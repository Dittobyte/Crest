// SPDX-License-Identifier: GPL-3.0-or-later
// System tick and high-resolution sleep. Pattern from smo-recomp runtime/os/os_threads.c sleep_ns and SuperMarioWonderRecomp kernel.cpp system_tick.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <string>

#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/kernel.h"
#include "nxrt/game.h"
#include "nxrt/tt.h"
#include "kernel_internal.h"
#if !defined(_WIN32)
#include "../os/nx_os_crest.h"
#endif

namespace nxrt::kernel {

uint64_t tick_hz() {
    static const uint64_t hz = game::info().platform == game::Platform::Switch2 ? kTickHzSwitch2 : kTickHzSwitch1;
    return hz;
}

uint64_t system_tick() {
    if (uint64_t vt; tt::virtual_tick(&vt)) return vt;      // deterministic mode: the virtual clock (test tooling)
    static const uint64_t freq = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<uint64_t>(f.QuadPart);
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    const uint64_t v = static_cast<uint64_t>(c.QuadPart);
    const uint64_t hz = tick_hz();
    return (v / freq) * hz + (v % freq) * hz / freq;     // split so the multiplication cannot overflow
}

// SleepThread takes nanoseconds and the console timer is good to a few microseconds. Sleep() counts whole milliseconds on a
// 1 ms or 15.6 ms grid, so the wait runs on a high-resolution waitable timer (100 ns units); Sleep() is only the fallback.
// A zero or negative span yields, as on the console.
namespace {
#if defined(_WIN32)
// [kernel] short_sleep = spin | wait | auto: how a sleep of 200 us or less is spent. spin (default) yields until the deadline, as before.
// wait: a timed RtlWaitOnAddress on a word nobody wakes (under Wine a futex wait inside the process, on the host kernel's hrtimer), asked
// for the span less the wait's learned lateness, the last kWaitSpinMaxNs spun through. Only under Wine; Windows always spins.
// Why: under Wine a very short sleep is far too long (Recompia measured a 100 us sleep taking about 1.1 ms on a Steam Deck OLED), and the
// yield-spin burns a core the 4-core Deck does not have. auto: wait when the host kernel is Linux (Wine on SteamOS), else spin.
// Technique from Recompia (short sleeps on a timed address wait).
using RtlWaitOnAddressFn = LONG(WINAPI*)(volatile VOID*, PVOID, SIZE_T, PLARGE_INTEGER);
bool host_linux_wine() {
    static const bool v = [] {
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        if (!nt) return false;
        using host_version_fn = void (*)(const char**, const char**);
        const auto fn = reinterpret_cast<host_version_fn>(GetProcAddress(nt, "wine_get_host_version"));
        if (!fn) return false;
        const char* sysname = nullptr;
        const char* release = nullptr;
        fn(&sysname, &release);
        return sysname && std::string(sysname) == "Linux";
    }();
    return v;
}
RtlWaitOnAddressFn short_wait_fn() {
    static const RtlWaitOnAddressFn fn = [] () -> RtlWaitOnAddressFn {
        const std::string m = config_get_str("kernel", "short_sleep", "spin");
        HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        const bool wine = nt && GetProcAddress(nt, "wine_get_version");
        const bool want = wine && (m == "wait" || (m == "auto" && host_linux_wine()));
        auto f = want ? reinterpret_cast<RtlWaitOnAddressFn>(GetProcAddress(nt, "RtlWaitOnAddress")) : nullptr;
        NXLOG_I("kernel", "short sleeps (up to 200 us): %s ([kernel] short_sleep = %s)", f ? "timed address wait, lateness corrected" : "yielded through", m.c_str());
        return f;
    }();
    return fn;
}
#else
// After Recompia (Dittobyte/Recompia, runtime/src/kernel/time.cpp at cc422cb3).
// Use the same lateness correction as Wine, but sleep directly on the monotonic clock.
bool short_wait_enabled() {
    static const bool enabled = [] {
        const std::string m = config_get_str("kernel", "short_sleep", "spin");
        const bool wait = m == "wait" || m == "auto";
        NXLOG_I("kernel", "short sleeps (up to 200 us): %s ([kernel] short_sleep = %s)",
                wait ? "monotonic sleep, lateness corrected" : "yielded through", m.c_str());
        return wait;
    }();
    return enabled;
}
#endif
constexpr int64_t kWaitLateStartNs = 60000, kWaitMinNs = 20000, kWaitSpinMaxNs = 30000;   // Linux timer slack 50 us plus the wake-up
std::atomic<int64_t> g_wait_late{kWaitLateStartNs};

#if defined(_WIN32)
void short_wait(RtlWaitOnAddressFn wait, int64_t ns) {
    static thread_local uint32_t word = 0;                  // nobody wakes it: the wait ends on its timeout
#else
void short_wait(int64_t ns) {
#endif
    LARGE_INTEGER f, s, n;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&s);
    const auto since = [&](const LARGE_INTEGER& a) { return (a.QuadPart - s.QuadPart) * 1000000000 / f.QuadPart; };
    for (;;) {
        QueryPerformanceCounter(&n);
        const int64_t rem = ns - since(n);
        if (rem <= 0) return;
        const int64_t late = g_wait_late.load(std::memory_order_relaxed);
        // too little left to wait without overshooting by the learned lateness: spin the rest, as before. A lateness raised by one
        // preempted wait would keep every later sleep spinning, so each such spin lets it decay a little.
        const bool too_late = rem - late < kWaitMinNs;
        if (rem <= kWaitSpinMaxNs || too_late) {
            if (too_late) g_wait_late.store(late - late / 64, std::memory_order_relaxed);
            do {
                YieldProcessor();
                QueryPerformanceCounter(&n);
            } while (since(n) < ns);
            return;
        }
        const int64_t ask = rem - late;
#if defined(_WIN32)
        uint32_t expected = 0;
        LARGE_INTEGER span;
        span.QuadPart = -((ask + 99) / 100);
        LARGE_INTEGER b;
        QueryPerformanceCounter(&b);
        wait(&word, &expected, sizeof word, &span);
        QueryPerformanceCounter(&n);
        const int64_t took = (n.QuadPart - b.QuadPart) * 1000000000 / f.QuadPart;
#else
        // The POSIX performance counter is CLOCK_MONOTONIC in nanoseconds.
        const int64_t before = n.QuadPart;
        if (!nx_os_sleep_until_ns(static_cast<uint64_t>(before + ask))) {
            do {
                YieldProcessor();
                QueryPerformanceCounter(&n);
            } while (since(n) < ns);
            return;
        }
        QueryPerformanceCounter(&n);
        const int64_t took = n.QuadPart - before;
#endif
        g_wait_late.store(std::clamp<int64_t>(late + (took - ask - late) / 8, 0, 500000), std::memory_order_relaxed);   // moving average of the overshoot
    }
}

void sleep_once(int64_t ns) {
    static thread_local HANDLE timer = nullptr;
    static thread_local bool no_timer = false;
    if (ns <= 0) {
        yield_host();
        return;
    }
    // Short sleeps (polls such as Pokopia's GPU-fence wait, 100 us a round) overshoot to about half a millisecond on the timer: yield until the
    // deadline instead. Longer ones keep the timer (no busy waiting while a thread idles).
    if (ns <= 200000) {
#if defined(_WIN32)
        if (RtlWaitOnAddressFn w = short_wait_fn()) {
            short_wait(w, ns);
            return;
        }
#else
        if (short_wait_enabled()) {
            short_wait(ns);
            return;
        }
#endif
        LARGE_INTEGER f, s, n;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&s);
        const int64_t ticks = ns * f.QuadPart / 1000000000;
        do {
            yield_host();
            QueryPerformanceCounter(&n);
        } while (n.QuadPart - s.QuadPart < ticks);
        return;
    }
    if (!timer && !no_timer) {
        timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer) no_timer = true;
    }
    LARGE_INTEGER due;
    due.QuadPart = -((ns + 99) / 100);
    if (!timer || !SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
        Sleep(static_cast<DWORD>((ns + 999999) / 1000000));
    else
        WaitForSingleObject(timer, INFINITE);
}
}  // namespace

// On the thread set_blocked_hook names, a sleep longer than 10 ms is cut into 10 ms slices with the hook run between them, as in the kernel
// waits: Pokopia's main thread sleeps in SleepThread while the software keyboard applet is open (the freeze report's main stack).
void sleep_ns(int64_t ns) {
    if (tt::virtual_sleep(ns)) return;                      // deterministic mode: time advances, the thread only yields
    constexpr int64_t kSlice = 10000000;
    void (*fn)() = ns > kSlice ? detail::blocked_hook_here() : nullptr;
    if (!fn) return sleep_once(ns);
    const auto qpc_ns = [] {
        LARGE_INTEGER f, c;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&c);
        return static_cast<int64_t>(c.QuadPart / f.QuadPart * 1000000000 + c.QuadPart % f.QuadPart * 1000000000 / f.QuadPart);
    };
    const int64_t until = qpc_ns() + ns;
    for (int64_t rem = ns; rem > 0; rem = until - qpc_ns()) {
        if (rem <= kSlice) return sleep_once(rem);
        sleep_once(kSlice);
        fn();
    }
}

}  // namespace nxrt::kernel
