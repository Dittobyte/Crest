// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// os_posix_mem.cpp: the POSIX side of src/os/nx_os.h -- VirtualAlloc/Free/Protect/Query and section objects.
//
// This is the one part of the shim that is not a rename. The guest address space is an identity map, so the runtime
// reserves exact addresses, commits and decommits inside a reservation at guest granularity (4 KiB, mem::kPage), and
// maps several views of one pagefile section so that the heap, the NVN memory pools and MapMemory aliases share pages
// (include/nxrt/memory.h). Host and guest pages are both 4 KiB on Linux x86-64. PAGE_EXECUTE* never adds PROT_EXEC because the
// recompiled game does not execute guest code from these mappings. A section is sparse POSIX shared memory:
// ftruncate sets its size without charging pages until first touch, and mmap(MAP_SHARED) gives its views the same pages.
#include "nx_os_internal.h"

#if !defined(_WIN32)

#include "nx_os_crest.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

using namespace nxos;

namespace nxos {

struct SectionObj : Obj {
    int fd = -1;
    uint64_t size = 0;
    uintptr_t reserved_view = 0;   // the primary heap view, covering the whole section (g_reg_mu)
    std::string name;
    explicit SectionObj() : Obj(Kind::Section) {}
    ~SectionObj() override {
        if (fd >= 0) ::close(fd);
        if (!name.empty()) ::shm_unlink(name.c_str());
    }
};

}  // namespace nxos

namespace {

// ---- host page geometry ------------------------------------------------------------------------------------------
size_t host_page() {
    static const size_t p = [] {
        long v = sysconf(_SC_PAGESIZE);
        return v > 0 ? static_cast<size_t>(v) : 4096u;
    }();
    return p;
}

uintptr_t round_down(uintptr_t a) { return a & ~(static_cast<uintptr_t>(host_page()) - 1); }
uintptr_t round_up(uintptr_t a) { return round_down(a + host_page() - 1); }

bool page_range(uintptr_t addr, SIZE_T size, uintptr_t* first, uintptr_t* end) {
    if (!size || size > UINTPTR_MAX - addr || addr + size > UINTPTR_MAX - (host_page() - 1)) return false;
    *first = round_down(addr);
    *end = round_up(addr + size);
    return true;
}

// ---- region table ------------------------------------------------------------------------------------------------
// Guest-granular bookkeeping for everything VirtualAlloc made or a section view mapped. Sorted by base, non-overlapping.
struct Region {
    uintptr_t base = 0;
    uintptr_t size = 0;
    uintptr_t alloc_base = 0;   // base of the allocation this entry came from (VirtualAlloc / MapViewOfFile); 0 = its own
    DWORD state = MEM_FREE;   // MEM_RESERVE or MEM_COMMIT
    DWORD protect = PAGE_NOACCESS;
    DWORD alloc_protect = PAGE_NOACCESS;
    bool own_mapping = false;   // mmap'd by us: MEM_RELEASE munmaps it
    bool section_view = false;
    uint64_t section_off = 0;
    SectionObj* section = nullptr;   // retained while the view exists
};

std::mutex g_reg_mu;
std::vector<Region> g_regions;   // sorted by base

int region_find(uintptr_t a) {
    // Binary search for the region containing `a`.
    size_t lo = 0, hi = g_regions.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (g_regions[mid].base + g_regions[mid].size <= a) lo = mid + 1;
        else hi = mid;
    }
    if (lo < g_regions.size() && g_regions[lo].base <= a) return static_cast<int>(lo);
    return -1;
}

void region_insert(const Region& r) {
    size_t i = 0;
    while (i < g_regions.size() && g_regions[i].base < r.base) ++i;
    g_regions.insert(g_regions.begin() + static_cast<std::ptrdiff_t>(i), r);
}

