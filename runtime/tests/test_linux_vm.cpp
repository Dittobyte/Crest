// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

#include "nx_os_crest.h"
#include "nxrt/memory.h"

#include <windows.h>
#include <sys/mman.h>

#include <memory>

NXTEST_GROUP(linux_vm)

namespace {

namespace mem = nxrt::mem;
constexpr size_t kPage = mem::kPage;
constexpr size_t kGranule = mem::kAllocGranularity;

MEMORY_BASIC_INFORMATION query(const void* addr) {
    MEMORY_BASIC_INFORMATION info{};
    CHECK_EQ(VirtualQuery(addr, &info, sizeof info), sizeof info);
    return info;
}

}  // namespace

NXTEST(section_protection_is_per_view_and_reports_host_overlays) {
    std::unique_ptr<void, decltype(&CloseHandle)> section(
        CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE, 0, 3 * kGranule, nullptr), CloseHandle);
    REQUIRE(section);
    void* const addr = reinterpret_cast<void*>(mem::kHeapBase);
    std::unique_ptr<void, decltype(&UnmapViewOfFile)> primary(
        nx_os_heap_reserve_view(section.get(), addr, 3 * kGranule), UnmapViewOfFile);
    REQUIRE(primary && primary.get() == addr);
    auto* const page = static_cast<unsigned char*>(primary.get()) + kGranule;
    std::unique_ptr<void, decltype(&UnmapViewOfFile)> alias(
        MapViewOfFile(section.get(), FILE_MAP_ALL_ACCESS, 0, kGranule, kGranule), UnmapViewOfFile);
    REQUIRE(alias);
    CHECK_EQ(query(page).State, MEM_RESERVE);

    DWORD old = 0;
    REQUIRE(VirtualAlloc(alias.get(), 3 * kPage, MEM_COMMIT, PAGE_READWRITE) == alias.get());
    CHECK_EQ(query(page + 3 * kPage).State, MEM_RESERVE);
    CHECK(!VirtualProtect(page, 4 * kPage, PAGE_NOACCESS, &old));
    CHECK_EQ(query(page).Protect, PAGE_READWRITE);
    REQUIRE(VirtualProtect(page + kPage, kPage, PAGE_NOACCESS, &old));
    CHECK_EQ(old, PAGE_READWRITE);
    const auto middle = query(page + kPage);
    CHECK_EQ(middle.AllocationBase, primary.get());
    CHECK_EQ(middle.AllocationProtect, PAGE_READWRITE);
    CHECK_EQ(middle.RegionSize, kPage);
    CHECK_EQ(middle.Protect, PAGE_NOACCESS);
    CHECK_EQ(query(page + 2 * kPage).Protect, PAGE_READWRITE);
    CHECK_EQ(query(static_cast<unsigned char*>(alias.get()) + kPage).Protect, PAGE_READWRITE);

    // Recommit across split entries and check that they coalesce without exposing the next reserved page.
    REQUIRE(VirtualAlloc(page, 3 * kPage, MEM_COMMIT, PAGE_READWRITE) == page);
    CHECK_EQ(query(page + kPage).RegionSize, 3 * kPage);
    CHECK_EQ(query(page + 3 * kPage).State, MEM_RESERVE);

    // Write-watch bypasses the table, but VirtualQuery must still report the kernel's protection and boundary.
    REQUIRE(nx_os_ww_protect(page + kPage, kPage, PAGE_READONLY));
    CHECK_EQ(query(page).RegionSize, kPage);
    CHECK_EQ(query(page + kPage).Protect, PAGE_READONLY);
    CHECK_EQ(query(page + kPage).RegionSize, kPage);
    REQUIRE(VirtualProtect(page + kPage, kPage, PAGE_READWRITE, &old));
    CHECK_EQ(old, PAGE_READONLY);
    CHECK_EQ(query(page).RegionSize, 3 * kPage);

    std::unique_ptr<void, decltype(&UnmapViewOfFile)> reader(
        MapViewOfFile(section.get(), FILE_MAP_READ, 0, kGranule, kGranule), UnmapViewOfFile);
    REQUIRE(reader);
    CHECK(!VirtualProtect(reader.get(), kPage, PAGE_READWRITE, &old));
    CHECK(!VirtualAlloc(reader.get(), kPage, MEM_COMMIT, PAGE_READWRITE));
    CHECK_EQ(query(reader.get()).Protect, PAGE_READONLY);
}

