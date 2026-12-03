#if !defined(_WIN32)
// SPDX-License-Identifier: GPL-3.0-or-later
#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <numeric>
#include <random>
#include <thread>
#include <unistd.h>

#include "nxrt/memory.h"
#include "nxrt/write_watch.h"
#include "test_framework.h"
#include "test_platform.h"

NXTEST_GROUP(linux_write_watch_storm)

namespace {

namespace mem = nxrt::mem;
namespace ww = mem::ww;
using namespace std::chrono_literals;
constexpr size_t kPages = 4096;
constexpr size_t kWriters = 8;
constexpr size_t kLane = 32;
constexpr size_t kRandomBase = kWriters * kLane;
constexpr size_t kRandomEnd = kPages - kLane;
constexpr size_t kRandomPages = (kRandomEnd - kRandomBase) / 2;

struct WatchHeap {
    ww::Region* region = nullptr;
    explicit WatchHeap(size_t pages) {
        mem::shutdown();
        if (mem::init() && mem::heap_create(64ull << 20) && mem::heap_commit(0, pages * mem::kPage))
            region = ww::region_create(mem::kHeapBase, pages * mem::kPage);
    }
    ~WatchHeap() {
        ww::region_destroy(region);
        mem::shutdown();
    }
};

struct Deadline {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    std::thread watchdog{[this] {
        std::unique_lock lock(mu);
        if (!cv.wait_for(lock, 9s, [this] { return done; })) {
            std::fputs("linux_write_watch_storm: timed out waiting for faults or re-arms\n", stderr);
            std::_Exit(EXIT_FAILURE);
        }
    }};
    ~Deadline() {
        {
            std::lock_guard lock(mu);
            done = true;
        }
        cv.notify_one();
        watchdog.join();
    }
};

volatile uint8_t& byte_at(size_t page, size_t offset = 0) {
    return *reinterpret_cast<volatile uint8_t*>(mem::kHeapBase + page * mem::kPage + offset);
}

}  // namespace

NXTEST(random_writers_race_collection_and_rearm) {
    Deadline deadline;
    const auto start = std::chrono::steady_clock::now();
    const char* setting = std::getenv("NXRT_MEMORY_WRITE_WATCH_COALESCE");
    const std::string previous = setting ? setting : "";
    REQUIRE(NXTEST_SETENV("NXRT_MEMORY_WRITE_WATCH_COALESCE", "1") == 0);
    const WatchHeap heap(kPages);
    REQUIRE(NXTEST_SETENV("NXRT_MEMORY_WRITE_WATCH_COALESCE", previous.c_str()) == 0);
    REQUIRE(heap.region);
    constexpr uint8_t rounds = 6;
    const uint64_t coalesced0 = ww::coalesced_pages();
    std::barrier sync(kWriters + 1);
    std::atomic<size_t> lanes_done{0}, random_done{0};
    std::atomic<bool> rearmed{false};
    std::array<std::thread, kWriters> writers;
    for (size_t t = 0; t < kWriters; ++t) {
        writers[t] = std::thread([&, t] {
            std::mt19937 rng(static_cast<unsigned>(0xc2e570 + t));
            std::array<size_t, kRandomPages> order;
            std::iota(order.begin(), order.end(), 0);
            for (uint8_t round = 1; round <= rounds; ++round) {
                std::shuffle(order.begin(), order.end(), rng);
                sync.arrive_and_wait();
                for (size_t p = t * kLane; p < t * kLane + 3; ++p) byte_at(p, t) = round;
                lanes_done.fetch_add(1);
                sync.arrive_and_wait();
                for (size_t i = 0; i < order.size(); ++i) {
                    // Distinct bytes avoid a C++ data race while all eight writers contend on protection for the same pages.
                    byte_at(kRandomBase + order[i] * 2, t) = round;
                    if (i == 63)
                        while (!rearmed.load()) std::this_thread::yield();
                }
                random_done.fetch_add(1);
                sync.arrive_and_wait();
            }
        });
    }

    std::vector<uint64_t> dirty;
    dirty.reserve(kPages);
    std::array<unsigned, kPages> seen;
    std::array<bool, kPages> can_report;
    bool armed = true, clean = true, intact = true;
    unsigned live_rearms = 0;
    for (uint8_t round = 1; round <= rounds; ++round) {
        armed &= ww::arm(heap.region, 0, kPages);
        seen.fill(0);
        can_report.fill(true);
        lanes_done.store(0);
        random_done.store(0);
        rearmed.store(false);
        sync.arrive_and_wait();

        auto collect = [&](bool random, bool rearm) {
            dirty.clear();
            ww::take_written_if_any(heap.region, dirty);
            uint64_t last = kPages;
            for (const uint64_t p : dirty) {
                if (p >= kPages || (last != kPages && p <= last)) {
                    clean = false;
                    continue;
                }
                last = p;
                ++seen[p];
                if (random) {
                    clean &= p >= kRandomBase && p < kRandomEnd && !(p & 1);
                    clean &= can_report[p];
                    can_report[p] = false;
                    if (rearm && ww::arm(heap.region, p, 1)) {
                        can_report[p] = true;
                        if (random_done.load() < kWriters) ++live_rearms;
                        rearmed.store(true);
                    } else if (rearm) {
                        armed = false;
                        rearmed.store(true);
                    }
                }
            }
            if (dirty.empty()) std::this_thread::yield();
        };
        // The third adjacent fault releases eight pages ahead. The collector must see them even without a store there.
        while (lanes_done.load() != kWriters) collect(false, false);
        collect(false, false);
        for (size_t p = 0; p < kPages; ++p) clean &= seen[p] == (p < kRandomBase && p % kLane < 11 ? 1u : 0u);
        sync.arrive_and_wait();

        while (random_done.load() != kWriters) collect(true, true);
        sync.arrive_and_wait();
        collect(true, false);
        for (size_t p = kRandomBase; p < kRandomEnd; p += 2) {
            clean &= seen[p] != 0;
            for (size_t t = 0; t < kWriters; ++t) intact &= byte_at(p, t) == round;
        }
    }
    for (auto& writer : writers) writer.join();

    CHECK(armed);
    CHECK_MSG(clean, "dirty pages were missing, duplicated without re-arm, or outside the written/coalesced set");
    CHECK_MSG(intact, "a completed store did not reach guest memory");
    CHECK(live_rearms > 0);
    CHECK_EQ(ww::coalesced_pages() - coalesced0, rounds * kWriters * 8);
    CHECK(std::chrono::steady_clock::now() - start < 10s);
}

