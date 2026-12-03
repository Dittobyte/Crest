// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#if !defined(_WIN32)
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace nxtest {

inline std::string find_spirv_val() {
    const auto executable = [](const std::filesystem::path& path) {
        std::error_code ec;
        return std::filesystem::is_regular_file(path, ec) && access(path.c_str(), X_OK) == 0;
    };
    const char* override_path = std::getenv("NXRT_SPIRV_VAL");
    const std::string_view name = override_path && *override_path ? override_path : "spirv-val";
    if (name.find('/') != std::string_view::npos) return executable(name) ? std::string(name) : std::string();
    if (const char* path = std::getenv("PATH")) {
        std::string_view dirs(path);
        for (;;) {
            const size_t colon = dirs.find(':');
            const auto candidate = std::filesystem::path(dirs.substr(0, colon)) / name;
            if (executable(candidate)) return candidate.string();
            if (colon == std::string_view::npos) break;
            dirs.remove_prefix(colon + 1);
        }
    }
    return {};
}

inline int run_spirv_val(std::string exe, std::string spv, const char* log = nullptr) {
    char target_opt[] = "--target-env", target[] = "vulkan1.3";
    char* argv[] = {exe.data(), target_opt, target, spv.data(), nullptr};
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return -1;
    int rc = 0;
    if (log) {
        rc = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (rc == 0) rc = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    }
    pid_t pid;
    if (rc == 0) rc = posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc != 0) return -1;
    int status;
    pid_t waited;
    do {
        waited = waitpid(pid, &status, 0);
    } while (waited < 0 && errno == EINTR);
    return waited == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

}  // namespace nxtest
#endif
