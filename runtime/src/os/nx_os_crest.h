// SPDX-License-Identifier: GPL-3.0-or-later
// nx_os_crest.h: Crest's own platform functions, one name for Windows and native Linux (docs/LINUX_NATIVE_PLAN.md section 6.1).
//
// The POSIX shim (src/os, from Recompia) answers the Win32 calls the runtime makes. What Crest needs beyond that does not become more
// emulated Win32: it is a function here. The Windows side is inline and calls exactly what the code called before, so the Windows
// build compiles to the same code; the Linux side lives in os_posix_crest_*.cpp.
#pragma once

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
#endif

// ---- C library names that differ (the CRT's underscore names on Windows) -----------------------------------------------------------
inline int nx_os_stricmp(const char* a, const char* b) {
#if defined(_WIN32)
    return _stricmp(a, b);
#else
    return strcasecmp(a, b);
#endif
}

inline int nx_os_strnicmp(const char* a, const char* b, size_t n) {
#if defined(_WIN32)
    return _strnicmp(a, b, n);
#else
    return strncasecmp(a, b, n);
#endif
}

inline int nx_os_wcsicmp(const wchar_t* a, const wchar_t* b) {
#if defined(_WIN32)
    return _wcsicmp(a, b);
#else
    return wcscasecmp(a, b);
#endif
}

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

namespace nxrt {
struct SymbolInfo;
}

void nx_os_symbols_snapshot();
size_t nx_os_symbols_load(bool include_static);
size_t nx_os_symbols_count();
std::string nx_os_symbols_path();
nxrt::SymbolInfo nx_os_symbols_lookup(uint64_t host_addr);

bool nx_os_crash_reporter_start(void (*report)());
void nx_os_crash_reporter_stop();
bool nx_os_crash_on_reporter();
bool nx_os_crash_reporter_run();
void nx_os_crash_note(const char* text, size_t size);
[[noreturn]] void nx_os_crash_exit(uint32_t code);
#endif

#if !defined(_WIN32)
#include <filesystem>
#include <string>

// Native Linux implementations for WIC and the PE code-mod loader.
bool nx_os_write_png(const std::filesystem::path& file, const uint8_t* rgba, uint32_t width, uint32_t height, std::string* err);
std::filesystem::path nx_os_executable_path(std::error_code& ec);
void* nx_os_open_code_mod(const char* path, std::string& err);
void* nx_os_code_mod_symbol(void* mod, const char* name);
void nx_os_close_code_mod(void* mod);
#endif
