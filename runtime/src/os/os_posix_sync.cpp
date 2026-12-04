// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// os_posix_sync.cpp: synchronisation for src/os/nx_os.h -- SRWLOCK, CONDITION_VARIABLE, CRITICAL_SECTION, and the waitable
// objects: WaitForSingleObject / WaitForMultipleObjects, events, (named) mutexes and semaphores. Every wait follows the one
// rule at the top of os_posix.cpp: one process-wide condition variable for state changes. Waits with timers also wake
// directly at the next timer deadline.
#include "nx_os_internal.h"

#if !defined(_WIN32)

#include "os_posix_wait_timer.h"

#include <errno.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>

#include <algorithm>
#include <atomic>


using namespace nxos;

// Critical sections are backed by recursive pthread mutexes. SRWLOCK and CONDITION_VARIABLE live in os_posix_futex_sync.cpp.
namespace {

struct CsImpl {
    pthread_mutex_t mu;
};

pthread_mutex_t g_cs_init_mu = PTHREAD_MUTEX_INITIALIZER;

CsImpl* cs_get(CRITICAL_SECTION* cs) {
    CsImpl* impl = static_cast<CsImpl*>(__atomic_load_n(&cs->impl, __ATOMIC_ACQUIRE));
    if (impl) return impl;
    pthread_mutex_lock(&g_cs_init_mu);
    impl = static_cast<CsImpl*>(cs->impl);
    if (!impl) {
        impl = new CsImpl();
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&impl->mu, &attr);
        pthread_mutexattr_destroy(&attr);
        __atomic_store_n(&cs->impl, impl, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&g_cs_init_mu);
    return impl;
}

}  // namespace


// ==================================================================================================================
// CRITICAL_SECTION
// ==================================================================================================================
void InitializeCriticalSection(PCRITICAL_SECTION cs) { (void)cs_get(cs); }
void EnterCriticalSection(PCRITICAL_SECTION cs) { pthread_mutex_lock(&cs_get(cs)->mu); }
void LeaveCriticalSection(PCRITICAL_SECTION cs) { pthread_mutex_unlock(&cs_get(cs)->mu); }
BOOL TryEnterCriticalSection(PCRITICAL_SECTION cs) { return pthread_mutex_trylock(&cs_get(cs)->mu) == 0 ? TRUE : FALSE; }
void DeleteCriticalSection(PCRITICAL_SECTION) {}

// ==================================================================================================================
// waitable objects
// ==================================================================================================================
namespace {

// The shared mutex covers the first acquisition. Recursion and the mapping reference are local to the owner.
struct NamedMutexObj final : MutexObj {
    NamedMutexState* shared = nullptr;
    NamedMutexObj* next_name = nullptr;
    NamedMutexObj* next_owned = nullptr;

    ~NamedMutexObj() override {
        if (shared) munmap(shared, sizeof *shared);
    }
};

pthread_mutex_t g_named_mu = PTHREAD_MUTEX_INITIALIZER;
NamedMutexObj* g_named_mutexes = nullptr;

NamedMutexObj* as_named(Obj* o) {
    if (o->kind != Kind::Mutex || static_cast<MutexObj*>(o)->name.empty()) return nullptr;
    return static_cast<NamedMutexObj*>(o);
}

struct OwnedNames {
    pid_t pid = getpid();
    NamedMutexObj* head = nullptr;

    // A forked child can wait on an inherited handle, but does not inherit thread ownership.
    void check_fork() {
        const pid_t now = getpid();
        if (pid == now) return;
        pid = now;
        while (head) {
            NamedMutexObj* m = head;
            head = m->next_owned;
            release(m);   // only the child's copy of the mapping reference
        }
    }

    ~OwnedNames() {
        check_fork();
        while (head) drop(&head, true);
    }

    void add(NamedMutexObj* m) {
        retain(m);   // keep the robust futex mapped until the owner unlocks it
        m->depth = 1;
        m->next_owned = head;
        head = m;
    }

    NamedMutexObj** find(NamedMutexObj* m) {
        auto** slot = &head;
        while (*slot && *slot != m) slot = &(*slot)->next_owned;
        return slot;
    }

