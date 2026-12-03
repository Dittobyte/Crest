// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)
#include "test_framework.h"
#include "../src/os/nx_os_crest.h"

#include <link.h>
#include <sys/auxv.h>

NXTEST_GROUP(linux_flat_base)

namespace {
void probe() {}
}

NXTEST(executable_load_address_and_offset) {
    const uintptr_t base = nx_os_image_base();
    REQUIRE(base != 0);

    uintptr_t first_load = 0;
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* arg) {
        if (reinterpret_cast<uintptr_t>(info->dlpi_phdr) != getauxval(AT_PHDR)) return 0;
        for (size_t i = 0; i < info->dlpi_phnum; ++i) {
            const auto& ph = info->dlpi_phdr[i];
            // ELF lists PT_LOAD segments in ascending virtual address order.
            if (ph.p_type == PT_LOAD) {
                *static_cast<uintptr_t*>(arg) = info->dlpi_addr + ph.p_vaddr;
                break;
            }
        }
        return 1;
    }, &first_load);
    CHECK_EQ(base, first_load);
    const uintptr_t address = reinterpret_cast<uintptr_t>(&probe);
    REQUIRE(address > base && address - base <= UINT32_MAX);
    const uint32_t offset = static_cast<uint32_t>(address - base);
    CHECK_EQ(base + offset, address);
}
#endif
