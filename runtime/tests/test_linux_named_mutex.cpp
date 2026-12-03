// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include <windows.h>
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>

NXTEST_GROUP(linux_named_mutex)

NXTEST(other_process_owns_until_it_exits) {
    const std::string name = "nxrt-test-process-mutex-" + std::to_string(getpid());
    int ready[2], finish[2];
    REQUIRE(pipe(ready) == 0);
    REQUIRE(pipe(finish) == 0);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        close(ready[0]);
        close(finish[1]);
        HANDLE mutex = CreateMutexA(nullptr, TRUE, name.c_str());
        if (!mutex || GetLastError() != ERROR_SUCCESS || WaitForSingleObject(mutex, 0) != WAIT_OBJECT_0) _exit(1);
        if (!ReleaseMutex(mutex) || write(ready[1], "r", 1) != 1) _exit(2);
        char done;
        // Exit without releasing the final acquisition.
        _exit(read(finish[0], &done, 1) == 1 ? 0 : 3);
    }

    close(ready[1]);
    close(finish[0]);
    char acquired;
    const bool ready_read = read(ready[0], &acquired, 1) == 1;
    close(ready[0]);
    CHECK(ready_read);
    HANDLE mutex = ready_read ? CreateMutexA(nullptr, TRUE, name.c_str()) : nullptr;
    CHECK(mutex);
    if (mutex) {
        CHECK_EQ(GetLastError(), ERROR_ALREADY_EXISTS);
        CHECK_EQ(WaitForSingleObject(mutex, 0), WAIT_TIMEOUT);
        CHECK_EQ(WaitForSingleObject(mutex, 30), WAIT_TIMEOUT);
    }
    if (ready_read) CHECK_EQ(write(finish[1], "x", 1), 1);
    close(finish[1]);
    int status = 0;
    CHECK_EQ(waitpid(child, &status, 0), child);
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    REQUIRE(mutex);
    CHECK_EQ(WaitForSingleObject(mutex, 1000), WAIT_ABANDONED);
    CHECK(ReleaseMutex(mutex));
    CHECK(CloseHandle(mutex));
}

NXTEST(wait_all_keeps_abandonment_on_timeout) {
    const std::string name = "nxrt-test-thread-mutex-" + std::to_string(getpid());
    HANDLE mutex = CreateMutexA(nullptr, FALSE, name.c_str());
    REQUIRE(mutex);
    HANDLE event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    REQUIRE(event);
    DWORD result = WAIT_FAILED;
    struct Worker { HANDLE mutex; DWORD* result; } arg{mutex, &result};
    pthread_t thread;
    REQUIRE(pthread_create(&thread, nullptr, [](void* p) -> void* {
        auto& worker = *static_cast<Worker*>(p);
        *worker.result = WaitForSingleObject(worker.mutex, 0);
        return nullptr;
    }, &arg) == 0);
    REQUIRE(pthread_join(thread, nullptr) == 0);
    CHECK_EQ(result, WAIT_OBJECT_0);
    HANDLE handles[] = {event, mutex};
    HANDLE rollback[] = {mutex, event};
    CHECK_EQ(WaitForMultipleObjects(2, rollback, TRUE, 0), WAIT_TIMEOUT);
    CHECK(SetEvent(event));
    CHECK_EQ(WaitForMultipleObjects(2, handles, TRUE, 0), WAIT_ABANDONED_0 + 1);
    CHECK(ReleaseMutex(mutex));
    CHECK(!ReleaseMutex(mutex));
    CHECK_EQ(WaitForSingleObject(event, 0), WAIT_TIMEOUT);
    CHECK(CloseHandle(event));
    CHECK(CloseHandle(mutex));
}

#endif
