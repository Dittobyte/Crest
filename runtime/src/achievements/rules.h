// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace nxrt::ach {

using EarnedIds = std::unordered_set<std::string>;

bool lower_hex(std::string_view text, size_t digits);
bool valid_id(std::string_view id);
bool json_has_nul(std::string_view text);

struct Reader {
    virtual ~Reader() = default;
    virtual uint64_t module_base(const char* name) = 0;   // 0 if unavailable
    virtual bool read(uint64_t address, void* bytes, size_t size) = 0;
};

// One parsed rules file and its session state. Only the frame thread uses it after start().
class Rules {
public:
    using Report = void (*)(const char* id, const char* event, bool earlier, void* user);
    // A bad document returns nullptr and an error. Bad rules or sound metadata are dropped and listed in warnings.
    static std::unique_ptr<Rules> parse(const std::string& json, std::string& error, std::vector<std::string>& warnings);
    ~Rules();

    size_t size() const;
    bool dropped_rules() const;
    const char* game_id() const;
    const std::string& build() const;
    const std::string& list_version() const;
    const std::string& sound_path() const;
    float sound_gain() const;
    const std::string& title(const char* id, const std::string& language) const;
    void start(uint64_t now_ms, uint64_t interval_ms, uint64_t settle_ms);
    void save_loaded(uint64_t now_ms);
    uint64_t quiet_until() const;
    bool due(uint64_t now_ms) const;
    void frame(uint64_t now_ms, Reader& memory, Report report, void* user, const EarnedIds* earned = nullptr);

private:
    struct Impl;
    Rules();
    std::unique_ptr<Impl> impl_;
};

}  // namespace nxrt::ach
