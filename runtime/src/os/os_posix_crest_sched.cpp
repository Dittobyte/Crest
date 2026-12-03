// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nx_os_internal.h"
#include "nxrt/log.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <charconv>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <sched.h>
#include <string_view>
#include <sys/resource.h>

namespace {

std::atomic<uint64_t> g_process_limit{0};

const cpu_set_t& launch_affinity() {
    static const auto cpus = [] {
        cpu_set_t set{};
        if (sched_getaffinity(getpid(), sizeof set, &set) != 0) CPU_ZERO(&set);
        return set;
    }();
    return cpus;
}

uint64_t group0(const cpu_set_t& cpus) {
    uint64_t mask = 0;
    for (int i = 0; i < 64; ++i)
        if (CPU_ISSET(i, &cpus)) mask |= 1ull << i;
    return mask;
}

bool set_affinity(pid_t tid, const cpu_set_t& cpus) {
    if (sched_setaffinity(tid, sizeof cpus, &cpus) == 0) return true;
    const int error = errno;
    if (error != ESRCH) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) NXLOG_W("sched", "Linux sched_setaffinity failed (errno %d)", error);
    }
    return false;
}

bool set_affinity(pid_t tid, uint64_t mask) {
    if (!mask) return false;
    cpu_set_t cpus{};
    for (; mask; mask &= mask - 1) CPU_SET(std::countr_zero(mask), &cpus);
    return set_affinity(tid, cpus);
}

uint64_t affinity_of(pid_t tid) {
    cpu_set_t cpus;
    return sched_getaffinity(tid, sizeof cpus, &cpus) == 0 ? group0(cpus) : 0;
}

pid_t thread_tid(void* handle, bool wait = false) {
    if (handle == GetCurrentThread()) return gettid();
    const auto* t = nxos::as<nxos::ThreadObj>(handle, nxos::Kind::Thread);
    if (!t) return 0;
    // CreateThread returns before the trampoline publishes the TID, even for CREATE_SUSPENDED.
    // Wait before ResumeThread so the guest never runs with its creator's placement or band by accident.
    for (int n = 0;; ++n) {
        if (t->exited.load(std::memory_order_acquire)) return 0;
        if (const pid_t tid = t->sig_tid.load(std::memory_order_acquire); tid > 0) return tid;
        if (!wait) return 0;
        if (n == 1000) {
            static std::atomic<bool> warned{false};
            if (!warned.exchange(true)) NXLOG_W("sched", "Linux scheduling skipped: host thread did not publish its TID");
            return 0;
        }
        Sleep(1);
    }
}

std::string read_token(const std::filesystem::path& path) {
    std::ifstream f(path);
    std::string s;
    f >> s;
    return s;
}

int cpu_number(std::string_view s, int fallback = -1) {
    if (s.empty()) return fallback;
    int cpu;
    const auto ret = std::from_chars(s.data(), s.data() + s.size(), cpu);
    return ret.ec == std::errc{} && ret.ptr == s.data() + s.size() && cpu >= 0 ? cpu : fallback;
}

uint64_t cpu_list(std::string_view s) {
    uint64_t mask = 0;
    while (!s.empty()) {
        const auto comma = s.find(',');
        const auto range = s.substr(0, comma);
        const auto dash = range.find('-');
        const int first = cpu_number(range.substr(0, dash));
        const int last = dash == std::string_view::npos ? first : cpu_number(range.substr(dash + 1));
        if (first >= 0)
            for (int cpu = first; cpu <= std::min(last, 63); ++cpu) mask |= 1ull << cpu;
        if (comma == std::string_view::npos) break;
        s.remove_prefix(comma + 1);
    }
    return mask;
}

int l3_domain(const std::filesystem::path& cpu, int fallback) {
    // The same domain as diag/cpu_info counts: all CPUs sharing a level 3 cache, not all cores in a package.
    std::error_code ec;
    for (std::filesystem::directory_iterator it(cpu / "cache", ec), end; it != end && !ec; it.increment(ec)) {
        const auto idx = it->path();
        if (!idx.filename().string().starts_with("index") || read_token(idx / "level") != "3") continue;
        const auto list = read_token(idx / "shared_cpu_list");
        return cpu_number(std::string_view(list).substr(0, list.find_first_of(",-")), fallback);
    }
    return fallback;
}

std::vector<NxOsSchedCore> read_cores() {
    const std::filesystem::path root = "/sys/devices/system/cpu";
    uint64_t online = cpu_list(read_token(root / "online"));
    if (!online) online = affinity_of(0);
    // On x86 Intel hybrid systems may expose the CPU type through the two PMU CPU lists
    // instead of cpu_capacity. Do not equate SMT with being a P-core (SMT can be off).
    const uint64_t p_cores = cpu_list(read_token("/sys/devices/cpu_core/cpus"));
    const uint64_t e_cores = cpu_list(read_token("/sys/devices/cpu_atom/cpus"));
    std::vector<NxOsSchedCore> out;
    for (uint64_t remaining = online; remaining;) {
        const int id = std::countr_zero(remaining);
        const uint64_t bit = 1ull << id;
        const auto cpu = root / ("cpu" + std::to_string(id));
        const uint64_t siblings = (cpu_list(read_token(cpu / "topology/thread_siblings_list")) & remaining) | bit;
        const int capacity = (p_cores | e_cores) & bit ? ((p_cores & bit) ? 2 : 1)
                                                      : cpu_number(read_token(cpu / "cpu_capacity"), 0);
        out.push_back({siblings, capacity, l3_domain(cpu, id)});
        remaining &= ~siblings;
    }
    return out;
}

}  // namespace

