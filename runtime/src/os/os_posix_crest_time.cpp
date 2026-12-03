// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"

#if !defined(_WIN32)

#include <errno.h>
#include <time.h>

bool nx_os_sleep_until_ns(uint64_t deadline) {
    constexpr uint64_t kNsPerSecond = 1000000000;
    const timespec ts{static_cast<time_t>(deadline / kNsPerSecond), static_cast<long>(deadline % kNsPerSecond)};
    int err;
    do {
        err = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr);
    } while (err == EINTR);
    return err == 0;
}

#endif
