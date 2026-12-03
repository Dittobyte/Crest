#if !defined(_WIN32)
// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "test_framework.h"

#include <algorithm>
#include <chrono>
#include <thread>

NXTEST_GROUP(linux_wait64)

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr uint64_t kBatchBytes = uint64_t{1} << 32;
constexpr uint32_t kWaitMs = 1000;
constexpr auto kWakeBudget = 200ms;

template <class F>
bool wait_until(Clock::time_point deadline, F ready) {
    while (!ready()) {
        if (Clock::now() >= deadline) return false;
        std::this_thread::yield();
    }
    return true;
}

}  // namespace

NXTEST(batched_publish_wakes_worker) {
    std::atomic<uint64_t> pub{0}, tail{0};
    NxWait64 seq;
    std::atomic<uint32_t> sleeping{0};
    std::atomic<bool> stop{false}, stopped{false};
    std::thread worker([&] {
        uint64_t t = 0;
        for (;;) {
            uint64_t p = pub.load(std::memory_order_acquire);
            if (p == t) {
                if (stop.load()) break;
                for (int i = 0; i < 64 && (p = pub.load(std::memory_order_acquire)) == t; ++i) __builtin_ia32_pause();
                if (p == t) {
                    sleeping.store(1, std::memory_order_seq_cst);
                    nx_os_wait64(&pub, t, &seq, kWaitMs, &stop);
                    sleeping.store(0, std::memory_order_relaxed);
                    continue;
                }
            }
            t = p;
            tail.store(t, std::memory_order_release);
        }
        stopped.store(true, std::memory_order_release);
    });

    // The test thread produces the batches. Each round sometimes races entry to the wait and sometimes lets the worker park first.
    // Progress has to arrive well before the futex timeout, so polling after a missed wake cannot pass the test.
    const auto deadline = Clock::now() + 5s;
    constexpr int kRounds = 2000, kBatches = 4;
    uint64_t head = 0;
    int completed = 0;
    for (; completed < kRounds; ++completed) {
        if (Clock::now() >= deadline) break;
        const auto round_deadline = std::min(deadline, Clock::now() + kWakeBudget);
        if (completed % 3 != 0 && !wait_until(round_deadline, [&] { return sleeping.load() != 0; })) break;
        if (completed % 3 == 2) std::this_thread::sleep_for(50us);
        for (int batch = 0; batch < kBatches; ++batch) {
            head += kBatchBytes;
            pub.store(head, std::memory_order_seq_cst);
            if (sleeping.load(std::memory_order_seq_cst)) nx_os_wake64_one(&pub, &seq);
        }
        if (!wait_until(round_deadline, [&] { return tail.load(std::memory_order_acquire) == head; })) break;
    }

    const bool parked = wait_until(Clock::now() + kWakeBudget, [&] { return sleeping.load() != 0; });
    stop.store(true);
    nx_os_wake64_one(&pub, &seq);
    const bool shutdown_woke = wait_until(Clock::now() + kWakeBudget, [&] { return stopped.load(std::memory_order_acquire); });
    worker.join();
    CHECK_EQ(completed, kRounds);
    CHECK_EQ(tail.load(), kRounds * kBatches * kBatchBytes);
    CHECK(parked);
    CHECK(shutdown_woke);
}

NXTEST(already_published_high_bits_skip_wait) {
    std::atomic<uint64_t> pub{0};
    NxWait64 seq;
    pub.store(kBatchBytes);
    nx_os_wake64_one(&pub, &seq);

    const auto start = Clock::now();
    nx_os_wait64(&pub, 0, &seq, kWaitMs);
    CHECK(Clock::now() - start < kWakeBudget);
}

NXTEST(already_stopped_skips_wait) {
    std::atomic<uint64_t> pub{0};
    std::atomic<bool> stop{false};
    NxWait64 seq;
    stop.store(true);
    nx_os_wake64_one(&pub, &seq);

    const auto start = Clock::now();
    nx_os_wait64(&pub, 0, &seq, kWaitMs, &stop);
    CHECK(Clock::now() - start < kWakeBudget);
}

NXTEST(unchanged_value_times_out) {
    std::atomic<uint64_t> pub{0};
    NxWait64 seq;

    const auto start = Clock::now();
    nx_os_wait64(&pub, 0, &seq, 25);
    const auto elapsed = Clock::now() - start;
    CHECK(elapsed >= 24ms);
    CHECK(elapsed < 250ms);
}
#endif