    void drop(NamedMutexObj** slot, bool abandoned) {
        NamedMutexObj* m = *slot;
        *slot = m->next_owned;
        m->shared->abandoned = abandoned;
        pthread_mutex_unlock(&m->shared->mutex);
        release(m);
    }
};

OwnedNames& owned_names() {
    thread_local OwnedNames owned;
    owned.check_fork();
    return owned;
}

timespec as_timespec(uint64_t ns) {
    return {static_cast<time_t>(ns / kNsPerSecond), static_cast<long>(ns % kNsPerSecond)};
}

DWORD take_named(NamedMutexObj* m, DWORD ms, const timespec& deadline) {
    auto& owned = owned_names();
    if (*owned.find(m)) {
        ++m->depth;
        return WAIT_OBJECT_0;
    }
    auto* mutex = &m->shared->mutex;
    const int err = ms == 0 ? pthread_mutex_trylock(mutex) :
                    ms == INFINITE ? pthread_mutex_lock(mutex) :
                    pthread_mutex_clocklock(mutex, CLOCK_MONOTONIC, &deadline);
    if (err == EBUSY || err == ETIMEDOUT) return WAIT_TIMEOUT;
    if (err != 0 && err != EOWNERDEAD) {
        SetLastError(ERROR_GEN_FAILURE);
        return WAIT_FAILED;
    }
    if (err == EOWNERDEAD) pthread_mutex_consistent(mutex);
    const bool abandoned = err == EOWNERDEAD || m->shared->abandoned;
    m->shared->abandoned = false;
    owned.add(m);
    return abandoned ? WAIT_ABANDONED : WAIT_OBJECT_0;
}

bool release_named(NamedMutexObj* m, bool abandoned) {
    auto& owned = owned_names();
    auto** slot = owned.find(m);
    if (!*slot) return false;
    if (--m->depth == 0) owned.drop(slot, abandoned);
    return true;
}

DWORD wait_any(const HANDLE* handles, DWORD count, BOOL all, DWORD ms) {
    if (!handles || count == 0 || count > MAXIMUM_WAIT_OBJECTS) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return WAIT_FAILED;
    }
    Obj* objs[MAXIMUM_WAIT_OBJECTS];
    bool named = false;
    for (DWORD i = 0; i < count; ++i) {
        objs[i] = as_obj(handles[i]);
        if (!objs[i]) {
            SetLastError(ERROR_INVALID_HANDLE);
            return WAIT_FAILED;
        }
        for (DWORD j = 0; j < i; ++j) {
            if (objs[j] == objs[i]) {
                SetLastError(ERROR_INVALID_PARAMETER);
                return WAIT_FAILED;
            }
        }
        named |= as_named(objs[i]) != nullptr;
    }
    const uint64_t timeout = ms == INFINITE ? UINT64_MAX : monotonic_now_ns() + ms * 1000000ull;
    if (named && count == 1) {
        const timespec deadline = ms != INFINITE ? as_timespec(timeout) : timespec{};
        return take_named(as_named(objs[0]), ms, deadline);
    }

