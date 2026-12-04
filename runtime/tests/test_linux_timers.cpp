// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nxrt/kernel.h"

#include <windows.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>

NXTEST_GROUP(linux_timers)

namespace {

using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

Handle timer(DWORD flags = CREATE_WAITABLE_TIMER_HIGH_RESOLUTION) {
    return {CreateWaitableTimerExW(nullptr, nullptr, flags, TIMER_ALL_ACCESS), CloseHandle};
}

bool arm(HANDLE h, int64_t due_100ns, LONG period_ms = 0) {
    LARGE_INTEGER due{};
    due.QuadPart = due_100ns;
    return SetWaitableTimer(h, &due, period_ms, nullptr, nullptr, FALSE) != FALSE;
}

}  // namespace

NXTEST(relative_and_absolute_one_shots) {
    for (DWORD flags : {static_cast<DWORD>(0), static_cast<DWORD>(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)}) {
        const auto h = timer(flags);
        REQUIRE(h);
        const auto relative_start = Clock::now();
        REQUIRE(arm(h.get(), -12500));
        REQUIRE(WaitForSingleObject(h.get(), 1000) == WAIT_OBJECT_0);
        CHECK(Clock::now() >= relative_start + 1250us);
        CHECK_EQ(WaitForSingleObject(h.get(), 0), WAIT_TIMEOUT);

        const auto absolute_start = Clock::now();
        FILETIME wall{};
        GetSystemTimePreciseAsFileTime(&wall);
        LARGE_INTEGER due{};
        due.QuadPart = static_cast<int64_t>((static_cast<uint64_t>(wall.dwHighDateTime) << 32) | wall.dwLowDateTime) + 200000;
        REQUIRE(SetWaitableTimerEx(h.get(), &due, 0, nullptr, nullptr, nullptr, 0));
        REQUIRE(WaitForSingleObject(h.get(), 1000) == WAIT_OBJECT_0);
        CHECK(Clock::now() >= absolute_start + 19999us);
        REQUIRE(arm(h.get(), 0));
        CHECK_EQ(WaitForSingleObject(h.get(), 0), WAIT_OBJECT_0);
    }
}

NXTEST(manual_reset_and_cancel) {
    const auto h = timer(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION | CREATE_WAITABLE_TIMER_MANUAL_RESET);
    REQUIRE(h);
    REQUIRE(arm(h.get(), 0));
    REQUIRE(CancelWaitableTimer(h.get()));
    CHECK_EQ(WaitForSingleObject(h.get(), 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(h.get(), 0), WAIT_OBJECT_0);

    REQUIRE(arm(h.get(), INT64_MIN));
    CHECK_EQ(WaitForSingleObject(h.get(), 1), WAIT_TIMEOUT);
    REQUIRE(CancelWaitableTimer(h.get()));
    CHECK_EQ(WaitForSingleObject(h.get(), 1), WAIT_TIMEOUT);
}

NXTEST(periodic_auto_reset_and_cancel) {
    const auto h = timer();
    REQUIRE(h);
    const auto start = Clock::now();
    REQUIRE(arm(h.get(), -10000, 25));
    for (int i = 0; i < 3; ++i) REQUIRE(WaitForSingleObject(h.get(), 1000) == WAIT_OBJECT_0);
    CHECK(Clock::now() >= start + 51ms);
    REQUIRE(CancelWaitableTimer(h.get()));
    // Cancel preserves a signal if another period elapsed before it took effect, but no more can arrive.
    WaitForSingleObject(h.get(), 0);
    CHECK_EQ(WaitForSingleObject(h.get(), 40), WAIT_TIMEOUT);
}

NXTEST(wait_all_keeps_timer_signal_until_every_object_is_ready) {
    const auto h = timer();
    const Handle e(CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle);
    REQUIRE(h && e);
    const HANDLE handles[] = {e.get(), h.get()};
    REQUIRE(arm(h.get(), 0));
    CHECK_EQ(WaitForMultipleObjects(2, handles, TRUE, 0), WAIT_TIMEOUT);
    CHECK_EQ(WaitForMultipleObjects(2, handles, FALSE, 0), WAIT_OBJECT_0 + 1);
    REQUIRE(arm(h.get(), 0));
    REQUIRE(SetEvent(e.get()));
    CHECK_EQ(WaitForMultipleObjects(2, handles, FALSE, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForMultipleObjects(2, handles, TRUE, 0), WAIT_OBJECT_0);
    CHECK_EQ(WaitForSingleObject(h.get(), 0), WAIT_TIMEOUT);
    REQUIRE(arm(h.get(), -30000));
    CHECK_EQ(WaitForMultipleObjects(2, handles, TRUE, 1000), WAIT_OBJECT_0);
}

NXTEST(rearm_wakes_waiters_but_only_one_consumes_an_auto_reset_signal) {
    const auto h = timer();
    REQUIRE(h);
    REQUIRE(arm(h.get(), -100000000));
    DWORD a = WAIT_FAILED, b = WAIT_FAILED;
    std::thread first([&] { a = WaitForSingleObject(h.get(), 150); });
    std::thread second([&] { b = WaitForSingleObject(h.get(), 150); });
    std::this_thread::sleep_for(5ms);
    CHECK(arm(h.get(), 0));
    first.join();
    second.join();
    CHECK((a == WAIT_OBJECT_0 && b == WAIT_TIMEOUT) || (a == WAIT_TIMEOUT && b == WAIT_OBJECT_0));
}

NXTEST(guest_sleep_reaches_its_deadline) {
    for (const int64_t ns : {30000, 100000, 200000, 250000}) {
        const auto start = Clock::now();
        nxrt::kernel::sleep_ns(ns);
        CHECK(Clock::now() >= start + std::chrono::nanoseconds(ns));
    }
}

#endif
