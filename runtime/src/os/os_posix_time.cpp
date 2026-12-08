// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// os_posix_time.cpp: time for src/os/nx_os.h -- the performance counter, tick counts, system and file times, the
// timer-resolution calls (mmsystem.h) and the waitable timers.
#include "nx_os_internal.h"

// The SDK-shaped header whose entry points (timeBeginPeriod, timeGetDevCaps) live in this file.
#include "mmsystem.h"

#if !defined(_WIN32)

#include "os_posix_wait_timer.h"

#include <pthread.h>
#include <time.h>

#include <algorithm>
#include <cstdint>

using namespace nxos;

// ==================================================================================================================
// time
// ==================================================================================================================
BOOL QueryPerformanceCounter(LARGE_INTEGER* out) {
    if (!out) return FALSE;
    out->QuadPart = static_cast<LONGLONG>(monotonic_now_ns());
    return TRUE;
}

BOOL QueryPerformanceFrequency(LARGE_INTEGER* out) {
    if (!out) return FALSE;
    out->QuadPart = 1000000000LL;
    return TRUE;
}

DWORD GetTickCount(void) { return static_cast<DWORD>(GetTickCount64() & 0xFFFFFFFFu); }

ULONGLONG GetTickCount64(void) { return monotonic_now_ns() / 1000000ull; }

static void fill_systemtime(LPSYSTEMTIME st, const struct tm& t) {
    st->wYear = static_cast<WORD>(t.tm_year + 1900);
    st->wMonth = static_cast<WORD>(t.tm_mon + 1);
    st->wDayOfWeek = static_cast<WORD>(t.tm_wday);
    st->wDay = static_cast<WORD>(t.tm_mday);
    st->wHour = static_cast<WORD>(t.tm_hour);
    st->wMinute = static_cast<WORD>(t.tm_min);
    st->wSecond = static_cast<WORD>(t.tm_sec);
    st->wMilliseconds = 0;
}

void GetSystemTime(LPSYSTEMTIME st) {
    if (!st) return;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm t{};
    gmtime_r(&ts.tv_sec, &t);
    fill_systemtime(st, t);
    st->wMilliseconds = static_cast<WORD>(ts.tv_nsec / 1000000);
}

void GetLocalTime(LPSYSTEMTIME st) {
    if (!st) return;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm t{};
    localtime_r(&ts.tv_sec, &t);
    fill_systemtime(st, t);
    st->wMilliseconds = static_cast<WORD>(ts.tv_nsec / 1000000);
}

void GetSystemTimeAsFileTime(LPFILETIME ft) {
    if (!ft) return;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    set_filetime(ft, filetime_of(ts));
}

ULONGLONG GetSystemTimeAsUnixTime(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<ULONGLONG>(ts.tv_sec);
}

BOOL SystemTimeToFileTime(const SYSTEMTIME* st, LPFILETIME ft) {
    if (!st || !ft) return FALSE;
    struct tm t{};
    t.tm_year = st->wYear - 1900;
    t.tm_mon = st->wMonth - 1;
    t.tm_mday = st->wDay;
    t.tm_hour = st->wHour;
    t.tm_min = st->wMinute;
    t.tm_sec = st->wSecond;
    const time_t secs = timegm(&t);
    set_filetime(ft, 11644473600ull * 10000000ull + static_cast<uint64_t>(secs) * 10000000ull +
                         static_cast<uint64_t>(st->wMilliseconds) * 10000ull);
    return TRUE;
}

BOOL FileTimeToSystemTime(const FILETIME* ft, LPSYSTEMTIME st) {
    if (!ft || !st) return FALSE;
    const uint64_t v = (static_cast<uint64_t>(ft->dwHighDateTime) << 32) | ft->dwLowDateTime;
    const uint64_t unix_100ns = v - 11644473600ull * 10000000ull;
    time_t secs = static_cast<time_t>(unix_100ns / 10000000ull);
    struct tm t{};
    gmtime_r(&secs, &t);
    fill_systemtime(st, t);
    st->wMilliseconds = static_cast<WORD>((unix_100ns % 10000000ull) / 10000ull);
    return TRUE;
}

BOOL FileTimeToLocalFileTime(const FILETIME* ft, LPFILETIME local) {
    if (!ft || !local) return FALSE;
    const uint64_t v = (static_cast<uint64_t>(ft->dwHighDateTime) << 32) | ft->dwLowDateTime;
    const time_t secs = static_cast<time_t>((v - 11644473600ull * 10000000ull) / 10000000ull);
    struct tm t{};
    localtime_r(&secs, &t);
    set_filetime(local, 11644473600ull * 10000000ull + static_cast<uint64_t>(timegm(&t)) * 10000000ull +
                            (v - 11644473600ull * 10000000ull) % 10000000ull);
    return TRUE;
}

BOOL LocalFileTimeToFileTime(const FILETIME* ft, LPFILETIME utc) {
    if (!ft || !utc) return FALSE;
    const uint64_t v = (static_cast<uint64_t>(ft->dwHighDateTime) << 32) | ft->dwLowDateTime;
    const time_t secs = static_cast<time_t>((v - 11644473600ull * 10000000ull) / 10000000ull);
    struct tm t{};
    gmtime_r(&secs, &t);
    const time_t utc_secs = timegm(&t);
    struct tm local{};
    localtime_r(&utc_secs, &local);
    set_filetime(utc, 11644473600ull * 10000000ull + static_cast<uint64_t>(timegm(&local)) * 10000000ull +
                          (v - 11644473600ull * 10000000ull) % 10000000ull);
    return TRUE;
}

