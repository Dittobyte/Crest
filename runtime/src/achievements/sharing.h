// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <optional>

#include "progress.h"

namespace nxrt::ach {

constexpr size_t kHttpLimit = 512 * 1024;
constexpr uint64_t kReportIntervalMs = 60'000;
constexpr uint64_t kNoticeDelayMs = 10'000;
// The one-time notice before the first report (shown for kNoticeDelayMs).
inline const Notice kShareNotice{"Shared achievements", "Counted without your name",
                                 "Turn off in Crest.ini: [achievements] share = 0", static_cast<uint32_t>(kNoticeDelayMs)};

struct HttpReply {
    unsigned status{};
    std::string body;
};

struct Http {
    virtual ~Http() = default;
    // A body selects POST. The transport must return an empty reply on failure or overflow.
    virtual HttpReply request(const std::string& url, const std::string* body, size_t limit) = 0;
};

std::unique_ptr<Http> system_http();
bool valid_service(std::string_view url);

struct DownloadedRules {
    std::unique_ptr<Rules> rules;
    std::string json;
};

struct ReportData {
    std::string account;
    std::string list;
    EarnedIds earned;
    bool operator==(const ReportData&) const = default;
};

class ShareNotice {
public:
    explicit ShareNotice(const std::filesystem::path& folder);
    bool pending() const { return !allowed_ && !shown_; }
    void shown(uint64_t now);
    bool allow(uint64_t now) const;

private:
    std::optional<uint64_t> shown_;
    bool allowed_{};
};

class Sharing {
public:
    Sharing(Http& http, std::filesystem::path folder, std::string service, std::string build, std::string version);
    DownloadedRules fetch();
    bool needs_report(const ReportData& data) const;
    uint64_t next_report() const { return next_report_; }
    std::optional<Counts> report(uint64_t now, const ReportData& data);

private:
    enum Failure : unsigned { Fetch, Rules, Cache, Notice, Identity, Payload, Report, Stats, StatsSave };
    void warn(Failure kind, const char* message);

    Http& http_;
    std::filesystem::path folder_;
    std::string service_, build_, version_;
    uint64_t next_report_{};
    std::unordered_map<std::string, ReportData> sent_;
    bool notice_saved_{};
    unsigned warned_{};
};

}  // namespace nxrt::ach
