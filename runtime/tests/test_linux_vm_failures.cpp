// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)
#include "test_framework.h"

#include "nx_os_crest.h"
#include "nxrt/abi.h"
#include "nxrt/config.h"
#include "nxrt/memory.h"
#include "nxrt/svc.h"
#include "nxrt/write_watch.h"

#include <windows.h>
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>

#include <memory>
#include <vector>

NXTEST_GROUP(linux_vm_failures)

namespace nxrt {
void svc_memory_reset_for_tests();
}

namespace {
namespace mem = nxrt::mem;
namespace ww = mem::ww;
constexpr size_t kPage = mem::kPage;
constexpr size_t kGranule = mem::kAllocGranularity;

// Scoped to this test thread and the exact operation. The production library has no injection hooks.
struct Fault {
    void* addr = nullptr;
    int prot = 0;
    size_t prefix = 0;
    int error = ENOMEM;
    bool hit = false;
};
thread_local Fault protect_fault, map_fault, unmap_fault;

DWORD host_protection(const void* p) {
    return nx_os_ww_protection(reinterpret_cast<uintptr_t>(p));
}

MEMORY_BASIC_INFORMATION query(const void* addr) {
    MEMORY_BASIC_INFORMATION info{};
    CHECK_EQ(VirtualQuery(addr, &info, sizeof info), sizeof info);
    return info;
}

struct Heap {
    const std::string mode = nxrt::config_get_str("memory", "heap_section", "auto");
    const std::string freeze = nxrt::config_get_str("memory", "freeze_table", "true");
    const char* const lazy_env = getenv("NXRT_MEMORY_HEAP_LAZY_COMMIT");
    const std::string lazy = lazy_env ? lazy_env : "";

    ~Heap() {
        mem::shutdown();
        nxrt::config_set("memory", "heap_section", mode.c_str());
        nxrt::config_set("memory", "freeze_table", freeze.c_str());
        if (lazy_env) setenv("NXRT_MEMORY_HEAP_LAZY_COMMIT", lazy.c_str(), 1);
        else unsetenv("NXRT_MEMORY_HEAP_LAZY_COMMIT");
    }
};

uint32_t svc(uint32_t id, uint64_t address, uint64_t bytes) {
    ::Ctx c{};
    c.x[0] = address;
    c.x[1] = bytes;
    nxrt::svc_dispatch(&c, id);
    return static_cast<uint32_t>(c.x[0]);
}
}  // namespace

extern "C" int __real_mprotect(void*, size_t, int);
extern "C" void* __real_mmap(void*, size_t, int, int, int, off_t);
extern "C" int __real_munmap(void*, size_t);

extern "C" int __wrap_mprotect(void* addr, size_t size, int prot) {
    if (!protect_fault.addr || protect_fault.addr != addr || protect_fault.prot != prot) return __real_mprotect(addr, size, prot);
    auto& fault = protect_fault;
    fault.addr = nullptr;
    fault.hit = fault.prefix == 0 || (fault.prefix < size && __real_mprotect(addr, fault.prefix, prot) == 0);
    errno = fault.error;
    return -1;
}

extern "C" void* __wrap_mmap(void* addr, size_t size, int prot, int flags, int fd, off_t offset) {
    if (!map_fault.addr || map_fault.addr != addr || !(flags & MAP_FIXED))
        return __real_mmap(addr, size, prot, flags, fd, offset);
    map_fault.addr = nullptr;
    map_fault.hit = true;
    errno = ENOMEM;
    return MAP_FAILED;
}

extern "C" int __wrap_munmap(void* addr, size_t size) {
    if (!unmap_fault.addr || unmap_fault.addr != addr) return __real_munmap(addr, size);
    unmap_fault.addr = nullptr;
    unmap_fault.hit = true;
    errno = ENOMEM;
    return -1;
}

