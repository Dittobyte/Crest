// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// <intrin.h> for Linux x86-64: the handful of MSVC intrinsics used by the runtime, backed by the compiler's x86 headers.
#pragma once
#include "nx_os.h"

static inline void nxos_spin_hint(void) { __asm__ __volatile__("pause" ::: "memory"); }

static inline void YieldProcessor(void) { nxos_spin_hint(); }
static inline void _ReadWriteBarrier(void) { __atomic_signal_fence(__ATOMIC_SEQ_CST); }

// The compiler's own headers declare these, with the target attribute each instruction needs. Including them keeps the Linux
// x86-64 build on the same names as a native one instead of a second definition (ours were redefinitions of GCC's).
#include_next <xmmintrin.h>    // _mm_pause
#include_next <emmintrin.h>   // _mm_mfence, _mm_sfence, _mm_lfence
#include_next <x86gprintrin.h>   // __rdtsc (ia32intrin.h refuses direct inclusion)

// CPU feature probes use the host CPUID instruction.
static inline void nxos_cpuid(int out[4], int leaf, int sub) {
    __asm__ __volatile__("cpuid" : "=a"(out[0]), "=b"(out[1]), "=c"(out[2]), "=d"(out[3]) : "a"(leaf), "c"(sub));
}

static inline void __cpuid(int out[4], int leaf) { nxos_cpuid(out, leaf, 0); }

static inline void __cpuidex(int out[4], int leaf, int sub) { nxos_cpuid(out, leaf, sub); }

static inline unsigned char _BitScanForward(unsigned long* index, unsigned long mask) {
    if (!mask) return 0;
    *index = static_cast<unsigned long>(__builtin_ctzl(mask));
    return 1;
}

static inline unsigned char _BitScanReverse(unsigned long* index, unsigned long mask) {
    if (!mask) return 0;
    *index = static_cast<unsigned long>(63 - __builtin_clzl(mask));
    return 1;
}
