// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nx_os.h"

#include <cerrno>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

bool nx_os_ww_protect(void* addr, size_t size, uint32_t access) {
    if (access != PAGE_READWRITE && access != PAGE_READONLY && access != PAGE_NOACCESS) return false;
    const int prot = access == PAGE_READWRITE ? PROT_READ | PROT_WRITE : access == PAGE_READONLY ? PROT_READ : PROT_NONE;
    const int saved = errno;
    const bool ok = mprotect(addr, size, prot) == 0;
    errno = saved;
    return ok;
}

uint32_t nx_os_ww_protection(uintptr_t addr, uintptr_t* end) {
    const int saved = errno;
    uintptr_t base = 0, hi = 0;
    const uint32_t pr = nx_os_vm_protection(addr, base, hi);
    if (end && pr) *end = hi;
    errno = saved;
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
