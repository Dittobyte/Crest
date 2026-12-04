// SPDX-License-Identifier: GPL-3.0-or-later
// nx_os_crest.h: Crest's own platform functions, one name for Windows and native Linux (docs/LINUX_NATIVE_PLAN.md section 6.1).
//
// The POSIX shim (src/os, from Recompia) answers the Win32 calls the runtime makes. What Crest needs beyond that does not become more
// emulated Win32: it is a function here. The Windows side is a macro or inline and calls exactly what the code called before, so the Windows
// build compiles to the same code; the Linux side lives in os_posix_crest_*.cpp.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#include <windows.h>
#include <string.h>
#include <wchar.h>
#else
#include <strings.h>
#include <wchar.h>
#include <wctype.h>
#include <string>
#include <vector>
#endif

// ---- C library names that differ (the CRT's underscore names on Windows) -----------------------------------------------------------
// Windows: macros, so a call site expands to the very call it made before (the same code at every optimisation level, Debug too).
#if defined(_WIN32)
#define nx_os_stricmp _stricmp
#define nx_os_strnicmp _strnicmp
#define nx_os_wcsicmp _wcsicmp
#else
inline int nx_os_stricmp(const char* a, const char* b) { return strcasecmp(a, b); }
inline int nx_os_strnicmp(const char* a, const char* b, size_t n) { return strncasecmp(a, b, n); }
inline int nx_os_wcsicmp(const wchar_t* a, const wchar_t* b) { return wcscasecmp(a, b); }
#endif

#if defined(_WIN32)
inline bool nx_os_is_regular_file(const char* path) {
    WIN32_FILE_ATTRIBUTE_DATA a;
    return GetFileAttributesExA(path, GetFileExInfoStandard, &a) && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}
#else
bool nx_os_is_regular_file(const char* path);
// Resolve a drive-qualified config path. Absolute Z: paths map to the Linux root.
void nx_os_resolve_config_path(std::string& path, const char* section, const char* key);
// Sample the page at each stride in a mapped range. Returns false if the range could not be sampled.
bool nx_os_sample_resident_pages(uintptr_t base, size_t stride, size_t count, uint8_t* resident);
// Sum RSS for mappings wholly outside the given range.
bool nx_os_rss_outside_range(uintptr_t base, size_t size, uint64_t& rss_bytes);
#endif

// ---- single-consumer address wait (the NVN recording queue) -------------------------------------------------------------------------
// Publish before waking. Wait may return early, so the caller rechecks the full value and its stop flag on return.
#if defined(_WIN32)
struct NxWait64;

inline void nx_os_wait64(const std::atomic<uint64_t>* value, uint64_t seen, NxWait64*, uint32_t timeout_ms,
                         const std::atomic<bool>* = nullptr) {
    WaitOnAddress(const_cast<std::atomic<uint64_t>*>(value), &seen, sizeof seen, timeout_ms);
}

inline void nx_os_wake64_one(std::atomic<uint64_t>* value, NxWait64*) {
    WakeByAddressSingle(value);
}
#else
struct NxWait64 {
    alignas(std::atomic_ref<uint32_t>::required_alignment) uint32_t seq = 0;
};

// Check stop after sampling the sequence so a shutdown wake cannot arrive before the wait and be missed.
void nx_os_wait64(const std::atomic<uint64_t>* value, uint64_t seen, NxWait64* seq_word, uint32_t timeout_ms,
                  const std::atomic<bool>* stop = nullptr);
void nx_os_wake64_one(std::atomic<uint64_t>* value, NxWait64* seq_word);
#endif

// ---- the executable's image base (the flat call table's offsets are relative to it) -------------------------------------------------
#if defined(_WIN32)
#define nx_os_image_base() reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))   // a macro: the expression dispatch.cpp had
#else
uintptr_t nx_os_image_base();
// The soft stack limit after the shim's pre-main constructor. Unlimited is UINT64_MAX.
bool nx_os_main_stack_limit(uint64_t& bytes);
#endif

// ---- thread context: the registers a fault handler, the sampler and the stack walk read ---------------------------------------------
// Windows: the x64 CONTEXT. Linux: the shim's CONTEXT, filled from the signal's ucontext.
#if defined(_WIN32)
inline uint64_t nx_os_ctx_pc(const CONTEXT* c) { return c->Rip; }
inline uint64_t nx_os_ctx_sp(const CONTEXT* c) { return c->Rsp; }
inline uint64_t nx_os_ctx_fp(const CONTEXT* c) { return c->Rbp; }
#else
uint64_t nx_os_ctx_pc(const struct _CONTEXT* c);
uint64_t nx_os_ctx_sp(const struct _CONTEXT* c);
uint64_t nx_os_ctx_fp(const struct _CONTEXT* c);

