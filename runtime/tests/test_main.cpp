// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_framework.h"
#include "test_platform.h"
#include "project_root.h"

#include <cstdlib>
#include <cstring>
#include <set>

#if !defined(_WIN32)
#include "nxrt/config.h"
#endif

#ifdef NXRT_TEST_GAME_REGISTER
void NXRT_TEST_GAME_REGISTER();     // the test game (CMakeLists.txt NXRT_TEST_GAME): the tests run with its tables registered (docs/GAME_BOUNDARY.md)
#endif

namespace nxtest {
std::vector<Case>& cases() {
    static std::vector<Case> v;
    return v;
}
std::vector<Child>& children() {
    static std::vector<Child> v;
    return v;
}
static thread_local int t_failures = 0;
static thread_local bool t_skipped = false;
void fail(const char* file, int line, const char* expr, const std::string& detail) {
    std::printf("    FAILED %s:%d: %s %s\n", file, line, expr, detail.c_str());
    std::fflush(stdout);
    t_failures++;
}
void skip(const char* why) {
    std::printf("    SKIP: %s\n", why);
    t_skipped = true;
}
}  // namespace nxtest

int main(int argc, char** argv) {
    using namespace nxtest;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // The write-watch tests count faults page by page: no [memory] write_watch_coalesce unless a test turns it on.
    if (!std::getenv("NXRT_MEMORY_WRITE_WATCH_COALESCE")) NXTEST_SETENV("NXRT_MEMORY_WRITE_WATCH_COALESCE", "0");
#ifdef NXRT_TEST_GAME_REGISTER
    NXRT_TEST_GAME_REGISTER();
#endif
    // The runtime opens its shader cache only from [nvn] shader_cache / NXRT_NVN_SHADER_CACHE (no work-folder fallback),
    // so the test process points it at the game's cache unless the environment already sets it.
    if (!std::getenv("NXRT_NVN_SHADER_CACHE") && !project_root().empty()) NXTEST_SETENV("NXRT_NVN_SHADER_CACHE", project_path("work/shader_cache/spirv").c_str());
    // Tests count log lines: no [log] repeat_limit in the test process unless the environment asks for one.
    if (!std::getenv("NXRT_LOG_REPEAT_LIMIT")) NXTEST_SETENV("NXRT_LOG_REPEAT_LIMIT", "0");
    // The memory tests check what heap_commit commits: the heap is committed eagerly unless a test turns [memory] heap_lazy_commit on.
    if (!std::getenv("NXRT_MEMORY_HEAP_LAZY_COMMIT")) NXTEST_SETENV("NXRT_MEMORY_HEAP_LAZY_COMMIT", "0");
#if !defined(_WIN32)
    // The memory tests check the section heap (alias and private views), which [memory] heap_section = auto picks on Windows; native
    // Linux picks private memory in auto mode (src/mem/memory.cpp heap_create), so the tests ask for the section. A config value, not
    // the environment: the tests that check the private heap set their own value and restore this one.
    nxrt::config_set("memory", "heap_section", "1");
#endif
    // The graphics validation oracles count every validation error: [gfx] validation_fixes on (its two fixes are SyncVal/VUID errors
    // otherwise) unless the environment says otherwise. Players get it once the A/B says so (runtime/docs/config/frame-rate.md).
    if (!std::getenv("NXRT_GFX_VALIDATION_FIXES")) NXTEST_SETENV("NXRT_GFX_VALIDATION_FIXES", "1");
    if (argc >= 2 && !std::strcmp(argv[1], "--list")) {
        std::set<std::string> groups;
        for (auto& c : cases()) groups.insert(c.group);
        for (auto& g : groups) std::printf("%s\n", g.c_str());
        return 0;
    }
    if (argc >= 3 && !std::strcmp(argv[1], "--child")) {
        for (auto& c : children())
            if (!std::strcmp(c.name, argv[2])) return c.fn(argc - 3, argv + 3);
        std::fprintf(stderr, "no child mode %s\n", argv[2]);
        return 90;
    }
    const char* want = argc >= 2 ? argv[1] : "--all";
    bool all = !std::strcmp(want, "--all");
    int passed = 0, failed = 0, skipped = 0, ran = 0;
    for (auto& c : cases()) {
        std::string full = std::string(c.group) + "." + c.name;
        if (!all && full != want && std::strcmp(c.group, want) != 0) continue;
        ran++;
        t_failures = 0;
        t_skipped = false;
        std::printf("[ RUN  ] %s\n", full.c_str());
        c.fn();
        if (t_failures) {
            failed++;
            std::printf("[ FAIL ] %s (%d check(s) failed)\n", full.c_str(), t_failures);
        } else if (t_skipped) {
            skipped++;
            std::printf("[ SKIP ] %s\n", full.c_str());
        } else {
            passed++;
            std::printf("[  OK  ] %s\n", full.c_str());
        }
    }
    if (!ran) {
        std::printf("no test matches '%s'\n", want);
        return 2;
    }
    std::printf("SUMMARY %s: %d passed, %d failed, %d skipped (of %d)\n", want, passed, failed, skipped, ran);
    return failed ? 1 : 0;
}
