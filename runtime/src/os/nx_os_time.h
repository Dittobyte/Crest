// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// nx_os_time.h: part of src/os/nx_os.h for the POSIX build -- clocks, system and file times, timer resolution (os_posix_time.cpp).
#pragma once

#if !defined(NX_OS_H_PARTS)
#error "nx_os_time.h is a part of nx_os.h: include nx_os.h"
#endif

// ---- time --------------------------------------------------------------------------------------------------------
BOOL QueryPerformanceCounter(LARGE_INTEGER* out);
BOOL QueryPerformanceFrequency(LARGE_INTEGER* out);
DWORD GetTickCount(void);
ULONGLONG GetTickCount64(void);
void GetSystemTime(LPSYSTEMTIME st);
void GetLocalTime(LPSYSTEMTIME st);
void GetSystemTimeAsFileTime(LPFILETIME ft);
BOOL SystemTimeToFileTime(const SYSTEMTIME* st, LPFILETIME ft);
BOOL FileTimeToSystemTime(const FILETIME* ft, LPSYSTEMTIME st);
BOOL FileTimeToLocalFileTime(const FILETIME* ft, LPFILETIME local);
BOOL LocalFileTimeToFileTime(const FILETIME* ft, LPFILETIME utc);
ULONGLONG GetSystemTimeAsUnixTime(void);
DWORD timeBeginPeriod(UINT ms);
DWORD timeEndPeriod(UINT ms);

// The local zone's offset (diag/runlog.cpp). Bias is the current offset from UTC in minutes (UTC = local + Bias) and the call
// returns TIME_ZONE_ID_UNKNOWN, so a caller that adds DaylightBias/StandardBias by the return value adds nothing.
typedef struct _TIME_ZONE_INFORMATION {
    LONG Bias;
    WCHAR StandardName[32];
    SYSTEMTIME StandardDate;
    LONG StandardBias;
    WCHAR DaylightName[32];
    SYSTEMTIME DaylightDate;
    LONG DaylightBias;
} TIME_ZONE_INFORMATION, *PTIME_ZONE_INFORMATION, *LPTIME_ZONE_INFORMATION;
#define TIME_ZONE_ID_INVALID ((DWORD)0xFFFFFFFF)
#define TIME_ZONE_ID_UNKNOWN 0
#define TIME_ZONE_ID_STANDARD 1
#define TIME_ZONE_ID_DAYLIGHT 2
DWORD GetTimeZoneInformation(LPTIME_ZONE_INFORMATION tz);
