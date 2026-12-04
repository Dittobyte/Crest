// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)
#include "test_framework.h"
#include "nxrt/dispatch.h"
#include "nxrt/memory.h"

#define NX_INLINE_INDIRECT
#include <nxrecomp/cxx.h>

NXTEST_GROUP(linux_flat_dispatch)

namespace {
void hash_target(Ctx* c) { c->x[0] = 1; }
void flat_target(Ctx* c) { c->x[0] = 2; }
}

NXTEST(inline_and_runtime_dispatch_take_flat_slot) {
    constexpr uint64_t addr = nxrt::mem::kMainBase + 0x400;
    nxrt::fn_clear();
    struct Reset { ~Reset() { nxrt::fn_clear(); } } reset;
    nxrt::fn_register(addr, hash_target);
    constexpr uint64_t i = (addr - nxrt::mem::kMainBase) / 4;
    REQUIRE(nx_fn_flat && i < nx_fn_flat_n && nx_fn_flat_host);
    CHECK_EQ(nx_fn_flat_host + nx_fn_flat[i], reinterpret_cast<uintptr_t>(hash_target));

    // Give the flat slot and the hash different targets, so a silent fallback cannot pass.
    const uintptr_t target = reinterpret_cast<uintptr_t>(flat_target);
    REQUIRE(target > nx_fn_flat_host && target - nx_fn_flat_host <= UINT32_MAX);
    nx_fn_flat[i] = static_cast<uint32_t>(target - nx_fn_flat_host);
    Ctx c{};
    nx_call_indirect(&c, addr);
    CHECK_EQ(c.x[0], 2u);
    c.x[0] = 0;
    nxrt::dispatch_call(&c, addr);
    CHECK_EQ(c.x[0], 2u);

    nx_fn_flat[i] = 0;
    nx_call_indirect(&c, addr);
    CHECK_EQ(c.x[0], 1u);
}
#endif