NXTEST(private_decommit_of_interior_pages_clears_contents) {
    const auto release = [](void* p) { VirtualFree(p, 0, MEM_RELEASE); };
    std::unique_ptr<void, decltype(release)> area(
        VirtualAlloc(nullptr, kGranule, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), release);
    REQUIRE(area);
    auto* const page = static_cast<unsigned char*>(area.get());
    page[0] = 0x11;
    page[kPage] = 0x22;
    page[2 * kPage] = 0x33;
    REQUIRE(VirtualFree(page + kPage, kPage, MEM_DECOMMIT));
    CHECK_EQ(query(page + kPage).State, MEM_RESERVE);
    REQUIRE(VirtualAlloc(page, 3 * kPage, MEM_COMMIT, PAGE_READWRITE) == page);
    CHECK_EQ(page[0], 0x11u);
    CHECK_EQ(page[kPage], 0u);
    CHECK_EQ(page[2 * kPage], 0x33u);
}

NXTEST(speculative_read_leaves_inaccessible_pages_alone) {
    const auto release = [](void* p) { VirtualFree(p, 0, MEM_RELEASE); };
    std::unique_ptr<void, decltype(release)> area(
        VirtualAlloc(nullptr, kGranule, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE), release);
    REQUIRE(area);
    auto* const page = static_cast<uint8_t*>(area.get());
    page[0] = 9;
    uint8_t value{};
    CHECK(nxos_try_read_memory(&value, page, 1));
    CHECK_EQ(value, 9u);
    DWORD old = 0;
    REQUIRE(VirtualProtect(page + kPage, kPage, PAGE_NOACCESS, &old));
    CHECK(!nxos_try_read_memory(&value, page + kPage, 1));
    CHECK_EQ(query(page + kPage).Protect, PAGE_NOACCESS);
    CHECK(nxos_try_read_memory(&value, page, 1));
}

NXTEST(query_free_gap_stops_at_native_noaccess_mapping) {
    auto* const addr = static_cast<unsigned char*>(
        mmap(nullptr, 2 * kGranule, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    REQUIRE(addr != MAP_FAILED);
    const auto unmap = [](void* p) { munmap(p, kGranule); };
    std::unique_ptr<void, decltype(unmap)> boundary(addr + kGranule, unmap);
    REQUIRE(munmap(addr, kGranule) == 0);
    const auto gap = query(addr);
    CHECK_EQ(gap.State, MEM_FREE);
    CHECK_EQ(gap.RegionSize, kGranule);
    const auto occupied = query(boundary.get());
    CHECK_EQ(occupied.State, MEM_COMMIT);
    CHECK_EQ(occupied.Protect, PAGE_NOACCESS);
}

NXTEST(heap_recommit_restores_the_primary_without_losing_alias_data) {
    mem::shutdown();
    const auto shutdown = [](void*) { mem::shutdown(); };
    std::unique_ptr<void, decltype(shutdown)> heap(reinterpret_cast<void*>(mem::kHeapBase), shutdown);
    REQUIRE(mem::heap_create(kGranule));
    REQUIRE(mem::heap_commit(0, kGranule));
    const uint64_t alias = mem::heap_alias(0, kGranule, 0, mem::Prot::RW);
    REQUIRE(alias);
    auto* const peer = reinterpret_cast<unsigned char*>(alias);
    auto* const primary = static_cast<unsigned char*>(heap.get());
    peer[kPage] = 0x5a;
    REQUIRE(mem::heap_decommit(kPage, kPage));
    CHECK_EQ(query(primary + kPage).Protect, PAGE_NOACCESS);
    CHECK_EQ(peer[kPage], 0x5au);
    REQUIRE(mem::heap_commit(kPage, kPage));
    REQUIRE(query(primary + kPage).Protect == PAGE_READWRITE);
    REQUIRE(nx_os_ww_protection(reinterpret_cast<uintptr_t>(primary + kPage)) == PAGE_READWRITE);
    CHECK_EQ(primary[kPage], 0x5au);
    primary[kPage] = 0xa5;
    CHECK_EQ(peer[kPage], 0xa5u);
}

#endif
