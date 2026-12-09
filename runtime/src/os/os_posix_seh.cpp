// SPDX-License-Identifier: GPL-3.0-or-later
// From Recompia's POSIX shim (Dittobyte/Recompia, runtime/src/os at cc422cb3, GPL-3.0-or-later), trimmed to Linux x86-64 for Crest.
// os_posix_seh.cpp: structured exceptions for src/os/nx_os.h -- the vectored handlers, the top-level filter, RaiseException,
// the guarded call (the __try/__except stand-in) and the signal handler they all run from, with its altstack and fault ring.
#include "nx_os_internal.h"

#if !defined(_WIN32)

#include "nx_os_crest.h"

#include <dlfcn.h>
#include <errno.h>
#include <setjmp.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <ucontext.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

using namespace nxos;

// ==================================================================================================================
// Structured exceptions run on the faulting thread. If a vectored handler makes a page writable and asks to continue,
// returning from the signal handler retries the instruction. The shim reads RIP, RSP and RBP from ucontext_t.
// ==================================================================================================================
namespace {

// The vectored handlers, in a fixed table. The signal handler runs on the faulting thread and MUST NOT allocate or take a
// lock: the first version copied a std::vector under a std::mutex, the allocation itself faulted (a guarded memcpy over a
// decommitted page), and the nested handler deadlocked on the mutex it already held. Registration is rare and takes the
// mutex; readers only load the published count (release) and the slots.
constexpr int kVehMax = 32;
std::atomic<PVECTORED_EXCEPTION_HANDLER> g_veh[kVehMax] = {};
std::atomic<int> g_veh_count{0};
std::atomic<uintptr_t> g_fault_pthread{0};   // pthread_self() of the thread that faulted, for the report's stack bounds
std::atomic<uintptr_t> g_image_base{0};      // the main image's load address, so a fault pc can be turned into an RVA
std::mutex g_veh_mu;   // registration only: never taken by the signal handler
std::atomic<LPTOP_LEVEL_EXCEPTION_FILTER> g_top_filter{nullptr};
static_assert(decltype(g_top_filter)::is_always_lock_free);
pthread_once_t g_signal_once = PTHREAD_ONCE_INIT;

constexpr size_t kAltHalf = 64 * 1024;
pthread_once_t g_alt_once = PTHREAD_ONCE_INIT;
pthread_key_t g_alt_key;
bool g_alt_ready = false;

void free_altstack(void* mapping) {
    stack_t disabled{};
    disabled.ss_flags = SS_DISABLE;
    if (sigaltstack(&disabled, nullptr) == 0) munmap(mapping, 2 * kAltHalf);
}

// The __try/__except stand-in (nx_os.h): a fault inside nxos_guarded_call jumps back to its sigsetjmp instead of
// reaching the top-level filter. One frame per nesting level, per thread.
struct GuardFrame {
    sigjmp_buf env;
    GuardFrame* prev;
    bool read_probe;
};
thread_local GuardFrame* t_guard = nullptr;
// The name the runtime gave this thread (log_set_thread_name), read by the fault note and the report. A thread-local pointer,
// not pthread_getname_np: the handler may run on an exhausted stack, where a libc call can trap.
thread_local const char* t_thread_name = nullptr;

// The last faults, in a fixed ring written without locks or allocation from the signal handler. The report prints them: the
// fatal fault alone does not say whether it was the first, nor whether a guard was armed at the time.
struct FaultRec {
    uint64_t pc;
    uint64_t sp;
    uint64_t guard_ptr;   // t_guard at the time of the fault
    uint64_t slot;        // &t_guard, to tell a TLS mix-up from a plain null
    const char* name;     // the thread's name (t_thread_name)
    uint64_t tp_ro;       // first thread-pointer slot in the diagnostic output
    uint64_t tp;
    uint32_t sig;
    uint32_t guard;
};
FaultRec g_fault_ring[8] = {};
std::atomic<uint32_t> g_fault_seq{0};

void record_fault(int sig, uint64_t pc, uint64_t sp, bool guard) {
    const uint32_t i = g_fault_seq.fetch_add(1, std::memory_order_relaxed);
    uint64_t tp_ro = 0, tp = 0;
    // On glibc x86-64, %fs:0 holds the thread control block's address. Keep both diagnostic fields populated.
    __asm__ volatile("movq %%fs:0, %0" : "=r"(tp));
    tp_ro = tp;
    g_fault_ring[i % 8] = FaultRec{pc, sp, reinterpret_cast<uint64_t>(t_guard), reinterpret_cast<uint64_t>(&t_guard),
                                   t_thread_name, tp_ro, tp, static_cast<uint32_t>(sig), guard ? 1u : 0u};
}

DWORD code_of_signal(int sig) {
    switch (sig) {
        case SIGSEGV: return EXCEPTION_ACCESS_VIOLATION;
        case SIGBUS: return EXCEPTION_IN_PAGE_ERROR;
        case SIGILL: return EXCEPTION_ILLEGAL_INSTRUCTION;
        case SIGFPE: return EXCEPTION_PRIV_INSTRUCTION;
        case SIGTRAP: return EXCEPTION_BREAKPOINT;
        case SIGABRT: return 0xE0000004u;   // "ABORT": the guest's abort()/std::terminate, reported like a fault
        default: return EXCEPTION_ACCESS_VIOLATION;
    }
}

void fill_context(CONTEXT* cx, void* uctx) {
    std::memset(cx, 0, sizeof *cx);
    auto* uc = static_cast<ucontext_t*>(uctx);
    const auto& g = uc->uc_mcontext.gregs;
    cx->pc = static_cast<ULONGLONG>(g[REG_RIP]);
    cx->sp = static_cast<ULONGLONG>(g[REG_RSP]);
    cx->fp = static_cast<ULONGLONG>(g[REG_RBP]);
}

// Runs the registered handlers in order. No allocation and no lock: safe from the signal handler. True when a handler
// continued execution (the faulting instruction is resumed).
bool run_veh(EXCEPTION_POINTERS* ep) {
    const int n = std::min<int>(g_veh_count.load(std::memory_order_acquire), kVehMax);
    for (int i = 0; i < n; ++i) {
        PVECTORED_EXCEPTION_HANDLER h = g_veh[i].load(std::memory_order_acquire);
        if (h && h(ep) == EXCEPTION_CONTINUE_EXECUTION) return true;
    }
    return false;
}

// Best-effort signal note: the reporter may not get far enough to print the original fault.
void note_fault(int sig, void* addr, uint64_t pc, uint64_t sp) {
    char b[160];
    size_t n = 0;
    auto put = [&](const char* s) {
        while (*s && n < sizeof b - 1) b[n++] = *s++;
    };
    auto hex = [&](uint64_t v) {
        put("0x");
        char t[16];
        int k = 0;
        do {
            t[k++] = "0123456789abcdef"[v & 15u];
            v >>= 4;
        } while (v);
        while (k && n < sizeof b - 1) b[n++] = t[--k];
    };
    auto dec = [&](int v) {
        char t[12];
        int k = 0;
        if (v <= 0) {
            put("0");
            return;
        }
        while (v > 0) {
            t[k++] = static_cast<char>('0' + v % 10);
            v /= 10;
        }
        while (k && n < sizeof b - 1) b[n++] = t[--k];
    };
    put("nxrt: unhandled signal ");
    dec(sig);
    put(" at ");
    hex(reinterpret_cast<uintptr_t>(addr));
    put(", pc ");
    hex(pc);
    put(", sp ");
    hex(sp);
    put(" on ");
    put(t_thread_name && *t_thread_name ? t_thread_name : "(unnamed)");
    put(", base ");
    hex(g_image_base.load(std::memory_order_relaxed));
    put("\n");
    nx_os_crash_note(b, n);
}

void handler(int sig, siginfo_t* info, void* uctx) {
    // A speculative read should not make a deferred page current or commit an unbacked one.
    if (t_guard && t_guard->read_probe && info && info->si_code > 0 && (sig == SIGSEGV || sig == SIGBUS))
        siglongjmp(t_guard->env, 1);
    EXCEPTION_RECORD rec{};
    rec.ExceptionCode = code_of_signal(sig);
    rec.ExceptionAddress = info ? info->si_addr : nullptr;
    const auto& g = static_cast<ucontext_t*>(uctx)->uc_mcontext.gregs;
    const bool page_fault = info && info->si_code > 0 && g[REG_TRAPNO] == 14;
    if ((sig == SIGSEGV && page_fault) || sig == SIGBUS) {
        rec.NumberParameters = 2;
        // The x86 page-fault error code has W/R at bit 1 and instruction fetch at bit 4.
        rec.ExceptionInformation[0] = !page_fault ? 1 : (g[REG_ERR] & 16) ? 8 : (g[REG_ERR] & 2) ? 1 : 0;
        rec.ExceptionInformation[1] = reinterpret_cast<ULONG_PTR>(info ? info->si_addr : nullptr);
    }
    CONTEXT cx;
    fill_context(&cx, uctx);
    EXCEPTION_POINTERS ep{&rec, &cx};
    record_fault(sig, cx.pc, cx.sp, t_guard != nullptr);

    // SIGILL and SIGTRAP are never part of the guarded-call machinery (write watch, GPU page faults), so note them before
    // anything can swallow them: an illegal instruction that a vectored handler continues from would otherwise leave no trace.
    if (sig == SIGILL || sig == SIGTRAP) note_fault(sig, info ? info->si_addr : nullptr, cx.pc, cx.sp);
    if (run_veh(&ep)) return;   // resumes the faulting instruction
    // A guarded call is the SEH frame: on Windows the frame handler runs after the vectored handlers, so this does too.
    if (t_guard) siglongjmp(t_guard->env, 1);
    // Nothing handled it. Leave a note without blocking the reporter handoff.
    note_fault(sig, info ? info->si_addr : nullptr, cx.pc, cx.sp);
    if (const auto filter = g_top_filter.load(std::memory_order_acquire);
        filter && filter(&ep) != EXCEPTION_CONTINUE_SEARCH) return;
    // Nothing handled it: restore the default action and return, so the fault kills the process and the kernel writes
    // a core instead of the thread spinning on a re-faulting instruction.
    signal(sig, SIG_DFL);
}

void install_signals_once() {
    nxos_install_altstack();   // the main thread; every other thread installs its own when it starts
    nx_os_crash_prepare_note();
    // Resolve these libc calls on a normal stack before the signal handler can call through an unbound PLT stub.
    {
        // Volatile sinks: the compiler drops calls whose result is unused (it did), and the stubs stayed unbound.
        static volatile intptr_t bind_sink = 0;
        bind_sink = static_cast<intptr_t>((uintptr_t)::pthread_self());
        bind_sink = static_cast<intptr_t>(::write(-1, "x", 1));   // fd -1: fails with EBADF, binds the stub
        sigjmp_buf jb;
        const int jumped = sigsetjmp(jb, 1);
        bind_sink = jumped;
        if (!jumped) siglongjmp(jb, 1);
    }
    struct sigaction sa{};
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    // SIGABRT too: the guest's abort()/std::terminate is where a failed init ends, and without it the run just stops.
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGTRAP, SIGABRT}) sigaction(sig, &sa, nullptr);
}

