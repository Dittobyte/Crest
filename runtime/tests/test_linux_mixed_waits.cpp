// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "../src/os/os_posix_wait_timer.h"

#include <barrier>
#include <memory>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <windows.h>

NXTEST_GROUP(linux_mixed_waits)

namespace {

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;

Handle timer() { return {CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS), CloseHandle}; }

bool arm(HANDLE timer, int64_t ticks) {
    LARGE_INTEGER due{};
    due.QuadPart = ticks;
    return SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) != FALSE;
}

}  // namespace

NXTEST(timer_can_satisfy_wait_any_while_another_process_owns_the_named_mutex) {
    const std::string name = "nxrt-test-named-timer-" + std::to_string(getpid());
    const auto t = timer();
    const Handle event(CreateEventA(nullptr, FALSE, FALSE, nullptr), CloseHandle);
    REQUIRE(t && event);

    int ready[2], finish[2];
    REQUIRE(pipe(ready) == 0);
    REQUIRE(pipe(finish) == 0);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        close(ready[0]);
        close(finish[1]);
        const HANDLE mutex = CreateMutexA(nullptr, TRUE, name.c_str());
        char done;
        const bool ok = mutex && GetLastError() == ERROR_SUCCESS && write(ready[1], "r", 1) == 1 &&
                        read(finish[0], &done, 1) == 0 && ReleaseMutex(mutex);
        _exit(ok ? 0 : 1);
    }

    close(ready[1]);
    close(finish[0]);
    char byte;
    const bool locked = read(ready[0], &byte, 1) == 1;
    close(ready[0]);
    const Handle mutex(locked ? CreateMutexA(nullptr, FALSE, name.c_str()) : nullptr, CloseHandle);
    const HANDLE handles[] = {mutex.get(), t.get(), event.get()};
    if (mutex) {
        CHECK(arm(t.get(), -20000));
        CHECK_EQ(WaitForMultipleObjects(3, handles, FALSE, 500), WAIT_OBJECT_0 + 1);
        CHECK_EQ(WaitForSingleObject(t.get(), 0), WAIT_TIMEOUT);
        CHECK(arm(t.get(), 0));
        CHECK(SetEvent(event.get()));
        CHECK_EQ(WaitForMultipleObjects(3, handles, TRUE, 0), WAIT_TIMEOUT);
    }
    close(finish[1]);
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    REQUIRE(mutex);
    // Neither the timer nor the event was consumed by the failed wait-all.
    CHECK_EQ(WaitForMultipleObjects(3, handles, TRUE, 500), WAIT_OBJECT_0);
    CHECK(ReleaseMutex(mutex.get()));
    CHECK_EQ(WaitForSingleObject(t.get(), 0), WAIT_TIMEOUT);
    CHECK_EQ(WaitForSingleObject(event.get(), 0), WAIT_TIMEOUT);
}

NXTEST(two_wait_all_callers_cannot_consume_the_same_event_or_semaphore) {
    const Handle event(CreateEventA(nullptr, FALSE, FALSE, nullptr), CloseHandle);
    const Handle sem(CreateSemaphoreW(nullptr, 0, 1, nullptr), CloseHandle);
    const Handle timers[] = {timer(), timer()};
    REQUIRE(event && sem && timers[0] && timers[1]);
    constexpr int runs = 256;
    std::barrier step(3);
    DWORD results[2]{};
    auto wait = [&](int worker) {
        for (int i = 0; i < runs; ++i) {
            step.arrive_and_wait();
            const HANDLE handles[]{timers[worker].get(), i % 2 ? event.get() : sem.get()};
            results[worker] = WaitForMultipleObjects(2, handles, TRUE, 0);
            step.arrive_and_wait();
        }
    };
    std::thread first(wait, 0), second(wait, 1);
    for (int i = 0; i < runs; ++i) {
        CHECK(arm(timers[0].get(), 0));
        CHECK(arm(timers[1].get(), 0));
        CHECK(i % 2 ? SetEvent(event.get()) : ReleaseSemaphore(sem.get(), 1, nullptr));
        step.arrive_and_wait();
        step.arrive_and_wait();
        CHECK((results[0] == WAIT_OBJECT_0 && results[1] == WAIT_TIMEOUT) ||
              (results[0] == WAIT_TIMEOUT && results[1] == WAIT_OBJECT_0));
    }
    first.join();
    second.join();
}

NXTEST(pending_absolute_timer_follows_wall_clock_but_relative_timer_does_not) {
    constexpr uint64_t sec = nxos::kNsPerSecond;
    nxos::WaitTimerObj absolute(false), relative(false);
    absolute.wall_due_ns = 1200 * sec;
    relative.due_ns = 300 * sec;

    // Both would expire in 200 seconds when armed. Move wall time back and advance only monotonic time.
    nxos::timer_update_at(&absolute, 301 * sec, 900 * sec);
    nxos::timer_update_at(&relative, 301 * sec, 900 * sec);
    CHECK_EQ(absolute.signaled_ns, 0u);
    CHECK_EQ(absolute.wall_due_ns, 1200 * sec);
    CHECK_EQ(relative.signaled_ns, 300 * sec);

    // A forward correction can now expire the absolute timer without any corresponding monotonic advance.
    nxos::timer_update_at(&absolute, 302 * sec, 1201 * sec);
    CHECK_EQ(absolute.signaled_ns, 301 * sec);
    CHECK_EQ(absolute.wall_due_ns, 0u);
}

#endif
