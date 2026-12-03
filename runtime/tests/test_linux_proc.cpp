#if !defined(_WIN32)
// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_framework.h"
#include "../src/os/nx_os_crest.h"

#include <fcntl.h>
#include <latch>
#include <sys/mman.h>
#include <thread>
#include <unistd.h>
#include <windows.h>

NXTEST_GROUP(linux_proc)

NXTEST(touched_pages_raise_working_set_and_fault_count) {
    constexpr size_t size = 64ull << 20;
    constexpr uint64_t min_growth = 56ull << 20;  // leave room for the kernel's batched RSS accounting
    const long page = sysconf(_SC_PAGESIZE);
    REQUIRE(page > 0);
    NxOsProcessMemory before, after, released;
    REQUIRE(nx_os_process_memory(before));
    CHECK(before.rss > 0);
    CHECK(before.peak_rss >= before.rss);
    void* mapping = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(mapping != MAP_FAILED);
    auto* bytes = static_cast<volatile unsigned char*>(mapping);
    const uint64_t faults = nx_os_process_page_faults();
    for (size_t offset = 0; offset < size; offset += static_cast<size_t>(page)) bytes[offset] = 1;
    CHECK(nx_os_process_page_faults() > faults);
    CHECK(nx_os_process_memory(after));
    CHECK(after.rss >= before.rss + min_growth);
    CHECK(after.footprint() >= before.footprint() + min_growth);
    CHECK(after.peak_rss >= after.rss);
    CHECK_EQ(munmap(mapping, size), 0);
    CHECK(nx_os_process_memory(released));
    CHECK(after.rss >= released.rss + min_growth);
    CHECK(released.peak_rss >= before.rss + min_growth);
}

NXTEST(system_memory_reports_available_ram_and_commit_accounting) {
    NxOsSystemMemory m;
    REQUIRE(nx_os_system_memory(m));
    CHECK(m.total > 0);
    CHECK(m.available > 0);
    CHECK(m.available < m.total);
    CHECK(m.has_commit);
    CHECK(m.commit_headroom <= m.commit_limit);
}

NXTEST(thread_and_fd_counts_are_live) {
    NxOsProcessMemory before, running;
    REQUIRE(nx_os_process_memory(before));
    const uint32_t fds = nx_os_process_fd_count();
    CHECK(fds > 0);
    const int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
    REQUIRE(fd >= 0);
    CHECK_EQ(nx_os_process_fd_count(), fds + 1);
    CHECK_EQ(close(fd), 0);
    CHECK_EQ(nx_os_process_fd_count(), fds);

    std::latch started(1), stop(1);
    std::thread worker([&] {
        started.count_down();
        stop.wait();
    });
    started.wait();
    CHECK(nx_os_process_memory(running));
    CHECK_EQ(running.threads, before.threads + 1);
    stop.count_down();
    worker.join();
}

NXTEST(bios_registry_lookup_reports_not_found) {
    char value[128]{};
    DWORD size = sizeof value;
    CHECK_EQ(RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS", "SystemProductName",
                          RRF_RT_REG_SZ, nullptr, value, &size), ERROR_FILE_NOT_FOUND);
}
#endif