// Copy from a possibly corrupt pointer without faulting on an invalid frame.
bool nx_os_read_self(uintptr_t addr, void* out, size_t size);

namespace nxrt::cpu {
struct Static;
struct Load;
}

nxrt::cpu::Static nx_os_cpu_info();
void nx_os_cpu_memory(nxrt::cpu::Load& load);
std::string nx_os_cpu_power();
uint64_t nx_os_cpu_wall_ns();
bool nx_os_cpu_times(uint64_t& process_ns, uint64_t& idle_ticks, uint64_t& total_ticks);
bool nx_os_thread_cpu_ns(void* thread, uint64_t& cpu_ns);

// Linux scheduling masks use CPU IDs as bit numbers, like group 0 of the shim (IDs 0..63).
struct NxOsSchedCore {
    uint64_t mask;
    int capacity;
    int l3_first_cpu;
};
const std::vector<NxOsSchedCore>& nx_os_sched_cores();
uint64_t nx_os_sched_process_mask();
bool nx_os_sched_limit_process(uint64_t mask);
void nx_os_sched_reset_inherited_affinity();
bool nx_os_sched_set_affinity(void* thread, uint64_t mask);
uint64_t nx_os_sched_thread_mask(void* thread);
int nx_os_sched_current_cpu();
int nx_os_sched_nice_floor();
int nx_os_sched_nice_for_band(int band, int floor);
bool nx_os_sched_get_nice(void* thread, int& nice);
bool nx_os_sched_set_nice(void* thread, int nice, int floor);

struct NxOsSchedSample {
    unsigned long long runtime_ns;
    unsigned long long slices;
    bool runnable;
};
bool nx_os_sched_sample(void* thread, NxOsSchedSample& sample);

namespace nxrt {
struct SymbolInfo;
}

void nx_os_symbols_snapshot();
void nx_os_symbols_refresh();
size_t nx_os_symbols_load();
size_t nx_os_symbols_count();
std::string nx_os_symbols_path();
nxrt::SymbolInfo nx_os_symbols_lookup(uint64_t host_addr);

bool nx_os_crash_reporter_start(void (*report)());
bool nx_os_crash_on_reporter();
bool nx_os_crash_reporter_run();
void nx_os_crash_prepare_note();
void nx_os_crash_note(const char* text, size_t size);
[[noreturn]] void nx_os_crash_exit(uint32_t code);
#endif

#if !defined(_WIN32)
#include <filesystem>
#include <string>

// Sleep to an absolute CLOCK_MONOTONIC deadline. Returns false if the sleep could not be made.
bool nx_os_sleep_until_ns(uint64_t deadline);

// Native Linux implementations for WIC and the PE code-mod loader.
bool nx_os_write_png(const std::filesystem::path& file, const uint8_t* rgba, uint32_t width, uint32_t height, std::string* err);
std::filesystem::path nx_os_executable_path(std::error_code& ec);
void* nx_os_open_code_mod(const char* path, std::string& err);
void* nx_os_code_mod_symbol(void* mod, const char* name);
void nx_os_close_code_mod(void* mod);

// Map the primary heap view as reserved until VirtualAlloc commits pages in it.
void* nx_os_heap_reserve_view(void* section, void* addr, size_t size);
bool nx_os_heap_cancel_lazy(void* addr, size_t size);

// Query the containing Linux VMA, or return 0 and the next VMA's start in end for a gap.
// On failure both bounds stay unchanged. This query is for callers outside signal handlers.
uint32_t nx_os_vm_protection(uintptr_t addr, uintptr_t& base, uintptr_t& end);

// Write-watch overlays the guest heap's base protection. These calls use the kernel view, not the shim's mapping table.
// These calls are allocation-free and may run in the SIGSEGV handler. The query returns 0 if no mapping can be found.
bool nx_os_ww_protect(void* addr, size_t size, uint32_t protection);
uint32_t nx_os_ww_protection(uintptr_t addr, uintptr_t* end = nullptr);
void nx_os_ww_wait(bool sleep);
#endif

#if !defined(_WIN32)
// Native Linux counters, not Win32 private commit or a WDDM charge.
struct NxOsProcessMemory {
    uint64_t rss = 0;
    uint64_t peak_rss = 0;
    uint64_t swap = 0;
    uint32_t threads = 0;
    uint64_t footprint() const { return rss + swap; }
};

struct NxOsSystemMemory {
    uint64_t total = 0;
    uint64_t available = 0;
    uint64_t commit_limit = 0;
    uint64_t commit_headroom = 0;
    bool has_commit = false;
};

bool nx_os_process_memory(NxOsProcessMemory& out);
bool nx_os_system_memory(NxOsSystemMemory& out);
uint64_t nx_os_process_page_faults();
uint32_t nx_os_process_fd_count();
#endif
