// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"

#include <sys/resource.h>

bool nx_os_main_stack_limit(uint64_t& bytes) {
    rlimit limit{};
    if (getrlimit(RLIMIT_STACK, &limit) != 0) return false;
    bytes = limit.rlim_cur == RLIM_INFINITY ? UINT64_MAX : limit.rlim_cur;
    return true;
}
