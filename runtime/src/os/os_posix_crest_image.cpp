// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"

#include <link.h>

uintptr_t nx_os_image_base() {
    uintptr_t base = 0;
    // After Recompia (Dittobyte/Recompia, runtime/src/diag/symbols.cpp at cc422cb3).
    // The loader visits the main executable first. Its lowest load segment is the base for PIE and non-PIE alike.
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* arg) {
        uintptr_t lowest = UINTPTR_MAX;
        for (size_t i = 0; i < info->dlpi_phnum; ++i) {
            const auto& ph = info->dlpi_phdr[i];
            if (ph.p_type == PT_LOAD && ph.p_vaddr < lowest) lowest = ph.p_vaddr;
        }
        if (lowest != UINTPTR_MAX) *static_cast<uintptr_t*>(arg) = info->dlpi_addr + lowest;
        return 1;
    }, &base);
    return base;
}
