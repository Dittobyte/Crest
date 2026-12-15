// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <filesystem>
#include <optional>
#include <unordered_map>

#include "nxrt/achievements.h"
#include "rules.h"

namespace nxrt::ach {

constexpr size_t kRulesFileLimit = 4 * 1024 * 1024;

std::optional<std::string> read_file(const std::filesystem::path& path, size_t limit);
bool write_atomic(const std::filesystem::path& path, std::string_view text);
std::string account_key(uint64_t hi, uint64_t lo);
std::string player_id(const std::filesystem::path& account_folder);

struct Counts {
    uint64_t players{};
    std::unordered_map<std::string, uint64_t> earned;
    std::string tsv() const;
    static Counts from_tsv(std::string_view text);
};

// How far the list's entries are, per account (progress.tsv, also for a launcher's page): the value of the save last played and the
// highest one seen. The game's counters belong to a save, so `current` can go down.
struct Tally {
    uint64_t current{}, best{};
    bool operator==(const Tally&) const = default;
};
using Tallies = std::unordered_map<std::string, Tally>;
std::string tallies_tsv(const Tallies& tallies);
Tallies tallies_from_tsv(std::string_view text);

constexpr uint32_t kUnlockNoticeMs = 5000;   // how long one unlock message stays up

Notice unlock_message(std::string_view title, std::string_view id, const Counts& counts);

class Progress {
public:
    explicit Progress(std::filesystem::path folder);
    bool select(std::string key);
    enum class Earn { Added, Known, Failed };
    Earn earn(std::string_view id, uint64_t unix_seconds);
    const EarnedIds& earned() const { return earned_; }
    const std::string& key() const { return key_; }

private:
    std::filesystem::path folder_;
    std::string key_;
    EarnedIds earned_;
};

}  // namespace nxrt::ach
