// SPDX-License-Identifier: GPL-3.0-or-later
// Linked into the instrumented Linux player. The runtime can exit without running the profile runtime's exit hook.
#include <pthread.h>
#include <unistd.h>

extern "C" int __llvm_profile_write_file(void);

static void* pgo_writer(void*) {
    for (;;) {
        sleep(15);
        __llvm_profile_write_file();
    }
}

__attribute__((constructor)) static void start_profile_writer() {
    pthread_t writer;
    if (pthread_create(&writer, nullptr, pgo_writer, nullptr) == 0)
        pthread_detach(writer);
}
