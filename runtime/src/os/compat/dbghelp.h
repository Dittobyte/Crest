// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// <dbghelp.h> for the POSIX build: UnDecorateSymbolName.
//
// The shim demangles Itanium ABI names with __cxa_demangle when available.
#pragma once
#include "nx_os.h"

#define UNDNAME_COMPLETE 0x0000
#define UNDNAME_NO_LEADING_UNDERSCORES 0x0001
#define UNDNAME_NO_MS_KEYWORDS 0x0002
#define UNDNAME_NO_FUNCTION_RETURNS 0x0004
#define UNDNAME_NO_ALLOCATION_MODEL 0x0008
#define UNDNAME_NO_ALLOCATION_LANGUAGE 0x0010
#define UNDNAME_NO_MS_THISTYPE 0x0020
#define UNDNAME_NO_CV_THISTYPE 0x0040
#define UNDNAME_NO_THISTYPE 0x0060
#define UNDNAME_NO_ACCESS_SPECIFIERS 0x0080
#define UNDNAME_NO_THROW_SIGNATURES 0x0100
#define UNDNAME_NO_MEMBER_TYPE 0x0200
#define UNDNAME_NO_RETURN_UDT_MODEL 0x0400

#if defined(__cplusplus)
extern "C" {
#endif
DWORD UnDecorateSymbolName(LPCSTR name, LPSTR out, DWORD cap, DWORD flags);
#if defined(__cplusplus)
}
#endif
