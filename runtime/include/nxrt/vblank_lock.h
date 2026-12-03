// SPDX-License-Identifier: GPL-3.0-or-later
// [latency] vblank_lock: the frame limiter paced to the display's measured refresh, at a fixed phase against its vblank.
// Technique from Recompia (vblank lock / present timing): the screen times of VK_KHR_present_wait measure the display, and the limiter's
// schedule follows them instead of its own clock.
//
// Why: with vsync on (FIFO) and the frame rate at the refresh rate (or the refresh rate / k), the limiter paces on its own clock at
// hz * 0.9995 ([latency] vsync_cap) or at the game's 60.000. Neither is the display's real rate, so the limiter's releases drift against
// the vblanks: at 0.05 % under 60 Hz a frame is shown twice about every 33 s, and while the drift passes the phase where a frame's work
// ends near a vblank, frames alternate between making and missing it. With the lock on:
// - the period is the refresh interval measured from the screen times of the last few hundred presents (span / refreshes counted). Only a
//   frame rate equal to the refresh rate is locked (k = 1): at refresh / k an early frame reaches the screen a refresh before its slot,
//   which Recompia's present hold prevents; that hold is not ported, so k >= 2 stays on the limiter's own clock (logged);
// - the phase: the time from a present call to the screen is held at a guard (a step of 20 % of the error, at most 0.5 ms a frame). A
//   frame queued behind another one (a refresh more than the guard) moves the schedule later until the queue is drained; the guard grows
//   by 1 ms while more than 1.5 % of 128 frames miss their refresh and shrinks by 0.25 ms after 128 frames without a miss, but never below
//   a floor that each miss sets 0.5 ms above the guard that missed (the floor itself comes down 0.25 ms per 36000 frames without a miss),
//   so the guard does not settle where a frame misses every few seconds;
// - a late frame does not move the schedule (FrameLimiter::set_vblank_period): the frames after it keep their phase.
// The lock lets go (the limiter's schedule is exactly today's) without present wait, with frame generation, Reflex or Anti-Lag on, while
// frames are unpaced (loading), when the game's rate is not the refresh rate (60 fps on a 90 Hz panel) or when the measured refresh is more than
// 2 % from the reported one (a VRR display: the key is for fixed-refresh panels). Every change of state is logged (tag "vblank").
#pragma once
#include <cstdint>

namespace nxrt {

class FrameLimiter;

// The controller, without threads, clocks or settings (unit-tested on a synthetic display).
class VblankLockCore {
public:
    struct Out {
        bool locked = false;       // period_ns and shift_ns apply
        double period_ns = 0;      // the limiter's period: k measured refresh intervals
        double shift_ns = 0;       // move the limiter's schedule by this (positive: later)
        double refresh_hz = 0;     // measured (0: not yet)
        int k = 0;                 // refreshes a frame
        bool late = false;         // this frame missed its refresh (the one before it was shown a refresh longer)
        bool measuring = false;    // not locked because the refresh interval is not measured yet
        const char* why = "";      // why not locked
    };
    // guard_ns: the starting guard (0: one frame period).
    explicit VblankLockCore(double guard_ns = 0) : guard0_(guard_ns) {}
    void reset();
    // A present that reached the screen: queued (the present call) and shown on one clock (ns). nominal_hz: the refresh rate the system
    // reports; fps: the rate the limiter paces to. paced: the limiter waits for this frame (false while unpaced: the phase is left alone).
    Out sample(uint64_t queued_ns, uint64_t shown_ns, double nominal_hz, double fps, bool paced);
    double guard_ns() const { return guard_; }
    uint64_t late_total() const { return late_total_; }

private:
    static constexpr int kRing = 256;           // screen times kept for the refresh estimate
    static constexpr int kMinRefreshes = 120;   // the estimate needs at least this span
    double guard0_ = 0, guard_ = 0;
    uint64_t t_[kRing] = {};
    int64_t idx_[kRing] = {};
    int n_ = 0, pos_ = 0;
    uint64_t last_q_ = 0, last_s_ = 0;
    int64_t last_idx_ = 0;
    double period_ = 0;                         // measured refresh interval (0: not yet)
    bool period_ok_ = false;                    // period_ was measured on this swapchain (reset() clears it)
    int span_frames_ = 0, span_late_ = 0, clean_frames_ = 0;
    double floor_ = 1000000.0;                  // the guard never shrinks below this (raised by each miss)
    uint64_t late_total_ = 0;
    bool have_guard_ = false;
};

// Play mode, on every frame cap update: the limiter that paces the frames, whether the swapchain presents FIFO (vsync with a frame cap) and
// the display's reported refresh rate. No-op while the key is off.
void vblank_lock_configure(FrameLimiter* lim, bool fifo, double nominal_hz);
// The present waiter ([gfx] present_log): a present was queued at queued_ns and reached the screen at shown_ns (one clock, ns).
void vblank_lock_shown(uint64_t queued_ns, uint64_t shown_ns);
// The swapchain goes: the measurement restarts.
void vblank_lock_reset();
// The present waiter does not run (why): the lock cannot work. Logged once when the key is on.
void vblank_lock_no_waiter(const char* why);
bool vblank_lock_wanted();     // [latency] vblank_lock (read once)

}  // namespace nxrt
