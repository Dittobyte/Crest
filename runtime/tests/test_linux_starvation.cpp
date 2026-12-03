// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include <sched.h>
#include <windows.h>

#include <atomic>
#include <bit>
#include <thread>

#include "nx_os_crest.h"
#include "nxrt/config.h"
#include "nxrt/dispatch.h"
#include "nxrt/kernel.h"
#include "nxrt/memory.h"
#include "nxrt/svc.h"
#include "test_framework.h"

NXTEST_GROUP(kernel_starvation)

namespace k = nxrt::kernel;
namespace {

std::atomic<bool> stop_guest{false}, went_idle{false};

void idle_guest(::Ctx*) {
    // CFS allots CPU time to ordinary niced spinners. Use the idle policy in the test only
    // to produce a ready guest that an ordinary-priority hog can leave unscheduled.
    const sched_param param{};
    went_idle = sched_setscheduler(0, SCHED_IDLE, &param) == 0;
    while (!stop_guest.load(std::memory_order_relaxed)) YieldProcessor();
}

struct Case {
    std::atomic<bool> stop_hog{false}, hog_pinned{false};
    std::thread hog;
    ~Case() {
        k::starvation_guard_stop();
        stop_guest = true;
        stop_hog = true;
        if (hog.joinable()) hog.join();
        k::kernel_reset();
        nxrt::fn_clear();
        nxrt::mem::shutdown();
        nxrt::config_clear();
        k::sched_reset_for_tests();
    }
};

}  // namespace

NXTEST(strict_affinity_ages_a_runnable_guest_and_restores_its_pin) {
    Case cleanup;
    nxrt::config_clear();
    nxrt::config_set("sched", "linux_affinity", "true");
    nxrt::config_set("sched", "linux_nice", "false");
    nxrt::config_set("sched", "affinity", "strict");
    nxrt::config_set("sched", "starvation_ms", "35");
    nxrt::config_set("sched", "starvation_poll_ms", "10");
    nxrt::config_set("sched", "starvation_lean", "false");
    k::sched_reset_for_tests();
    const auto si = k::sched_info();
    if (!si.active || std::popcount(si.pool) < 2) return nxtest::skip("not enough usable Linux CPU IDs for strict placement and aging");

    stop_guest = false;
    went_idle = false;
    k::kernel_reset();
    nxrt::svc_init();
    nxrt::mem::shutdown();
    REQUIRE(nxrt::mem::init());
    k::ThreadParams p;
    p.entry = 0x7100010000ull;
    p.stack_top = 0x7C00100000ull;
    p.prio = 59;
    p.core = 0;
    p.name = "linux-idle-guest";
    nxrt::fn_register(p.entry, idle_guest);
    const uint32_t h = k::thread_create(p);
    REQUIRE(h != 0);

    const uint64_t pin = si.host_masks[0];
    cleanup.hog = std::thread([&] {
        cleanup.hog_pinned = nx_os_sched_set_affinity(GetCurrentThread(), pin);
        while (!cleanup.stop_hog.load(std::memory_order_relaxed)) YieldProcessor();
    });
    REQUIRE(k::thread_start(h) == k::kOk);
    const auto t = k::handle_as<k::KThread>(h);
    REQUIRE(t && t->host_handle);
    for (int i = 0; i < 300 && !(went_idle && cleanup.hog_pinned); ++i) Sleep(10);
    if (!went_idle) return nxtest::skip("host did not schedule the guest with SCHED_IDLE");
    REQUIRE(cleanup.hog_pinned);
    CHECK_EQ(nx_os_sched_thread_mask(t->host_handle), pin);

    const uint64_t before = k::starvation_boosts();
    k::starvation_guard_start();
    bool widened = false;
    for (int i = 0; i < 300 && !widened; ++i) {
        widened = t->aged && nx_os_sched_thread_mask(t->host_handle) == si.pool;
        if (!widened) Sleep(10);
    }
    cleanup.stop_hog = true;
    for (int i = 0; widened && t->aged && i < 100; ++i) Sleep(10);
    CHECK(!t->aged);  // the timed boost, not shutdown, must restore the pin
    k::starvation_guard_stop();
    CHECK_MSG(widened, "the guard did not widen the runnable guest's affinity");
    CHECK(k::starvation_boosts() > before);
    CHECK_EQ(nx_os_sched_thread_mask(t->host_handle), pin);
}
#endif
