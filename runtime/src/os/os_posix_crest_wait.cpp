// SPDX-License-Identifier: GPL-3.0-or-later
// Wait on a 32-bit futex without comparing only half of the published value.
// After Recompia (Dittobyte/Recompia, runtime/src/os/os_posix_futex_sync.cpp at cc422cb3).
#include "nx_os_crest.h"

#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static_assert(alignof(NxWait64) >= 4);
static_assert(std::atomic_ref<uint32_t>::is_always_lock_free);

void nx_os_wait64(const std::atomic<uint64_t>* value, uint64_t seen, NxWait64* seq_word, uint32_t timeout_ms,
                  const std::atomic<bool>* stop) {
    // The producer's seq_cst store to pub happens before its release bump. Read the sequence before rechecking pub: if the load
    // sees the bump, the new pub is visible. If the bump comes later, the kernel sees a different sequence or wakes the queued waiter.
    // The queue may skip the bump when sleeping is clear: its seq_cst sleeping load and the waiter's seq_cst sleeping store and
    // pub recheck ensure that either the producer sees a sleeper or the waiter sees the publish.
    const uint32_t seq = std::atomic_ref(seq_word->seq).load(std::memory_order_acquire);
    if (value->load(std::memory_order_seq_cst) != seen || (stop && stop->load(std::memory_order_seq_cst))) return;

    const timespec relative{static_cast<time_t>(timeout_ms / 1000), static_cast<long>(timeout_ms % 1000) * 1000000L};
    // A changed sequence, a signal or a timeout all return to the caller's recheck.
    syscall(SYS_futex, &seq_word->seq, FUTEX_WAIT_PRIVATE, seq, timeout_ms == UINT32_MAX ? nullptr : &relative, nullptr, 0);
}

void nx_os_wake64_one(std::atomic<uint64_t>*, NxWait64* seq_word) {
    std::atomic_ref(seq_word->seq).fetch_add(1, std::memory_order_release);
    syscall(SYS_futex, &seq_word->seq, FUTEX_WAKE_PRIVATE, 1, nullptr, nullptr, 0);
}
