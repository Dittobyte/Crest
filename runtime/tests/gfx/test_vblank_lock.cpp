// SPDX-License-Identifier: GPL-3.0-or-later
// [latency] vblank_lock: the controller against a synthetic FIFO display, and the limiter's display period with its expiry.
#include "test_framework.h"

#include <windows.h>
#include <immintrin.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <vector>

#include "nxrt/frame_limiter.h"
#include "nxrt/vblank_lock.h"

NXTEST_GROUP(gfx_vblank)

namespace {

using nxrt::FrameLimiter;
using nxrt::VblankLockCore;

struct SimResult {
    bool locked = false;
    int k = 0;
    double period_ns = 0;
    int repeats_tail = 0;          // refreshes that showed the previous frame again, in the second half
    double screen_ms_tail = 0;     // mean present -> screen in the last 500 frames
    bool ever_locked = false;
};

// A FIFO display at panel_hz (one new frame per refresh at most, a frame shown at the first refresh after it is ready, reported
// report_ms after it); the limiter releases a frame every period (the controller's outputs reach it two frames late, as the screen
// times do); a frame is presented 1 ms after its release and its GPU work ends work_ms (+- jitter_ms) after that.
SimResult simulate(double panel_hz, double nominal_hz, double fps, double work_ms, double jitter_ms, int frames) {
    VblankLockCore core;
    const double T = 1e9 / panel_hz, phase0 = 3.3e6, report = 0.4e6;
    double period = 1e9 / fps, rel = 1e9;
    int64_t last_v = -1;
    uint32_t rng = 12345;
    std::deque<VblankLockCore::Out> pending;
    SimResult r;
    double screen_sum = 0;
    int screen_n = 0;
    for (int i = 0; i < frames; ++i) {
        rng = rng * 1664525u + 1013904223u;
        const double j = (static_cast<double>(rng >> 8) / 16777216.0 * 2.0 - 1.0) * jitter_ms * 1e6;
        const double q = rel + 1e6, ready = q + work_ms * 1e6 + j;
        int64_t v = static_cast<int64_t>(std::ceil((ready - phase0) / T));
        if (v <= last_v) v = last_v + 1;
        const int k_expect = std::max(1, static_cast<int>(std::lround(panel_hz / fps)));
        if (i >= frames / 2 && last_v >= 0 && v - last_v > k_expect) r.repeats_tail += static_cast<int>(v - last_v - k_expect);
        last_v = v;
        const double shown = phase0 + static_cast<double>(v) * T + report;
        if (i >= frames - 500) {
            screen_sum += shown - q;
            ++screen_n;
        }
        const VblankLockCore::Out o = core.sample(static_cast<uint64_t>(q), static_cast<uint64_t>(shown), nominal_hz, fps, true);
        if (o.locked) r.ever_locked = true;
        pending.push_back(o);
        double shift = 0;
        if (pending.size() > 2) {
            const VblankLockCore::Out& a = pending.front();
            period = a.locked ? a.period_ns : 1e9 / fps;
            shift = a.locked ? a.shift_ns : 0;
            r.locked = a.locked;
            r.k = a.k;
            r.period_ns = a.period_ns;
            pending.pop_front();
        }
        rel += period + shift;
    }
    r.screen_ms_tail = screen_n ? screen_sum / screen_n * 1e-6 : 0;
    std::printf("    panel %.3f Hz (reported %.0f), %.0f fps: locked %d (k %d, period %.5f ms vs refresh %.5f ms), repeats in the second half %d, "
                "present -> screen %.2f ms (last 500)\n",
                panel_hz, nominal_hz, fps, r.locked, r.k, r.period_ns * 1e-6, T * 1e-6, r.repeats_tail, r.screen_ms_tail);
    return r;
}

// the median interval between frame starts (from the second start: the first one is not paced), robust against one preempted frame
double median_interval(const std::vector<uint64_t>& s) {
    std::vector<double> iv;
    for (std::size_t i = 2; i < s.size(); ++i) iv.push_back(static_cast<double>(s[i] - s[i - 1]));
    std::sort(iv.begin(), iv.end());
    return iv.empty() ? 0.0 : iv[iv.size() / 2];
}

void spin_ns(uint64_t ns) {
    const uint64_t end = FrameLimiter::now_ns() + ns;
    while (FrameLimiter::now_ns() < end) _mm_pause();
}

}  // namespace

NXTEST(locks_to_slow_and_fast_panels) {
    for (double hz : {59.94, 60.02}) {
        // long enough for the guard to come down to the work and settle (about 11 min of 60 fps): the second half must repeat far
        // fewer frames than the limiter's own clock at 0.05 % under the refresh rate (1 in 2000)
        const SimResult r = simulate(hz, 60.0, 60.0, 5.0, 2.0, 40000);
        CHECK_MSG(r.locked && r.k == 1, "did not lock at k = 1");
        CHECK_MSG(std::fabs(r.period_ns - 1e9 / hz) < 1e9 / hz * 1e-4, "the period is not the panel's refresh interval");
        CHECK_MSG(r.repeats_tail <= 2, "frames were shown twice again and again after the lock settled");
        CHECK_MSG(r.screen_ms_tail < 1000.0 / hz + 1.0, "a frame stays queued behind the display");
    }
}

