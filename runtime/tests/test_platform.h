// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdlib>

#if defined(_WIN32)
#define NXTEST_NOINLINE __declspec(noinline)
#define NXTEST_SETENV _putenv_s
#else
#include "test_framework.h"

#include <windows.h>
#include <unistd.h>

#include <filesystem>

#define NXTEST_NOINLINE __attribute__((noinline))

namespace nxtest {

// An empty value removes the variable, as it does in the Windows CRT.
inline int set_env(const char* name, const char* value) {
    return *value ? ::setenv(name, value, 1) : ::unsetenv(name);
}

inline std::string temp_file(const char* prefix) {
    std::string path = (std::filesystem::temp_directory_path() / (std::string(prefix) + "-XXXXXX")).string();
    const int fd = ::mkstemp(path.data());
    if (fd < 0) return {};
    ::close(fd);
    return path;
}

// The callable must not own resources: the shim jumps out of it without unwinding.
template <class F>
int guarded_call(F fn) {
    return nxos_guarded_call([](void* p) { (*static_cast<F*>(p))(); }, &fn);
}

struct TestFault {
    EXCEPTION_RECORD record{};
    CONTEXT context{};

    EXCEPTION_POINTERS pointers() { return {&record, &context}; }
};

inline thread_local TestFault* fault_probe = nullptr;

inline LONG record_fault(EXCEPTION_POINTERS* ep) {
    if (fault_probe) {
        fault_probe->record = *ep->ExceptionRecord;
        fault_probe->record.ExceptionRecord = nullptr;
        fault_probe->context = *ep->ContextRecord;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// Copy the exception while it is live, then check it or build a report outside the signal handler.
template <class F>
bool capture_fault(F fn, TestFault& fault) {
    auto* handler = AddVectoredExceptionHandler(0, record_fault);
    CHECK_MSG(handler, "could not install the fault probe");
    if (!handler) return false;
    auto* previous = fault_probe;
    fault_probe = &fault;
    const bool faulted = !guarded_call(fn);
    fault_probe = previous;
    RemoveVectoredExceptionHandler(handler);
    return faulted;
}

}  // namespace nxtest

#define NXTEST_SETENV ::nxtest::set_env
#endif
