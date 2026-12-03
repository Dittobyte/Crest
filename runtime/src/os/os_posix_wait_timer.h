// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "nx_os_internal.h"

namespace nxos {

struct WaitTimerObj final : TimerObj {
    // The first expiration of an absolute timer is a wall-clock deadline. Once it
    // fires, any periodic interval is measured on the monotonic clock.
    uint64_t wall_due_ns = 0;
    explicit WaitTimerObj(bool manual_reset) : TimerObj(manual_reset) {}
};

inline uint64_t realtime_now_ns() {
    timespec ts{};
    clock_gettime(CLOCK_REALTIME, &ts);
    return ts.tv_sec < 0 ? 0 : static_cast<uint64_t>(ts.tv_sec) * kNsPerSecond + ts.tv_nsec;
}

// Separate clock samples let the deadline logic be tested without setting the host clock.
void timer_update_at(WaitTimerObj* t, uint64_t mono, uint64_t wall);

}  // namespace nxos
