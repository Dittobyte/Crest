// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <dirent.h>
#include <string_view>
#include <sys/resource.h>

namespace {

struct ProcField {
    std::string_view key;
    uint64_t& value;
    uint64_t scale = 1024;
    bool found = false;
};

template <size_t N>
void read_fields(const char* path, ProcField (&fields)[N]) {
    std::FILE* file = std::fopen(path, "re");
    if (!file) return;
    char buffer[4096];
    std::setvbuf(file, buffer, _IOFBF, sizeof buffer);
    char line[256];
    size_t remaining = N;
    while (remaining && std::fgets(line, sizeof line, file)) {
        const std::string_view text(line);
        for (auto& field : fields) {
            if (field.found || !text.starts_with(field.key)) continue;
            const auto first = text.find_first_not_of(" \t", field.key.size());
            if (first == std::string_view::npos) break;
            uint64_t value = 0;
            if (std::from_chars(text.data() + first, text.data() + text.size(), value).ec == std::errc{}) {
                field.value = value * field.scale;
                field.found = true;
                --remaining;
            }
            break;
        }
    }
    std::fclose(file);
}

}  // namespace

bool nx_os_process_memory(NxOsProcessMemory& out) {
    // After Recompia (Dittobyte/Recompia, runtime/src/os/os_posix_diag.cpp at cc422cb3).
    // VmRSS / VmHWM are current / peak working set. RSS + VmSwap is a cheap footprint proxy, not PrivateUsage:
    // RSS includes resident file and shared mappings (aliases can count more than once), and VmSwap excludes shmem.
    // Neither counts untouched reservations or dedicated video memory. Do not walk page tables on the guard or trace threads.
    NxOsProcessMemory m;
    uint64_t threads = 0;
    ProcField fields[] = {{"VmRSS:", m.rss}, {"VmHWM:", m.peak_rss}, {"VmSwap:", m.swap}, {"Threads:", threads, 1}};
    read_fields("/proc/self/status", fields);
    const bool ok = fields[0].found && fields[1].found && fields[2].found && fields[3].found;
    m.peak_rss = std::max(m.peak_rss, m.rss);  // the kernel's RSS can rise between the two lines
    m.threads = static_cast<uint32_t>(threads);
    out = ok ? m : NxOsProcessMemory{};
    return ok;
}

bool nx_os_system_memory(NxOsSystemMemory& out) {
    // MemAvailable includes RAM the kernel expects to reclaim without swapping. CommitLimit and Committed_AS are
    // global overcommit accounting, not swap totals or an allocation guarantee (the kernel can allow a negative margin).
    NxOsSystemMemory m;
    uint64_t committed = 0;
    ProcField fields[] = {{"MemTotal:", m.total}, {"MemAvailable:", m.available},
                         {"CommitLimit:", m.commit_limit}, {"Committed_AS:", committed}};
    read_fields("/proc/meminfo", fields);
    const bool ok = fields[0].found && fields[1].found;
    m.has_commit = fields[2].found && fields[3].found;
    if (m.has_commit && m.commit_limit > committed) m.commit_headroom = m.commit_limit - committed;
    out = ok ? m : NxOsSystemMemory{};
    return ok;
}

uint64_t nx_os_process_page_faults() {
    // The hitch monitor calls this every frame. Get the Linux soft + hard fault count without opening procfs.
    struct rusage ru{};
    if (getrusage(RUSAGE_SELF, &ru) != 0) return 0;
    return static_cast<uint64_t>(ru.ru_minflt) + static_cast<uint64_t>(ru.ru_majflt);
}

uint32_t nx_os_process_fd_count() {
    uint32_t count = 0;
    if (DIR* dir = opendir("/proc/self/fd")) {
        while (const auto* ent = readdir(dir))
            if (ent->d_name[0] >= '0' && ent->d_name[0] <= '9') ++count;
        closedir(dir);
        if (count) --count;  // the directory opened for this count
    }
    return count;
}