// Splits the region containing `a` so that a region boundary lands exactly on `a`. Returns the index of the region
// that starts at `a`, or -1.
int region_split_at(uintptr_t a) {
    const int i = region_find(a);
    if (i < 0) return -1;
    Region& r = g_regions[static_cast<size_t>(i)];
    if (r.base == a) return i;
    Region tail = r;
    tail.base = a;
    tail.size = r.base + r.size - a;
    if (tail.section_view) {
        tail.section_off = r.section_off + (a - r.base);
        if (tail.section) retain(tail.section);
    }
    r.size = a - r.base;
    g_regions.insert(g_regions.begin() + i + 1, tail);
    return i + 1;
}

uintptr_t region_alloc(const Region& r) { return r.alloc_base ? r.alloc_base : r.base; }

// A protection or state change may cross splits but never the end of one allocation.
int region_range(uintptr_t base, uintptr_t end, bool committed_only) {
    const int first = region_find(base);
    if (first < 0) return -1;
    const uintptr_t alloc = region_alloc(g_regions[static_cast<size_t>(first)]);
    for (size_t i = static_cast<size_t>(first); i < g_regions.size(); ++i) {
        const Region& r = g_regions[i];
        if (r.base > base || region_alloc(r) != alloc || (committed_only && r.state != MEM_COMMIT)) break;
        base = r.base + r.size;
        if (base >= end) return first;
    }
    return -1;
}

// The entries of one allocation: a contiguous, sorted range (a region only splits into neighbours). Sets [first, last).
bool region_alloc_range(uintptr_t alloc, size_t* first, size_t* last) {
    bool found = false;
    for (size_t k = 0; k < g_regions.size(); ++k) {
        if (region_alloc(g_regions[k]) != alloc) continue;
        if (!found) {
            *first = k;
            found = true;
        }
        *last = k + 1;
    }
    return found;
}

// Merge matching neighbours at or inside the changed boundaries. Repeated protect/restore cycles must not fragment the table.
// The caller holds g_reg_mu.
void region_coalesce(size_t first, uintptr_t end) {
    if (g_regions.size() < 2) return;
    for (size_t i = first > 0 ? first - 1 : 0; i + 1 < g_regions.size() && g_regions[i + 1].base <= end;) {
        Region& x = g_regions[i];
        const Region& y = g_regions[i + 1];
        // Two allocations that happen to sit next to each other with the same state are not one region: merging them makes
        // VirtualFree/UnmapViewOfFile of the second fail and releasing the first unmap both, which is guest memory still in
        // use.
        const bool same = x.base + x.size == y.base && region_alloc(x) == region_alloc(y) && x.state == y.state && x.protect == y.protect &&
                          x.own_mapping == y.own_mapping && x.section_view == y.section_view && x.section == y.section &&
                          (!x.section_view || x.section_off + x.size == y.section_off);
        if (!same) {
            ++i;
            continue;
        }
        if (y.section_view && y.section) release(y.section);   // the merged entry keeps x's reference
        x.size += y.size;
        g_regions.erase(g_regions.begin() + static_cast<std::ptrdiff_t>(i + 1));
    }
}

// ---- protection translation -------------------------------------------------------------------------------------
// Guest mappings do not need PROT_EXEC.
int prot_of(DWORD protect) {
    const DWORD p = protect & 0xFF;
    switch (p) {
        case PAGE_READONLY: return PROT_READ;
        case PAGE_READWRITE: return PROT_READ | PROT_WRITE;
        case PAGE_WRITECOPY: return PROT_READ | PROT_WRITE;
        case PAGE_EXECUTE: return PROT_READ;
        case PAGE_EXECUTE_READ: return PROT_READ;
        case PAGE_EXECUTE_READWRITE: return PROT_READ | PROT_WRITE;
        case PAGE_EXECUTE_WRITECOPY: return PROT_READ | PROT_WRITE;
        case PAGE_NOACCESS:
        default: return PROT_NONE;
    }
}

