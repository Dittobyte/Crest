// SPDX-License-Identifier: GPL-3.0-or-later
// nx_os_crest.h: Crest's own platform functions, one name for Windows and native Linux (docs/LINUX_NATIVE_PLAN.md section 6.1).
//
// The POSIX shim (src/os, from Recompia) answers the Win32 calls the runtime makes. What Crest needs beyond that does not become more
// emulated Win32: it is a function here. The Windows side is inline and calls exactly what the code called before, so the Windows
// build compiles to the same code; the Linux side lives in os_posix_crest_*.cpp.
#pragma once

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#include <windows.h>
#include <string.h>
#include <wchar.h>
#else
#include <strings.h>
#include <wchar.h>
#include <wctype.h>
#endif

// ---- C library names that differ (the CRT's underscore names on Windows) -----------------------------------------------------------
inline int nx_os_stricmp(const char* a, const char* b) {
#if defined(_WIN32)
    return _stricmp(a, b);
#else
    return strcasecmp(a, b);
#endif
}

inline int nx_os_strnicmp(const char* a, const char* b, size_t n) {
#if defined(_WIN32)
    return _strnicmp(a, b, n);
#else
    return strncasecmp(a, b, n);
#endif
}

inline int nx_os_wcsicmp(const wchar_t* a, const wchar_t* b) {
#if defined(_WIN32)
    return _wcsicmp(a, b);
#else
    return wcscasecmp(a, b);
#endif
}

// ---- thread context: the registers a fault handler, the sampler and the stack walk read ---------------------------------------------
// Windows: the x64 CONTEXT. Linux: the shim's CONTEXT, filled from the signal's ucontext.
#if defined(_WIN32)
inline uint64_t nx_os_ctx_pc(const CONTEXT* c) { return c->Rip; }
inline uint64_t nx_os_ctx_sp(const CONTEXT* c) { return c->Rsp; }
inline uint64_t nx_os_ctx_fp(const CONTEXT* c) { return c->Rbp; }
#else
uint64_t nx_os_ctx_pc(const struct _CONTEXT* c);
uint64_t nx_os_ctx_sp(const struct _CONTEXT* c);
uint64_t nx_os_ctx_fp(const struct _CONTEXT* c);
#endif