NXTEST(partial_protect_and_commit_keep_linux_region_state) {
    const auto release = [](void* p) { VirtualFree(p, 0, MEM_RELEASE); };
    std::unique_ptr<void, decltype(release)> area(VirtualAlloc(nullptr, kGranule, MEM_RESERVE, PAGE_READWRITE), release);
    REQUIRE(area);
    auto* const page = static_cast<unsigned char*>(area.get());
    REQUIRE(madvise(page, kPage, MADV_DONTDUMP) == 0);

    protect_fault = {page, PROT_READ | PROT_WRITE, kPage};
    CHECK(!VirtualAlloc(page, 2 * kPage, MEM_COMMIT, PAGE_READWRITE));
    REQUIRE(protect_fault.hit);
    CHECK_EQ(query(page).State, MEM_COMMIT);
    CHECK_EQ(query(page + kPage).State, MEM_RESERVE);
    REQUIRE(VirtualAlloc(page, 2 * kPage, MEM_COMMIT, PAGE_READWRITE) == page);

    DWORD old = 0;
    protect_fault = {page, PROT_READ, kPage};
    CHECK(!VirtualProtect(page, 2 * kPage, PAGE_READONLY, &old));
    REQUIRE(protect_fault.hit);
    CHECK_EQ(query(page).Protect, PAGE_READONLY);
    CHECK_EQ(query(page + kPage).Protect, PAGE_READWRITE);
    REQUIRE(VirtualProtect(page + kPage, kPage, PAGE_NOACCESS, &old));
    CHECK_EQ(old, PAGE_READWRITE);
}

NXTEST(alias_commit_reports_which_primary_pages_changed) {
    std::unique_ptr<void, decltype(&CloseHandle)> section(
        CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE, 0, kGranule, nullptr), CloseHandle);
    REQUIRE(section);
    std::unique_ptr<void, decltype(&UnmapViewOfFile)> primary(
        nx_os_heap_reserve_view(section.get(), reinterpret_cast<void*>(mem::kHeapBase), kGranule), UnmapViewOfFile);
    REQUIRE(primary);
    auto* const page = static_cast<unsigned char*>(primary.get());
    std::unique_ptr<void, decltype(&UnmapViewOfFile)> alias(
        MapViewOfFile(section.get(), FILE_MAP_ALL_ACCESS, 0, 0, kGranule), UnmapViewOfFile);
    REQUIRE(alias);
    DWORD old = 0;
    REQUIRE(VirtualProtect(alias.get(), 4 * kPage, PAGE_NOACCESS, &old));
    REQUIRE(VirtualAlloc(page + kPage, kPage, MEM_COMMIT, PAGE_READWRITE));
    REQUIRE(madvise(page + 2 * kPage, kPage, MADV_DONTDUMP) == 0);

    protect_fault = {page + 2 * kPage, PROT_READ | PROT_WRITE, kPage};
    CHECK(!VirtualAlloc(alias.get(), 4 * kPage, MEM_COMMIT, PAGE_READWRITE));
    REQUIRE(protect_fault.hit);
    CHECK_EQ(query(page).State, MEM_COMMIT);
    CHECK_EQ(query(page + 2 * kPage).State, MEM_COMMIT);
    CHECK_EQ(query(page + 3 * kPage).State, MEM_RESERVE);
    CHECK_EQ(query(alias.get()).Protect, PAGE_NOACCESS);
    REQUIRE(VirtualAlloc(alias.get(), 4 * kPage, MEM_COMMIT, PAGE_READWRITE));
    CHECK_EQ(query(page + 3 * kPage).State, MEM_COMMIT);
}

NXTEST(partial_heap_protection_updates_fast_path) {
    const Heap cleanup;
    nxrt::config_set("memory", "heap_section", "0");
    REQUIRE(mem::heap_create(kGranule));
    REQUIRE(mem::heap_commit(0, 2 * kPage));
    auto* const page = reinterpret_cast<unsigned char*>(mem::kHeapBase);
    REQUIRE(madvise(page, kPage, MADV_DONTDUMP) == 0);

    protect_fault = {page, PROT_READ, kPage};
    CHECK(!mem::protect(mem::kHeapBase, 2 * kPage, mem::Prot::RX));
    REQUIRE(protect_fault.hit);
    CHECK_EQ(mem::heap_rw_pages(mem::kHeapBase, kPage), 0);
    CHECK_EQ(mem::heap_rw_pages(mem::kHeapBase + kPage, kPage), 1);

    protect_fault = {page, PROT_NONE, kPage};
    CHECK(!mem::heap_decommit(0, 2 * kPage));
    REQUIRE(protect_fault.hit);
    CHECK(!mem::is_mapped(mem::kHeapBase, kPage));
    CHECK_EQ(mem::heap_committed(), kPage);

    protect_fault = {page, PROT_READ | PROT_WRITE, kPage, EACCES};
    CHECK(!mem::heap_commit(0, 2 * kPage));
    REQUIRE(protect_fault.hit);
    CHECK_EQ(mem::heap_rw_pages(mem::kHeapBase, 2 * kPage), 1);
    CHECK_EQ(mem::heap_committed(), 2 * kPage);
}

