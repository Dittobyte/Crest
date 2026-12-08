// SPDX-License-Identifier: GPL-3.0-or-later
// Internal: host stack capture without allocation (safe to call while another thread is suspended).
#pragma once
#include <windows.h>

#include <cstddef>
#include <cstdint>

namespace nxrt::detail {

#if defined(_WIN32)
// Walks the host stack described by *ctx with RtlLookupFunctionEntry/RtlVirtualUnwind. Writes up to `max` return
// addresses (the first is ctx->Rip). Does not modify *ctx. Never allocates.
#else
// Walks the saved frame pointers in *ctx, or the current thread with the unwinder when ctx is null.
// The saved walk never allocates and stops at an unreadable frame. Lifted code may omit frame pointers.
#endif
size_t capture_stack(const CONTEXT* ctx, uint64_t* frames, size_t max);

// capture_stack for a context taken from another, suspended thread (`thread`, a handle with THREAD_QUERY_INFORMATION): such a thread
// can be stopped anywhere (mid prolog, on a stack it is switching), and RtlVirtualUnwind then reads through whatever its registers
// hold (laptop, Dec 6: the sampling profiler's walk read address 0x7 in ntdll and ended the run). The walk stays inside the thread's
// own stack (its TEB's bounds) with a rising stack pointer; a thread on another stack gives its instruction only. A fault the bounds
// can't rule out ends the walk: returns the frames read so far and sets *faulted.
size_t capture_stack_guarded(HANDLE thread, const CONTEXT* ctx, uint64_t* frames, size_t max, bool* faulted);

}  // namespace nxrt::detail
