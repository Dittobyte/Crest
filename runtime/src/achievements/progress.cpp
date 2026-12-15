// SPDX-License-Identifier: GPL-3.0-or-later
#include "progress.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <utility>
#include <vector>

#include <windows.h>
#include <bcrypt.h>
#if defined(_WIN32)
#include <io.h>
#include <share.h>
#else
#include <sys/file.h>
#include <unistd.h>
#endif

namespace nxrt::ach {
namespace fs = std::filesystem;
namespace {

// The TSV layout follows Dittobyte/Recompia's Community Achievements reader (launcher/src-tauri/src/achievements.rs at 608a924c).
constexpr std::string_view kHeader = "# id\tunix time\n";

std::string random_hex() {
    std::array<unsigned char, 16> bytes;
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return {};
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (unsigned char byte : bytes) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 15]);
    }
    return result;
}

bool count(std::string_view value, uint64_t& out) {
    if (value.empty()) return false;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, out);
    return result.ec == std::errc{} && result.ptr == end;
}

template <class Add>
void read_tsv(std::string_view text, Add add) {
    while (!text.empty()) {
        const auto newline = text.find('\n');
        auto line = text.substr(0, newline);
        if (line.ends_with('\r')) line.remove_suffix(1);
        const auto tab = line.find('\t');
        uint64_t value;
        if (tab != line.npos && valid_id(line.substr(0, tab)) && count(line.substr(tab + 1), value))
            add(line.substr(0, tab), value);
        if (newline == text.npos) break;
        text.remove_prefix(newline + 1);
    }
}

EarnedIds read_earned(std::string_view text) {
    EarnedIds ids;
    read_tsv(text, [&](std::string_view id, uint64_t) { ids.emplace(id); });
    return ids;
}

// Take a nonblocking, process-wide advisory lock for the read/append operation. Windows readers
// (including the launcher) can still read the TSV: the lock byte is far beyond the end of the file.
class LockedFile {
public:
    explicit LockedFile(const fs::path& path) {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        if (ec) return;
#if defined(_WIN32)
        file_ = _wfsopen(path.c_str(), L"a+b", _SH_DENYNO);
        if (!file_) return;
        const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file_)));
        OVERLAPPED offset{};
        offset.OffsetHigh = 1;
        const bool locked = LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &offset);
#else
        file_ = std::fopen(path.c_str(), "a+be");
        if (!file_) return;
        const bool locked = flock(fileno(file_), LOCK_EX | LOCK_NB) == 0;
#endif
        if (!locked || std::setvbuf(file_, nullptr, _IONBF, 0) != 0) {
            std::fclose(file_);
            file_ = nullptr;
        }
    }

    ~LockedFile() { if (file_) std::fclose(file_); }
    LockedFile(const LockedFile&) = delete;
    LockedFile& operator=(const LockedFile&) = delete;

    std::optional<std::string> read() const {
        if (!file_ || std::fseek(file_, 0, SEEK_END) != 0) return {};
        const auto size = std::ftell(file_);
        if (size < 0 || std::fseek(file_, 0, SEEK_SET) != 0) return {};
        std::string text(static_cast<size_t>(size), '\0');
        if (std::fread(text.data(), 1, text.size(), file_) != text.size()) return {};
        return text;
    }

    bool append(std::string_view text, size_t original_size) const {
        if (std::fseek(file_, 0, SEEK_END) != 0) return false;
        if (std::fwrite(text.data(), 1, text.size(), file_) == text.size() && std::fflush(file_) == 0) return true;
#if defined(_WIN32)
        _chsize_s(_fileno(file_), original_size);
#else
        ftruncate(fileno(file_), static_cast<off_t>(original_size));
#endif
        return false;
    }

private:
    std::FILE* file_{};
};

}  // namespace

std::optional<std::string> read_file(const fs::path& path, size_t limit) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (size < 0 || size > static_cast<std::streamoff>(limit)) return {};
    std::string text(static_cast<size_t>(size), '\0');
    if (!in.seekg(0) || !in.read(text.data(), size)) return {};
    return text;
}

