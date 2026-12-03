// SPDX-License-Identifier: GPL-3.0-or-later
// Reused record storage of command lists (nvn_cmdlist_pool.h). Technique from Zonith (reuse command recording buffers): there,
// freed recording copies and recording buffers are kept (up to 32 blocks and 256 MiB) and handed out again for requests they fit
// within twice their size; the same bounds are used here. The code is new.
//
// Threads: lists are taken by the game threads that begin recordings, and given back by whichever thread drops the last reference
// (the render thread after a submission's replay, a game thread whose recording drops older lists from the handle table, or one
// finalizing a handle or a pool). One short mutex covers the pool; at most a few hundred lists a frame pass through it. Storage that
// leaves the pool (evicted, too large) is freed after the lock is released.
#include "nvn_cmdlist_pool.h"

#include <algorithm>
#include <deque>
#include <mutex>
#include <utility>

#include "nxrt/config.h"
#include "nxrt/gauge.h"

namespace nxrt::nvn::be {
namespace {

constexpr size_t kMinBytes = 64u << 10;        // smaller blocks come from the heap's own free lists, not fresh mappings
constexpr size_t kMaxBytes = 80u << 20;        // a 64 MiB hint plus its eighth fits; anything larger is freed
constexpr size_t kMaxCount = 32;
constexpr size_t kMaxTotal = 256u << 20;
constexpr size_t kNoHintMax = 1u << 20;        // a recording without a hint takes the smallest pooled block up to this

struct Entry {
    std::vector<uint8_t> bytes;
    std::vector<Ref<Obj>> held;
    size_t size() const { return bytes.capacity() + held.capacity() * sizeof(Ref<Obj>); }
};

struct Pool {
    std::mutex mu;
    std::deque<Entry> entries;   // oldest first
    size_t total = 0;
    // Never destroyed: lists are freed until the process ends, after static destructors may have run.
    nxrt::GaugeCounter* bytes_gauge = new nxrt::GaugeCounter("nvn.cmdlist.pool_bytes");
    nxrt::GaugeCounter* reused_gauge = new nxrt::GaugeCounter("nvn.cmdlist.pool_reused");
};

Pool& pool() {
    static Pool* p = new Pool();
    return *p;
}

bool reuse_on() {
    static const bool on = nxrt::config_get_bool("nvn", "cmdlist_reuse", false);
    return on;
}

}  // namespace

void cmdlist_pool_take(std::vector<uint8_t>& bytes, std::vector<Ref<Obj>>& held, size_t want_bytes) {
    if (!reuse_on()) return;
    Pool& p = pool();
    std::lock_guard<std::mutex> lk(p.mu);
    // newest first; a block fits a request it covers within twice its size (with a floor, so small requests still find one)
    size_t best = p.entries.size();
    for (size_t i = p.entries.size(); i-- > 0;) {
        const size_t cap = p.entries[i].bytes.capacity();
        if (want_bytes == 0) {
            if (cap <= kNoHintMax && (best == p.entries.size() || cap < p.entries[best].bytes.capacity())) best = i;
        } else if (cap >= want_bytes && cap <= 2 * std::max(want_bytes, kMinBytes)) {
            best = i;
            break;
        }
    }
    if (best == p.entries.size()) return;
    Entry& e = p.entries[best];
    const size_t n = e.size();
    bytes.swap(e.bytes);
    held.swap(e.held);
    p.entries.erase(p.entries.begin() + static_cast<std::ptrdiff_t>(best));   // the list's own vectors were empty: nothing to free
    p.total -= n;
    p.bytes_gauge->sub(static_cast<int64_t>(n));
    p.reused_gauge->add(1);
}

void cmdlist_pool_give(std::vector<uint8_t>& bytes, std::vector<Ref<Obj>>& held) {
    if (!reuse_on()) return;
    held.clear();    // releases the held objects here, as the list's destruction would, before any lock is taken
    bytes.clear();
    Entry in;
    in.bytes.swap(bytes);
    in.held.swap(held);
    const size_t n = in.size();
    if (in.bytes.capacity() < kMinBytes || n > kMaxBytes) return;   // `in` frees it
    std::deque<Entry> evicted;
    {
        Pool& p = pool();
        std::lock_guard<std::mutex> lk(p.mu);
        while (!p.entries.empty() && (p.entries.size() >= kMaxCount || p.total + n > kMaxTotal)) {
            const size_t old = p.entries.front().size();
            evicted.push_back(std::move(p.entries.front()));
            p.entries.pop_front();
            p.total -= old;
            p.bytes_gauge->sub(static_cast<int64_t>(old));
        }
        p.total += n;
        p.bytes_gauge->add(static_cast<int64_t>(n));
        p.entries.push_back(std::move(in));
    }
    // evicted blocks are freed here, outside the lock
}

}  // namespace nxrt::nvn::be
