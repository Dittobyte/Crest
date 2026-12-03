// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nx_os.h"

#include <atomic>
#include <cerrno>

#include <fcntl.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace {

// After Recompia (Dittobyte/Recompia, runtime/src/diag/crash.cpp at cc422cb3).
// Build the report off the faulting thread's stack. The signal path wakes a prestarted reporter without taking locks.
sem_t g_request;
void (*g_report)() = nullptr;
std::atomic<DWORD> g_tid{0};
std::atomic<bool> g_done{false};
std::atomic<bool> g_ready{false};
std::atomic<int> g_note_fd{-1};
static_assert(std::atomic<bool>::is_always_lock_free && std::atomic<DWORD>::is_always_lock_free &&
              std::atomic<int>::is_always_lock_free);

DWORD WINAPI reporter(LPVOID) {
    g_tid.store(GetCurrentThreadId(), std::memory_order_release);
    for (;;) {
        int rc;
        do rc = sem_wait(&g_request); while (rc != 0 && errno == EINTR);
        if (rc != 0) return 0;
        g_report();
        g_done.store(true, std::memory_order_release);
    }
}

}  // namespace

bool nx_os_crash_reporter_start(void (*report)()) {
    // Install calls are serialized. Once published, the semaphore and consumer outlive every filter invocation.
    if (g_ready.load(std::memory_order_acquire)) return true;
    if (sem_init(&g_request, 0, 0) != 0) return false;
    g_report = report;
    if (HANDLE thread = CreateThread(nullptr, 1u << 20, reporter, nullptr, 0, nullptr)) {
        CloseHandle(thread);
        g_ready.store(true, std::memory_order_release);
        return true;
    }
    sem_destroy(&g_request);
    return false;
}

bool nx_os_crash_on_reporter() {
    return GetCurrentThreadId() == g_tid.load(std::memory_order_acquire);
}

bool nx_os_crash_reporter_run() {
    if (!g_ready.load(std::memory_order_acquire)) return false;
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

void nx_os_crash_prepare_note() {
    // A dup would share stderr's status flags. Reopen pipes and terminals with a separate nonblocking description.
    // Regular files can block regardless of O_NONBLOCK, so only the reporter writes to those.
    struct stat original{};
    if (fstat(STDERR_FILENO, &original) != 0 || (!S_ISFIFO(original.st_mode) && !isatty(STDERR_FILENO))) return;
    const int fd = open("/proc/self/fd/2", O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    if (fd < 0) return;
    struct stat reopened{};
    if (fstat(fd, &reopened) != 0 || reopened.st_dev != original.st_dev || reopened.st_ino != original.st_ino) {
        close(fd);
        return;
    }
    g_note_fd.store(fd, std::memory_order_release);
}

void nx_os_crash_note(const char* text, size_t size) {
    const int fd = g_note_fd.load(std::memory_order_acquire);
    if (fd < 0) return;
    // The pipe reader can go away after install. Do not let the diagnostic replace the original fault with SIGPIPE.
    const int saved_errno = errno;
    sigset_t pipe, previous, pending;
    sigemptyset(&pipe);
    sigaddset(&pipe, SIGPIPE);
    if (sigprocmask(SIG_BLOCK, &pipe, &previous) == 0) {
        const bool remove_sigpipe = sigpending(&pending) == 0 && !sigismember(&pending, SIGPIPE);
        if (write(fd, text, size) < 0 && errno == EPIPE && remove_sigpipe) {
            const timespec no_wait{};
            sigtimedwait(&pipe, nullptr, &no_wait);
        }
        sigprocmask(SIG_SETMASK, &previous, nullptr);
    }
    errno = saved_errno;
}

[[noreturn]] void nx_os_crash_exit(uint32_t code) { _exit(static_cast<int>(code)); }
