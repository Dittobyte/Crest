// SPDX-License-Identifier: GPL-3.0-or-later
#include <mutex>

#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace nxrt::mem {

// Linux keeps crash behavior rather than mapping zero pages in response to faults (L3).
void unmapped_install() {
    static std::once_flag once;
    std::call_once(once, [] {
        NXLOG_W("mem", "[memory] unmapped_access is not available on native Linux: stale low addresses crash");
    });
}

void unmapped_release(uint64_t, uint64_t) {}   // no fault-mapped pages to give back

}  // namespace nxrt::mem
