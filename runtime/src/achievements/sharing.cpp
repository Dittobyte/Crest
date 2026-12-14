// SPDX-License-Identifier: GPL-3.0-or-later
#include "sharing.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <utility>

#include <cJSON.h>

#include "nxrt/log.h"

namespace nxrt::ach {
namespace {

constexpr size_t kMaxReportBytes = 8192;
constexpr size_t kMaxReportIds = 200;

bool valid_version(std::string_view version) {
    return !version.empty() && version.size() <= 24 && std::ranges::all_of(version, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               c == '.' || c == '+' || c == '-';
    });
}

bool valid_port(std::string_view port) {
    unsigned value{};
    const auto end = port.data() + port.size();
    const auto result = std::from_chars(port.data(), end, value);
    return result.ec == std::errc{} && result.ptr == end && value > 0 && value <= 65535;
}

bool count(const cJSON* node, uint64_t& value) {
    if (!cJSON_IsNumber(node)) return false;
    const auto n = node->valuedouble;
    // cJSON represents numbers as doubles. Restrict counts to exactly representable integers.
    if (!(n >= 0 && n <= 9007199254740991.0) || std::floor(n) != n) return false;
    value = static_cast<uint64_t>(n);
    return true;
}

std::optional<Counts> parse_counts(const std::string& text) {
    if (json_has_nul(text)) return {};
    const char* end = nullptr;
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> json(
        cJSON_ParseWithLengthOpts(text.c_str(), text.size() + 1, &end, true), cJSON_Delete);
    if (!json || end != text.data() + text.size()) return {};
    Counts counts;
    const auto* earned = cJSON_GetObjectItemCaseSensitive(json.get(), "earned");
    if (!count(cJSON_GetObjectItemCaseSensitive(json.get(), "players"), counts.players) || !cJSON_IsObject(earned))
        return {};
    for (auto* entry = earned->child; entry; entry = entry->next) {
        uint64_t n;
        if (valid_id(entry->string) && count(entry, n) && n <= counts.players) counts.earned.emplace(entry->string, n);
    }
    return counts;
}

std::string report_body(const ReportData& data, const std::string& player, const std::string& version,
                        const std::string& build) {
    if (data.earned.size() > kMaxReportIds) return {};
    std::vector<std::string> ids(data.earned.begin(), data.earned.end());
    std::ranges::sort(ids);
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> json(cJSON_CreateObject(), cJSON_Delete);
    if (!json || !cJSON_AddStringToObject(json.get(), "player", player.c_str()) ||
        !cJSON_AddStringToObject(json.get(), "game", version.c_str()) ||
        !cJSON_AddStringToObject(json.get(), "build", build.c_str()) ||
        !cJSON_AddStringToObject(json.get(), "list", data.list.c_str())) return {};
    auto* earned = cJSON_AddArrayToObject(json.get(), "earned");
    if (!earned) return {};
    for (const auto& id : ids) {
        auto* value = cJSON_CreateString(id.c_str());
        if (!value || !cJSON_AddItemToArray(earned, value)) {
            cJSON_Delete(value);
            return {};
        }
    }
    // cJSON's preallocated serializer can require a few spare bytes past the actual output.
    char buffer[kMaxReportBytes + 6];
    if (!cJSON_PrintPreallocated(json.get(), buffer, sizeof buffer, false) ||
        std::char_traits<char>::length(buffer) > kMaxReportBytes) return {};
    return buffer;
}

}  // namespace

bool valid_service(std::string_view url) {
    if (url.empty() || url.size() > 2048 || url.find_first_of("\\?#@\"<>") != url.npos ||
        std::ranges::any_of(url, [](unsigned char ch) { return ch <= 32 || ch >= 127; })) return false;

    const bool https = url.starts_with("https://");
    if (!https && !url.starts_with("http://")) return false;
    url.remove_prefix(https ? 8 : 7);
    const auto authority = url.substr(0, url.find('/'));
    auto host = authority;
    std::string_view port;
    if (authority.starts_with('[')) {
        const auto close = authority.find(']');
        if (!https || close == authority.npos || close <= 1) return false;
        host = authority.substr(0, close + 1);
    } else {
        host = authority.substr(0, authority.find(':'));
    }
    if (authority.size() > host.size()) {
        if (authority[host.size()] != ':') return false;
        port = authority.substr(host.size() + 1);
        if (!valid_port(port)) return false;
    }
    if (!https) return (host == "127.0.0.1" || host == "localhost") && !port.empty();
    if (host.starts_with('[')) {
        return std::ranges::all_of(host.substr(1, host.size() - 2), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') ||
                   c == ':' || c == '.';
        });
    }
    return !host.empty() && std::ranges::all_of(host, [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
               c == '-' || c == '.';
    });
}

