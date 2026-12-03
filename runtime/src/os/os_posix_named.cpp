// SPDX-License-Identifier: GPL-3.0-or-later
// After Recompia (Dittobyte/Recompia, runtime/src/os/os_posix_named.cpp at cc422cb3).
// The shared flock records existence for the console core slots. A separate robust pthread mutex in the file
// serializes owners across processes and reports owner death, even when only the owning thread dies.
#include "nx_os_internal.h"

#if !defined(_WIN32)

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <string>

namespace {

int open_lock(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) return -1;
    struct stat st{};
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & 0077)) return fd;
    ::close(fd);
    errno = EACCES;
    return -1;
}

int flock_retry(int fd, int op) {
    int r;
    do r = ::flock(fd, op); while (r != 0 && errno == EINTR);
    return r;
}

bool init_mutex(nxos::NamedMutexState* state, bool initial_owner) {
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) != 0) return false;
    const bool ready = pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED) == 0 &&
                       pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST) == 0 &&
                       pthread_mutex_init(&state->mutex, &attr) == 0;
    pthread_mutexattr_destroy(&attr);
    if (!ready) return false;
    state->abandoned = false;
    return !initial_owner || pthread_mutex_lock(&state->mutex) == 0;
}

}  // namespace

namespace nxos {

int named_claim(const std::string& name, bool initial_owner, bool* others, NamedMutexState** state) {
    const char* dir = getenv("XDG_RUNTIME_DIR");
    const std::string prefix = "/nxrt-" + std::to_string(static_cast<unsigned long>(geteuid())) + "-mutex-v1-";
    std::string base = std::string(dir && *dir ? dir : "/tmp") + prefix;
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : name) hash = (hash ^ c) * 1099511628211ull;
    char suffix[22];
    std::snprintf(suffix, sizeof suffix, "%016llx.lock", static_cast<unsigned long long>(hash));
    int guard = open_lock(base + "names.guard");
    if (guard < 0 && dir && *dir) {
        base = "/tmp" + prefix;
        guard = open_lock(base + "names.guard");
    }
    if (guard < 0) return -1;
    if (flock_retry(guard, LOCK_EX) != 0) {
        ::close(guard);
        return -1;
    }
    // Never unlink a lock file: another process could already have opened its inode. If nobody has it open,
    // start a fresh object, including after a reboot that left old lock files in /tmp.
    const int fd = open_lock(base + suffix);
    bool ok = false;
    if (fd >= 0) {
        const bool alone = flock_retry(fd, LOCK_EX | LOCK_NB) == 0;
        const bool held = !alone && errno == EWOULDBLOCK;
        const auto size = static_cast<off_t>(sizeof(NamedMutexState));
        struct stat st{};
        if ((alone && ftruncate(fd, 0) == 0 && ftruncate(fd, size) == 0) ||
            (held && fstat(fd, &st) == 0 && st.st_size == size)) {
            void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) {
                auto* shared = static_cast<NamedMutexState*>(p);
                // Establish the lifetime claim before locking the new mutex. The guard keeps other opens out.
                if (flock_retry(fd, LOCK_SH | LOCK_NB) == 0 && (!alone || init_mutex(shared, initial_owner))) {
                    *state = shared;
                    *others = held;
                    ok = true;
                } else {
                    munmap(p, size);
                }
            }
        }
        if (!ok) ::close(fd);
    }
    ::close(guard);
    return ok ? fd : -1;
}

}  // namespace nxos

#endif  // !_WIN32
