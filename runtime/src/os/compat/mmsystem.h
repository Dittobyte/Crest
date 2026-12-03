// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// <mmsystem.h> for Linux. The audio thread's timer-resolution requests succeed without changing the host timer.
#pragma once
#include "nx_os.h"

typedef struct timecaps_tag {
    UINT wPeriodMin;
    UINT wPeriodMax;
} TIMECAPS, *PTIMECAPS, *LPTIMECAPS;

#define TIMERR_NOERROR 0
#define TIMERR_NOCANDO 97

#if defined(__cplusplus)
extern "C" {
#endif
UINT timeGetDevCaps(TIMECAPS* caps, UINT size);
#if defined(__cplusplus)
}
#endif
