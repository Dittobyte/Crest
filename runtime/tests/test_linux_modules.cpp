// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nx_os_crest.h"
#include "nxrt/diag.h"
#include "nxrt/symbols.h"

#include <windows.h>
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>

NXTEST_GROUP(linux_modules)

NXTEST_CHILD(linux_module_path) {
    if (argc != 1 || chdir("/") != 0) return 1;
    char path[4096];
    const auto len = GetModuleFileNameA(nullptr, path, sizeof path);
    if (!len || std::string(path, len) != argv[0]) return 2;
    const auto main = GetModuleHandleA(nullptr);
    if (!main || GetModuleFileNameA(main, path, sizeof path) != len || std::string(path, len) != argv[0]) return 3;
    return nxrt::crash_report_path() == std::string(argv[0]) + "_crash.txt" ? 0 : 4;
}

NXTEST(relative_executable_keeps_an_absolute_report_path) {
    std::error_code ec;
    const auto exe = nx_os_executable_path(ec);
    REQUIRE(!ec);
    const auto relative = std::string("./") + exe.filename().string();
    const auto dir = exe.parent_path();
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        if (chdir(dir.c_str()) != 0) _exit(80);
        execl(relative.c_str(), relative.c_str(), "--child", "linux_module_path", exe.c_str(), nullptr);
        _exit(81);
    }
    int status = 0;
    CHECK_EQ(waitpid(child, &status, 0), child);
    REQUIRE(WIFEXITED(status));
    CHECK_EQ(WEXITSTATUS(status), 0);
}

NXTEST(late_symbols_and_dependency_entry_points) {
    nxrt::symbols_load_map();
    std::string why;
    void* mod = nx_os_open_code_mod(NXRT_TEST_LINUX_MOD, why);
    REQUIRE(mod);
    auto* entry = nx_os_code_mod_symbol(mod, "nxmod_early");
    CHECK(entry != nullptr);
    CHECK(dlsym(mod, "nxmod_init") != nullptr);   // the loader searches DT_NEEDED libraries
    CHECK(nx_os_code_mod_symbol(mod, "nxmod_init") == nullptr);

    const uint64_t address = reinterpret_cast<uint64_t>(entry);
    CHECK_EQ(nxrt::symbols_lookup(address).module, "?");
    nxrt::symbols_load_map();
    const auto info = nxrt::symbols_lookup(address);
    CHECK_EQ(info.module, "libnxrt_test_mod.so");
    CHECK_EQ(info.symbol, "nxmod_early");
    nx_os_close_code_mod(mod);
    nxrt::symbols_load_map();
    CHECK_EQ(nxrt::symbols_lookup(address).module, "?");
}

#endif
