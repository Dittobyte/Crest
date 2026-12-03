// SPDX-License-Identifier: GPL-3.0-or-later
// [latency] vblank_lock: see include/nxrt/vblank_lock.h. Technique from Recompia (vblank lock / present timing).
#include "nxrt/vblank_lock.h"

#include <algorithm>
#include <cmath>
#include <mutex>

#include "nxrt/config.h"
#include "nxrt/frame_limiter.h"
#include "nxrt/log.h"
#include "nxrt/lowlat.h"
#include "extras/framegen.h"

namespace nxrt {

namespace {
constexpr double kMaxDriftFromReported = 0.02;  // the measured refresh may be this far from the reported one (59 vs 59.94 is 1.6 %)
constexpr double kRateMatch = 0.005;            // the limiter's rate must be within this of refresh / k
constexpr double kGain = 0.2;                   // share of the phase error corrected each frame (its effect shows a frame or two later)
constexpr double kMaxStepNs = 500000.0;         // the schedule moves at most this much a frame
constexpr int kSpan = 128;                      // frames per guard update
constexpr double kLateRate = 0.015;             // more late frames than this in a span: the guard grows
constexpr double kGuardUpNs = 1000000.0, kGuardDownNs = 250000.0, kGuardMinNs = 1000000.0;
constexpr double kFloorMarginNs = 500000.0;     // a miss puts the guard's floor this far above the guard that missed
constexpr int kFloorRelaxFrames = 36000;        // frames without a miss before the floor comes down a step (10 min at 60 fps)
}  // namespace

void VblankLockCore::reset() {
    n_ = pos_ = 0;
    last_q_ = last_s_ = 0;
    last_idx_ = 0;
    span_frames_ = span_late_ = 0;
    period_ok_ = false;     // another swapchain may be on another display: measure again
    // period_ (the last estimate, used only to count refreshes until a new one is ready) and the guard are kept
}

VblankLockCore::Out VblankLockCore::sample(uint64_t queued_ns, uint64_t shown_ns, double nominal_hz, double fps, bool paced) {
    Out o;
    if (!(nominal_hz > 0) || !(fps > 0)) {
        o.why = "no refresh rate or no frame rate";
        return o;
    }
    const double tnom = 1e9 / nominal_hz;
    const double tref = period_ > 0 && std::fabs(period_ - tnom) <= kMaxDriftFromReported * tnom ? period_ : tnom;
    auto push = [&](int64_t idx) {
        t_[pos_] = shown_ns;
        idx_[pos_] = idx;
        pos_ = (pos_ + 1) % kRing;
        n_ = std::min(n_ + 1, kRing);
        last_idx_ = idx;
    };
    // count the refreshes since the last screen time: a whole number of refresh intervals, give or take the report's delay
    bool chained = false, together = false;
    if (!last_s_) {
        push(0);
    } else if (shown_ns <= last_s_ || static_cast<double>(shown_ns - last_s_) < 0.5 * tref) {
        together = true;     // reported with the one before (replaced, or two reports for one refresh): no new vblank
    } else {
        const double d = static_cast<double>(shown_ns - last_s_);
        const double m = std::round(d / tref);
        if (m >= 1 && m <= 8 && std::fabs(d - m * tref) <= 0.35 * tref) {
            push(last_idx_ + static_cast<int64_t>(m));
            chained = true;
        } else {
            n_ = pos_ = 0;   // a gap or a time off the grid: count again from here
            span_frames_ = span_late_ = 0;
            push(0);
        }
    }
    const uint64_t prev_q = last_q_, prev_s = last_s_;
    last_q_ = queued_ns;
    if (!together) last_s_ = shown_ns;

    // the refresh interval: the span of the kept screen times over the refreshes they cover
    // (after a gap in the screen times, a loading stall, the last estimate stands until the new span is long enough)
    if (n_ >= 2) {
        const int newest = (pos_ + kRing - 1) % kRing, oldest = (pos_ + kRing - n_) % kRing;
        const int64_t span = idx_[newest] - idx_[oldest];
        if (span >= kMinRefreshes) {
            period_ = static_cast<double>(t_[newest] - t_[oldest]) / static_cast<double>(span);
            period_ok_ = true;
        }
    }
    if (!period_ok_) {
        o.why = "measuring the refresh interval";
        o.measuring = true;
        return o;
    }
    o.refresh_hz = 1e9 / period_;
    if (std::fabs(period_ - tnom) > kMaxDriftFromReported * tnom) {
        o.why = "the measured refresh rate is more than 2% from the reported one (a variable refresh display?)";
        return o;
    }
    const double k = std::round(o.refresh_hz / fps);
    if (k < 1 || k > 4 || std::fabs(o.refresh_hz / k - fps) > kRateMatch * fps) {
        o.why = "the frame rate is not the refresh rate or a whole fraction of it";
        return o;
    }
    if (k > 1) {
        // At refresh / k a frame that is ready early goes out on the next refresh, a refresh before its slot: the time to the screen
        // then follows the frame's work, not the schedule, and cannot be held at the guard. Recompia holds such a present back to just
        // after the vblank before its slot; that hold is not ported, so the lock stays at k = 1.
        o.why = "the frame rate is a whole fraction of the refresh rate (needs a present hold: only frame rate = refresh rate is locked)";
        return o;
    }
    o.locked = true;
    o.k = static_cast<int>(k);
    o.period_ns = k * period_;
    if (!have_guard_) {
        guard_ = guard0_ > 0 ? guard0_ : o.period_ns;
        have_guard_ = true;
    }
    if (!paced || !chained || !prev_q || !prev_s || queued_ns <= prev_q || shown_ns <= queued_ns) return o;

    // the phase: present call -> screen held at the guard
    const double slot = (k + 0.5) * period_;
    const double interval = static_cast<double>(shown_ns - prev_s), qiv = static_cast<double>(queued_ns - prev_q);
    if (interval >= slot && qiv < slot) {
        // the frame before stayed a refresh longer although this one was queued on time: this one missed its refresh. No step: the
        // queue it leaves behind (the next frames wait a refresh more) shows as a long present -> screen and is drained by the steps.
        // The guard it had is too short: the floor goes above it, so the guard never shrinks back to where frames miss.
        o.late = true;
        ++span_late_;
        ++late_total_;
        floor_ = std::min(std::max(floor_, guard_ + kFloorMarginNs), 2.0 * o.period_ns);
        guard_ = std::max(guard_, floor_);
        clean_frames_ = 0;
    } else {
        const double e = static_cast<double>(shown_ns - queued_ns) - guard_;     // > 0: the present can come later
        o.shift_ns = std::clamp(e * kGain, -kMaxStepNs, kMaxStepNs);
    }
    if (++span_frames_ >= kSpan) {
        if (static_cast<double>(span_late_) > kLateRate * kSpan) guard_ = std::min(guard_ + kGuardUpNs, 2.0 * o.period_ns);
        else if (span_late_ == 0) guard_ = std::max(guard_ - kGuardDownNs, floor_);
        span_frames_ = span_late_ = 0;
    }
    // the floor comes down only very slowly (a scene that needed it may be over), so a miss is minutes apart, not seconds
    if (++clean_frames_ >= kFloorRelaxFrames) {
        floor_ = std::max(floor_ - kGuardDownNs, kGuardMinNs);
        clean_frames_ = 0;
    }
    return o;
}

// ---- the glue: play mode's settings, the present waiter, the limiter ------------------------------------------------------------------
namespace {
constexpr const char* kTag = "vblank";
constexpr uint64_t kValidNs = 250000000ull;     // the limiter drops the period when no screen time renewed it for this long
constexpr uint64_t kSummaryNs = 60000000000ull;

struct State {
    std::mutex mu;
    VblankLockCore core{config_get_double("latency", "vblank_lock_guard_ms", 0.0) * 1e6};
    FrameLimiter* lim = nullptr;
    bool fifo = false;
    double hz = 0;
    bool on = false;
    const char* why = nullptr;     // the last reason logged for off
    int lines = 0;
    // summary while on
    uint64_t sum_t0 = 0, sum_frames = 0, sum_late = 0;
    double shift_pos = 0, shift_neg = 0, hz_meas = 0;
    int k = 0;
};
State& st() {
    static State s;
    return s;
}

void release_locked(State& s) {
    if (s.lim) s.lim->set_vblank_period(0, 0);
}

void set_off(State& s, const char* why) {
    release_locked(s);
    if ((s.on || s.why != why) && s.lines < 32) {
        ++s.lines;
        NXLOG_I(kTag, "vblank lock: off (%s): the frame limiter keeps its own clock ([latency] vblank_lock)", why);
    }
    s.on = false;
    s.why = why;
}
}  // namespace

bool vblank_lock_wanted() {
    static const bool v = config_get_bool("latency", "vblank_lock", false);
    return v;
}

void vblank_lock_configure(FrameLimiter* lim, bool fifo, double nominal_hz) {
    if (!vblank_lock_wanted()) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    static bool logged = false;
    if (!logged) {
        logged = true;
        NXLOG_I(kTag, "vblank lock wanted: the frame limiter follows the display's measured refresh once present wait has measured it "
                      "([latency] vblank_lock, technique from Recompia)");
    }
    if (s.lim && s.lim != lim) release_locked(s);
    s.lim = lim;
    s.fifo = fifo;
    s.hz = nominal_hz;
    if (!fifo) {
        s.core.reset();
        set_off(s, "needs vsync on with a frame limit (FIFO presents)");
    }
}

void vblank_lock_shown(uint64_t queued_ns, uint64_t shown_ns) {
    if (!vblank_lock_wanted()) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.lim) return;
    const char* off = nullptr;
    if (!s.fifo) off = "needs vsync on with a frame limit (FIFO presents)";
    else if (extras::framegen_requested()) off = "frame generation is on";
    else if (const extras::LowLatency* l = extras::lowlat(); l && l->enabled()) off = "Reflex / Anti-Lag paces the frames";
    if (off) {
        s.core.reset();
        set_off(s, off);
        return;
    }
    const VblankLockCore::Out o = s.core.sample(queued_ns, shown_ns, s.hz, s.lim->effective_fps(), !frame_limiter_unpaced());
    if (!o.locked) {
        if (o.measuring && !s.on && !s.why) return;     // the first measurement after start: nothing to say yet
        set_off(s, o.why);
        return;
    }
    s.lim->set_vblank_period(o.period_ns, FrameLimiter::now_ns() + kValidNs);
    if (o.shift_ns != 0) s.lim->shift_schedule(o.shift_ns);
    if (!s.on || o.k != s.k) {
        if (s.lines < 32) {
            ++s.lines;
            NXLOG_I(kTag, "vblank lock: on (measured %.3f Hz, reported %.2f Hz, a frame every %d refresh%s, the limiter's period %.4f ms, "
                          "present -> screen guard %.2f ms)",
                    o.refresh_hz, s.hz, o.k, o.k == 1 ? "" : "es", o.period_ns * 1e-6, s.core.guard_ns() * 1e-6);
        }
        s.on = true;
        s.why = nullptr;
        s.k = o.k;
        s.sum_t0 = shown_ns;
        s.sum_frames = s.sum_late = 0;
        s.shift_pos = s.shift_neg = 0;
    }
    ++s.sum_frames;
    if (o.late) ++s.sum_late;
    (o.shift_ns > 0 ? s.shift_pos : s.shift_neg) += o.shift_ns;
    s.hz_meas = o.refresh_hz;
    if (shown_ns - s.sum_t0 >= kSummaryNs) {
        NXLOG_I(kTag, "vblank lock (%.0f s): %llu frames, %llu missed their refresh; measured %.3f Hz; guard %.2f ms; schedule moved %+.2f / %+.2f ms",
                static_cast<double>(shown_ns - s.sum_t0) * 1e-9, static_cast<unsigned long long>(s.sum_frames),
                static_cast<unsigned long long>(s.sum_late), s.hz_meas, s.core.guard_ns() * 1e-6, s.shift_pos * 1e-6, s.shift_neg * 1e-6);
        s.sum_t0 = shown_ns;
        s.sum_frames = s.sum_late = 0;
        s.shift_pos = s.shift_neg = 0;
    }
}

void vblank_lock_reset() {
    if (!vblank_lock_wanted()) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.core.reset();
    release_locked(s);
}

void vblank_lock_no_waiter(const char* why) {
    if (!vblank_lock_wanted()) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    set_off(s, why);
}

}  // namespace nxrt
