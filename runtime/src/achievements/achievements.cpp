// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/achievements.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>

#include <windows.h>

#include <rl_achievements.h>

#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/module.h"
#include "rules.h"

namespace nxrt::ach {
namespace {
constexpr uint64_t kSaveDebounceMs = 1000;
constexpr size_t kMaxRulesBytes = 4 * 1024 * 1024;

std::atomic<bool> g_active{false};
// The SDK and this session's rules have process lifetime. After init, only the present thread calls the SDK.
std::unique_ptr<Rules> g_rules;
std::atomic<uint64_t> g_save_at{0};   // time + 1, so that 0 means no save read yet
uint64_t g_reported_save{};
std::atomic<bool> g_test_tools{false};
bool g_reported_casual{};

uint64_t now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

class GuestReader final : public Reader {
    uint64_t module_base(const char* name) override { return module_try_base(name); }

    bool read(uint64_t address, void* bytes, size_t size) override {
        // Only sample guest ranges. The guarded copy still checks the actual pages, which may change after the VM check.
        // Do not run guest fault handlers or make deferred GPU pages current just to check an achievement.
        if (!mem::vm_try_readable(address, size)) return false;
        const auto* src = reinterpret_cast<const void*>(address);
#if defined(_WIN32)
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), src, bytes, size, &got) && got == size;
#else
        // Unlike the POSIX ReadProcessMemory shim, this catches faults during the copy itself.
        return nxos_try_read_memory(bytes, src, size);
#endif
    }
};

void report(const char* id, const char* event, bool earlier, void*) {
    if (earlier) rl_ach_event_earlier(event);
    else rl_ach_event(event);
    NXLOG_I("ach", "rule %s fired (%s)", id, earlier ? "earlier" : "live");
}

}  // namespace

void init(const char* version) {
    if (g_active.load(std::memory_order_relaxed) || !config_get_bool("achievements", "enable", false)) return;
    const auto rules_path = config_get_str("achievements", "rules", "achievements.json");
    const auto interval = std::max<int64_t>(1, config_get_int("achievements", "interval_ms", 1000));
    const auto settle = std::max<int64_t>(0, config_get_int("achievements", "settle_ms", 10000));
    try {
        const std::filesystem::path path(std::u8string(rules_path.begin(), rules_path.end()));
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            NXLOG_W("ach", "inactive: cannot read rules file '%s'", rules_path.c_str());
            return;
        }
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        const auto size = in.tellg();
        if (size <= 0 || size > static_cast<std::streamoff>(kMaxRulesBytes)) {
            NXLOG_W("ach", "inactive: rules file '%s' is unreadable, empty or exceeds 4 MiB", rules_path.c_str());
            return;
        }
        std::string json(static_cast<size_t>(size), '\0');
        if (!in.seekg(0) || !in.read(json.data(), static_cast<std::streamsize>(json.size()))) {
            NXLOG_W("ach", "inactive: cannot read rules file '%s'", rules_path.c_str());
            return;
        }
        std::string error;
        std::vector<std::string> warnings;
        auto rules = Rules::parse(json, error, warnings);
        for (const auto& warning : warnings) NXLOG_W("ach", "%s", warning.c_str());
        if (!rules || !rules->size()) {
            NXLOG_W("ach", "inactive: rules file '%s': %s", rules_path.c_str(), rules ? "no usable rules" : error.c_str());
            return;
        }
        // Events-only integration with elripalda's Recomp Achievements SDK (see third_party/rl_achievements/VERSION).
        rl_ach_set_info(rules->game_id(), version);
        rl_ach_init("", nullptr, nullptr);
        rules->start(now_ms(), static_cast<uint64_t>(interval), static_cast<uint64_t>(settle));
        NXLOG_I("ach", "rules loaded: %zu", rules->size());
        g_rules = std::move(rules);
        g_active.store(true, std::memory_order_release);
    } catch (const std::exception& e) {
        NXLOG_W("ach", "inactive: rules file '%s': %s", rules_path.c_str(), e.what());
    }
}

void frame() {
    if (!g_active.load(std::memory_order_acquire)) return;
    rl_ach_frame();
    if (!g_reported_casual && g_test_tools.load(std::memory_order_relaxed)) {
        rl_ach_casual("test_tools");
        g_reported_casual = true;
    }
    const uint64_t saved = g_save_at.load(std::memory_order_relaxed);
    if (saved != g_reported_save) {
        g_reported_save = saved;
        g_rules->save_loaded(saved - 1);
        rl_ach_save_loaded();
    }
    GuestReader reader;
    g_rules->frame(now_ms(), reader, report, nullptr);
}

void save_read() {
    if (!g_active.load(std::memory_order_relaxed)) return;
    const uint64_t now = now_ms() + 1;
    auto last = g_save_at.load(std::memory_order_relaxed);
    while (!last || (now >= last && now - last >= kSaveDebounceMs)) {
        if (g_save_at.compare_exchange_weak(last, now, std::memory_order_relaxed)) return;
    }
}

void test_tools_used() {
    if (g_active.load(std::memory_order_relaxed)) g_test_tools.store(true, std::memory_order_relaxed);
}

}  // namespace nxrt::ach
