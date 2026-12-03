// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nxrt/diag.h"

#include <windows.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <thread>

NXTEST_GROUP(linux_crash)

namespace {

int reap_with_timeout(pid_t child) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    int status = 0;
    for (;;) {
        const auto result = waitpid(child, &status, WNOHANG);
        if (result == child) return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        if (result < 0 && errno != EINTR) return -1;
        if (std::chrono::steady_clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    kill(child, SIGKILL);
    waitpid(child, &status, 0);
    return -2;
}

struct ReportFile {
    char path[32] = "/tmp/nxrt-crash-test-XXXXXX";
    int fd = mkstemp(path);
    ~ReportFile() {
        if (fd >= 0) {
            close(fd);
            unlink(path);
        }
    }

    bool has_report() const {
        std::ifstream file(path);
        const std::string contents{std::istreambuf_iterator<char>(file), {}};
        return contents.find("HOST EXCEPTION") != std::string::npos;
    }
};

}  // namespace

NXTEST_CHILD(linux_crash_full_pipe) {
    if (argc != 1) return 80;
    nxrt::CrashOptions opt;
    opt.report_path = argv[0];
    opt.exit_code = 37;
    nxrt::crash_install(opt);
    if (fcntl(STDERR_FILENO, F_GETFL) & O_NONBLOCK) return 81;
    std::abort();
}

NXTEST(full_stderr_cannot_stall_exit) {
    ReportFile report;
    REQUIRE(report.fd >= 0);
    int pipefd[2];
    REQUIRE(pipe2(pipefd, O_CLOEXEC | O_NONBLOCK) == 0);
    const char block[4096]{};
    while (write(pipefd[1], block, sizeof block) > 0) {}
    while (write(pipefd[1], block, 1) > 0) {}
    REQUIRE(errno == EAGAIN);
    REQUIRE(fcntl(pipefd[1], F_SETFL, 0) == 0);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        if (dup2(pipefd[1], STDERR_FILENO) < 0) _exit(80);
        close(pipefd[0]);
        close(pipefd[1]);
        execl("/proc/self/exe", "nxrt_tests", "--child", "linux_crash_full_pipe", report.path, nullptr);
        _exit(82);
    }
    close(pipefd[1]);
    // Keep the read end open but do not drain it.
    CHECK_EQ(reap_with_timeout(child), 37);
    close(pipefd[0]);
    CHECK(report.has_report());
}

NXTEST_CHILD(linux_crash_reinstall) {
    if (argc != 1) return 80;
    nxrt::CrashOptions opt;
    opt.report_path = argv[0];
    opt.exit_code = 39;
    opt.on_report = [](const char*, void* p) {
        nxrt::CrashOptions next;
        next.report_path = "";
        next.exit_code = 40;
        nxrt::crash_install(next);
        nxrt::crash_uninstall();
        const int fd = open(static_cast<const char*>(p), O_WRONLY | O_APPEND | O_CLOEXEC);
        if (fd < 0 || write(fd, "callback\n", 9) != 9) _exit(81);
        close(fd);
    };
    opt.user = argv[0];
    nxrt::crash_install(opt);
    std::abort();
}

NXTEST(callback_can_reinstall_and_uninstall_its_reporter) {
    ReportFile report;
    REQUIRE(report.fd >= 0);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        execl("/proc/self/exe", "nxrt_tests", "--child", "linux_crash_reinstall", report.path, nullptr);
        _exit(82);
    }
    CHECK_EQ(reap_with_timeout(child), 39);
    CHECK(report.has_report());
    char marker[9]{};
    REQUIRE(lseek(report.fd, -static_cast<off_t>(sizeof marker), SEEK_END) >= 0);
    CHECK_EQ(read(report.fd, marker, sizeof marker), 9);
    CHECK_EQ(std::string(marker, sizeof marker), "callback\n");
}

#endif
