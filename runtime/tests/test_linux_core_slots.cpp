// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nx_os_crest.h"
#include "nxrt/config.h"
#include "nxrt/kernel.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <sched.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

NXTEST_GROUP(linux_core_slots)

namespace {

bool restrict_cpus(uint64_t mask) {
    cpu_set_t set{};
    for (; mask; mask &= mask - 1) CPU_SET(std::countr_zero(mask), &set);
    return sched_setaffinity(0, sizeof set, &set) == 0;
}

uint64_t claimed() {
    const auto info = nxrt::kernel::sched_info();
    return info.active && info.slot >= 0 ? info.host_masks[0] | info.host_masks[1] | info.host_masks[2] : 0;
}

}  // namespace

NXTEST_CHILD(linux_slot_overlap) {
    if (argc != 1 || setenv("XDG_RUNTIME_DIR", argv[0], 1)) return 1;
    cpu_set_t set{};
    if (sched_getaffinity(0, sizeof set, &set)) return 2;
    uint64_t allowed = 0;
    for (int i = 0; i < 64; ++i) if (CPU_ISSET(i, &set)) allowed |= 1ull << i;
    std::vector<NxOsSchedCore> cores;
    for (auto core : nx_os_sched_cores()) {
        core.mask &= allowed;
        if (core.mask) cores.push_back(core);
    }
    if (cores.size() < 6) return 77;
    std::sort(cores.begin(), cores.end(), [](const auto& a, const auto& b) {
        if (a.capacity != b.capacity) return a.capacity > b.capacity;
        if (a.l3_first_cpu != b.l3_first_cpu) return a.l3_first_cpu < b.l3_first_cpu;
        return std::countr_zero(a.mask) < std::countr_zero(b.mask);
    });
    uint64_t lower = 0, upper = 0;
    for (size_t i = 0; i < 6; ++i) (i < 3 ? lower : upper) |= 1ull << std::countr_zero(cores[i].mask);

    nxrt::config_set("log", "path", "");
    nxrt::config_set("log", "async", "0");
    nxrt::config_set("sched", "linux_affinity", "true");
    nxrt::config_set("sched", "console_cores", "true");
    nxrt::config_set("sched", "app_cores", "3");
    nxrt::config_set("sched", "affinity", "strict");
    nxrt::config_set("sched", "pick", "auto");
    int ready[2], finish[2];
    if (pipe(ready) || pipe(finish)) return 3;
    const pid_t child = fork();
    if (child < 0) return 4;
    if (child == 0) {
        close(ready[0]);
        close(finish[1]);
        // The narrow process sees the upper three physical cores as its slot 0.
        char done;
        const bool ok = restrict_cpus(upper) && claimed() == upper && write(ready[1], "r", 1) == 1 &&
                        read(finish[0], &done, 1) == 0;
        _exit(ok ? 0 : 1);
    }
    close(ready[1]);
    close(finish[0]);
    char byte;
    // The wide process must claim the lower three, not skip its slot 0 and reuse the narrow process's CPUs.
    const bool ok = read(ready[0], &byte, 1) == 1 && restrict_cpus(lower | upper) && claimed() == lower;
    close(ready[0]);
    close(finish[1]);
    int status;
    return waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0 && ok ? 0 : 5;
}

NXTEST(different_affinity_sets_do_not_reserve_the_same_physical_cores) {
    char dir[] = "/tmp/nxrt-core-slots-XXXXXX";
    REQUIRE(mkdtemp(dir));
    const char* argv[] = {"/proc/self/exe", "--child", "linux_slot_overlap", dir, nullptr};
    pid_t pid;
    const int rc = posix_spawn(&pid, argv[0], nullptr, nullptr, const_cast<char**>(argv), environ);
    int status = 0;
    pid_t waited = -1;
    if (!rc) {
        do { waited = waitpid(pid, &status, 0); } while (waited == -1 && errno == EINTR);
    }
    std::filesystem::remove_all(dir);
    REQUIRE(rc == 0 && waited == pid && WIFEXITED(status));
    if (WEXITSTATUS(status) == 77) return nxtest::skip("requires six allowed physical cores with CPU IDs below 64");
    CHECK_EQ(WEXITSTATUS(status), 0);
}

#endif
