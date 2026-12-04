// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)
#include "test_framework.h"
#include "test_platform.h"
#include "../src/services/timezone.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <optional>
#include <string>

NXTEST_GROUP(linux_tz)

namespace {
namespace tz = nxrt::services::tz;
using Rule = std::array<uint8_t, tz::kRuleSize>;

struct TestZone {
    std::optional<std::string> saved;

    TestZone() {
        if (const char* zone = std::getenv("TZ")) saved = zone;
    }

    ~TestZone() {
        if (saved) setenv("TZ", saved->c_str(), 1);
        else unsetenv("TZ");
        tzset();
    }

    bool set(const char* zone) {
        if (setenv("TZ", zone, 1) != 0) return false;
        tzset();
        return true;
    }
};

void check_type(const Rule& rule, time_t at, const char* abbr, int dst, int offset) {
    tz::CalendarTime cal{};
    tz::CalendarAdditionalInfo info{};
    REQUIRE(tz::to_calendar(rule.data(), at, &cal, &info));
    CHECK_EQ(info.tz_name, std::string(abbr));
    CHECK_EQ(info.is_dst, dst);
    CHECK_EQ(info.utc_offset, offset);
}
}  // namespace

NXTEST(vienna_2026_transitions) {
    TestZone zone;
    REQUIRE(zone.set("Europe/Vienna"));
    Rule rule{};
    std::string name;
    REQUIRE(tz::make_host_rule(rule.data(), &name));
    CHECK_EQ(name, std::string("Europe/Vienna"));

    constexpr time_t spring = 1774746000;   // 2026-03-29 01:00 UTC
    constexpr time_t fall = 1792890000;     // 2026-10-25 01:00 UTC
    check_type(rule, spring - 1, "CET", 0, 3600);
    check_type(rule, spring, "CEST", 1, 7200);
    check_type(rule, fall - 1, "CEST", 1, 7200);
    check_type(rule, fall, "CET", 0, 3600);
}

NXTEST(absolute_tzif_path) {
    TestZone zone;
    REQUIRE(zone.set(":/usr/share/zoneinfo/Europe/Vienna"));
    Rule rule{};
    std::string name;
    REQUIRE(tz::make_host_rule(rule.data(), &name));
    CHECK_EQ(name, std::string("Europe/Vienna"));
    check_type(rule, 0, "CET", 0, 3600);
}

NXTEST(utc_and_missing_zone) {
    TestZone zone;
    Rule rule{};
    std::string name;
    REQUIRE(zone.set("UTC"));
    REQUIRE(tz::make_host_rule(rule.data(), &name));
    CHECK_EQ(name, std::string("UTC"));
    check_type(rule, 0, "UTC", 0, 0);

    REQUIRE(zone.set("/crest-test/nonexistent/zone"));
    CHECK(!tz::make_host_rule(rule.data(), &name));
    CHECK_EQ(name, std::string("UTC"));
    Rule utc{};
    tz::make_utc_rule(utc.data());
    CHECK(rule == utc);
}

NXTEST(slim_footer_and_truncated_file) {
    // Both TZif blocks have one standard type and no transitions. Only the footer describes DST.
    constexpr char file[] =
        "TZif2\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
        "\0\0\0\0" "\0\0\0\0" "\0\0\0\0" "\0\0\0\0" "\0\0\0\1" "\0\0\0\4"
        "\xff\xff\xb9\xb0\0\0" "EST\0"
        "TZif2\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
        "\0\0\0\0" "\0\0\0\0" "\0\0\0\0" "\0\0\0\0" "\0\0\0\1" "\0\0\0\4"
        "\xff\xff\xb9\xb0\0\0" "EST\0"
        "\nEST5EDT,M3.2.0,M11.1.0\n";
    const struct Fixture {
        std::string path = nxtest::temp_file("crest-tzif");
        ~Fixture() { if (!path.empty()) unlink(path.c_str()); }
    } fixture;
    REQUIRE(!fixture.path.empty());
    TestZone zone;
    REQUIRE(std::ofstream(fixture.path, std::ios::binary).write(file, sizeof file - 1).good());
    REQUIRE(zone.set(fixture.path.c_str()));

    Rule rule{};
    std::string name;
    REQUIRE(tz::make_host_rule(rule.data(), &name));
    CHECK_EQ(name, std::string("localtime"));
    constexpr time_t spring = 2120108400;   // 2037-03-08 07:00 UTC
    check_type(rule, spring - 1, "EST", 0, -18000);
    check_type(rule, spring, "EDT", 1, -14400);

    REQUIRE(std::ofstream(fixture.path, std::ios::binary).write(file, sizeof file - 2).good());
    CHECK(!tz::make_host_rule(rule.data(), &name));
    CHECK_EQ(name, std::string("UTC"));
}

NXTEST(calendar_matches_glibc) {
    TestZone zone;
    for (const char* name : {"America/New_York", "Australia/Lord_Howe", "Asia/Kolkata"}) {
        REQUIRE(zone.set(name));
        Rule rule{};
        REQUIRE(tz::make_host_rule(rule.data(), nullptr));

        // Every 67 days across 1970..2037, plus the final second of the range.
        constexpr time_t last = 2145916799;
        constexpr time_t stride = 67 * 86400;
        for (time_t at = 0;; at = at + stride < last ? at + stride : last) {
            std::tm host{};
            REQUIRE(localtime_r(&at, &host));
            tz::CalendarTime cal{};
            tz::CalendarAdditionalInfo info{};
            REQUIRE(tz::to_calendar(rule.data(), at, &cal, &info));
            CHECK_MSG(cal.year == host.tm_year + 1900 && cal.month == host.tm_mon + 1 &&
                      cal.day == host.tm_mday && cal.hour == host.tm_hour && cal.minute == host.tm_min &&
                      cal.second == host.tm_sec && info.day_of_week == static_cast<uint32_t>(host.tm_wday) &&
                      info.day_of_year == static_cast<uint32_t>(host.tm_yday) &&
                      info.utc_offset == host.tm_gmtoff && info.is_dst == host.tm_isdst &&
                      std::strncmp(info.tz_name, host.tm_zone, sizeof info.tz_name) == 0,
                      std::string(name) + " at " + std::to_string(at));
            if (at == last) break;
        }
    }
}
#endif