DWORD protect_of_posix(int prot, bool writable_copy) {
    const bool r = (prot & PROT_READ) != 0, w = (prot & PROT_WRITE) != 0;
    if (w) return writable_copy ? PAGE_WRITECOPY : PAGE_READWRITE;
    if (r) return PAGE_READONLY;
    return PAGE_NOACCESS;
}

// Keep Win32-only protection bits if the kernel still has the permissions the shim applied.
DWORD effective_protect(DWORD recorded, DWORD host) {
    if (!host || (!(host & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) && prot_of(recorded) == prot_of(host)))
        return recorded;
    return host;
}

bool permits_protect(const Region& r, DWORD protect) {
    // The fd is writable even for a read-only view, so mprotect alone cannot enforce the view's access.
    return !r.section_view || !(prot_of(protect) & PROT_WRITE) || (prot_of(r.alloc_protect) & PROT_WRITE);
}

void region_update(uintptr_t base, uintptr_t end, DWORD state, DWORD protect) {
    const auto first = static_cast<size_t>(region_split_at(base));
    region_split_at(end);
    for (size_t i = first; i < g_regions.size() && g_regions[i].base < end; ++i) {
        g_regions[i].state = state;
        g_regions[i].protect = protect;
    }
    region_coalesce(first, end);
}

// A failed mprotect can leave earlier VMAs changed. Publish the effective permissions for the changed prefix.
bool region_protect(uintptr_t base, uintptr_t end, DWORD state, DWORD protect) {
    if (::mprotect(reinterpret_cast<void*>(base), end - base, prot_of(protect)) == 0) {
        region_update(base, end, state, protect);
        return true;
    }
    const int error = errno;
    for (uintptr_t a = base; a < end;) {
        uintptr_t vma_base, vma_end;
        const DWORD host = nx_os_vm_protection(a, vma_base, vma_end);
        if (!host) break;
        const Region& r = g_regions[static_cast<size_t>(region_find(a))];
        const uintptr_t next = std::min({end, vma_end, r.base + r.size});
        // A reserve already has no access. A failed commit to PAGE_NOACCESS has not made it accessible and need
        // not change its logical state. For other protections record every reserve that became accessible.
        if (prot_of(host) == prot_of(protect) && (r.state != MEM_RESERVE || prot_of(protect) != PROT_NONE))
            region_update(a, next, state, protect);
        a = next;
    }
    nxos_set_error_from_errno(error);
    return false;
}

// ---- the free/occupied question for a fixed reservation -----------------------------------------------------------
// Reserve [base, base+size) without replacing any existing mapping.
bool reserve_exact(uintptr_t base, uintptr_t size) {
    void* p = ::mmap(reinterpret_cast<void*>(base), size, PROT_NONE,
                     MAP_PRIVATE | MAP_ANON | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return false;
    if (reinterpret_cast<uintptr_t>(p) != base) {
        ::munmap(p, size);
        return false;
    }
    return true;
}

// Any region the shim already owns that intersects [base, base+size)? (The caller holds g_reg_mu.)
bool region_overlaps(uintptr_t base, uintptr_t size) {
    for (const Region& r : g_regions) {
        if (r.base >= base + size) break;
        if (r.base + r.size > base) return true;
    }
    return false;
}

}  // namespace