NXTEST(physical_memory_retries_after_partial_map_and_unmap) {
    const struct Fixture {
        ~Fixture() { nxrt::svc_memory_reset_for_tests(); mem::shutdown(); }
    } cleanup;
    REQUIRE(mem::init());
    nxrt::svc_init();
    const uint64_t base = mem::kAliasBase + 0x40000;
    auto* const page = reinterpret_cast<unsigned char*>(base);
    REQUIRE(svc(0x2C, base + kPage, kPage) == 0);

    protect_fault = {page + 2 * kPage, PROT_READ | PROT_WRITE};
    CHECK(svc(0x2C, base, 3 * kPage) != 0);
    REQUIRE(protect_fault.hit);
    CHECK_EQ(mem::vm_query(base).state, mem::kMemAlias);
    CHECK_EQ(mem::vm_query(base + 2 * kPage).state, mem::kMemFree);
    REQUIRE(svc(0x2C, base, 3 * kPage) == 0);

    map_fault = {page + kPage};
    CHECK(svc(0x2D, base, 2 * kPage) != 0);
    REQUIRE(map_fault.hit);
    CHECK_EQ(mem::vm_query(base).state, mem::kMemFree);
    CHECK_EQ(mem::vm_query(base + kPage).state, mem::kMemAlias);
    CHECK_EQ(host_protection(page + kPage), PAGE_READWRITE);
    REQUIRE(svc(0x2D, base, 2 * kPage) == 0);

    unmap_fault = {page};
    CHECK(svc(0x2D, base + 2 * kPage, kPage) != 0);
    REQUIRE(unmap_fault.hit);
    CHECK_EQ(mem::vm_query(base + 2 * kPage).state, mem::kMemAlias);
    REQUIRE(svc(0x2D, base + 2 * kPage, kPage) == 0);
    CHECK_EQ(mem::vm_query(base + 2 * kPage).state, mem::kMemFree);

    // One commit call can also fail midway through a run of previously free pages.
    REQUIRE(svc(0x2C, base + 3 * kPage, kPage) == 0);
    REQUIRE(madvise(page, kPage, MADV_DONTDUMP) == 0);
    protect_fault = {page, PROT_READ | PROT_WRITE, kPage};
    CHECK(svc(0x2C, base, 2 * kPage) != 0);
    REQUIRE(protect_fault.hit);
    CHECK_EQ(mem::vm_query(base).state, mem::kMemAlias);
    CHECK_EQ(mem::vm_query(base + kPage).state, mem::kMemFree);
    REQUIRE(svc(0x2C, base, 2 * kPage) == 0);
    REQUIRE(svc(0x2D, base, 4 * kPage) == 0);
}

NXTEST(partial_import_and_thaw_keep_ownership) {
    const Heap cleanup;
    nxrt::config_set("memory", "freeze_table", "true");
    REQUIRE(mem::heap_create(kGranule));
    REQUIRE(mem::heap_commit(0, 3 * kPage));
    auto* const page = reinterpret_cast<unsigned char*>(mem::kHeapBase);
    REQUIRE(madvise(page, kPage, MADV_DONTDUMP) == 0);
    REQUIRE(mem::protect(mem::kHeapBase + 2 * kPage, kPage, mem::Prot::R));

    protect_fault = {page, PROT_READ, kPage};
    {
        const ww::ImportFreeze freeze(page, 2 * kPage);
        REQUIRE(protect_fault.hit);
        CHECK(!freeze.ready());
        CHECK_EQ(host_protection(page), PAGE_READONLY);
        CHECK_EQ(host_protection(page + kPage), PAGE_READWRITE);
    }
    CHECK_EQ(host_protection(page), PAGE_READWRITE);

    {
        const ww::ImportFreeze freeze(page, 2 * kPage);
        REQUIRE(freeze.ready());
        REQUIRE(host_protection(page) == PAGE_READONLY);
        protect_fault = {page, PROT_READ | PROT_WRITE, kPage};
    }
    REQUIRE(protect_fault.hit);
    CHECK_EQ(host_protection(page), PAGE_READWRITE);
    REQUIRE(host_protection(page + kPage) == PAGE_READONLY);
    reinterpret_cast<volatile unsigned char*>(page)[kPage] = 0x5a;   // fault retries the failed thaw
    CHECK_EQ(page[kPage], 0x5a);
    CHECK_EQ(host_protection(page + kPage), PAGE_READWRITE);
    CHECK_EQ(host_protection(page + 2 * kPage), PAGE_READONLY);
}

