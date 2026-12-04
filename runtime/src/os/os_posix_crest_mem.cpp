// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "nx_os.h"
#include "nx_os_crest.h"

#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace nxos {
void* map_section_view(void* section, uint32_t access, uint64_t offset, size_t size, void* addr, bool reserved);
bool reserve_section_pages(void* addr, size_t size);
}

namespace {

uint32_t protection(bool r, bool w, bool x) {
    if (x) return w ? PAGE_EXECUTE_READWRITE : r ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
    return w ? PAGE_READWRITE : r ? PAGE_READONLY : PAGE_NOACCESS;
}

// Keep a descriptor available for fault recovery and queries after a failed VM operation.
const pid_t g_maps_pid = getpid();
const int g_maps_fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);

uintptr_t hex(const char*& p) {
    uintptr_t n = 0;
    for (; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'); ++p)
        n = n * 16 + (*p <= '9' ? *p - '0' : *p - 'a' + 10);
    return n;
}

uint32_t maps_protection(int fd, uintptr_t addr, uintptr_t& base, uintptr_t& end) {
    // Older kernels expose the same VMA bounds as text. Use a private offset so concurrent fault handlers do not share a cursor.
    char header[40], buf[4096];
    size_t used = 0;
    off_t offset = 0;
    for (;;) {
        const long n = syscall(SYS_pread64, fd, buf, sizeof buf, offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) {
            if (n == 0) end = UINTPTR_MAX;
            return 0;
        }
        offset += n;
        for (long i = 0; i < n; ++i) {
            if (buf[i] != '\n') {
                if (used < sizeof header - 1) header[used++] = buf[i];
                continue;
            }
            header[used] = '\0';
            const char* p = header;
            const uintptr_t lo = hex(p);
            if (addr < lo) {
                end = lo;
                return 0;
            }
            if (*p++ != '-') return 0;
            const uintptr_t hi = hex(p);
            if (addr < hi) {
                if (*p++ != ' ' || header + used - p < 3) return 0;
                base = lo;
                end = hi;
                return protection(p[0] == 'r', p[1] == 'w', p[2] == 'x');
            }
            used = 0;
        }
    }
}

uint32_t vm_protection(int fd, uintptr_t addr, uintptr_t& base, uintptr_t& end) {
#ifdef PROCMAP_QUERY
    procmap_query query{};
    query.size = sizeof query;
    query.query_addr = addr;
    query.query_flags = PROCMAP_QUERY_COVERING_OR_NEXT_VMA;
    if (syscall(SYS_ioctl, fd, PROCMAP_QUERY, &query) == 0) {
        if (addr < query.vma_start) {
            end = query.vma_start;
            return 0;
        }
        base = query.vma_start;
        end = query.vma_end;
        return protection(query.vma_flags & PROCMAP_QUERY_VMA_READABLE, query.vma_flags & PROCMAP_QUERY_VMA_WRITABLE,
                          query.vma_flags & PROCMAP_QUERY_VMA_EXECUTABLE);
    }
    if (errno == ENOENT) {
        end = UINTPTR_MAX;
        return 0;
    }
#endif
    return maps_protection(fd, addr, base, end);
}

}  // namespace

uint32_t nx_os_vm_protection(uintptr_t addr, uintptr_t& base, uintptr_t& end) {
    base = end = 0;
    // A maps fd opened before fork describes the parent's memory, not the child's.
    if (g_maps_fd >= 0 && syscall(SYS_getpid) == g_maps_pid) return vm_protection(g_maps_fd, addr, base, end);
    const int fd = static_cast<int>(syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
    if (fd < 0) return 0;
    const uint32_t result = vm_protection(fd, addr, base, end);
    syscall(SYS_close, fd);
    return result;
}

void* nx_os_heap_reserve_view(void* section, void* addr, size_t size) {
    // Keep the reservation policy on the primary view. Other views share the same sparse backing.
    return nxos::map_section_view(section, FILE_MAP_ALL_ACCESS, 0, size, addr, true);
}

bool nx_os_heap_cancel_lazy(void* addr, size_t size) {
    // These pages never faulted in. Restore their reservation without changing any alias view.
    return nxos::reserve_section_pages(addr, size);
}

#endif
