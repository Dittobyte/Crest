// SPDX-License-Identifier: GPL-3.0-or-later
#include "nx_os_crest.h"
#include "nxrt/symbols.h"

#include <cxxabi.h>
#include <fcntl.h>
#include <link.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>
#include <vector>

namespace {

struct Range {
    uint64_t begin, end;
    bool executable;
};

struct Entry {
    uint64_t value, size;
    std::string name;
};

struct Image {
    uint64_t bias, base;
    std::string path, name;
    std::vector<Range> ranges;
    std::vector<Entry> entries;
};

struct Snapshot {
    std::vector<Image> images;
    std::string path;
    size_t count = 0;
};

std::atomic<const Snapshot*> g_snapshot{nullptr};

std::string exe_name() {
    char path[4096];
    const ssize_t len = readlink("/proc/self/exe", path, sizeof path);
    if (len <= 0 || static_cast<size_t>(len) == sizeof path) return "exe";
    const std::string_view full(path, static_cast<size_t>(len));
    return std::string(full.substr(full.find_last_of('/') + 1));
}

// After Recompia (Dittobyte/Recompia, runtime/src/diag/symbols.cpp at cc422cb3).
// Take the image list before fault handling. Looking up a PC must not take the loader lock on the reporter's thread.
Snapshot snapshot_images() {
    Snapshot snap;
    dl_iterate_phdr([](dl_phdr_info* info, size_t, void* arg) {
        const bool main = !info->dlpi_name || !*info->dlpi_name;
        Image img{};
        img.bias = info->dlpi_addr;
        img.base = UINT64_MAX;
        img.path = main ? "/proc/self/exe" : info->dlpi_name;
        img.name = main ? exe_name() : img.path.substr(img.path.find_last_of('/') + 1);
        for (size_t i = 0; i < info->dlpi_phnum; ++i) {
            const auto& ph = info->dlpi_phdr[i];
            if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;
            const uint64_t addr = img.bias + ph.p_vaddr;
            img.base = std::min(img.base, addr);
            img.ranges.push_back({addr, addr + ph.p_memsz, (ph.p_flags & PF_X) != 0});
        }
        if (!img.ranges.empty()) static_cast<Snapshot*>(arg)->images.push_back(std::move(img));
        return 0;
    }, &snap);
    return snap;
}

class ElfFile {
public:
    explicit ElfFile(const std::string& path) : fd(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK)) {
        struct stat st{};
        if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) size = st.st_size;
    }
    ~ElfFile() { if (fd >= 0) close(fd); }

    bool contains(uint64_t off, uint64_t bytes) const { return off <= size && bytes <= size - off; }

    bool read(uint64_t off, void* data, size_t bytes) const {
        if (!contains(off, bytes)) return false;
        auto* p = static_cast<char*>(data);
        while (bytes) {
            const ssize_t n = pread(fd, p, bytes, static_cast<off_t>(off));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) return false;
            p += n;
            off += n;
            bytes -= n;
        }
        return true;
    }

private:
    int fd;
    uint64_t size = 0;
};