    pthread_mutex_lock(&g_wait_mu);
    for (;;) {
        const uint64_t now = monotonic_now_ns();
        uint64_t mono_wake = timeout;
        uint64_t wall_wake = UINT64_MAX;
        uint64_t wall_now = 0;
        bool have_wall = false;
        DWORD acquired[MAXIMUM_WAIT_OBJECTS]{};
        DWORD first_abandoned = count;
        bool all_ready = true;
        bool failed = false;
        for (DWORD i = 0; i < count; ++i) {
            Obj* o = objs[i];
            auto* m = as_named(o);
            DWORD r = WAIT_TIMEOUT;
            if (m) {
                // There is no POSIX multi-wait on robust mutexes. Never block with g_wait_mu held.
                r = take_named(m, 0, {});
                if (r == WAIT_FAILED) {
                    failed = true;
                    break;
                }
                if (r != WAIT_TIMEOUT) {
                    acquired[i] = r == WAIT_ABANDONED ? 2 : 1;
                    if (r == WAIT_ABANDONED && first_abandoned == count) first_abandoned = i;
                }
            } else if (o->kind == Kind::Timer) {
                auto* t = static_cast<WaitTimerObj*>(o);
                if (t->wall_due_ns && !have_wall) {
                    wall_now = realtime_now_ns();
                    have_wall = true;
                }
                timer_update_at(t, now, wall_now);
                // A late scheduler wake must not let a timer due after the caller's timeout win the wait.
                if (t->signaled_ns != 0 && (ms == 0 || t->signaled_ns <= timeout)) r = WAIT_OBJECT_0;
                else {
                    if (t->wall_due_ns) wall_wake = std::min(wall_wake, t->wall_due_ns);
                    if (t->due_ns) mono_wake = std::min(mono_wake, t->due_ns);
                }
            } else if (signaled_of(o)) {
                r = WAIT_OBJECT_0;
            }

            if (r == WAIT_TIMEOUT) all_ready = false;
            else if (!all) {
                if (!m) consume(o);
                pthread_mutex_unlock(&g_wait_mu);
                return r + i;   // the lowest ready index
            }
        }

        if (all && all_ready && !failed) {
            for (DWORD i = 0; i < count; ++i)
                if (!acquired[i]) consume(objs[i]);
            pthread_mutex_unlock(&g_wait_mu);
            return first_abandoned == count ? WAIT_OBJECT_0 : WAIT_ABANDONED_0 + first_abandoned;
        }
        // A failed wait-all must leave the named mutexes and their abandoned state as it found them.
        for (DWORD i = 0; i < count; ++i)
            if (acquired[i]) release_named(as_named(objs[i]), acquired[i] == 2);
        if (failed || ms == 0 || now >= timeout) {
            pthread_mutex_unlock(&g_wait_mu);
            return failed ? WAIT_FAILED : WAIT_TIMEOUT;
        }

        // A mutex released in another process cannot signal this process's condition variable.
        if (named) mono_wake = std::min(mono_wake, now + 1000000);
        if (wall_wake != UINT64_MAX && mono_wake == UINT64_MAX) {
            const timespec deadline = as_timespec(wall_wake);
            pthread_cond_clockwait(&g_wait_cv, &g_wait_mu, CLOCK_REALTIME, &deadline);
        } else if (mono_wake != UINT64_MAX) {
            // With deadlines from both clocks, bound the resampling interval so wall-clock jumps still take effect.
            if (wall_wake != UINT64_MAX)
                mono_wake = std::min(mono_wake, now + std::min<uint64_t>(wall_wake - wall_now, 10000000));
            const timespec deadline = as_timespec(mono_wake);
            pthread_cond_clockwait(&g_wait_cv, &g_wait_mu, CLOCK_MONOTONIC, &deadline);
        } else {
            pthread_cond_wait(&g_wait_cv, &g_wait_mu);
        }
    }
}

}  // namespace

DWORD WaitForSingleObject(HANDLE h, DWORD ms) { return wait_any(&h, 1, FALSE, ms); }
DWORD WaitForSingleObjectEx(HANDLE h, DWORD ms, BOOL) { return wait_any(&h, 1, FALSE, ms); }
DWORD WaitForMultipleObjects(DWORD count, const HANDLE* handles, BOOL all, DWORD ms) {
    return wait_any(handles, count, all, ms);
}
DWORD WaitForMultipleObjectsEx(DWORD count, const HANDLE* handles, BOOL all, DWORD ms, BOOL) {
    return wait_any(handles, count, all, ms);
}

HANDLE nxos_create_event(const char* name, BOOL manual_reset, BOOL initial) {
    (void)name;   // the two named uses are single-process slot mutexes; see nxos_create_mutex
    auto* e = new EventObj(manual_reset != FALSE);
    e->signaled.store(initial != FALSE, std::memory_order_relaxed);
    return e;
}

HANDLE CreateEventA(void*, BOOL manual_reset, BOOL initial, LPCSTR name) {
    return nxos_create_event(name, manual_reset, initial);
}