// These timer-resolution requests are no-ops on Linux.
DWORD timeBeginPeriod(UINT) { return 0; }
DWORD timeEndPeriod(UINT) { return 0; }

UINT timeGetDevCaps(TIMECAPS* caps, UINT size) {
    if (!caps || size < sizeof(TIMECAPS)) return 97;   // TIMERR_NOCANDO
    caps->wPeriodMin = 1;
    caps->wPeriodMax = 1000;
    return 0;   // TIMERR_NOERROR
}

void GetSystemTimePreciseAsFileTime(LPFILETIME ft) { GetSystemTimeAsFileTime(ft); }

// ---- waitable timers ----------------------------------------------------------------------------------------------
namespace {

// Cap requests far beyond any runtime session at the kernel's signed nanosecond limit.
constexpr uint64_t kTimerLimitNs = INT64_MAX;

}  // namespace

void nxos::timer_update_at(WaitTimerObj* t, uint64_t now, uint64_t wall) {
    if (t->wall_due_ns) {
        if (wall < t->wall_due_ns) return;
        // Keep the first expiration's phase when a wake is late, without underflow on a large clock jump.
        t->due_ns = now > 1 ? now - std::min(now - 1, wall - t->wall_due_ns) : 1;
        t->wall_due_ns = 0;
    }
    if (t->due_ns == 0 || t->due_ns > now) return;
    if (t->signaled_ns == 0) t->signaled_ns = t->due_ns;
    // Keep the original phase when waits are late. Do not return one signal per missed period.
    t->due_ns = t->period_ns ? now + t->period_ns - (now - t->due_ns) % t->period_ns : 0;
}

void nxos::timer_update(TimerObj* t, uint64_t now) {
    auto* timer = static_cast<WaitTimerObj*>(t);
    timer_update_at(timer, now, timer->wall_due_ns ? realtime_now_ns() : 0);
}

HANDLE nxos_create_waitable_timer(const char* name, DWORD flags, DWORD) {
    (void)name;
    // Both resolutions can use the native deadline. Waiters block directly on it instead of waking a worker first.
    return new WaitTimerObj((flags & CREATE_WAITABLE_TIMER_MANUAL_RESET) != 0);
}

BOOL SetWaitableTimer(HANDLE h, const LARGE_INTEGER* due, LONG period, void*, void*, BOOL) {
    auto* t = as<WaitTimerObj>(h, Kind::Timer);
    if (!t) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (!due || period < 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    pthread_mutex_lock(&g_wait_mu);
    const int64_t q = due->QuadPart;
    const uint64_t now = monotonic_now_ns();
    t->wall_due_ns = 0;
    t->due_ns = now;
    if (q < 0) {
        const uint64_t delta_100ns = 0 - static_cast<uint64_t>(q);
        t->due_ns = delta_100ns > (kTimerLimitNs - now) / 100 ? kTimerLimitNs : now + delta_100ns * 100;
    } else {
        // Absolute inputs are UTC FILETIMEs. Keep the UTC deadline so pending timers follow wall-clock changes.
        constexpr int64_t unix_epoch_100ns = 11644473600LL * 10000000;
        const uint64_t wall = realtime_now_ns();
        if (q > unix_epoch_100ns) {
            const uint64_t unix_100ns = q - unix_epoch_100ns;
            const uint64_t wall_due = unix_100ns > kTimerLimitNs / 100 ? kTimerLimitNs : unix_100ns * 100;
            if (wall_due > wall) {
                t->wall_due_ns = wall_due;
                t->due_ns = 0;
            }
        }
    }
    t->period_ns = period > 0 ? static_cast<uint64_t>(period) * 1000000ull : 0;
    t->signaled_ns = 0;
    pthread_cond_broadcast(&g_wait_cv);
    pthread_mutex_unlock(&g_wait_mu);
    return TRUE;
}

BOOL SetWaitableTimerEx(HANDLE h, const LARGE_INTEGER* due, LONG period, void* routine, void* arg, void* wake_context,
                        ULONG flags) {
    (void)wake_context;   // no suspend/resume power management to attach a timer to
    (void)flags;
    return SetWaitableTimer(h, due, period, routine, arg, FALSE);
}

BOOL CancelWaitableTimer(HANDLE h) {
    auto* t = as<WaitTimerObj>(h, Kind::Timer);
    if (!t) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    pthread_mutex_lock(&g_wait_mu);
    // Cancel disarms future expirations but does not clear a signal that has already arrived.
    timer_update(t, monotonic_now_ns());
    t->wall_due_ns = 0;
    t->due_ns = 0;
    t->period_ns = 0;
    pthread_cond_broadcast(&g_wait_cv);
    pthread_mutex_unlock(&g_wait_mu);
    return TRUE;
}


DWORD GetTimeZoneInformation(LPTIME_ZONE_INFORMATION tz) {
    if (!tz) return TIME_ZONE_ID_INVALID;
    *tz = TIME_ZONE_INFORMATION{};
    const time_t now = time(nullptr);
    struct tm local{};
    if (!localtime_r(&now, &local)) return TIME_ZONE_ID_INVALID;
    tz->Bias = static_cast<LONG>(-local.tm_gmtoff / 60);   // tm_gmtoff already holds daylight saving
    return TIME_ZONE_ID_UNKNOWN;
}

#endif  // !_WIN32
