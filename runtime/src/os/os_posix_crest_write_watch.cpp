// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nx_os.h"

#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

namespace {

uint32_t protection(bool r, bool w, bool x) {
    if (x) return w ? PAGE_EXECUTE_READWRITE : r ? PAGE_EXECUTE_READ : PAGE_EXECUTE;
    return w ? PAGE_READWRITE : r ? PAGE_READONLY : PAGE_NOACCESS;
}

uintptr_t hex(const char*& p) {
    uintptr_t n = 0;
    for (; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'); ++p)
        n = n * 16 + (*p <= '9' ? *p - '0' : *p - 'a' + 10);
    return n;
}

uint32_t maps_protection(int fd, uintptr_t addr, uintptr_t* end) {
    // Only the two addresses and permissions matter. Pathnames can exceed a buffer or contain spaces.
    char header[40], buf[4096];
    size_t used = 0;
    for (;;) {
        const long n = syscall(SYS_read, fd, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return 0;
        for (long i = 0; i < n; ++i) {
            if (buf[i] != '\n') {
                if (used < sizeof header - 1) header[used++] = buf[i];
                continue;
            }
            header[used] = '\0';
            const char* p = header;
            const uintptr_t lo = hex(p);
            if (addr < lo) return 0;
            if (*p++ != '-') return 0;
            const uintptr_t hi = hex(p);
            if (addr < hi) {
                if (*p++ != ' ' || header + used - p < 3) return 0;
                if (end) *end = hi;
                return protection(p[0] == 'r', p[1] == 'w', p[2] == 'x');
            }
            used = 0;
        }
    }
}

}  // namespace

bool nx_os_ww_protect(void* addr, size_t size, uint32_t access) {
    if (access != PAGE_READWRITE && access != PAGE_READONLY && access != PAGE_NOACCESS) return false;
    const int prot = access == PAGE_READWRITE ? PROT_READ | PROT_WRITE : access == PAGE_READONLY ? PROT_READ : PROT_NONE;
    const int saved = errno;
    const bool ok = syscall(SYS_mprotect, addr, size, prot) == 0;
    errno = saved;
    return ok;
}

uint32_t nx_os_ww_protection(uintptr_t addr, uintptr_t* end) {
    const int fd = static_cast<int>(syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
    if (fd < 0) return 0;
    uint32_t pr;
#ifdef PROCMAP_QUERY
    // Newer kernels can look up one VMA without walking the process's maps. Older kernels use the same file as text.
    procmap_query query{};
    query.size = sizeof query;
    query.query_addr = addr;
    if (syscall(SYS_ioctl, fd, PROCMAP_QUERY, &query) == 0) {
        if (end) *end = query.vma_end;
        pr = protection(query.vma_flags & PROCMAP_QUERY_VMA_READABLE, query.vma_flags & PROCMAP_QUERY_VMA_WRITABLE,
                        query.vma_flags & PROCMAP_QUERY_VMA_EXECUTABLE);
    } else if (errno == ENOENT) {
        pr = 0;
    } else
#endif
    {
        pr = maps_protection(fd, addr, end);
    }
    syscall(SYS_close, fd);
    return pr;
}

void nx_os_ww_wait(bool sleep) {
    if (!sleep) {
        syscall(SYS_sched_yield);
        return;
    }
    timespec left{0, 1000000};
    while (syscall(SYS_nanosleep, &left, &left) < 0 && errno == EINTR) {}
}