void install_signals() { pthread_once(&g_signal_once, install_signals_once); }

}  // namespace

extern "C" uintptr_t nxos_fault_pthread() { return g_fault_pthread.load(std::memory_order_relaxed); }

extern "C" int nxos_recent_faults(uint64_t* pcs, uint64_t* sps, uint32_t* sigs, uint32_t* guards, int max) {
    const uint32_t seq = g_fault_seq.load(std::memory_order_relaxed);
    const int n = static_cast<int>(seq < 8 ? seq : 8);
    const int k = n < max ? n : max;
    for (int i = 0; i < k; ++i) {
        const FaultRec& r = g_fault_ring[(seq - static_cast<uint32_t>(k) + static_cast<uint32_t>(i)) % 8];
        pcs[i] = r.pc;
        sps[i] = r.sp;
        sigs[i] = r.sig;
        guards[i] = r.guard;
    }
    return k;
}

extern "C" int nxos_recent_fault_details(uint64_t* guard_ptrs, uint64_t* slots, const char** names, uint64_t* tps, int max) {
    const uint32_t seq = g_fault_seq.load(std::memory_order_relaxed);
    const int n = static_cast<int>(seq < 8 ? seq : 8);
    const int k = n < max ? n : max;
    for (int i = 0; i < k; ++i) {
        const FaultRec& r = g_fault_ring[(seq - static_cast<uint32_t>(k) + static_cast<uint32_t>(i)) % 8];
        guard_ptrs[i] = r.guard_ptr;
        slots[i] = r.slot;
        names[i] = r.name;
        if (tps) { tps[2 * i] = r.tp_ro; tps[2 * i + 1] = r.tp; }
    }
    return k;
}

