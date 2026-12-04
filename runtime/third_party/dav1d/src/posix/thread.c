/* SPDX-License-Identifier: BSD-2-Clause */
/* nxrt's hook follows the Windows trampoline in the vendored VideoLAN dav1d 1.5.1 src/win32/thread.c.
 * Upstream's POSIX path uses pthreads directly. Only creation needs a wrapper to notify nxrt on the worker. */
#include <errno.h>
#include <stdlib.h>

#include "config.h"
#include "src/thread.h"
#undef pthread_create

void (*dav1d_nxrt_thread_hook)(int begin) = NULL;

struct thread_start {
    void *(*func)(void*);
    void *arg;
};

static void *thread_entrypoint(void *data) {
    const struct thread_start start = *(struct thread_start *)data;
    free(data);
    void (*const hook)(int) = dav1d_nxrt_thread_hook;
    if (hook) hook(1);
    void *const result = start.func(start.arg);
    if (hook) hook(0);
    return result;
}

int dav1d_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                         void *(*func)(void*), void *arg) {
    struct thread_start *start = malloc(sizeof(*start));
    if (!start) return ENOMEM;
    *start = (struct thread_start) { func, arg };
    const int rc = pthread_create(thread, attr, thread_entrypoint, start);
    if (rc) free(start);
    return rc;
}
