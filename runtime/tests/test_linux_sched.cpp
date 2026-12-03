// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include <windows.h>
#include <sched.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/wait.h>

#include <algorithm>
#include <barrier>
#include <bit>
#include <cerrno>
#include <thread>

#include "nx_os_crest.h"
#include "nxrt/config.h"
#include "nxrt/cpu_limit.h"
#include "nxrt/kernel.h"
#include "test_framework.h"

NXTEST_GROUP(linux_sched)

namespace k = nxrt::kernel;
namespace {

struct Probe {
    cpu_set_t cpus{};
    int nice = 0;
    int core = -1;
    bool ok = false;
};

Probe sample() {
    Probe p;
    const bool affinity_ok = sched_getaffinity(0, sizeof p.cpus, &p.cpus) == 0;
    errno = 0;
    p.nice = getpriority(PRIO_PROCESS, 0);
    p.ok = affinity_ok && (p.nice != -1 || errno == 0);
    return p;
}

DWORD WINAPI probe_thread(void* data) {
    auto& p = *static_cast<Probe*>(data);
    p = sample();
    p.core = k::sched_current_core();
    return 0;
}

Probe guest_probe(int prio, uint64_t guest_mask = 1) {
    Probe p;
    k::KThread guest;
    guest.prio = prio;
    guest.core_mask = guest_mask;
    guest.host_handle = CreateThread(nullptr, 0, probe_thread, &p, CREATE_SUSPENDED, nullptr);
    if (!guest.host_handle) return p;
    k::sched_apply(guest);
    ResumeThread(guest.host_handle);
    WaitForSingleObject(guest.host_handle, INFINITE);
    return p;
}

struct Settings {
    Settings(bool affinity, bool nice, const char* how = "strict") {
        nxrt::config_set("sched", "linux_affinity", affinity ? "true" : "false");
        nxrt::config_set("sched", "linux_nice", nice ? "true" : "false");
        nxrt::config_set("sched", "console_cores", "true");
        nxrt::config_set("sched", "host_cpus", "");
        nxrt::config_set("sched", "affinity", how);
        k::sched_reset_for_tests();
    }
    ~Settings() {
        nxrt::config_set("sched", "linux_affinity", "");
        nxrt::config_set("sched", "linux_nice", "");
        nxrt::config_set("sched", "console_cores", "");
        nxrt::config_set("sched", "host_cpus", "");
        nxrt::config_set("sched", "affinity", "");
        k::sched_reset_for_tests();
    }
};

cpu_set_t cpus_for(uint64_t mask) {
    cpu_set_t cpus{};
    for (; mask; mask &= mask - 1) CPU_SET(std::countr_zero(mask), &cpus);
    return cpus;
}

int run_child(const char* mode, const char* argument = nullptr) {
    const char* exe = "/proc/self/exe";
    const char* args[] = {exe, "--child", mode, argument, nullptr};
    pid_t pid;
    if (posix_spawn(&pid, exe, nullptr, nullptr, const_cast<char**>(args), environ) != 0) return -1;
    int status;
    pid_t waited;
    do { waited = waitpid(pid, &status, 0); } while (waited == -1 && errno == EINTR);
    return waited == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}  // namespace

NXTEST(disabled_switches_leave_kernel_affinity_and_nice_unchanged) {
    Settings settings(false, false);
    const auto before = sample();
    const auto guest = guest_probe(59);
    REQUIRE(before.ok && guest.ok);
    CHECK(CPU_EQUAL(&guest.cpus, &before.cpus));
    CHECK_EQ(guest.nice, before.nice);
}

NXTEST(strict_affinity_pins_the_guest_mask_without_changing_nice) {
    Settings settings(true, false);
    const auto si = k::sched_info();
    if (!si.active) return nxtest::skip("not enough usable Linux CPU IDs below 64 for the console core model");
    const auto off = sample();
    const auto guest = guest_probe(59, 2);
    const auto expected = cpus_for(si.host_masks[1]);
    REQUIRE(off.ok && guest.ok);
    CHECK_EQ(CPU_COUNT(&guest.cpus), 1);
    CHECK(CPU_EQUAL(&guest.cpus, &expected));
    CHECK_EQ(guest.core, 1);
    CHECK_EQ(guest.nice, off.nice);
}

NXTEST(soft_affinity_keeps_the_pool) {
    Settings settings(true, false, "soft");
    const auto si = k::sched_info();
    if (!si.active) return nxtest::skip("not enough usable Linux CPU IDs below 64 for the console core model");
    const auto guest = guest_probe(44);
    const auto expected = cpus_for(si.pool);
    REQUIRE(guest.ok);
    CHECK(CPU_EQUAL(&guest.cpus, &expected));
}

NXTEST(nice_bands_follow_the_limit_without_changing_affinity) {
    Settings settings(false, true);
    const auto si = k::sched_info();
    const auto before = sample();
    REQUIRE(before.ok);
    const struct { int prio, target; } bands[] = {
        {32, si.active ? -8 : -5}, {36, si.active ? -5 : -2}, {43, -2}, {44, 0}, {45, 3}, {59, 7}
    };
    for (const auto& band : bands) {
        const int requested = band.target < 0 ? std::max(band.target, std::min(si.linux_nice_floor, 0)) : band.target;
        const int expected = requested < before.nice ? std::min(before.nice, std::max(requested, si.linux_nice_floor)) : requested;
        const auto guest = guest_probe(band.prio);
        REQUIRE(guest.ok);
        CHECK(CPU_EQUAL(&guest.cpus, &before.cpus));
        CHECK_EQ(guest.nice, expected);
    }
}

NXTEST_CHILD(linux_nice_transition) {
    if (argc) {
        rlimit limit{};
        if (getrlimit(RLIMIT_NICE, &limit) != 0) return 1;
        limit.rlim_cur = 0;
        if (setrlimit(RLIMIT_NICE, &limit) != 0) return 2;
    }
    Settings settings(false, true);
    const auto before = sample();
    if (!before.ok) return 3;
    const int floor = k::sched_info().linux_nice_floor;
    std::barrier step(2);
    pid_t tid = 0;
    HANDLE host = nullptr;
    std::thread worker([&] {
        tid = gettid();
        DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &host, 0, FALSE, DUPLICATE_SAME_ACCESS);
        step.arrive_and_wait();
        step.arrive_and_wait();
    });
    step.arrive_and_wait();
    k::KThread guest;
    guest.host_handle = host;
    guest.prio = 59;
    k::sched_apply(guest);
    const int low = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
    const bool aged = k::sched_age_native(guest, host, true);
    const int boosted = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
    if (aged) k::sched_age_native(guest, host, false);
    const int restored = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
    guest.prio = 44;
    k::sched_apply(guest);
    const int normal = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
    step.arrive_and_wait();
    worker.join();
    const int expected_low = before.nice <= 7 ? 7 : std::min(before.nice, std::max(7, floor));
    const int expected_boost = std::min(expected_low, std::max(-8, floor));
    const int expected_normal = std::min(expected_low, std::max(0, floor));
    if (!host || low != expected_low || normal != expected_normal) return 4;
    return boosted == expected_boost && aged == (expected_boost < expected_low) && restored == expected_low ? 0 : 5;
}