// ==================================================================================================================
// VirtualAlloc / VirtualFree / VirtualProtect / VirtualQuery
// ==================================================================================================================
LPVOID VirtualAlloc(LPVOID addr, SIZE_T size, DWORD type, DWORD protect) {
    uintptr_t want, end;
    if (!page_range(reinterpret_cast<uintptr_t>(addr), size, &want, &end) || (addr && !want)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const uintptr_t bytes = end - want;
    std::lock_guard<std::mutex> guard(g_reg_mu);

    if (type & MEM_RESERVE) {
        // MEM_RESERVE | MEM_COMMIT reserves and makes the pages accessible in one call, as the Windows API does.
        const bool also_commit = (type & MEM_COMMIT) != 0;
        if (want == 0) {
            void* p = ::mmap(nullptr, bytes, also_commit ? prot_of(protect) : PROT_NONE,
                             MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
            if (p == MAP_FAILED) {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return nullptr;
            }
            Region r;
            r.base = reinterpret_cast<uintptr_t>(p);
            r.size = bytes;
            r.state = also_commit ? MEM_COMMIT : MEM_RESERVE;
            r.protect = protect;
            r.alloc_protect = protect;
            r.own_mapping = true;
            r.alloc_base = r.base;
            region_insert(r);
            return p;
        }
        if (region_overlaps(want, bytes)) {
            SetLastError(ERROR_INVALID_ADDRESS);
            return nullptr;
        }
        if (!reserve_exact(want, bytes)) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return nullptr;
        }
        if (also_commit && ::mprotect(reinterpret_cast<void*>(want), bytes, prot_of(protect)) != 0) {
            const int e = errno;
            ::munmap(reinterpret_cast<void*>(want), bytes);
            nxos_set_error_from_errno(e);
            return nullptr;
        }
        Region r;
        r.base = want;
        r.size = bytes;
        r.state = also_commit ? MEM_COMMIT : MEM_RESERVE;
        r.protect = protect;
        r.alloc_protect = protect;
        r.own_mapping = true;
        r.alloc_base = r.base;
        region_insert(r);
        return reinterpret_cast<LPVOID>(want);
    }

    if (type & MEM_COMMIT) {
        if (want == 0) {
            void* p = ::mmap(nullptr, bytes, prot_of(protect), MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
            if (p == MAP_FAILED) {
                SetLastError(ERROR_NOT_ENOUGH_MEMORY);
                return nullptr;
            }
            Region r;
            r.base = reinterpret_cast<uintptr_t>(p);
            r.size = bytes;
            r.state = MEM_COMMIT;
            r.protect = protect;
            r.alloc_protect = protect;
            r.own_mapping = true;
            r.alloc_base = r.base;
            region_insert(r);
            return p;
        }
        const int i = region_range(want, end, false);
        if (i < 0) {
            SetLastError(ERROR_INVALID_ADDRESS);
            return nullptr;
        }
        const Region r = g_regions[static_cast<size_t>(i)];
        if (!permits_protect(r, protect)) {
            SetLastError(ERROR_ACCESS_DENIED);
            return nullptr;
        }
        // Committing through an alias also commits the corresponding reserved pages in the primary view. Already
        // committed pages keep their per-view protection, including no-access pages from heap_decommit.
        if (r.section && r.section->reserved_view && region_alloc(r) != r.section->reserved_view) {
            uintptr_t a = r.section->reserved_view + r.section_off + (want - r.base);
            const uintptr_t stop = a + bytes;
            while (a < stop) {
                const Region& peer = g_regions[static_cast<size_t>(region_find(a))];
                const uintptr_t next = std::min(stop, peer.base + peer.size);
                if (peer.state == MEM_RESERVE) {
                    if (!region_protect(a, next, MEM_COMMIT, peer.alloc_protect)) return nullptr;
                }
                a = next;
            }
        }
        // A section page may already be committed but protected after heap_decommit. Restore access in this view.
        if (!region_protect(want, end, MEM_COMMIT, protect)) return nullptr;
        return reinterpret_cast<LPVOID>(want);
    }

    SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
}

LPVOID VirtualAllocEx(HANDLE, LPVOID addr, SIZE_T size, DWORD type, DWORD protect) {
    return VirtualAlloc(addr, size, type, protect);
}

BOOL VirtualFree(LPVOID addr, SIZE_T size, DWORD type) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(addr);
    if (a == 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    std::lock_guard<std::mutex> guard(g_reg_mu);
    const int i = region_find(a);
    if (i < 0) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }
    const Region& r = g_regions[static_cast<size_t>(i)];

    if (type & MEM_RELEASE) {
        // A protection change can split an allocation into several entries, but release always frees the whole allocation.
        const uintptr_t alloc = region_alloc(r);
        if (a != alloc || size || r.section_view) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        size_t first = static_cast<size_t>(i), last = first + 1;
        region_alloc_range(alloc, &first, &last);
        uintptr_t total = 0;
        for (size_t k = first; k < last; ++k) total += g_regions[k].size;
        if (::munmap(reinterpret_cast<void*>(alloc), total) != 0) {
            nxos_set_error_from_errno(errno);
            return FALSE;
        }
        g_regions.erase(g_regions.begin() + static_cast<std::ptrdiff_t>(first), g_regions.begin() + static_cast<std::ptrdiff_t>(last));
        return TRUE;
    }

    if (type & MEM_DECOMMIT) {
        if (r.section_view) {
            // Heap sections use VirtualProtect to remove access from the primary view without discarding shared contents.
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        uintptr_t first, end;
        if (!page_range(a, size, &first, &end) || region_range(first, end, false) < 0 || !r.own_mapping) {
            SetLastError(ERROR_INVALID_ADDRESS);
            return FALSE;
        }
        // Replace only pages of this owned private reservation. They keep their address and read as zero after recommit.
        if (::mmap(reinterpret_cast<void*>(first), end - first, PROT_NONE,
                   MAP_PRIVATE | MAP_ANON | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED) {
            nxos_set_error_from_errno(errno);
            return FALSE;
        }
        region_update(first, end, MEM_RESERVE, PAGE_NOACCESS);
        return TRUE;
    }

    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

BOOL VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old_protect) {
    uintptr_t a, end;
    if (!page_range(reinterpret_cast<uintptr_t>(addr), size, &a, &end) || !a) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    std::lock_guard<std::mutex> guard(g_reg_mu);
    const int i = region_range(a, end, true);
    if (i < 0) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }
    const Region& r = g_regions[static_cast<size_t>(i)];
    if (!permits_protect(r, protect)) {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    const DWORD old = old_protect ? effective_protect(r.protect, nx_os_ww_protection(a)) : 0;
    if (!region_protect(a, end, MEM_COMMIT, protect)) return FALSE;
    if (old_protect) *old_protect = old;
    return TRUE;
}

BOOL VirtualProtectEx(HANDLE, LPVOID addr, SIZE_T size, DWORD protect, PDWORD old_protect) {
    return VirtualProtect(addr, size, protect, old_protect);
}

SIZE_T VirtualQuery(LPCVOID addr, MEMORY_BASIC_INFORMATION* mbi, SIZE_T len) {
    if (!mbi || len < sizeof(MEMORY_BASIC_INFORMATION)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    const uintptr_t a = round_down(reinterpret_cast<uintptr_t>(addr));
    std::memset(mbi, 0, sizeof *mbi);

    std::lock_guard<std::mutex> guard(g_reg_mu);
    const int i = region_find(a);
    uintptr_t base = 0, end = 0;
    // The table owns state and allocation bounds. Write-watch changes the kernel protection without taking this lock.
    const DWORD host = nx_os_vm_protection(a, base, end);
    if (i >= 0) {
        const Region& r = g_regions[static_cast<size_t>(i)];
        const uintptr_t first = host ? std::max(base, r.base) : r.base;
        const uintptr_t last = host ? std::min(end, r.base + r.size) : r.base + r.size;
        mbi->BaseAddress = reinterpret_cast<PVOID>(first);
        mbi->AllocationBase = reinterpret_cast<PVOID>(region_alloc(r));
        mbi->AllocationProtect = r.alloc_protect;
        mbi->RegionSize = last - first;
        mbi->State = r.state;
        mbi->Protect = r.state == MEM_COMMIT ? effective_protect(r.protect, host) : 0;
        mbi->Type = r.section_view ? MEM_MAPPED : MEM_PRIVATE;
        return sizeof *mbi;
    }

    if (!end) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return 0;
    }
    if (!host) {
        // A fixed-address caller needs the length of the gap, not just whether its first page is free.
        mbi->BaseAddress = reinterpret_cast<PVOID>(a);
        mbi->RegionSize = end - a;
        mbi->State = MEM_FREE;
        return sizeof *mbi;
    }
    // A native VMA may extend past a boundary known only to the shim.
    const auto next = std::upper_bound(g_regions.begin(), g_regions.end(), a,
                                       [](uintptr_t p, const Region& r) { return p < r.base; });
    if (next != g_regions.end()) end = std::min(end, next->base);
    if (next != g_regions.begin()) {
        const Region& prev = *(next - 1);
        base = std::max(base, prev.base + prev.size);
    }
    mbi->BaseAddress = reinterpret_cast<PVOID>(base);
    mbi->AllocationBase = reinterpret_cast<PVOID>(base);
    mbi->AllocationProtect = host;
    mbi->RegionSize = end - base;
    mbi->State = MEM_COMMIT;
    mbi->Protect = host;
    mbi->Type = MEM_PRIVATE;
    return sizeof *mbi;
}

SIZE_T VirtualQueryEx(HANDLE, LPCVOID addr, MEMORY_BASIC_INFORMATION* mbi, SIZE_T len) {
    return VirtualQuery(addr, mbi, len);
}

BOOL FlushInstructionCache(HANDLE, LPCVOID, SIZE_T) { return TRUE; }   // guest mappings contain no executable host code

// ==================================================================================================================
// system information
// ==================================================================================================================
void GetSystemInfo(LPSYSTEM_INFO si) {
    if (!si) return;
    std::memset(si, 0, sizeof *si);
    si->wProcessorArchitecture = PROCESSOR_ARCHITECTURE_AMD64;
    si->dwPageSize = static_cast<DWORD>(host_page());
    si->lpMinimumApplicationAddress = reinterpret_cast<LPVOID>(static_cast<uintptr_t>(0x10000));
    si->lpMaximumApplicationAddress = reinterpret_cast<LPVOID>(~static_cast<uintptr_t>(0));
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    si->dwNumberOfProcessors = n > 0 ? static_cast<DWORD>(n) : 1;
    si->dwActiveProcessorMask = (si->dwNumberOfProcessors < 64) ? ((static_cast<DWORD_PTR>(1) << si->dwNumberOfProcessors) - 1)
                                                                : ~static_cast<DWORD_PTR>(0);
    si->dwAllocationGranularity = 0x10000;   // mem::kAllocGranularity: every section view starts on a 64 KiB boundary
    si->dwProcessorType = 0;
    si->wProcessorLevel = 0;
    si->wProcessorRevision = 0;
}

void GetNativeSystemInfo(LPSYSTEM_INFO si) { GetSystemInfo(si); }

BOOL GlobalMemoryStatusEx(LPMEMORYSTATUSEX ms) {
    if (!ms || ms->dwLength < sizeof(MEMORYSTATUSEX)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    struct sysinfo info{};
    const uint64_t mem = sysinfo(&info) == 0 ? static_cast<uint64_t>(info.totalram) * info.mem_unit : 0;
    ms->ullTotalPhys = mem;
    ms->ullAvailPhys = mem;   // unified memory: free RAM is not a meaningful number for the guest
    ms->ullTotalPageFile = mem;
    ms->ullAvailPageFile = mem;
    ms->ullTotalVirtual = mem;
    ms->ullAvailVirtual = mem;
    ms->ullAvailExtendedVirtual = 0;
    ms->dwMemoryLoad = 0;
    return TRUE;
}

// ==================================================================================================================
// sections
// ==================================================================================================================
namespace {
std::atomic<uint32_t> g_section_seq{1};
}

HANDLE CreateFileMappingW(HANDLE file, void*, DWORD protect, DWORD hi, DWORD lo, LPCWSTR) {
    if (file != INVALID_HANDLE_VALUE) {
        // A named file mapping over a real file is not used by the runtime; refuse rather than silently alias the fd.
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return nullptr;
    }
    if (!(protect & (SEC_RESERVE | SEC_COMMIT | SEC_IMAGE)) && !(protect & (PAGE_READWRITE | PAGE_READONLY))) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const uint64_t size = (static_cast<uint64_t>(hi) << 32) | lo;
    if (size == 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    // After Recompia (Dittobyte/Recompia, runtime/src/os/os_posix_mem.cpp at cc422cb3).
    // A memfd stays sparse until touched, shares pages across views, and does not use the /dev/shm mount.
    const int memfd = ::memfd_create("nxrt-section", MFD_CLOEXEC);
    if (memfd >= 0) {
        if (::ftruncate(memfd, static_cast<off_t>(size)) != 0) {
            const int e = errno;
            ::close(memfd);
            nxos_set_error_from_errno(e);
            return nullptr;
        }
        auto* s = new SectionObj();
        s->fd = memfd;
        s->size = size;
        return s;
    }
    if (const int e = errno; e != ENOSYS) {
        nxos_set_error_from_errno(e);
        return nullptr;
    }
    static std::atomic_flag fallback_logged{};
    if (!fallback_logged.test_and_set(std::memory_order_relaxed))
        std::fprintf(stderr, "nxos: memfd_create unavailable (ENOSYS); using /dev/shm for sections\n");
    char name[64];
    for (int attempt = 0; attempt < 8; attempt++) {
        const uint32_t id = g_section_seq.fetch_add(1, std::memory_order_relaxed);
        std::snprintf(name, sizeof name, "/nxrt.%u.%u", static_cast<unsigned>(getpid()), id);
        const int fd = ::shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd < 0) {
            if (errno == EEXIST) continue;
            nxos_set_error_from_errno(errno);
            return nullptr;
        }
        // ftruncate on a POSIX shm object is sparse: pages are charged on first touch, which is exactly SEC_RESERVE.
        if (::ftruncate(fd, static_cast<off_t>(size)) != 0) {
            const int e = errno;
            ::close(fd);
            ::shm_unlink(name);
            nxos_set_error_from_errno(e);
            return nullptr;
        }
        // Unlinked at once: the fd keeps the object alive, and a crash (which never runs a destructor) leaves nothing
        // behind to fill tmpfs and cause later mappings to fault with SIGBUS on first touch.
        ::shm_unlink(name);
        auto* s = new SectionObj();
        s->fd = fd;
        s->size = size;
        s->name = name;
        return s;
    }
    SetLastError(ERROR_ALREADY_EXISTS);
    return nullptr;
}

HANDLE CreateFileMappingA(HANDLE file, void* sa, DWORD protect, DWORD hi, DWORD lo, LPCSTR) {
    return CreateFileMappingW(file, sa, protect, hi, lo, nullptr);
}

namespace nxos {

bool reserve_section_pages(void* addr, size_t size) {
    uintptr_t base, end;
    if (!page_range(reinterpret_cast<uintptr_t>(addr), size, &base, &end)) return false;
    std::lock_guard<std::mutex> guard(g_reg_mu);
    const int i = region_range(base, end, false);
    if (i < 0) return false;
    const Region& r = g_regions[static_cast<size_t>(i)];
    if (!r.section || r.section->reserved_view != region_alloc(r)) return false;
    if (::mprotect(reinterpret_cast<void*>(base), end - base, PROT_NONE) != 0) return false;
    region_update(base, end, MEM_RESERVE, PAGE_NOACCESS);
    return true;
}

LPVOID map_section_view(HANDLE section, DWORD access, uint64_t off, SIZE_T size, LPVOID at, bool reserved) {
    auto* s = as<SectionObj>(section, Kind::Section);
    if (!s) {
        SetLastError(ERROR_INVALID_HANDLE);
        return nullptr;
    }
    if (off >= s->size || size > s->size - off) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const uint64_t bytes = size ? size : s->size - off;   // a zero size maps to the end of the section
    const int prot = (access & FILE_MAP_WRITE) ? PROT_READ | PROT_WRITE : PROT_READ;
    const uintptr_t want = reinterpret_cast<uintptr_t>(at);
    // Windows fails a fixed view when the range is occupied (ERROR_INVALID_ADDRESS); MAP_FIXED silently unmaps whatever
    // is there. MAP_FIXED_NOREPLACE lets callers such as heap_alias try the next address without destroying a mapping.
    const int flags = MAP_SHARED | (want ? MAP_FIXED_NOREPLACE : 0);

    std::lock_guard<std::mutex> guard(g_reg_mu);
    if (reserved && (!want || off || bytes != s->size || s->reserved_view)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    // The primary heap view starts reserved. Other views keep their own protection and share the same sparse backing.
    void* p = ::mmap(at, bytes, reserved ? PROT_NONE : prot, flags, s->fd,
                     static_cast<off_t>(off));
    if (p == MAP_FAILED) {
        if (errno == EEXIST) SetLastError(ERROR_INVALID_ADDRESS);
        else nxos_set_error_from_errno(errno);
        return nullptr;
    }
    if (want && reinterpret_cast<uintptr_t>(p) != want) {
        ::munmap(p, bytes);
        SetLastError(ERROR_INVALID_ADDRESS);
        return nullptr;
    }

    Region r;
    r.base = reinterpret_cast<uintptr_t>(p);
    r.size = round_up(bytes);
    r.state = reserved ? MEM_RESERVE : MEM_COMMIT;
    r.alloc_protect = protect_of_posix(prot, false);
    r.protect = reserved ? PAGE_NOACCESS : r.alloc_protect;
    r.own_mapping = false;
    r.section_view = true;
    r.section_off = off;
    r.section = s;
    r.alloc_base = r.base;
    if (reserved) s->reserved_view = r.base;
    retain(s);
    region_insert(r);
    return p;
}

}  // namespace nxos

LPVOID MapViewOfFileEx(HANDLE section, DWORD access, DWORD hi, DWORD lo, SIZE_T size, LPVOID at) {
    return nxos::map_section_view(section, access, (static_cast<uint64_t>(hi) << 32) | lo, size, at, false);
}

LPVOID MapViewOfFile(HANDLE section, DWORD access, DWORD hi, DWORD lo, SIZE_T size) {
    return MapViewOfFileEx(section, access, hi, lo, size, nullptr);
}

BOOL UnmapViewOfFile(LPCVOID view) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(view);
    if (!a) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    std::lock_guard<std::mutex> guard(g_reg_mu);
    const int i = region_find(a);
    if (i < 0 || region_alloc(g_regions[static_cast<size_t>(i)]) != a || !g_regions[static_cast<size_t>(i)].section_view) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }
    Region& r = g_regions[static_cast<size_t>(i)];
    // a view split by VirtualProtect is several entries: unmap the whole allocation and drop all of them
    const uintptr_t alloc = region_alloc(r);
    size_t first = static_cast<size_t>(i), last = first + 1;
    region_alloc_range(alloc, &first, &last);
    uintptr_t total = 0;
    for (size_t k = first; k < last; ++k) total += g_regions[k].size;
    if (::munmap(reinterpret_cast<void*>(alloc), total) != 0) {
        nxos_set_error_from_errno(errno);
        return FALSE;
    }
    if (r.section->reserved_view == a) r.section->reserved_view = 0;
    for (size_t k = first; k < last; ++k)
        if (g_regions[k].section) release(g_regions[k].section);
    g_regions.erase(g_regions.begin() + static_cast<std::ptrdiff_t>(first), g_regions.begin() + static_cast<std::ptrdiff_t>(last));
    return TRUE;
}

BOOL FlushViewOfFile(LPCVOID view, SIZE_T size) {
    if (!view) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    // msync on shared memory is a no-op the kernel does not need; report success so the callers do not log a failure.
    (void)size;
    return TRUE;
}

#endif  // !_WIN32
