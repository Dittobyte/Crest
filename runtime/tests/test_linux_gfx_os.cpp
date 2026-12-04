// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)
#include "test_framework.h"
#include "nx_os_crest.h"

#include <array>

#include <sys/mman.h>

NXTEST_GROUP(linux_gfx_os)

NXTEST(resident_page_sampling_across_batches) {
    constexpr size_t stride = 64 * 1024;
    constexpr size_t count = 129;
    void* mapping = mmap(nullptr, stride * count, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(mapping != MAP_FAILED);
    auto* bytes = static_cast<volatile uint8_t*>(mapping);
    bytes[0] = 1;
    bytes[128 * stride] = 2;
    std::array<uint8_t, count> resident{};
    const auto base = reinterpret_cast<uintptr_t>(mapping);
    CHECK(nx_os_sample_resident_pages(base, stride, count, resident.data()));
    CHECK_EQ(resident[0], 1);
    CHECK_EQ(resident[64], 0);
    CHECK_EQ(resident[128], 1);
    CHECK(!nx_os_sample_resident_pages(base + 1, stride, count, resident.data()));
    CHECK_EQ(munmap(mapping, stride * count), 0);
}

NXTEST(proc_rss_and_regular_file) {
    uint64_t rss = 0;
    CHECK(nx_os_rss_outside_range(0, 0, rss));
    CHECK(rss > 0);
    CHECK(nx_os_is_regular_file("/proc/self/exe"));
    CHECK(!nx_os_is_regular_file("/proc/self"));
}
#endif
