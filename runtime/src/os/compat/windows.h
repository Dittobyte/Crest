// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// <windows.h> for Crest's Linux build. The Windows build uses the real SDK header.
#pragma once

#include "nx_os.h"

// winnt.h pulls in <intrin.h> on x86/x64, which is how include/nxrt/ftrace.h gets __rdtsc without including it. Do the
// same, so a header that relied on that transitively keeps compiling.
#include "intrin.h"
