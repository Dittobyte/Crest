// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "nx_os.h"
#include "nx_os_crest.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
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

uint32_t maps_protection(FILE* maps, uintptr_t addr, uintptr_t& base, uintptr_t& end) {
    char line[256];
    while (std::fgets(line, sizeof line, maps)) {
        unsigned long lo, hi;
        char r, w, x;
        if (std::sscanf(line, "%lx-%lx %c%c%c", &lo, &hi, &r, &w, &x) == 5) {
            if (addr < lo) {
                end = lo;
                return 0;
            }
            if (addr < hi) {
                base = lo;
                end = hi;
                return protection(r == 'r', w == 'w', x == 'x');
            }
        }
        // Skip any remainder of a long pathname before reading another VMA header.
        if (!std::strchr(line, '\n')) {
            int c;
            do { c = std::fgetc(maps); } while (c != EOF && c != '\n');
        }
    }
    if (std::feof(maps)) end = UINTPTR_MAX;
    return 0;
}

}  // namespace

uint32_t nx_os_vm_protection(uintptr_t addr, uintptr_t& base, uintptr_t& end) {
    const int fd = ::open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
#ifdef PROCMAP_QUERY
    procmap_query query{};
    query.size = sizeof query;
    query.query_addr = addr;
    query.query_flags = PROCMAP_QUERY_COVERING_OR_NEXT_VMA;
    if (::ioctl(fd, PROCMAP_QUERY, &query) == 0) {
        ::close(fd);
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
        ::close(fd);
        end = UINTPTR_MAX;
        return 0;
    }
#endif
    // Older kernels expose the same VMA bounds and permissions as text.
    FILE* maps = ::fdopen(fd, "r");
    if (!maps) {
        ::close(fd);
        return 0;
    }
    const uint32_t result = maps_protection(maps, addr, base, end);
    std::fclose(maps);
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