NXTEST(os_write_scope_commits_lazy_pages_before_syscalls) {
    const Heap cleanup;
    nxrt::config_set("memory", "heap_section", "1");
    REQUIRE(setenv("NXRT_MEMORY_HEAP_LAZY_COMMIT", "1", 1) == 0);
    REQUIRE(mem::heap_create(kGranule));
    REQUIRE(mem::heap_commit(0, 3 * kPage));
    auto* const page = reinterpret_cast<unsigned char*>(mem::kHeapBase);
    CHECK_EQ(host_protection(page), PAGE_NOACCESS);
    CHECK_EQ(getentropy(page, 16), -1);
    CHECK_EQ(errno, EFAULT);
    {
        const ww::OsWriteScope write(page, 16);
        REQUIRE(write.ready());
        CHECK_EQ(getentropy(page, 16), 0);
    }
    {
        const ww::OsWriteScope write(page + kPage - 1, 2);
        REQUIRE(write.ready());
        const int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
        REQUIRE(fd >= 0);
        const ssize_t n = pread(fd, page + kPage - 1, 2, 0);
        close(fd);
        CHECK_EQ(n, 2);
        CHECK_EQ(page[kPage], 'E');
    }
    CHECK_EQ(mem::heap_committed(), 2 * kPage);
    CHECK_EQ(host_protection(page + 2 * kPage), PAGE_NOACCESS);
    REQUIRE(mem::heap_decommit(2 * kPage, kPage));
    CHECK_EQ(mem::heap_committed(), 2 * kPage);
}

NXTEST(os_write_scope_refuses_failed_disarm) {
    const Heap cleanup;
    REQUIRE(mem::heap_create(kGranule));
    REQUIRE(mem::heap_commit(0, kPage));
    auto* const page = reinterpret_cast<unsigned char*>(mem::kHeapBase);
    const std::unique_ptr<ww::Region, decltype(&ww::region_destroy)> region(
        ww::region_create(mem::kHeapBase, kPage, "VM test"), ww::region_destroy);
    REQUIRE(region);
    REQUIRE(ww::arm(region.get(), 0, 1));
    protect_fault = {page, PROT_READ | PROT_WRITE};
    {
        const ww::OsWriteScope write(page, 16);
        CHECK(!write.ready());
        REQUIRE(protect_fault.hit);
        CHECK(ww::all_armed(region.get(), 0, 1));
    }
    const ww::OsWriteScope write(page, 16);
    REQUIRE(write.ready());
    CHECK_EQ(getentropy(page, 16), 0);
}

NXTEST(native_protection_query_survives_fd_exhaustion) {
    struct FdLimit {
        rlimit old{};
        std::vector<int> files;
        ~FdLimit() {
            for (const int fd : files) close(fd);
            if (old.rlim_cur) setrlimit(RLIMIT_NOFILE, &old);
        }
    };
    FdLimit limit;
    REQUIRE(getrlimit(RLIMIT_NOFILE, &limit.old) == 0);
    rlimit low = limit.old;
    if (low.rlim_cur > 64) low.rlim_cur = 64;
    REQUIRE(setrlimit(RLIMIT_NOFILE, &low) == 0);
    for (;;) {
        const int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (fd < 0) break;
        limit.files.push_back(fd);
    }
    REQUIRE(errno == EMFILE);
    int stack = 0;
    CHECK_EQ(host_protection(&stack), PAGE_READWRITE);
}

#endif
