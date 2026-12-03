// SPDX-License-Identifier: GPL-3.0-or-later
// After Recompia (Dittobyte/Recompia, runtime/include/nxrt/fault_guard.h at cc422cb3): the shared guarded call by featureJosh
// (Recompia ea1e04ee, "Runtime: one guarded call for Windows, Linux and macOS").
#pragma once

#if !defined(_WIN32)
#include <windows.h>
#include <memory>
#include <type_traits>

namespace nxrt {

// Keep resources outside the callable: a SIGSEGV or SIGBUS leaves it without unwinding.
// The Windows texture guards also skip C++ unwinding for access violations under /EHsc.
// Vectored handlers still run first, so a resolved fault can retry the instruction.
template <class F>
bool fault_guarded(F&& fn) {
    struct Thunk {
        std::remove_reference_t<F>* fn;
        static void call(void* p) { (*static_cast<Thunk*>(p)->fn)(); }
    } thunk{std::addressof(fn)};
    return nxos_guarded_call(&Thunk::call, &thunk) != 0;
}

}  // namespace nxrt
#endif