// refresh / k (k >= 2) needs a present hold that is not ported: the lock stays off
NXTEST(refuses_half_rate_on_120hz) {
    const SimResult r = simulate(119.98, 120.0, 60.0, 6.0, 2.0, 2000);
    CHECK_MSG(!r.ever_locked, "locked 60 fps on a 120 Hz panel");
}

// work that sometimes takes nearly a whole refresh: frames miss now and then, the guard grows past them and the queue a miss leaves is
// drained (present -> screen stays under two refreshes), the lock holds
NXTEST(recovers_from_misses) {
    const int frames = 6000;
    const SimResult r = simulate(60.0, 60.0, 60.0, 9.0, 7.5, frames);
    CHECK_MSG(r.locked && r.k == 1, "did not lock");
    CHECK_MSG(r.repeats_tail <= frames / 2 / 100, "more than 1% of the frames missed their refresh after the guard settled");
    CHECK_MSG(r.screen_ms_tail < 2000.0 / 60.0, "frames pile up behind the display");
}

NXTEST(refuses_60fps_on_90hz) {
    const SimResult r = simulate(90.0, 90.0, 60.0, 5.0, 1.0, 2000);
    CHECK_MSG(!r.ever_locked, "locked a 60 fps game on a 90 Hz panel");
}

NXTEST(refuses_far_from_reported) {
    const SimResult r = simulate(57.0, 60.0, 57.0, 5.0, 1.0, 2000);   // a VRR display following the frames
    CHECK_MSG(!r.ever_locked, "locked to a refresh rate 5% from the reported one");
}

// The limiter takes the display's period while it is valid and within 1 % of its own, and drops it when it expires.
NXTEST(limiter_period_and_expiry) {
    const DWORD old_class = GetPriorityClass(GetCurrentProcess());
    const int old_prio = GetThreadPriority(GetCurrentThread());
    SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    FrameLimiter l;
    l.set_target_fps(60.0);
    const double p = 1e9 / 59.5;     // 0.84 % slower: taken
    l.set_vblank_period(p, FrameLimiter::now_ns() + 5000000000ull);
    std::vector<uint64_t> a;
    for (int i = 0; i < 61; ++i) {
        a.push_back(l.begin_frame());
        spin_ns(3000000);
    }
    const double mean_a = median_interval(a);
    // a 40 ms stall: the frames after it keep the phase of the display's period
    spin_ns(40000000);
    std::vector<uint64_t> b;
    for (int i = 0; i < 20; ++i) {
        b.push_back(l.begin_frame());
        spin_ns(3000000);
    }
    double worst_phase = 0;
    for (std::size_t i = 1; i < b.size(); ++i) {
        const double ph = std::fmod(static_cast<double>(b[i] - a[1]), p);
        worst_phase = std::max(worst_phase, std::min(ph, p - ph));
    }
    l.set_vblank_period(p, FrameLimiter::now_ns());   // expired: the limiter's own period
    std::vector<uint64_t> c;
    for (int i = 0; i < 61; ++i) {
        c.push_back(l.begin_frame());
        spin_ns(3000000);
    }
    const double mean_c = median_interval(c);
    l.set_vblank_period(1e9 / 50.0, FrameLimiter::now_ns() + 5000000000ull);   // 20 % off: ignored
    std::vector<uint64_t> d;
    for (int i = 0; i < 31; ++i) {
        d.push_back(l.begin_frame());
        spin_ns(3000000);
    }
    const double mean_d = median_interval(d);
    SetThreadPriority(GetCurrentThread(), old_prio);
    SetPriorityClass(GetCurrentProcess(), old_class);
    std::printf("    display period %.4f ms: median interval %.4f ms; after a stall the starts are within %.3f ms of its phase; expired: median %.4f ms; "
                "20%% off: median %.4f ms (own period 16.6667 ms)\n",
                p * 1e-6, mean_a * 1e-6, worst_phase * 1e-6, mean_c * 1e-6, mean_d * 1e-6);
    CHECK_MSG(std::fabs(mean_a - p) < 0.02e6, "the display's period was not used");
    CHECK_MSG(worst_phase < 1.0e6, "a late frame moved the schedule's phase");
    CHECK_MSG(std::fabs(mean_c - 1e9 / 60.0) < 0.02e6, "an expired display period was still used");
    CHECK_MSG(std::fabs(mean_d - 1e9 / 60.0) < 0.02e6, "a display period 20% off the limiter's rate was used");
}
