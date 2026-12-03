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

NXTEST_GROUP(linux_tz_review)

namespace {
namespace tz = nxrt::services::tz;
using Rule = std::array<uint8_t, tz::kRuleSize>;

struct SavedTz {
    const char* const old = getenv("TZ");
    const std::optional<std::string> value = old ? std::optional<std::string>(old) : std::nullopt;
    ~SavedTz() {
        if (value) setenv("TZ", value->c_str(), 1);
        else unsetenv("TZ");
        tzset();
    }
};
}

NXTEST(posix_tz_matches_glibc_at_transitions) {
    const SavedTz saved;
    constexpr time_t spring = 1772953200;   // 2026-03-08 07:00 UTC
    constexpr time_t fall = 1793512800;     // 2026-11-01 06:00 UTC
    for (const char* zone : {"JST-9", "EST5EDT,M3.2.0,M11.1.0", "XST5XDT", "AET-10AEDT,M10.1.0,M4.1.0/3"}) {
        REQUIRE(setenv("TZ", zone, 1) == 0);
        tzset();
        Rule rule{};
        REQUIRE(tz::make_host_rule(rule.data(), nullptr));
        for (const time_t at : {time_t{0}, time_t{953553600}, spring - 1, spring, fall - 1, fall, time_t{2145916799}}) {
            std::tm local{};
            REQUIRE(localtime_r(&at, &local));
            tz::CalendarTime calendar{};
            tz::CalendarAdditionalInfo info{};
            REQUIRE(tz::to_calendar(rule.data(), at, &calendar, &info));
            CHECK_EQ(info.utc_offset, local.tm_gmtoff);
            CHECK_EQ(info.is_dst, local.tm_isdst);
            CHECK(std::strncmp(info.tz_name, local.tm_zone, sizeof info.tz_name) == 0);
        }
    }
}

NXTEST(tzif_validates_footer_past_guest_cutoff) {
    // The second TZif block has a single transition at 2038-01-19, beyond the guest's table.
    constexpr char blocks[] =
        "TZif2\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
        "\0\0\0\0" "\0\0\0\0" "\0\0\0\0" "\0\0\0\0" "\0\0\0\1" "\0\0\0\4"
        "\0\0\0\0\0\0" "UTC\0"
        "TZif2\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
        "\0\0\0\0" "\0\0\0\0" "\0\0\0\0" "\0\0\0\1" "\0\0\0\1" "\0\0\0\4"
        "\0\0\0\0\x7f\xff\xff\xff" "\0" "\0\0\0\0\0\0" "UTC\0";
    const struct Fixture {
        std::string path = nxtest::temp_file("crest-tzif-review");
        ~Fixture() { if (!path.empty()) unlink(path.c_str()); }
    } file;
    REQUIRE(!file.path.empty());
    const SavedTz saved;
    REQUIRE(setenv("TZ", file.path.c_str(), 1) == 0);
    Rule rule{};
    REQUIRE((std::ofstream(file.path, std::ios::binary).write(blocks, sizeof blocks - 1) << "\nUTC0\n").good());
    REQUIRE(tz::make_host_rule(rule.data(), nullptr));
    REQUIRE((std::ofstream(file.path, std::ios::binary).write(blocks, sizeof blocks - 1) << "\nnot-a-rule\n").good());
    CHECK(!tz::make_host_rule(rule.data(), nullptr));
}
#endif