ShareNotice::ShareNotice(const std::filesystem::path& folder) {
    std::error_code ec;
    allowed_ = std::filesystem::is_regular_file(folder / "share-notice", ec);
}

void ShareNotice::shown(uint64_t now) {
    if (pending()) shown_ = now;
}

bool ShareNotice::allow(uint64_t now) const {
    return allowed_ || (shown_ && now >= *shown_ && now - *shown_ >= kNoticeDelayMs);
}

Sharing::Sharing(Http& http, std::filesystem::path folder, std::string service, std::string build, std::string version)
    : http_(http), folder_(std::move(folder)), service_(std::move(service)), build_(std::move(build)),
      version_(std::move(version)) {
    if (!valid_service(service_) || !lower_hex(build_, 40)) service_.clear();
    while (service_.ends_with('/')) service_.pop_back();
}

void Sharing::warn(Failure kind, const char* message) {
    const unsigned bit = 1u << kind;
    if (warned_ & bit) return;
    warned_ |= bit;
    NXLOG_W("ach", "%s", message);
}

DownloadedRules Sharing::fetch() {
    if (service_.empty()) return {};
    auto response = http_.request(service_ + "/api/rules?build=" + build_, nullptr, kHttpLimit);
    if (response.status != 200) {
        warn(Fetch, "achievement rule download unavailable");
        return {};
    }
    std::string error;
    std::vector<std::string> warnings;
    auto parsed = Rules::parse(response.body, error, warnings);
    if (!parsed || !parsed->size() || parsed->dropped_rules() || parsed->build() != build_ ||
        std::string_view(parsed->game_id()) != "crest") {
        warn(Rules, "achievement rule download rejected");
        return {};
    }
    for (const auto& warning : warnings) NXLOG_W("ach", "%s", warning.c_str());
    if (!write_atomic(folder_ / "achievements.json", response.body))
        warn(Cache, "could not write the achievement rule cache");
    return {std::move(parsed), std::move(response.body)};
}

bool Sharing::needs_report(const ReportData& data) const {
    if (service_.empty() || !lower_hex(data.list, 12) ||
        (data.account != "default" && !lower_hex(data.account, 32))) return false;
    const auto sent = sent_.find(data.account);
    return sent == sent_.end() || !(data == sent->second);
}

std::optional<Counts> Sharing::report(uint64_t now, const ReportData& data) {
    if (now < next_report_ || !needs_report(data)) return {};
    next_report_ = now + kReportIntervalMs;
    if (!valid_version(version_)) {
        warn(Payload, "achievement report requires a release version");
        return {};
    }
    if (!notice_saved_) {
        const auto marker = folder_ / "share-notice";
        std::error_code ec;
        if (!std::filesystem::is_regular_file(marker, ec) && !write_atomic(marker, "")) {
            warn(Notice, "could not record the achievement sharing notice");
            return {};
        }
        notice_saved_ = true;
    }
    const auto player = player_id(folder_ / "accounts" / data.account);
    if (player.empty()) {
        warn(Identity, "could not read or create the achievement sharing ID");
        return {};
    }
    const auto body = report_body(data, player, version_, build_);
    if (body.empty()) {
        warn(Payload, "achievement report exceeds the service limits");
        return {};
    }
    const auto response = http_.request(service_ + "/api/report", &body, kHttpLimit);
    if (response.status != 200 && response.status != 429) {
        warn(Report, "achievement report unavailable");
        return {};
    }
    auto counts = parse_counts(response.body);
    if (!counts) {
        warn(Stats, "achievement service returned invalid counts");
        return {};
    }
    // A 429 may not have recorded the report. Keep it due for the next permitted attempt.
    if (response.status == 200) sent_.insert_or_assign(data.account, data);
    if (!write_atomic(folder_ / "shared.tsv", counts->tsv()))
        warn(StatsSave, "could not write the shared achievement counts");
    return counts;
}

}  // namespace nxrt::ach
