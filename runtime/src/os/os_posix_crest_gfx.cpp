// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

bool nx_os_is_regular_file(const char* path) {
    struct stat st{};
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

bool nx_os_sample_resident_pages(uintptr_t base, size_t stride, size_t count, uint8_t* resident) {
    if (!count) return true;
    const long page = sysconf(_SC_PAGESIZE);
    if (page <= 0 || !stride || base % page || stride % page) return false;
    const size_t pages_per_stride = stride / page;
    constexpr size_t kBatch = 128;
    std::vector<unsigned char> pages(std::min(count, kBatch) * pages_per_stride);
    for (size_t i = 0; i < count;) {
        const size_t n = std::min(count - i, kBatch);
        // For a shared heap this also sees pages faulted in through another view of the same memory.
        const size_t len = (n - 1) * stride + page;
        if (mincore(reinterpret_cast<void*>(base + i * stride), len, pages.data()) != 0) return false;
        for (size_t j = 0; j < n; ++j) resident[i + j] = pages[j * pages_per_stride] & 1;
        i += n;
    }
    return true;
}

bool nx_os_rss_outside_range(uintptr_t base, size_t size, uint64_t& rss_bytes) {
    FILE* f = std::fopen("/proc/self/smaps", "r");
    if (!f) return false;
    char line[4096];
    bool outside = false, have_rss = false;
    uint64_t total = 0;
    while (std::fgets(line, sizeof line, f)) {
        unsigned long long lo, hi, kib;
        if (std::sscanf(line, "%llx-%llx", &lo, &hi) == 2) {
            outside = !size || hi <= base || lo >= base + size;
        } else if (std::strncmp(line, "Rss:", 4) == 0 && std::sscanf(line + 4, "%llu", &kib) == 1) {
            have_rss = true;
            if (outside) total += kib * 1024;
        }
    }
    const bool ok = have_rss && !std::ferror(f);
    std::fclose(f);
    if (ok) rss_bytes = total;
    return ok;
}
