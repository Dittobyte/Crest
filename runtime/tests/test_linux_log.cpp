#if !defined(_WIN32)
// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_framework.h"

#include "nxrt/log.h"

#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

NXTEST_GROUP(linux_log)

NXTEST_CHILD(log_normal_exit) {
    if (argc != 1) return 2;
    if (::setenv("NXRT_LOG", argv[0], 1) || ::setenv("NXRT_LOG_ASYNC", "1", 1) ||
        ::setenv("NXRT_LOG_LEVEL", "info", 1) || ::setenv("NXRT_LOG_REPEAT_LIMIT", "0", 1)) return 3;
    if (std::atexit([] { NXLOG_I("exit-test", "from a later exit handler"); }) != 0) return 4;
    ::alarm(5);   // bound a regression in the worker's exit hook or the condition variable destructor
    for (int i = 0; i < 512; ++i) NXLOG_I("exit-test", "queued line %d", i);
    return 0;   // no explicit flush or shutdown
}

NXTEST(normal_exit_joins_the_writer_and_preserves_pending_lines) {
    char log[] = "/tmp/nxrt-log-exit-XXXXXX";
    const int fd = ::mkstemp(log);
    REQUIRE(fd >= 0);
    ::close(fd);

    char exe[] = "/proc/self/exe";
    char child[] = "--child";
    char mode[] = "log_normal_exit";
    char* argv[] = {exe, child, mode, log, nullptr};
    pid_t pid;
    const int rc = ::posix_spawn(&pid, exe, nullptr, nullptr, argv, environ);
    int status = 0;
    pid_t waited = -1;
    if (rc == 0) {
        do {
            waited = ::waitpid(pid, &status, 0);
        } while (waited < 0 && errno == EINTR);
    }

    std::ifstream in(log);
    const std::string contents{std::istreambuf_iterator<char>(in), {}};
    ::unlink(log);
    REQUIRE(rc == 0);
    REQUIRE(waited == pid);
    CHECK_MSG(WIFEXITED(status) && WEXITSTATUS(status) == 0, "the async logger did not exit cleanly");
    const size_t last = contents.find("queued line 511\n");
    const size_t late = contents.find("from a later exit handler\n");
    CHECK(last != std::string::npos && late != std::string::npos && last < late);
}
#endif