const std::vector<NxOsSchedCore>& nx_os_sched_cores() {
    static const auto cores = read_cores();
    return cores;
}

uint64_t nx_os_sched_process_mask() {
    if (const uint64_t limit = g_process_limit.load(std::memory_order_relaxed)) return limit;
    // The group-0 launch mask is shared by all sched call sites, even after the guest main thread is pinned.
    static const uint64_t launch = group0(launch_affinity());
    return launch;
}

void nx_os_sched_reset_inherited_affinity() {
    if (const uint64_t limit = g_process_limit.load(std::memory_order_relaxed)) {
        set_affinity(0, limit);
    } else {
        const auto& launch = launch_affinity();
        if (CPU_COUNT(&launch)) set_affinity(0, launch);
    }
}

bool nx_os_sched_limit_process(uint64_t mask) {
    mask &= nx_os_sched_process_mask();
    if (!set_affinity(0, mask)) return false;
    // This runs on the main thread before the pools start. New threads inherit the mask.
    // Also cover other threads already alive, such as a log writer started by an early log line.
    if (DIR* dir = opendir("/proc/self/task")) {
        const pid_t self = gettid();
        while (const auto* ent = readdir(dir)) {
            const pid_t tid = cpu_number(ent->d_name);
            if (tid > 0 && tid != self) set_affinity(tid, mask);
        }
        closedir(dir);
    } else {
        NXLOG_W("sched", "Linux cpu_limit could not enumerate existing threads (errno %d)", errno);
    }
    g_process_limit.store(mask, std::memory_order_relaxed);
    return true;
}

bool nx_os_sched_set_affinity(void* thread, uint64_t mask) {
    const pid_t tid = thread_tid(thread, true);
    return tid > 0 && set_affinity(tid, mask & nx_os_sched_process_mask());
}

uint64_t nx_os_sched_thread_mask(void* thread) {
    const pid_t tid = thread_tid(thread);
    return tid > 0 ? affinity_of(tid) : 0;
}

int nx_os_sched_current_cpu() { return sched_getcpu(); }

int nx_os_sched_nice_floor() {
    rlimit limit{};
    if (getrlimit(RLIMIT_NICE, &limit) != 0 || !limit.rlim_cur) return 20;   // no permission to lower a nice value
    return 20 - static_cast<int>(std::min<rlim_t>(limit.rlim_cur, 40));
}

int nx_os_sched_nice_for_band(int band, int floor) {
    // Windows band        time critical  highest  above normal  normal  below normal  lowest
    // Requested Linux nice      -8           -5         -2          0          +3        +7
    // Clip negative targets to the RLIMIT_NICE floor, or to 0 without permission for negatives.
    switch (band) {
        case THREAD_PRIORITY_TIME_CRITICAL: return std::max(-8, std::min(floor, 0));
        case THREAD_PRIORITY_HIGHEST:       return std::max(-5, std::min(floor, 0));
        case THREAD_PRIORITY_ABOVE_NORMAL:  return std::max(-2, std::min(floor, 0));
        case THREAD_PRIORITY_BELOW_NORMAL:  return 3;
        case THREAD_PRIORITY_LOWEST:        return 7;
        default:                            return 0;
    }
}

bool nx_os_sched_get_nice(void* thread, int& nice) {
    const pid_t tid = thread_tid(thread);
    if (tid <= 0) return false;
    errno = 0;
    const int value = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
    if (value == -1 && errno != 0) return false;
    nice = value;
    return true;
}

bool nx_os_sched_set_nice(void* thread, int nice, int floor) {
    const pid_t tid = thread_tid(thread, true);
    if (tid <= 0) return false;
    errno = 0;
    const int current = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
    if (current == -1 && errno != 0) return false;
    if (nice == current) return true;
    // Raising a thread that has already been niced also needs permission, even to return to 0.
    if (nice < current) {
        nice = std::min(current, std::max(nice, floor));
        if (nice == current) return false;
    }
    if (setpriority(PRIO_PROCESS, static_cast<id_t>(tid), nice) == 0) return true;
    const int error = errno;
    if (error != ESRCH) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true)) NXLOG_W("sched", "Linux setpriority failed (errno %d)", error);
    }
    return false;
}

bool nx_os_sched_sample(void* thread, NxOsSchedSample& sample) {
    const pid_t tid = thread_tid(thread);
    if (tid <= 0) return false;
    const auto base = "/proc/self/task/" + std::to_string(tid);
    std::ifstream stat(base + "/stat");
    std::string line;
    if (!std::getline(stat, line)) return false;
    const auto end = line.rfind(')');   // comm can contain spaces and parentheses
    if (end == std::string::npos || end + 2 >= line.size()) return false;
    sample.runnable = line[end + 2] == 'R';   // Linux combines Running and Ready
    if (!sample.runnable) return true;
    std::ifstream schedstat(base + "/schedstat");
    unsigned long long wait_ns;
    return static_cast<bool>(schedstat >> sample.runtime_ns >> wait_ns >> sample.slices);
}