NXTEST(positioned_read_needs_the_scope) {
    const WatchHeap heap(1);
    REQUIRE(heap.region);
    FILE* file = std::tmpfile();
    REQUIRE(file);
    const int fd = fileno(file);
    const uint8_t byte = 0xa5;
    CHECK_EQ(::pwrite(fd, &byte, 1, 0), 1);
    CHECK(ww::arm(heap.region, 0, 1));
    auto* const dst = reinterpret_cast<void*>(mem::kHeapBase);
    const ssize_t watched_read = ::pread(fd, dst, 1, 0);
    const int watched_errno = errno;
    CHECK_EQ(watched_read, -1);
    CHECK_EQ(watched_errno, EFAULT);
    CHECK(ww::page_valid(heap.region, 0));
    {
        const ww::OsWriteScope scope(dst, 1);
        CHECK(!ww::arm(heap.region, 0, 1));
        CHECK_EQ(::pread(fd, dst, 1, 0), 1);
    }
    CHECK_EQ(byte_at(0), byte);
    std::vector<uint64_t> dirty;
    ww::take_written(heap.region, dirty);
    CHECK(dirty.size() == 1 && dirty.front() == 0);
    std::fclose(file);
}

NXTEST(read_fault_does_not_dirty_a_guarded_page) {
    const WatchHeap heap(2);
    REQUIRE(heap.region);
    REQUIRE(ww::arm(heap.region, 0, 1));
    REQUIRE(ww::guard(heap.region, 0, 1));
    CHECK_EQ(byte_at(0), 0);
    CHECK(ww::all_armed(heap.region, 0, 1));
    std::vector<uint64_t> dirty;
    ww::take_written(heap.region, dirty);
    CHECK(dirty.empty());

    REQUIRE(mem::protect(mem::kHeapBase + mem::kPage, mem::kPage, mem::Prot::None));
    nxtest::TestFault read_fault, write_fault, execute_fault;
    CHECK(nxtest::capture_fault([] { const uint8_t value = byte_at(1); (void)value; }, read_fault));
    CHECK(nxtest::capture_fault([] { byte_at(1) = 1; }, write_fault));
    CHECK(nxtest::capture_fault([] { reinterpret_cast<void (*)()>(mem::kHeapBase + mem::kPage)(); }, execute_fault));
    CHECK_EQ(read_fault.record.NumberParameters, 2u);
    CHECK_EQ(write_fault.record.NumberParameters, 2u);
    CHECK_EQ(execute_fault.record.NumberParameters, 2u);
    CHECK_EQ(read_fault.record.ExceptionInformation[0], 0u);
    CHECK_EQ(write_fault.record.ExceptionInformation[0], 1u);
    CHECK_EQ(execute_fault.record.ExceptionInformation[0], 8u);
    CHECK_EQ(read_fault.record.ExceptionInformation[1], mem::kHeapBase + mem::kPage);
    CHECK_EQ(write_fault.record.ExceptionInformation[1], mem::kHeapBase + mem::kPage);
    CHECK_EQ(execute_fault.record.ExceptionInformation[1], mem::kHeapBase + mem::kPage);
    ww::take_written(heap.region, dirty);
    CHECK(dirty.empty());
}
#endif