void read_symbols(Image& img, bool include_static) {
    const ElfFile file(img.path);
    Elf64_Ehdr eh{};
    if (!file.read(0, &eh, sizeof eh) || std::memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
        eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_ident[EI_DATA] != ELFDATA2LSB || eh.e_machine != EM_X86_64 ||
        (eh.e_type != ET_EXEC && eh.e_type != ET_DYN) || eh.e_shentsize != sizeof(Elf64_Shdr) || !eh.e_shoff)
        return;

    uint64_t count = eh.e_shnum;
    if (!count) {
        Elf64_Shdr first{};
        if (!file.read(eh.e_shoff, &first, sizeof first)) return;
        count = first.sh_size;   // extended section count is stored in section zero
    }
    if (count > UINT32_MAX || !file.contains(eh.e_shoff, count * sizeof(Elf64_Shdr))) return;
    std::vector<Elf64_Shdr> sections(count);
    if (!file.read(eh.e_shoff, sections.data(), sections.size() * sizeof(Elf64_Shdr))) return;
    for (const auto& tab : sections) {
        if ((tab.sh_type != SHT_DYNSYM && !(include_static && tab.sh_type == SHT_SYMTAB)) ||
            tab.sh_entsize != sizeof(Elf64_Sym) || tab.sh_size % sizeof(Elf64_Sym) || tab.sh_link >= sections.size() ||
            !file.contains(tab.sh_offset, tab.sh_size))
            continue;
        const auto& str = sections[tab.sh_link];
        if (str.sh_type != SHT_STRTAB || !file.contains(str.sh_offset, str.sh_size)) continue;
        std::vector<char> names(str.sh_size);
        std::vector<Elf64_Sym> entries(tab.sh_size / sizeof(Elf64_Sym));
        if (!file.read(str.sh_offset, names.data(), names.size()) || !file.read(tab.sh_offset, entries.data(), tab.sh_size)) continue;

        for (const auto& sym : entries) {
            const unsigned type = ELF64_ST_TYPE(sym.st_info);
            if ((type != STT_FUNC && type != STT_GNU_IFUNC) || sym.st_shndx == SHN_UNDEF || sym.st_shndx >= SHN_LORESERVE ||
                sym.st_shndx >= sections.size() || !(sections[sym.st_shndx].sh_flags & SHF_EXECINSTR) ||
                !sym.st_name || sym.st_name >= names.size())
                continue;
            const char* name = names.data() + sym.st_name;
            const auto* end = static_cast<const char*>(std::memchr(name, 0, names.size() - sym.st_name));
            if (end && end != name) img.entries.push_back({sym.st_value, sym.st_size, std::string(name, end)});
        }
    }
    std::sort(img.entries.begin(), img.entries.end(), [](const Entry& a, const Entry& b) {
        if (a.value != b.value) return a.value < b.value;
        if (a.size != b.size) return a.size > b.size;
        return a.name < b.name;
    });
    img.entries.erase(std::unique(img.entries.begin(), img.entries.end(),
                      [](const Entry& a, const Entry& b) { return a.value == b.value; }), img.entries.end());
}

std::string display_name(const std::string& raw) {
    if (!raw.starts_with("_Z")) return raw;
    std::unique_ptr<char, decltype(&std::free)> pretty(abi::__cxa_demangle(raw.c_str(), nullptr, nullptr, nullptr), &std::free);
    return pretty ? std::string(pretty.get()) : raw;
}

Snapshot load_symbols(bool include_static) {
    Snapshot snap = snapshot_images();
    for (Image& img : snap.images) {
        read_symbols(img, include_static);
        snap.count += img.entries.size();
        if (img.path == "/proc/self/exe" && !img.entries.empty()) snap.path = img.path;
    }
    return snap;
}

}  // namespace

void nx_os_symbols_snapshot() {
    if (g_snapshot.load(std::memory_order_acquire)) return;
    // Keep published snapshots alive even during process shutdown, when the crash filter can still run.
    static const auto* modules = new const Snapshot(snapshot_images());
    const Snapshot* empty = nullptr;
    g_snapshot.compare_exchange_strong(empty, modules, std::memory_order_release, std::memory_order_relaxed);
}

size_t nx_os_symbols_load(bool include_static) {
    const Snapshot* symbols;
    if (include_static) {
        static const auto* all = new const Snapshot(load_symbols(true));
        symbols = all;
    } else {
        static const auto* dynamic = new const Snapshot(load_symbols(false));
        symbols = dynamic;
    }
    g_snapshot.store(symbols, std::memory_order_release);
    return symbols->count;
}

size_t nx_os_symbols_count() {
    const auto* snap = g_snapshot.load(std::memory_order_acquire);
    return snap ? snap->count : 0;
}

std::string nx_os_symbols_path() {
    const auto* snap = g_snapshot.load(std::memory_order_acquire);
    return snap ? snap->path : std::string();
}

nxrt::SymbolInfo nx_os_symbols_lookup(uint64_t host_addr) {
    const auto* snap = g_snapshot.load(std::memory_order_acquire);
    if (snap) for (const Image& img : snap->images) {
        for (const Range& range : img.ranges) {
            if (host_addr < range.begin || host_addr >= range.end) continue;
            nxrt::SymbolInfo info;
            info.module = img.name;
            info.offset = host_addr - img.base;
            if (!range.executable) return info;

            const uint64_t pc = host_addr - img.bias;
            auto next = std::upper_bound(img.entries.begin(), img.entries.end(), pc,
                                         [](uint64_t addr, const Entry& ent) { return addr < ent.value; });
            if (next == img.entries.begin()) return info;
            const Entry& ent = *--next;
            if (ent.value < range.begin - img.bias || pc - ent.value >= std::max(uint64_t{1}, ent.size)) return info;
            info.symbol = display_name(ent.name);
            info.sym_offset = pc - ent.value;
            return info;   // from_map is false: the name came from ELF
        }
    }
    return {"?", host_addr, {}, 0, false};
}
