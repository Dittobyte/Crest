// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// nx_os.h: the Win32 API subset used by Crest's native Linux build.
//
// The Linux build puts src/os/compat on the include path so <windows.h> resolves here. The implementation uses
// pthreads, Linux futexes, mmap, POSIX file APIs and clock_gettime. Section objects use shm_open and shared
// mmap views. Vectored exception handlers run on the faulting thread via sigaction, so write-watch can resume a store.
// Windows uses the real SDK headers.
//
// Core declarations are C-compatible. C++ overloads let the same call sites pass std::filesystem::path::c_str(),
// which is const char* on Linux and const wchar_t* on Windows.
//
// The POSIX declarations are split by job into the nx_os_<part>.h files below, included here in order: each relies on
// the parts before it, so they are never included on their own (each part stops with an #error if it is).
#pragma once

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#else  // ---------------------------------------------------------------- POSIX

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define NX_OS_H_PARTS 1   // the parts check it: they are included from here only
#include "nx_os_types.h"
#include "nx_os_memory.h"
#include "nx_os_thread.h"
#include "nx_os_sync.h"
#include "nx_os_time.h"
#include "nx_os_file.h"
#include "nx_os_module.h"
#include "nx_os_string.h"
#include "nx_os_process.h"
#include "nx_os_diag.h"
#include "nx_os_seh.h"
#include "nx_os_overloads.h"

#endif  // _WIN32