BOOL SetEvent(HANDLE h) {
    auto* w = as<Waitable>(h, Kind::Event);
    if (!w) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    pthread_mutex_lock(&g_wait_mu);
    w->signaled.store(true, std::memory_order_release);
    w->epoch.fetch_add(1);
    pthread_cond_broadcast(&g_wait_cv);
    pthread_mutex_unlock(&g_wait_mu);
    return TRUE;
}

BOOL ResetEvent(HANDLE h) {
    auto* w = as<Waitable>(h, Kind::Event);
    if (!w) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    pthread_mutex_lock(&g_wait_mu);
    w->signaled.store(false, std::memory_order_release);
    w->epoch.fetch_add(1);
    pthread_mutex_unlock(&g_wait_mu);
    return TRUE;
}

namespace nxos {

void release_named_mutex(MutexObj* base) {
    auto* m = static_cast<NamedMutexObj*>(base);
    pthread_mutex_lock(&g_named_mu);
    if (m->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
        auto** slot = &g_named_mutexes;
        while (*slot != m) slot = &(*slot)->next_name;
        *slot = m->next_name;
        delete m;
    }
    pthread_mutex_unlock(&g_named_mu);
}

}  // namespace nxos

HANDLE nxos_create_mutex(const char* name, BOOL initial_owner) {
    if (name && *name) {
        auto& owned = owned_names();
        pthread_mutex_lock(&g_named_mu);
        for (auto* m = g_named_mutexes; m; m = m->next_name) {
            if (m->name == name) {
                retain(m);
                pthread_mutex_unlock(&g_named_mu);
                SetLastError(ERROR_ALREADY_EXISTS);
                return m;
            }
        }
        auto* m = new NamedMutexObj();
        m->name = name;
        bool others = false;
        m->claim_fd = named_claim(m->name, initial_owner != FALSE, &others, &m->shared);
        if (m->claim_fd < 0) {
            delete m;
            pthread_mutex_unlock(&g_named_mu);
            SetLastError(ERROR_GEN_FAILURE);
            return nullptr;
        }
        if (initial_owner && !others) owned.add(m);
        m->next_name = g_named_mutexes;
        g_named_mutexes = m;
        pthread_mutex_unlock(&g_named_mu);
        SetLastError(others ? ERROR_ALREADY_EXISTS : ERROR_SUCCESS);
        return m;
    }
    auto* m = new MutexObj();
    if (initial_owner) {
        m->owner = self_tid();
        m->depth = 1;
        m->signaled.store(false, std::memory_order_release);
    } else {
        m->signaled.store(true, std::memory_order_release);   // unowned: the first wait takes it
    }
    return m;
}

BOOL ReleaseMutex(HANDLE h) {
    auto* m = as<MutexObj>(h, Kind::Mutex);
    if (!m) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (auto* named = as_named(m)) {
        if (release_named(named, false)) return TRUE;
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    pthread_mutex_lock(&g_wait_mu);
    if (m->owner == self_tid() && --m->depth == 0) {
        m->owner = 0;
        m->signaled.store(true, std::memory_order_release);
        m->epoch.fetch_add(1);
        pthread_cond_broadcast(&g_wait_cv);
    }
    pthread_mutex_unlock(&g_wait_mu);
    return TRUE;
}

HANDLE CreateSemaphoreW(void*, LONG initial, LONG max, LPCWSTR) {
    auto* s = new SemaphoreObj();
    s->count = initial;
    s->max = max;
    return s;
}

BOOL ReleaseSemaphore(HANDLE h, LONG release, PLONG previous) {
    auto* s = as<SemaphoreObj>(h, Kind::Semaphore);
    if (!s) {
        SetLastError(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    pthread_mutex_lock(&g_wait_mu);
    if (previous) *previous = s->count;
    s->count = std::min<long>(s->count + release, s->max);
    pthread_cond_broadcast(&g_wait_cv);
    pthread_mutex_unlock(&g_wait_mu);
    return TRUE;
}

#endif  // !_WIN32
