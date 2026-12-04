// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nxrt/diag.h"

#include <windows.h>
#include <pthread.h>
#include <signal.h>

#include <fstream>

NXTEST_GROUP(linux_thread_lifetime)

namespace {

int maps_count() {
    std::ifstream maps("/proc/self/maps");
    int count = 0;
    std::string line;
    while (std::getline(maps, line)) ++count;
    return count;
}

void* foreign_thread(void* arg) {
    nxrt::diag_register_thread("altstack-test", nullptr);
    stack_t alt{};
    const bool installed = sigaltstack(nullptr, &alt) == 0 && !(alt.ss_flags & SS_DISABLE);
    nxrt::diag_unregister_thread();
    if (arg) *static_cast<HANDLE*>(arg) = OpenThread(THREAD_QUERY_INFORMATION, FALSE, GetCurrentThreadId());
    return installed ? nullptr : reinterpret_cast<void*>(1);
}

bool run_foreign_thread(HANDLE* handle = nullptr) {
    pthread_t thread;
    if (pthread_create(&thread, nullptr, foreign_thread, handle) != 0) return false;
    void* result = nullptr;
    return pthread_join(thread, &result) == 0 && result == nullptr;
}

}  // namespace

NXTEST(alternate_stack_and_foreign_thread_exit) {
    // Let glibc create its reusable pthread stack and allocator arena before sampling the mappings.
    for (int i = 0; i < 32; ++i) REQUIRE(run_foreign_thread());
    const int before = maps_count();
    REQUIRE(before > 0);
    for (int i = 0; i < 2000; ++i) REQUIRE(run_foreign_thread());
    const int after = maps_count();
    REQUIRE(after > 0);
    CHECK_MSG(after <= before, "mapping count grew from " + std::to_string(before) + " to " + std::to_string(after));

    HANDLE retained = nullptr;
    REQUIRE(run_foreign_thread(&retained));
    REQUIRE(retained);
    DWORD code = STILL_ACTIVE;
    CHECK(GetExitCodeThread(retained, &code));
    CHECK_EQ(code, 0u);
    CHECK(CloseHandle(retained));
}

#endif
