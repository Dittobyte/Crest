// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nxrt/memory.h"

#include <windows.h>

#include <dirent.h>
#include <unistd.h>

#include <cstdio>
#include <memory>
#include <string_view>

NXTEST_GROUP(linux_heap)

namespace {

int section_fds() {
    const std::unique_ptr<DIR, decltype(&closedir)> dir(opendir("/proc/self/fd"), closedir);
    if (!dir) return -1;
    int count = 0;
    while (const dirent* entry = readdir(dir.get())) {
        char target[256];
        const ssize_t len = readlinkat(dirfd(dir.get()), entry->d_name, target, sizeof target);
        if (len > 0 && std::string_view(target, static_cast<size_t>(len)).starts_with("/memfd:nxrt-section")) ++count;
    }
    return count;
}

bool no_section_in_shm() {
    const std::unique_ptr<DIR, decltype(&closedir)> dir(opendir("/dev/shm"), closedir);
    if (!dir) return false;
    const std::string prefix = "nxrt." + std::to_string(getpid()) + ".";
    while (const dirent* entry = readdir(dir.get()))
        if (std::string_view(entry->d_name).starts_with(prefix)) return false;
    return true;
}

long rss_kib() {
    const std::unique_ptr<FILE, decltype(&std::fclose)> smaps(std::fopen("/proc/self/smaps_rollup", "r"), std::fclose);
    if (!smaps) return -1;
    char line[256];
    long kib = 0;
    while (std::fgets(line, sizeof line, smaps.get()))
        if (std::sscanf(line, "Rss: %ld kB", &kib) == 1) return kib;
    return -1;
}

}  // namespace

NXTEST(section_is_sparse_and_shared) {
    constexpr uint64_t kSize = 12ull << 30;
    constexpr uint64_t kTouch = 64ull << 20;
    constexpr uint64_t kOffset = kSize - kTouch;
    constexpr long kRssSlack = 8 * 1024;
    const long page = sysconf(_SC_PAGESIZE);
    REQUIRE(page > 0);
    const int fds_before = section_fds();
    const long rss_before = rss_kib();
    REQUIRE(fds_before >= 0);
    REQUIRE(rss_before >= 0);

    std::unique_ptr<void, decltype(&CloseHandle)> section(
        CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE,
                           static_cast<DWORD>(kSize >> 32), static_cast<DWORD>(kSize), nullptr), CloseHandle);
    REQUIRE(section);
    CHECK_EQ(section_fds(), fds_before + 1);
    CHECK(no_section_in_shm());

    void* const base = reinterpret_cast<void*>(nxrt::mem::kHeapBase);
    std::unique_ptr<void, decltype(&UnmapViewOfFile)> primary(
        MapViewOfFileEx(section.get(), FILE_MAP_ALL_ACCESS, 0, 0, kSize, base), UnmapViewOfFile);
    REQUIRE(primary && primary.get() == base);
    std::unique_ptr<void, decltype(&UnmapViewOfFile)> alias(
        MapViewOfFile(section.get(), FILE_MAP_ALL_ACCESS, static_cast<DWORD>(kOffset >> 32),
                      static_cast<DWORD>(kOffset), kTouch), UnmapViewOfFile);
    REQUIRE(alias && alias != primary);
    const long rss_mapped = rss_kib();
    REQUIRE(rss_mapped >= 0);
    CHECK_MSG(rss_mapped - rss_before < kRssSlack, "mapping the section grew RSS by " + std::to_string(rss_mapped - rss_before) + " KiB");

    auto* const owner = static_cast<volatile uint8_t*>(primary.get()) + kOffset;
    auto* const view = static_cast<volatile uint8_t*>(alias.get());
    for (uint64_t off = 0; off < kTouch; off += static_cast<uint64_t>(page)) owner[off] = 0x5a;
    // Sample before reading the alias, whose resident pages would also count towards process RSS.
    const long rss_touched = rss_kib();
    REQUIRE(rss_touched >= 0);
    const long growth = rss_touched - rss_mapped;
    const long expected = static_cast<long>(kTouch >> 10);
    // The point is that the 12 GiB section stays sparse. The upper bound allows twice the touched size: a GitHub ubuntu-24.04
    // runner showed 84,720 KiB for these 64 MiB (other resident memory of the test process), a dense section would be gigabytes.
    CHECK_MSG(growth >= expected - kRssSlack && growth <= 2 * expected,
              "touching 64 MiB grew RSS by " + std::to_string(growth) + " KiB");
    for (uint64_t off = 0; off < kTouch; off += static_cast<uint64_t>(page)) {
        const uint8_t value = view[off];
        REQUIRE(value == 0x5a);
    }
    view[0] = 0xa5;
    const uint8_t value = owner[0];
    CHECK_EQ(value, 0xa5);

    CHECK(UnmapViewOfFile(alias.release()));
    CHECK(UnmapViewOfFile(primary.release()));
    CHECK(CloseHandle(section.release()));
    CHECK_EQ(section_fds(), fds_before);
    CHECK(no_section_in_shm());
}

#endif