namespace {
// The main image's load address, once, before any thread exists: the note line can then print a fault pc as an RVA too.
struct ImageBaseInit {
    ImageBaseInit() {
        Dl_info dl{};
        if (dladdr(reinterpret_cast<void*>(&nxos_fault_pthread), &dl) && dl.dli_fbase)
            g_image_base.store(reinterpret_cast<uintptr_t>(dl.dli_fbase), std::memory_order_relaxed);
    }
} g_image_base_init;
}  // namespace

PVOID AddVectoredExceptionHandler(ULONG first, PVECTORED_EXCEPTION_HANDLER handler_fn) {
    if (!handler_fn) return nullptr;
    install_signals();
    std::lock_guard<std::mutex> g(g_veh_mu);
    const int n = g_veh_count.load(std::memory_order_relaxed);
    if (n >= kVehMax) {
        std::fprintf(stderr, "nxos: AddVectoredExceptionHandler: the table is full (%d handlers)\n", kVehMax);
        return nullptr;
    }
    if (first) {
        for (int i = n; i > 0; --i) g_veh[i].store(g_veh[i - 1].load(std::memory_order_relaxed), std::memory_order_relaxed);
        g_veh[0].store(handler_fn, std::memory_order_relaxed);
    } else {
        g_veh[n].store(handler_fn, std::memory_order_relaxed);
    }
    g_veh_count.store(n + 1, std::memory_order_release);
    return reinterpret_cast<PVOID>(handler_fn);
}

