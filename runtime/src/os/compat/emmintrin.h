// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// Forward to the compiler header for the SSE types and intrinsics after including the MSVC aliases.
#pragma once
#include "intrin.h"

#include_next <emmintrin.h>
