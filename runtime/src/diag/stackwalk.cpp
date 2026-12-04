// SPDX-License-Identifier: GPL-3.0-or-later
// Pattern from smo-recomp runtime/core/hostrt.c crash_filter (RtlVirtualUnwind loop).
#include "stackwalk.h"
#if !defined(_WIN32)
#include "nx_os_crest.h"

#include <unwind.h>
#endif

namespace nxrt::detail {

#if defined(_WIN32)
size_t capture_stack(const CONTEXT* ctx, uint64_t* frames, size_t max) {
    CONTEXT c = *ctx;
    size_t n = 0;
    while (n < max && c.Rip) {
        frames[n++] = c.Rip;
        DWORD64 image_base = 0;
        RUNTIME_FUNCTION* rf = RtlLookupFunctionEntry(c.Rip, &image_base, nullptr);
        if (!rf) {  // leaf function without unwind info: the return address is at [rsp]
            if (c.Rsp < 0x10000) break;
            c.Rip = *reinterpret_cast<DWORD64*>(c.Rsp);
            c.Rsp += 8;
            if (n > 1) break;   // only the first frame may be a leaf; anything else means we lost the chain
            continue;
        }
        void* handler_data = nullptr;
        DWORD64 establisher = 0;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image_base, c.Rip, rf, &c, &handler_data, &establisher, nullptr);
    }
    return n;
}
#else
size_t capture_stack(const CONTEXT* ctx, uint64_t* frames, size_t max) {
    if (!frames || max == 0) return 0;
    if (!ctx) {
        struct Walk {
            uint64_t* frames;
            size_t max;
            size_t n = 0;
            bool first = true;
        } walk{frames, max};
        _Unwind_Backtrace([](_Unwind_Context* current, void* arg) {
            auto& w = *static_cast<Walk*>(arg);
            if (w.first) {   // skip capture_stack itself
                w.first = false;
                return _URC_NO_REASON;
            }
            if (const auto pc = _Unwind_GetIP(current)) w.frames[w.n++] = pc;
            return w.n == w.max ? _URC_END_OF_STACK : _URC_NO_REASON;
        }, &walk);
        return walk.n;
    }

    const uint64_t pc = nx_os_ctx_pc(ctx);
    if (!pc) return 0;
    frames[0] = pc;
    size_t n = 1;
    const uint64_t sp = nx_os_ctx_sp(ctx);
    uint64_t fp = nx_os_ctx_fp(ctx);
    // After Recompia (Dittobyte/Recompia, runtime/src/diag/stackwalk.cpp at cc422cb3).
    // Follow the saved RBP and return address. Lifted code may omit frame pointers and leave only the faulting PC.
    while (n < max && sp && fp >= sp && fp - sp < (8ull << 20) && fp % alignof(uint64_t) == 0) {
        uint64_t record[2];
        if (!nx_os_read_self(fp, record, sizeof record) || !record[1]) break;
        frames[n++] = record[1];
        if (record[0] < fp || record[0] - fp < sizeof record) break;
        fp = record[0];
    }
    return n;
}
#endif

}  // namespace nxrt::detail
