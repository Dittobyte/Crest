// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nx_os.h"

#include <atomic>
#include <cerrno>

#include <semaphore.h>
#include <time.h>
#include <unistd.h>

namespace {

// After Recompia (Dittobyte/Recompia, runtime/src/diag/crash.cpp at cc422cb3).
// Build the report off the faulting thread's stack. The signal path wakes a prestarted reporter without taking locks.
sem_t g_request;
HANDLE g_reporter = nullptr;
void (*g_report)() = nullptr;
std::atomic<DWORD> g_tid{0};
std::atomic<bool> g_done{false};
std::atomic<bool> g_stop{false};
static_assert(std::atomic<bool>::is_always_lock_free && std::atomic<DWORD>::is_always_lock_free);

DWORD WINAPI reporter(LPVOID) {
    g_tid.store(GetCurrentThreadId(), std::memory_order_release);
    for (;;) {
        int rc;
        do rc = sem_wait(&g_request); while (rc != 0 && errno == EINTR);
        if (rc != 0 || g_stop.load(std::memory_order_acquire)) return 0;
        g_report();
        g_done.store(true, std::memory_order_release);
    }
}

}  // namespace

bool nx_os_crash_reporter_start(void (*report)()) {
    if (sem_init(&g_request, 0, 0) != 0) return false;
    g_report = report;
    g_stop.store(false, std::memory_order_relaxed);
    g_reporter = CreateThread(nullptr, 1u << 20, reporter, nullptr, 0, nullptr);
    if (!g_reporter) sem_destroy(&g_request);
    return g_reporter != nullptr;
}

void nx_os_crash_reporter_stop() {
    if (!g_reporter) return;
    g_stop.store(true, std::memory_order_release);
    sem_post(&g_request);
    WaitForSingleObject(g_reporter, INFINITE);
    CloseHandle(g_reporter);
    g_reporter = nullptr;
    g_tid.store(0, std::memory_order_relaxed);
    sem_destroy(&g_request);
}

bool nx_os_crash_on_reporter() {
    return GetCurrentThreadId() == g_tid.load(std::memory_order_acquire);
}

bool nx_os_crash_reporter_run() {
    if (!g_reporter) return false;
    timespec start{};
    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) return false;
    g_done.store(false, std::memory_order_relaxed);
    if (sem_post(&g_request) != 0) return false;
    // The faulting thread may hold a registry, heap or log lock the reporter needs. Do not wait forever.
    for (;;) {
        if (g_done.load(std::memory_order_acquire)) return true;
        timespec now{};
        if (clock_gettime(CLOCK_MONOTONIC, &now) != 0 ||
            now.tv_sec - start.tv_sec > 2 || (now.tv_sec - start.tv_sec == 2 && now.tv_nsec >= start.tv_nsec))
            return false;
        const timespec delay{0, 1000000L};
        nanosleep(&delay, nullptr);
    }
}

void nx_os_crash_note(const char* text, size_t size) { (void)write(STDERR_FILENO, text, size); }
[[noreturn]] void nx_os_crash_exit(uint32_t code) { _exit(static_cast<int>(code)); }
