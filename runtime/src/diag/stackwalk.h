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

}  // namespace nxrt::detail
