// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// os_posix_mem.cpp: the POSIX side of src/os/nx_os.h -- VirtualAlloc/Free/Protect/Query and section objects.
//
// This is the one part of the shim that is not a rename. The guest address space is an identity map, so the runtime
// reserves exact addresses, commits and decommits inside a reservation at guest granularity (4 KiB, mem::kPage), and
// maps several views of one pagefile section so that the heap, the NVN memory pools and MapMemory aliases share pages
// (include/nxrt/memory.h). The bookkeeping stays at guest granularity. When host pages are larger, mprotect uses
// the union of the protections of all guest pages they cover. PAGE_EXECUTE* never adds PROT_EXEC because the
// recompiled game does not execute guest code from these mappings. A section is sparse POSIX shared memory:
// ftruncate sets its size without charging pages until first touch, and mmap(MAP_SHARED) gives its views the same pages.
#include "nx_os_internal.h"

#if !defined(_WIN32)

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

// ---- region table ------------------------------------------------------------------------------------------------
// Guest-granular bookkeeping for everything VirtualAlloc made or a section view mapped. Sorted by base, non-overlapping.
struct Region {
    uintptr_t base = 0;
    uintptr_t size = 0;
    uintptr_t alloc_base = 0;   // base of the allocation this entry came from (VirtualAlloc / MapViewOfFile); 0 = its own
    DWORD state = MEM_FREE;   // MEM_RESERVE or MEM_COMMIT
    DWORD protect = PAGE_NOACCESS;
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

// Merges the neighbours in [first, last] that describe the same thing now: one state, one protection, one mapping, one section
// slice. Splitting a region at both ends of every protect call otherwise leaves one entry per call behind, and every later call
// walks the table: the write tracker arms and disarms the same pages thousands of times a second. The caller holds g_reg_mu.
//
// `last` is region_split_at()'s answer for the end of the range, which is -1 when the range runs past the final region; the
// merge then walks to the end of the table. The region before `first` is considered too: restoring the protection a page
// already had splits it off and leaves the entry before it describing the same thing, so a repeated arm/disarm of the same
// pages would otherwise leave one entry per page.
void region_coalesce(size_t first, int last) {
    if (g_regions.size() < 2) return;
    const size_t end = last < 0 ? g_regions.size() : static_cast<size_t>(last);
    for (size_t i = first > 0 ? first - 1 : 0; i < end && i + 1 < g_regions.size();) {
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

// The host protection of one host page: the union (most permissive) of the committed guest pages inside it. A 4 KiB guest
// page cannot get a protection of its own if the host page is larger. Applying guest runs separately could remove write
// access from a sibling guest page that still needs it. The caller holds g_reg_mu.
//
// *i is where the walk left off: the first region that can still overlap a later page. Both lists are sorted, so a range is
// read in one forward pass over the table rather than once per page (the old form scanned every region for every page, and
// write tracking applies a range thousands of times a second).
int host_page_protect(uintptr_t h, size_t* i) {
    const uintptr_t end = h + host_page();
    int p = PROT_NONE;
    for (size_t k = *i; k < g_regions.size(); ++k) {
        const Region& r = g_regions[k];
        if (r.base >= end) break;
        if (r.base + r.size <= h) continue;
        if (r.state == MEM_COMMIT) p |= prot_of(r.protect);
    }
    while (*i < g_regions.size() && g_regions[*i].base + g_regions[*i].size <= h) ++*i;
    return p;
}

// Applies the guest-granular table to the host pages covering [base, base+size). Call after the table was updated; the
// pages outside [base, base+size) that share a host page with it are recomputed too. The caller holds g_reg_mu.
//
// One mprotect per run of pages that end up with the same protection, not one per page. This is the hot path of the write
// tracker: a per-page call would split VMAs and flush TLBs repeatedly across the same range.
bool apply_host_protect(uintptr_t base, uintptr_t size) {
    if (size == 0) return true;
    const uintptr_t page = host_page();
    const uintptr_t a = round_down(base), b = round_up(base + size);
    size_t i = 0;
    while (i < g_regions.size() && g_regions[i].base + g_regions[i].size <= a) ++i;
    uintptr_t run = a;
    int run_prot = host_page_protect(a, &i);
    for (uintptr_t h = a + page; h < b; h += page) {
        const int p = host_page_protect(h, &i);
        if (p == run_prot) continue;
        if (::mprotect(reinterpret_cast<void*>(run), h - run, run_prot) != 0) return false;
        run = h;
        run_prot = p;
    }
    return ::mprotect(reinterpret_cast<void*>(run), b - run, run_prot) == 0;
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
    if (size == 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const uintptr_t want = reinterpret_cast<uintptr_t>(addr);
    const uintptr_t bytes = static_cast<uintptr_t>(size);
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
        } else if (also_commit) {
            ::mprotect(reinterpret_cast<void*>(want), bytes, prot_of(protect));
        }
        Region r;
        r.base = want;
        r.size = bytes;
        r.state = also_commit ? MEM_COMMIT : MEM_RESERVE;
        r.protect = protect;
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
            r.own_mapping = true;
            r.alloc_base = r.base;
            region_insert(r);
            return p;
        }
        const int i = region_find(want);
        if (i < 0 || g_regions[static_cast<size_t>(i)].base + g_regions[static_cast<size_t>(i)].size < want + bytes) {
            SetLastError(ERROR_INVALID_ADDRESS);
            return nullptr;
        }
        // Mark [want, want+bytes) committed. A section view is already mapped (its pages read as zeros until touched),
        // so committing only applies the protection; a plain reservation needs the mprotect as well.
        const int lo = region_split_at(want);
        const int hi = region_split_at(want + bytes);
        for (int k = lo; k >= 0 && k < static_cast<int>(g_regions.size()); ++k) {
            Region& r = g_regions[static_cast<size_t>(k)];
            if (r.base >= want + bytes) break;
            if (r.state != MEM_RESERVE) continue;
            r.state = MEM_COMMIT;
            r.protect = protect;
        }
        if (lo >= 0) region_coalesce(static_cast<size_t>(lo), hi);
        if (!apply_host_protect(want, bytes)) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return nullptr;
        }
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
    Region& r = g_regions[static_cast<size_t>(i)];
    if (r.base != a) {
        // Only the first page of a region can be released.
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    if (type & MEM_RELEASE) {
        // The whole allocation goes, not only the entry the caller named: a VirtualProtect splits an allocation into several
        // entries, and releasing just the first one left the rest mapped (an old leak, and with the merge above, guest memory
        // that is still in use).
        const uintptr_t alloc = region_alloc(r);
        size_t first = static_cast<size_t>(i), last = first + 1;
        region_alloc_range(alloc, &first, &last);
        uintptr_t total = 0;
        for (size_t k = first; k < last; ++k) total += g_regions[k].size;
        ::munmap(reinterpret_cast<void*>(alloc), total);
        for (size_t k = first; k < last; ++k)
            if (g_regions[k].section) release(g_regions[k].section);
        g_regions.erase(g_regions.begin() + static_cast<std::ptrdiff_t>(first), g_regions.begin() + static_cast<std::ptrdiff_t>(last));
        return TRUE;
    }

    if (type & MEM_DECOMMIT) {
        if (r.section_view) {
            // Windows refuses VirtualFree(MEM_DECOMMIT) on a section view (ERROR_INVALID_PARAMETER); memory.cpp:574
            // documents that and uses VirtualProtect instead, so refusing here keeps the two platforms identical.
            SetLastError(ERROR_INVALID_PARAMETER);
            return FALSE;
        }
        const int lo = region_split_at(a);
        const int hi = region_split_at(a + size);
        for (int k = lo; k >= 0 && k < static_cast<int>(g_regions.size()); ++k) {
            Region& q = g_regions[static_cast<size_t>(k)];
            if (q.base >= a + size) break;
            if (q.state != MEM_COMMIT) continue;
            q.state = MEM_RESERVE;
            q.protect = PAGE_NOACCESS;
        }
        if (lo >= 0) region_coalesce(static_cast<size_t>(lo), hi);
        apply_host_protect(a, size);
        return TRUE;
    }

    SetLastError(ERROR_INVALID_PARAMETER);
    return FALSE;
}

BOOL VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old_protect) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(addr);
    if (a == 0 || size == 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    std::lock_guard<std::mutex> guard(g_reg_mu);
    const int i = region_find(a);
    if (i < 0) {
        SetLastError(ERROR_INVALID_ADDRESS);
        return FALSE;
    }
    if (old_protect) *old_protect = g_regions[static_cast<size_t>(i)].protect;
    const int lo = region_split_at(a);
    const int hi = region_split_at(a + size);
    for (int k = lo; k >= 0 && k < static_cast<int>(g_regions.size()); ++k) {
        Region& r = g_regions[static_cast<size_t>(k)];
        if (r.base >= a + size) break;
        r.protect = protect;
        if (r.state == MEM_RESERVE && (protect & 0xFF) != PAGE_NOACCESS) r.state = MEM_COMMIT;
    }
    if (lo >= 0) region_coalesce(static_cast<size_t>(lo), hi);
    // A guest run that shares a host page with another must not undo its protection.
    if (!apply_host_protect(a, size)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return TRUE;
}

BOOL VirtualProtectEx(HANDLE, LPVOID addr, SIZE_T size, DWORD protect, PDWORD old_protect) {
    return VirtualProtect(addr, size, protect, old_protect);
}

namespace {

// A page range that is not in the table: ask the kernel. Used by crash.cpp:88 (is this address readable?) and by
// diag/testtools walks over the module image, which is in the table, so this is the malloc'd-memory case.
bool host_region_of(uintptr_t a, uintptr_t* base, uintptr_t* size, int* prot) {
    // No portable query: probe one page with mincore, and report a single page so the caller re-queries the next one.
    unsigned char vec = 0;
    if (::mincore(reinterpret_cast<void*>(round_down(a)), host_page(), &vec) != 0) return false;
    *base = round_down(a);
    *size = host_page();
    *prot = PROT_READ | PROT_WRITE;
    return true;
}

}  // namespace

SIZE_T VirtualQuery(LPCVOID addr, MEMORY_BASIC_INFORMATION* mbi, SIZE_T len) {
    if (!mbi || len < sizeof(MEMORY_BASIC_INFORMATION)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    const uintptr_t a = reinterpret_cast<uintptr_t>(addr);
    std::memset(mbi, 0, sizeof *mbi);

    {
        std::lock_guard<std::mutex> guard(g_reg_mu);
        const int i = region_find(a);
        if (i >= 0) {
            const Region& r = g_regions[static_cast<size_t>(i)];
            mbi->BaseAddress = reinterpret_cast<PVOID>(r.base);
            mbi->AllocationBase = reinterpret_cast<PVOID>(r.base);
            mbi->AllocationProtect = r.protect;
            mbi->RegionSize = r.size;   // the whole region from BaseAddress, as Windows reports it (not the rest from `addr`)
            mbi->State = r.state;
            mbi->Protect = r.protect;
            mbi->Type = r.section_view ? MEM_MAPPED : MEM_PRIVATE;
            return sizeof *mbi;
        }
    }

    uintptr_t base = 0, size = 0;
    int prot = 0;
    if (!host_region_of(a, &base, &size, &prot)) {
        // Nothing there: report free space up to the next region the kernel knows about, which is what a caller
        // walking the address space expects (nvn_gpu_pool.cpp:127 breaks on State != MEM_COMMIT).
        mbi->BaseAddress = reinterpret_cast<PVOID>(a);
        mbi->RegionSize = host_page();
        mbi->State = MEM_FREE;
        mbi->Protect = PAGE_NOACCESS;
        mbi->Type = 0;
        return sizeof *mbi;
    }
    mbi->BaseAddress = reinterpret_cast<PVOID>(base);
    mbi->AllocationBase = reinterpret_cast<PVOID>(base);
    mbi->AllocationProtect = protect_of_posix(prot, false);
    mbi->RegionSize = size;
    mbi->State = MEM_COMMIT;
    mbi->Protect = protect_of_posix(prot, false);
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

LPVOID MapViewOfFileEx(HANDLE section, DWORD access, DWORD hi, DWORD lo, SIZE_T size, LPVOID at) {
    auto* s = as<SectionObj>(section, Kind::Section);
    if (!s) {
        SetLastError(ERROR_INVALID_HANDLE);
        return nullptr;
    }
    const uint64_t off = (static_cast<uint64_t>(hi) << 32) | lo;
    uint64_t bytes = size;
    if (bytes == 0) bytes = s->size - off;   // a zero size maps to the end of the section
    if (off >= s->size || off + bytes > s->size) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const int prot = (access & FILE_MAP_ALL_ACCESS & (FILE_MAP_READ | FILE_MAP_WRITE)) ? (PROT_READ | PROT_WRITE)
                                                                                      : PROT_READ;
    const uintptr_t want = reinterpret_cast<uintptr_t>(at);
    // Windows fails a fixed view when the range is occupied (ERROR_INVALID_ADDRESS); MAP_FIXED silently unmaps whatever
    // is there. MAP_FIXED_NOREPLACE lets callers such as heap_alias try the next address without destroying a mapping.
    const int flags = MAP_SHARED | (want ? MAP_FIXED_NOREPLACE : 0);

    // The requested protection is applied per view: the pages are already backed by the section, and a view of pages
    // the owner has not committed yet reads as zeros, which is what MapViewOfFile guarantees on Windows too.
    void* p = ::mmap(want ? reinterpret_cast<void*>(want) : nullptr, bytes, prot, flags, s->fd,
                     static_cast<off_t>(off));
    if (p == MAP_FAILED && want && errno == EINVAL) {
        // A kernel before 4.17 answers MAP_FIXED_NOREPLACE with EINVAL instead of EEXIST; that is the only case where the
        // range is worth taking unconditionally (nothing else asked for it).
        p = ::mmap(reinterpret_cast<void*>(want), bytes, prot, MAP_SHARED | MAP_FIXED, s->fd, static_cast<off_t>(off));
    }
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

    std::lock_guard<std::mutex> guard(g_reg_mu);
    Region r;
    r.base = reinterpret_cast<uintptr_t>(p);
    r.size = bytes;
    r.state = MEM_COMMIT;
    r.protect = protect_of_posix(prot, false);
    r.own_mapping = false;
    r.section_view = true;
    r.section_off = off;
    r.section = s;
    r.alloc_base = r.base;
    retain(s);
    region_insert(r);
    return p;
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
    if (i < 0 || g_regions[static_cast<size_t>(i)].base != a) {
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