ULONG RemoveVectoredExceptionHandler(PVOID handle) {
    std::lock_guard<std::mutex> g(g_veh_mu);
    const int n = g_veh_count.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) {
        if (g_veh[i].load(std::memory_order_relaxed) == reinterpret_cast<PVECTORED_EXCEPTION_HANDLER>(handle)) {
            for (int k = i; k + 1 < n; ++k) g_veh[k].store(g_veh[k + 1].load(std::memory_order_relaxed), std::memory_order_relaxed);
            g_veh[n - 1].store(nullptr, std::memory_order_relaxed);
            g_veh_count.store(n - 1, std::memory_order_release);
            return 1;
        }
    }
    return 0;
}

LPTOP_LEVEL_EXCEPTION_FILTER SetUnhandledExceptionFilter(LPTOP_LEVEL_EXCEPTION_FILTER filter) {
    install_signals();
    return g_top_filter.exchange(filter, std::memory_order_acq_rel);
}

void RaiseException(DWORD code, DWORD flags, DWORD nargs, const ULONG_PTR* args) {
    EXCEPTION_RECORD rec{};
    rec.ExceptionCode = code;
    rec.ExceptionFlags = flags;
    rec.ExceptionAddress = __builtin_return_address(0);
    rec.NumberParameters = std::min<DWORD>(nargs, EXCEPTION_MAXIMUM_PARAMETERS);
    for (DWORD i = 0; i < rec.NumberParameters; i++) rec.ExceptionInformation[i] = args ? args[i] : 0;
    CONTEXT cx;
    std::memset(&cx, 0, sizeof cx);
    cx.pc = reinterpret_cast<ULONGLONG>(__builtin_return_address(0));
    cx.sp = reinterpret_cast<ULONGLONG>(__builtin_frame_address(0));
    EXCEPTION_POINTERS ep{&rec, &cx};

    if (run_veh(&ep)) return;
    if (t_guard) siglongjmp(t_guard->env, 1);
    if (const auto filter = g_top_filter.load(std::memory_order_acquire);
        filter && filter(&ep) != EXCEPTION_CONTINUE_SEARCH) return;
    // Every caller in the runtime raises one of its own trap codes and terminates on the next line; if control ever
    // comes back here the process state is unknown, so stop.
    std::fflush(nullptr);
    abort();
}

void nxos_install_altstack(void) {
    stack_t cur{};
    if (sigaltstack(nullptr, &cur) != 0 || (cur.ss_flags & SS_DISABLE) == 0) return;   // leave a host-owned stack alone
    pthread_once(&g_alt_once, [] { g_alt_ready = pthread_key_create(&g_alt_key, free_altstack) == 0; });
    if (!g_alt_ready) return;
    // Keep the alternate stack separate from the regular stack so a stack overflow can still be reported.
    // Give it 64 KiB of stack above a 64 KiB guard.
    auto* alt = static_cast<char*>(pthread_getspecific(g_alt_key));
    if (!alt) {
        void* p = ::mmap(nullptr, 2 * kAltHalf, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED) return;
        if (mprotect(p, kAltHalf, PROT_NONE) != 0 || pthread_setspecific(g_alt_key, p) != 0) {
            munmap(p, 2 * kAltHalf);
            return;
        }
        alt = static_cast<char*>(p);
    }
    stack_t ss{};
    ss.ss_sp = alt + kAltHalf;
    ss.ss_size = kAltHalf;
    ss.ss_flags = 0;
    if (sigaltstack(&ss, nullptr) != 0)
        std::fprintf(stderr, "nxrt: sigaltstack failed: %s\n", std::strerror(errno));
}

void nxos_set_thread_name(const char* name) { t_thread_name = name; }

static int guarded_call(void (*fn)(void*), void* arg, bool read_probe) {
    if (!fn) return 1;
    install_signals();
    nxos_install_altstack();   // a guarded copy can fault on a thread that has not installed one yet
    GuardFrame frame;
    frame.prev = t_guard;
    frame.read_probe = read_probe;
    if (sigsetjmp(frame.env, 1) == 0) {
        t_guard = &frame;
        fn(arg);
        t_guard = frame.prev;
        return 1;
    }
    t_guard = frame.prev;   // the signal handler's siglongjmp lands here
    return 0;
}

int nxos_guarded_call(void (*fn)(void*), void* arg) { return guarded_call(fn, arg, false); }

bool nxos_try_read_memory(void* out, const void* src, size_t size) {
    struct Copy { void* out; const void* src; size_t size; } args{out, src, size};
    return guarded_call([](void* p) {
        const auto& c = *static_cast<const Copy*>(p);
        std::memcpy(c.out, c.src, c.size);
    }, &args, true) != 0;
}

#endif  // !_WIN32
