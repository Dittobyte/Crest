// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nx_os_internal.h"
#include "nxrt/cpu_info.h"

#include <cpuid.h>
#include <dirent.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>
#include <string_view>
#include <tuple>

namespace {

uint64_t clock_ns(clockid_t clock) {
    timespec ts{};
    if (clock_gettime(clock, &ts) != 0) return 0;
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

std::string read_token(const std::filesystem::path& path) {
    std::ifstream f(path);
    std::string value;
    f >> value;
    return value;
}

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

int scaled_kb(const std::string& value) {
    std::istringstream in(value);
    int size = 0;
    char unit = 0;
    if (!(in >> size >> unit) || size <= 0) return 0;
    if (unit == 'K') return size;
    return unit == 'M' && size <= std::numeric_limits<int>::max() / 1024 ? size * 1024 : 0;
}

}  // namespace

nxrt::cpu::Static nx_os_cpu_info() {
    nxrt::cpu::Static s;
    std::vector<std::string> cpus;
    std::ifstream in("/proc/cpuinfo");
    for (std::string line; std::getline(in, line);) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const auto key = trim(std::string_view(line).substr(0, colon));
        const auto value = trim(std::string_view(line).substr(colon + 1));
        if (key == "processor" && !value.empty() && value.find_first_not_of("0123456789") == std::string_view::npos)
            cpus.emplace_back(value);
        else if (key == "model name" && s.brand.empty()) s.brand = value;
        else if (key == "vendor_id" && s.vendor.empty()) s.vendor = value;
    }
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    s.logical = !cpus.empty() ? static_cast<int>(cpus.size()) : online > 0 ? static_cast<int>(online) : 1;

    // The feature tests include the OS support for saving extended vector registers.
    s.sse42 = __builtin_cpu_supports("sse4.2");
    s.popcnt = __builtin_cpu_supports("popcnt");
    // Clang 18 does not expose CMPXCHG16B through __builtin_cpu_supports.
    unsigned eax, ebx, ecx, edx;
    s.cx16 = __get_cpuid(1, &eax, &ebx, &ecx, &edx) && (ecx & bit_CMPXCHG16B);
    s.avx = __builtin_cpu_supports("avx");
    s.avx2 = __builtin_cpu_supports("avx2");
    s.fma = __builtin_cpu_supports("fma");
    s.bmi2 = __builtin_cpu_supports("bmi2");
    s.avx512f = __builtin_cpu_supports("avx512f");

    std::set<std::string> cores;
    std::set<std::tuple<int, std::string, std::string>> caches;
    for (const std::string& id : cpus) {
        const std::filesystem::path cpu = "/sys/devices/system/cpu/cpu" + id;
        const auto siblings = read_token(cpu / "topology/thread_siblings_list");
        if (!siblings.empty()) cores.insert(siblings);
        if (!s.base_mhz) {
            std::ifstream base(cpu / "cpufreq/base_frequency");
            int khz = 0;
            if (base >> khz && khz > 0) s.base_mhz = khz / 1000;
        }
        // A shared cache appears under every CPU that can use it. Count the cache once, not once per thread.
        std::error_code ec;
        for (std::filesystem::directory_iterator it(cpu / "cache", ec), end; it != end && !ec; it.increment(ec)) {
            const auto idx = it->path();
            if (!idx.filename().string().starts_with("index")) continue;
            const auto level = read_token(idx / "level");
            if (level != "2" && level != "3") continue;
            const auto shared = read_token(idx / "shared_cpu_list");
            const auto type = read_token(idx / "type");
            const int kb = scaled_kb(read_token(idx / "size"));
            if (kb && !shared.empty() && !type.empty() && caches.emplace(level[0] - '0', type, shared).second)
                (level == "2" ? s.l2_kb : s.l3_kb) += kb;
        }
    }
    s.cores = static_cast<int>(cores.size());
    struct sysinfo mem{};
    if (sysinfo(&mem) == 0) s.ram_total = static_cast<uint64_t>(mem.totalram) * mem.mem_unit;
    return s;
}