NXTEST(without_nice_permission_lower_bands_cannot_be_undone) {
    CHECK_EQ(run_child("linux_nice_transition", "deny-raise"), 0);
}

NXTEST(nice_aging_uses_only_permitted_priority_and_restores_the_band) {
    CHECK_EQ(run_child("linux_nice_transition"), 0);
}

NXTEST_CHILD(linux_cpu_limit) {
    auto before = sample();
    if (!before.ok) return 1;
    // Group-0 masks must not renumber the CPUs allowed by taskset.
    const auto allowed = nx_os_sched_process_mask();
    if (!allowed) return 77;
    nxrt::config_set("sched", "cpu_limit", "1");
    nxrt::config_set("sched", "cpu_limit_smt", "false");
    nxrt::config_set("sched", "linux_affinity", "false");
    nxrt::cpu_limit_apply();
    const auto unchanged = sample();
    if (nxrt::cpu_limit_active() || !CPU_EQUAL(&before.cpus, &unchanged.cpus)) return 2;

    std::barrier step(2);
    Probe existing;
    std::thread worker([&] {
        step.arrive_and_wait();
        step.arrive_and_wait();
        existing = sample();
    });
    step.arrive_and_wait();
    nxrt::config_set("sched", "linux_affinity", "true");
    nxrt::cpu_limit_apply();
    step.arrive_and_wait();
    worker.join();
    const auto main = sample();
    Probe future;
    std::thread([&] { future = sample(); }).join();
    if (!nxrt::cpu_limit_active() || nxrt::host_threads() != 1 || nxrt::host_cores() != 1) return 3;
    if (!main.ok || !existing.ok || !future.ok || CPU_COUNT(&main.cpus) != 1) return 4;
    if (!CPU_EQUAL(&main.cpus, &existing.cpus) || !CPU_EQUAL(&main.cpus, &future.cpus)) return 5;
    cpu_set_t intersection;
    CPU_AND(&intersection, &main.cpus, &before.cpus);
    return CPU_EQUAL(&intersection, &main.cpus) ? 0 : 6;
}

NXTEST(cpu_limit_reaches_existing_and_future_threads) {
    const int result = run_child("linux_cpu_limit");
    if (result == 77) return nxtest::skip("no allowed Linux CPU IDs below 64");
    CHECK_EQ(result, 0);
}

#endif
