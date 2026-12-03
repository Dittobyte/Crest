// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nx_os.h"

#include <cerrno>
#include <fcntl.h>
#include <limits.h>
#include <sys/uio.h>
#include <unistd.h>

uint64_t nx_os_ctx_pc(const CONTEXT* c) { return c->pc; }
uint64_t nx_os_ctx_sp(const CONTEXT* c) { return c->sp; }
uint64_t nx_os_ctx_fp(const CONTEXT* c) { return c->fp; }

bool nx_os_read_self(uintptr_t addr, void* out, size_t size) {
    const iovec local{out, size};
    const iovec remote{reinterpret_cast<void*>(addr), size};
    const ssize_t got = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
    if (got >= 0) return static_cast<size_t>(got) == size;
    if (errno != EPERM && errno != EACCES && errno != ENOSYS) return false;

    // Sandboxes can block process_vm_readv even for our own PID. A small pipe write also lets the kernel check
    // the source without risking a fault in the reporter, and unlike /proc/self/mem it respects page protections.
    int fds[2];
    if (size > PIPE_BUF || pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) return false;
    const auto count = static_cast<ssize_t>(size);
    const bool ok = write(fds[1], remote.iov_base, size) == count && read(fds[0], out, size) == count;
    close(fds[0]);
    close(fds[1]);
    return ok;
}