uint64_t nx_os_cpu_wall_ns() { return clock_ns(CLOCK_MONOTONIC); }

bool nx_os_cpu_times(uint64_t& process_ns, uint64_t& idle_ticks, uint64_t& total_ticks) {
    process_ns = clock_ns(CLOCK_PROCESS_CPUTIME_ID);
    std::ifstream stat("/proc/stat");
    std::string tag;
    uint64_t user, nice, system, idle, iowait, irq, softirq, steal;
    if (!(stat >> tag >> user >> nice >> system >> idle >> iowait >> irq >> softirq >> steal) || tag != "cpu") return false;
    // Guest time is already in user/nice. I/O wait is idle time, and steal is time the host did not give this VM.
    idle_ticks = idle + iowait;
    total_ticks = user + nice + system + idle_ticks + irq + softirq + steal;
    return process_ns != 0;
}

bool nx_os_thread_cpu_ns(void* thread, uint64_t& cpu_ns) {
    const auto* t = nxos::as<nxos::ThreadObj>(thread, nxos::Kind::Thread);
    if (!t || t->exited.load(std::memory_order_acquire)) return false;
    // The registry has the shim's synthetic thread ID. procfs needs the kernel ID saved on the handle.
    const auto tid = t->sig_tid.load(std::memory_order_acquire);
    if (tid <= 0) return false;
    std::ifstream stat("/proc/self/task/" + std::to_string(tid) + "/stat");
    std::string line;
    if (!std::getline(stat, line)) return false;
    // comm can contain spaces or parentheses. Find its closing delimiter before counting fields.
    const auto end = line.rfind(')');
    if (end == std::string::npos) return false;
    std::istringstream fields(line.substr(end + 1));
    std::string unused;
    for (int field = 3; field < 14; ++field) fields >> unused;
    uint64_t user, system;
    static const long hz = sysconf(_SC_CLK_TCK);
    if (hz <= 0 || !(fields >> user >> system)) return false;
    const uint64_t ticks = user + system;
    cpu_ns = ticks / hz * 1000000000 + ticks % hz * 1000000000 / hz;
    return true;
}

void nx_os_cpu_memory(nxrt::cpu::Load& load) {
    auto read_kb = [](const char* path, std::string_view key) -> uint64_t {
        std::ifstream f(path);
        for (std::string line; std::getline(f, line);) {
            if (!std::string_view(line).starts_with(key)) continue;
            std::istringstream value(line.substr(key.size()));
            uint64_t kb = 0;
            if (value >> kb) return kb * 1024;
            break;
        }
        return 0;
    };
    load.working_set = read_kb("/proc/self/status", "VmRSS:");
    load.ram_avail = read_kb("/proc/meminfo", "MemAvailable:");
    // Linux has no per-process private commit counter equivalent to Windows' PrivateUsage (L2).
    if (DIR* dir = opendir("/proc/self/fd")) {
        while (const auto* ent = readdir(dir))
            if (ent->d_name[0] >= '0' && ent->d_name[0] <= '9') ++load.handles;
        closedir(dir);
        if (load.handles) --load.handles;   // the directory opened for this count
    }
}

std::string nx_os_cpu_power() {
    std::error_code ec;
    bool mains = false, battery = false;
    for (std::filesystem::directory_iterator it("/sys/class/power_supply", ec), end; it != end && !ec; it.increment(ec)) {
        const auto path = it->path();
        const auto type = read_token(path / "type");
        if (type == "Battery" && read_token(path / "status") == "Discharging") battery = true;
        if (type == "Mains" && read_token(path / "online") == "1") mains = true;
    }
    if (mains) return "on mains power";
    if (battery) return "ON BATTERY";
    return "power source unknown";
}