bool write_atomic(const fs::path& path, std::string_view text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    const auto suffix = random_hex();
    if (suffix.empty()) return false;
    auto temporary = path;
    temporary += "." + suffix + ".tmp";
    std::ofstream out(temporary, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    if (out) {
#if defined(_WIN32)
        if (MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
#else
        fs::rename(temporary, path, ec);
        if (!ec) return true;
#endif
    }
    fs::remove(temporary, ec);
    return false;
}

std::string account_key(uint64_t hi, uint64_t lo) {
    if (!(hi | lo)) return "default";
    // Match [account] uid: first the high word, then the low word, each zero-padded.
    char hex[33];
    std::snprintf(hex, sizeof hex, "%016llx%016llx", static_cast<unsigned long long>(hi),
                  static_cast<unsigned long long>(lo));
    return hex;
}

std::string player_id(const fs::path& account_folder) {
    LockedFile file(account_folder / "player.id");
    auto text = file.read();
    if (!text) return {};
    if (!text->empty()) {
        if (text->back() == '\n') text->pop_back();
        return lower_hex(*text, 32) ? *text : std::string{};
    }
    const auto id = random_hex();
    if (id.empty() || !file.append(id + "\n", 0)) return {};
    return id;
}

std::string Counts::tsv() const {
    std::string text = "players\t" + std::to_string(players) + "\n";
    for (const auto& [id, value] : earned) text += id + "\t" + std::to_string(value) + "\n";
    return text;
}

Counts Counts::from_tsv(std::string_view text) {
    Counts result;
    bool first = true;
    read_tsv(text, [&](std::string_view id, uint64_t value) {
        if (first && id == "players") result.players = value;
        else result.earned.emplace(id, value);
        first = false;
    });
    return result;
}

std::string tallies_tsv(const Tallies& tallies) {
    std::vector<std::string> lines;
    lines.reserve(tallies.size());
    for (const auto& [id, t] : tallies) lines.push_back(id + "\t" + std::to_string(t.current) + "\t" + std::to_string(t.best) + "\n");
    std::ranges::sort(lines);
    std::string text = "# id\tcurrent\tbest\n";
    for (const auto& line : lines) text += line;
    return text;
}

Tallies tallies_from_tsv(std::string_view text) {
    Tallies result;
    while (!text.empty()) {
        const auto newline = text.find('\n');
        auto line = text.substr(0, newline);
        if (line.ends_with('\r')) line.remove_suffix(1);
        const auto first = line.find('\t'), second = first == line.npos ? first : line.find('\t', first + 1);
        Tally t;
        if (second != line.npos && valid_id(line.substr(0, first)) && count(line.substr(first + 1, second - first - 1), t.current) &&
            count(line.substr(second + 1), t.best)) {
            t.best = std::max(t.best, t.current);
            result.insert_or_assign(std::string(line.substr(0, first)), t);
        }
        if (newline == text.npos) break;
        text.remove_prefix(newline + 1);
    }
    return result;
}

Notice unlock_message(std::string_view title, std::string_view id, const Counts& counts) {
    Notice notice{"Achievement unlocked", std::string(title), {}, kUnlockNoticeMs};
    const auto found = counts.earned.find(std::string(id));
    if (counts.players && found != counts.earned.end() && found->second <= counts.players) {
        const auto percent = std::lround(100.0 * (static_cast<double>(found->second) / static_cast<double>(counts.players)));
        notice.detail = std::to_string(percent) + "% of players have it";
    }
    return notice;
}

Progress::Progress(fs::path folder) : folder_(std::move(folder)) {}

bool Progress::select(std::string key) {
    if (key == key_) return true;
    if (key != "default" && !lower_hex(key, 32)) return false;
    const auto path = folder_ / "accounts" / key / "earned.tsv";
    std::error_code ec;
    const bool exists = fs::exists(path, ec);
    if (ec) return false;
    if (exists) {
        LockedFile file(path);
        const auto text = file.read();
        if (!text) return false;
        earned_ = read_earned(*text);
    } else {
        earned_.clear();
    }
    key_ = std::move(key);
    return true;
}

Progress::Earn Progress::earn(std::string_view id, uint64_t unix_seconds) {
    if (key_.empty() || !valid_id(id)) return Earn::Failed;
    if (earned_.contains(std::string(id))) return Earn::Known;
    LockedFile file(folder_ / "accounts" / key_ / "earned.tsv");
    const auto text = file.read();
    if (!text) return Earn::Failed;
    auto on_disk = read_earned(*text);
    if (on_disk.insert(std::string(id)).second) {
        std::string line;
        if (text->empty()) line = kHeader;
        else if (text->back() != '\n') line = "\n";
        line += id;
        line += "\t" + std::to_string(unix_seconds) + "\n";
        if (!file.append(line, text->size())) return Earn::Failed;
        earned_.merge(on_disk);
        return Earn::Added;
    }
    earned_.merge(on_disk);
    return Earn::Known;
}

}  // namespace nxrt::ach
