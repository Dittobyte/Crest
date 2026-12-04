// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// <avrt.h> for the POSIX build: MMCSS thread characteristics.
//
// MMCSS registration fails on Linux, so ThreadBoost falls back to SetThreadPriority, which only stores the value.
#pragma once
#include "nx_os.h"

#if defined(__cplusplus)
extern "C" {
#endif
HANDLE AvSetMmThreadCharacteristicsW(LPCWSTR task, LPDWORD index);
HANDLE AvSetMmThreadCharacteristicsA(LPCSTR task, LPDWORD index);
BOOL AvRevertMmThreadCharacteristics(HANDLE handle);
BOOL AvSetMmThreadPriority(HANDLE handle, int priority);
#if defined(__cplusplus)
}
#endif

#define THREAD_PRIORITY_CRITICAL 15

typedef enum _AVRT_PRIORITY {
    AVRT_PRIORITY_LOW = -1,
    AVRT_PRIORITY_NORMAL = 0,
    AVRT_PRIORITY_HIGH = 1,
    AVRT_PRIORITY_CRITICAL = 2,
} AVRT_PRIORITY;
