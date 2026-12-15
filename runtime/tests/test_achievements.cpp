// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_framework.h"
#include "test_platform.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <span>
#include <thread>
#include <utility>

#if NXRT_HAVE_LIBOPUS
#include <opus.h>
#endif

#include "nxrt/achievements.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/services.h"
#include "../src/achievements/chime.h"
#include "../src/achievements/sharing.h"
#include "../src/media/nx_opus_file.h"
#include "nxrt/audio_sink.h"

NXTEST_GROUP(achievements)

namespace {
using nxrt::ach::Rules;

constexpr uint64_t kMain = 0x1000, kOther = 0x1020, kTable = 0x1208, kBuckets = 0x1300, kPred = 0x1400;
constexpr uint64_t kNodeA = 0x1500, kNodeB = 0x1540, kNodeC = 0x1580, kValues = 0x1600, kField = 0x1708;
constexpr uint64_t kA = 0x1111111111111111, kB = 0x111111111111111d, kC = 0x2222222222222222;

struct Memory final : nxrt::ach::Reader {
    std::array<uint8_t, 0x1000> data{};
    uint64_t fail_address = 0;
    unsigned reads = 0;

    uint64_t module_base(const char* name) override {
        if (std::strcmp(name, "main") == 0) return kMain;
        if (std::strcmp(name, "test_module") == 0) return kOther;
        return 0;
    }

    bool read(uint64_t a, void* dest, size_t n) override {
        ++reads;
        if (a == fail_address || a < kMain || a - kMain > data.size() || n > data.size() - (a - kMain)) return false;
        std::memcpy(dest, &data[a - kMain], n);
        return true;
    }

    void put(uint64_t a, uint64_t v, unsigned n = 8) {
        for (unsigned i = 0; i < n; ++i) data.at(a - kMain + i) = static_cast<uint8_t>(v >> (8 * i));
    }

    explicit Memory(unsigned count = 4) {
        put(kMain + 0x40, 0x1100);
        put(0x1110, 0x1200);
        put(kTable + 8, kBuckets);
        put(kTable + 16, count);
        if (count) put(kBuckets + (kA % count) * 8, kPred);
        put(kPred, kNodeA);
        put(kNodeA, kNodeB);
        put(kNodeA + 8, kA);
        put(kNodeA + 16, kA);
        put(kNodeA + 24, kValues);
        put(kValues + 32, 0x12345678, 4);
        put(kNodeB, kNodeC);
        put(kNodeB + 8, kB);
        put(kNodeB + 16, kB);
        put(kNodeB + 24, kValues + 8);
        put(kValues + 40, 9, 4);
        put(kNodeC + 8, kC);   // next bucket's first node
        put(kNodeC + 16, kC);
        put(kOther + 0x60, 0x1700);
        put(kField, 0xfedcba98, 4);
        put(kMain + 0x98, 0x1234, 2);
        put(kMain + 0xa0, 0x89, 1);
        put(kMain + 0xa8, 0x20000000000001);
    }
};

std::string json(std::string_view rules) {
    return std::string(R"({
        "format": "crest-achievement-rules/1",
        "reader": {
            "registry": {
                "kind": "u64_hash_map",
                "table": {"module":"main","offset":"0x40","path":[16,"0x8"]},
                "buckets":"0x8","bucket_count":16,"node_next":0,"node_hash":8,
                "node_key":"0x10","node_value_ptr":24,"value_offset":"0x20","value_size":4
            },
            "fields": {
                "test_a": {"module":"test_module","offset":96,"path":["0x8"],"size":4},
                "test_b": {"module":"main","offset":"0x98","path":[],"size":2},
                "test_c": {"module":"main","offset":"0xa0","path":[],"size":1},
                "test_d": {"module":"main","offset":"0xa8","path":[],"size":8},
                "test_overflow": {"module":"main","offset":18446744073709551615,"path":[],"size":4}
            }
        },
        "rules":[)") + std::string(rules) + "]}";
}

struct Events {
    struct Event {
        std::string id, event;
        bool earlier;
        bool operator==(const Event&) const = default;
    };
    std::vector<Event> seen;

    void frame(Rules& rules, uint64_t now, Memory& mem) {
        rules.frame(now, mem, [](const char* id, const char* event, bool earlier, void* user) {
            static_cast<Events*>(user)->seen.push_back({id, event, earlier});
        }, this);
    }

    void expect(std::initializer_list<Event> wanted) {
        CHECK(seen == std::vector<Event>(wanted));
        seen.clear();
    }
};

std::unique_ptr<Rules> parse(std::string_view entries) {
    std::string error;
    std::vector<std::string> warnings;
    auto r = Rules::parse(json(entries), error, warnings);
    CHECK_MSG(error.empty(), error);
    CHECK(warnings.empty());
    return r;
}

}  // namespace

NXTEST(registry_chain_hit_miss_and_bucket_boundary) {
    auto r = parse(R"(
        {"id":"a","event":"test_a","expr":{"op":"==","lhs":{"op":"var","key":"1111111111111111","name":"ignore_123"},"rhs":305419896}},
        {"id":"b","event":"test_b","expr":{"op":"==","lhs":{"op":"var","key":"111111111111111D"},"rhs":9}},
        {"id":"c","event":"test_c","expr":{"op":"not","arg":{"op":"var","key":"2222222222222222"}}},
        {"id":"d","event":"test_d","expr":{"op":"not","arg":{"op":"var","key":"1111111111111129"}}}
    )");
    REQUIRE(r);
    CHECK_EQ(r->size(), 4u);
    CHECK_EQ(std::string(r->game_id()), "crest");
    for (unsigned count : {3, 4}) {
        Memory mem(count);
        Events out;
        r->start(0, 1, 0);
        out.frame(*r, 0, mem);
        out.expect({{"a", "test_a", false}, {"b", "test_b", false}, {"c", "test_c", false}, {"d", "test_d", false}});

        // A matching hash without a matching key can't return a value.
        r->start(0, 1, 0);
        mem.put(kNodeA + 16, kB);
        out.frame(*r, 0, mem);
        out.expect({{"b", "test_b", false}, {"c", "test_c", false}, {"d", "test_d", false}});
    }
    Memory empty(0);
    empty.put(kTable + 8, 0);
    Events out;
    r->start(0, 1, 0);
    out.frame(*r, 0, empty);
    out.expect({{"c", "test_c", false}, {"d", "test_d", false}});
}

NXTEST(expressions_paths_widths_and_exact_signed_integers) {
    auto r = parse(R"(
        {"id":"a","event":"test_a","expr":{"op":"&","args":[
            {"op":">","lhs":{"op":"field","name":"test_a"},"rhs":1},
            {"op":"==","lhs":{"op":"field","name":"test_b"},"rhs":4660},
            {"op":">=","lhs":{"op":"field","name":"test_c"},"rhs":137},
            {"op":"!=","lhs":{"op":"field","name":"test_d"},"rhs":9007199254740992},
            {"op":"<=","lhs":{"op":"int","value":-9223372036854775808},"rhs":-9223372036854775808},
            {"op":"<","lhs":{"op":"int","value":-1},"rhs":0},
            {"op":"!=","lhs":{"op":"int","value":9223372036854775807},"rhs":9223372036854775806},
            {"op":"==","lhs":{"op":"count","args":[{"op":"int","value":-1},{"op":"int","value":0},{"op":"int","value":5}]},"rhs":2},
            {"op":"|","args":[{"op":"int","value":0},{"op":"int","value":2},{"op":"int","value":0}]},
            {"op":"not","arg":{"op":"&","args":[{"op":"int","value":1},{"op":"int","value":0}]}},
            {"op":"not","arg":{"op":"|","args":[{"op":"int","value":0},{"op":"int","value":0}]}}
        ]}},
        {"id":"b","event":"test_b","expr":{"op":"not","arg":{"op":"field","name":"test_overflow"}}}
    )");
    REQUIRE(r);
    Memory mem;
    Events out;
    r->start(0, 1, 0);
    out.frame(*r, 0, mem);
    out.expect({{"a", "test_a", false}});
    CHECK_EQ(mem.reads, 5u);   // one pointer hop and four values, no copy at the overflowing offset
}

NXTEST(edges_interval_settle_and_meta_latch) {
    auto r = parse(R"(
        {"id":"meta","event":"test_meta","meta":true,"expr":{"op":"ach","id":"a"}},
        {"id":"a","event":"test_a","meta":false,"expr":{"op":"field","name":"test_c"}},
        {"id":"missing","event":"test_missing","meta":true,"expr":{"op":"ach","id":"not_in_file"}}
    )");
    REQUIRE(r);
    Memory mem;
    Events out;
    r->start(100, 10, 20);
    out.frame(*r, 100, mem);
    out.expect({{"a", "test_a", true}, {"meta", "test_meta", true}});
    mem.put(kMain + 0xa0, 0, 1);
    out.frame(*r, 109, mem);
    CHECK_EQ(mem.reads, 1u);
    out.frame(*r, 110, mem);
    out.expect({});
    mem.put(kMain + 0xa0, 1, 1);
    out.frame(*r, 120, mem);
    out.expect({{"a", "test_a", false}});   // exactly at quiet_until is live

    r->save_loaded(124);
    out.frame(*r, 130, mem);
    out.expect({});   // a save notification doesn't reset the edge or fired latch
    mem.put(kMain + 0xa0, 0, 1);
    out.frame(*r, 140, mem);
    mem.put(kMain + 0xa0, 1, 1);
    r->save_loaded(141);
    out.frame(*r, 150, mem);
    out.expect({{"a", "test_a", true}});
}

NXTEST(unknown_preserves_edges_and_is_not_false_or_absent) {
    auto r = parse(R"(
        {"id":"a","event":"test_a","expr":{"op":"field","name":"test_a"}},
        {"id":"b","event":"test_b","expr":{"op":"|","args":[{"op":"int","value":1},{"op":"field","name":"test_a"}]}},
        {"id":"c","event":"test_c","expr":{"op":"not","arg":{"op":"var","key":"1111111111111129"}}}
    )");
    REQUIRE(r);
    Memory mem;
    Events out;
    r->start(0, 1, 0);
    mem.put(kOther + 0x60, 0);
    mem.put(kNodeB, kNodeA);  // cyclic chain never proves an absence
    out.frame(*r, 0, mem);
    out.expect({});
    mem.put(kOther + 0x60, 0x1700);
    mem.put(kNodeB, kNodeC);
    out.frame(*r, 1, mem);
    out.expect({{"a", "test_a", false}, {"b", "test_b", false}, {"c", "test_c", false}});
    mem.fail_address = kField;
    mem.put(kPred, 0xffffffffffffffffull);
    out.frame(*r, 2, mem);
    out.expect({});
    mem.fail_address = 0;
    mem.put(kPred, kNodeA);
    out.frame(*r, 3, mem);
    out.expect({});   // no falling edge on failed reads
    mem.put(kField, 0, 4);
    out.frame(*r, 4, mem);
    mem.put(kField, 1, 4);
    out.frame(*r, 5, mem);
    out.expect({{"a", "test_a", false}});
}

NXTEST(invalid_documents_and_rules) {
    std::string error;
    std::vector<std::string> warnings;
    for (const auto& text : {std::string("{"), json("") + "x", std::string("{}"),
                             std::string(R"({"format":"crest-achievement-rules/1","rules":[]})"),
                             json(R"({"id":"a","expr":{"op":"int","value":01}})")}) {
        CHECK(!Rules::parse(text, error, warnings));
        CHECK(!error.empty());
    }
    auto text = json(R"(
        {"id":"bad1","event":"test_bad","expr":{"op":"unknown"}},
        {"id":"bad2","event":"test_bad","expr":{"op":"field","name":"not_in_file"}},
        {"id":"bad3","event":"test_bad","expr":{"op":"int","value":9223372036854775808}},
        {"id":"bad4","event":"test_bad","expr":{"op":"int","value":1.5}},
        {"id":"bad5","event":"test_bad","expr":{"op":"var","key":"0x1111"}},
        {"id":"bad6","event":"test_bad","meta":1,"expr":{"op":"int","value":1}},
        {"id":"a","event":"test_a","expr":{"op":"int","value":1}},
        {"id":"a","event":"test_bad","expr":{"op":"int","value":1}}
    )");
    text.insert(1, R"("game_id":"test_game",)");
    auto r = Rules::parse(text, error, warnings);
    REQUIRE(r);
    CHECK(error.empty());
    CHECK_EQ(r->size(), 1u);
    CHECK_EQ(warnings.size(), 7u);
    CHECK_EQ(std::string(r->game_id()), "test_game");
    Memory mem;
    Events out;
    r->start(0, 1, 0);
    out.frame(*r, 0, mem);
    out.expect({{"a", "test_a", false}});
}

namespace {
using namespace nxrt::ach;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr char kBuild[] = "0123456789abcdef0123456789abcdef01234567";
constexpr char kList[] = "abcdef123456";
constexpr char kService[] = "https://example.test/ach";
constexpr char kVersion[] = "1.2.3-beta";
constexpr char kStarter[] =
    R"({"id":"starter","event":"test_starter","title":"First step","desc":"Text","spoiler":true,"points":5,"cat":"example","i18n":{"de":{"title":"Erster Schritt","desc":"Text"}},"expr":{"op":"int","value":1}})";
constexpr char kMeta[] =
    R"({"id":"bonus","event":"test_bonus","title":"Bonus","meta":true,"expr":{"op":"ach","id":"starter"}})";

std::string v2(std::string_view entries, std::string_view build = kBuild) {
    auto text = json(entries);
    text[text.find("rules/1") + 6] = '2';
    text.insert(1, R"("game_id":"crest","build":")" + std::string(build) + R"(","list_version":")" + kList + "\",");
    return text;
}

std::string with_sound(std::string text, std::string_view sound) {
    return text.insert(1, std::string(R"("sound":)") + std::string(sound) + ",");
}

struct Scratch {
    fs::path run = fs::absolute("ach-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path folder = run / "achievements";
    fs::path previous = fs::current_path();

    ~Scratch() {
        nxrt::ach::shutdown();
        fs::current_path(previous);
        std::error_code ec;
        fs::remove_all(run, ec);
    }

    void new_run() {
        fs::create_directories(run);
        fs::current_path(run);
    }
};

struct ConfigScope {
    explicit ConfigScope(const char* ini) { nxrt::config_load_string(ini); }
    ~ConfigScope() { nxrt::config_clear(); }
};

struct EnvScope {
    const char* key;
    std::string previous;
    EnvScope(const char* name, const char* value) : key(name) {
        if (const char* old = std::getenv(key)) previous = old;
        NXTEST_SETENV(key, value);
    }
    ~EnvScope() { NXTEST_SETENV(key, previous.c_str()); }
};

struct FakeHttp : Http {
    HttpReply get, post;
    std::vector<std::string> urls, bodies;

    HttpReply request(const std::string& url, const std::string* body, size_t limit) override {
        CHECK_EQ(limit, kHttpLimit);
        urls.push_back(url);
        if (!body) return get;
        bodies.push_back(*body);
        return post;
    }
};

bool pump_until(const std::function<bool()>& ready, std::chrono::milliseconds timeout) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    do {
        nxrt::ach::frame();
        if (ready()) return true;
        std::this_thread::sleep_for(2ms);
    } while (std::chrono::steady_clock::now() < end);
    return false;
}

}  // namespace

NXTEST(v2_metadata_and_v1_title_fallback) {
    std::string error;
    std::vector<std::string> warnings;
    auto r = Rules::parse(v2(kStarter), error, warnings);
    REQUIRE(r && warnings.empty());
    CHECK_EQ(r->build(), kBuild);
    CHECK_EQ(r->list_version(), kList);
    CHECK_EQ(r->title("starter", "de"), "Erster Schritt");
    CHECK_EQ(r->title("starter", "de-AT"), "Erster Schritt");   // a region code falls back to its primary subtag
    CHECK_EQ(r->title("starter", "en"), "First step");
    CHECK(!Rules::parse(v2(kStarter, "ABC"), error, warnings));
    CHECK(!Rules::parse(v2(kStarter, std::string(kBuild) + R"(\u0000extra)"), error, warnings));

    r = Rules::parse(json(kStarter), error, warnings);
    REQUIRE(r && warnings.empty());
    CHECK_EQ(r->title("starter", "de"), "starter");
}

NXTEST(rules_sound_metadata) {
    std::string error;
    std::vector<std::string> warnings;
    const auto parse_sound = [&](std::string_view sound) {
        return Rules::parse(with_sound(v2(kStarter), sound), error, warnings);
    };
    auto rules = Rules::parse(v2(kStarter), error, warnings);
    REQUIRE(rules && error.empty() && warnings.empty());
    CHECK(rules->sound_path().empty());
    CHECK_EQ(rules->sound_gain(), 1.0f);

    rules = parse_sound(R"({"romfs":"/Sound/test.opus","gain":0.8})");
    REQUIRE(rules && error.empty() && warnings.empty());
    CHECK_EQ(rules->sound_path(), "/Sound/test.opus");
    CHECK_EQ(rules->sound_gain(), 0.8f);
    rules = parse_sound(R"({"romfs":"/Sound/test.opus"})");
    REQUIRE(rules && warnings.empty());
    CHECK_EQ(rules->sound_gain(), 1.0f);
    for (const char* gain : {"0", "2"}) {
        rules = parse_sound(std::string(R"({"romfs":"/Sound/test.opus","gain":)") + gain + "}");
        REQUIRE(rules && warnings.empty());
        CHECK_EQ(rules->sound_gain(), gain[0] - '0');
    }

    for (const char* sound : {"null", "[]", "{}", R"({"romfs":3})", R"({"romfs":""})", R"({"romfs":"/"})",
                              R"({"romfs":"Sound/test.opus"})", R"({"romfs":"/Sound/../test.opus"})",
                              R"({"romfs":"/Sound/test.opus","gain":"0.8"})",
                              R"({"romfs":"/Sound/test.opus","gain":-0.1})", R"({"romfs":"/Sound/test.opus","gain":2.1})",
                              R"({"romfs":"/Sound/test.opus","gain":1e999})"}) {
        rules = parse_sound(sound);
        REQUIRE(rules && error.empty());
        CHECK_EQ(rules->size(), 1u);
        CHECK(rules->sound_path().empty());
        CHECK_EQ(warnings.size(), 1u);
    }
    CHECK(!parse_sound(R"({"romfs":"/Sound/test.opus\u0000more"})"));   // an escaped NUL anywhere still rejects the document
}

NXTEST(earned_append_reload_account_switch_and_persistent_meta) {
    Scratch disk;
    Progress progress(disk.folder);
    const auto key = account_key(1, 0xabcdef);
    CHECK_EQ(key, "00000000000000010000000000abcdef");
    CHECK_EQ(account_key(0, 0), "default");

    REQUIRE(progress.select("default"));
    Progress concurrent(disk.folder);
    REQUIRE(concurrent.select("default"));
    CHECK_EQ(progress.earn("starter", 123), Progress::Earn::Added);
    CHECK_EQ(progress.earn("starter", 124), Progress::Earn::Known);
    CHECK_EQ(concurrent.earn("starter", 124), Progress::Earn::Known);
    const auto file = disk.folder / "accounts/default/earned.tsv";
    const auto contents = read_file(file, 1024);
    REQUIRE(contents);
    CHECK_EQ(*contents, "# id\tunix time\nstarter\t123\n");

    REQUIRE(progress.select(key));
    CHECK(progress.earned().empty());
    CHECK_EQ(progress.earn("different", 125), Progress::Earn::Added);
    CHECK(fs::is_regular_file(disk.folder / "accounts" / key / "earned.tsv"));
    REQUIRE(progress.select("default"));
    CHECK(progress.earned() == EarnedIds{"starter"});

    Progress reopened(disk.folder);
    REQUIRE(reopened.select("default"));
    CHECK(reopened.earned() == EarnedIds{"starter"});
    auto r = parse(kMeta);
    REQUIRE(r);
    Memory mem;
    Events out;
    r->start(0, 1, 0);
    r->frame(0, mem, [](const char* id, const char* event, bool earlier, void* user) {
        static_cast<Events*>(user)->seen.push_back({id, event, earlier});
    }, &out, &reopened.earned());
    out.expect({{"bonus", "test_bonus", false}});
}

NXTEST(overlay_live_save_batch_and_single_save) {
    Scratch disk;
    disk.new_run();
    const auto text = v2(std::string(kStarter) + "," + kMeta);
    REQUIRE(write_atomic(disk.run / "test-rules.json", text));
    REQUIRE(write_atomic(disk.folder / "shared.tsv", "players\t20\nstarter\t5\n"));
    {
        ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 0\n[gfx]\nui_language = de\n");
        nxrt::ach::init(kVersion);
        CHECK(pump_until([] { return !overlay_notice().empty(); }, 500ms));
        CHECK_EQ(overlay_notice().text(), "Achievement unlocked: Erster Schritt, 25% of players have it");
        nxrt::ach::shutdown();
    }
    const auto earned = disk.folder / "accounts/default/earned.tsv";
    REQUIRE(fs::remove(earned));
    {
        // ui_language left at auto: titles follow the game's language ([system] language).
        ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 0\n[system]\nlanguage = German\n[title]\nsupported_languages = AmericanEnglish,German\n");
        nxrt::services::profile_reload();
        nxrt::ach::init(kVersion);
        CHECK(pump_until([] { return !overlay_notice().empty(); }, 500ms));
        CHECK_EQ(overlay_notice().text(), "Achievement unlocked: Erster Schritt, 25% of players have it");
        nxrt::ach::shutdown();
    }
    nxrt::services::profile_reload();
    REQUIRE(fs::remove(earned));
    {
        ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 30\n");
        nxrt::ach::init(kVersion);
        nxrt::ach::frame();
        CHECK(overlay_notice().empty());
        CHECK(pump_until([] { return !overlay_notice().empty(); }, 500ms));
        CHECK_EQ(overlay_notice().text(), "From your save: 2 achievements");
        nxrt::ach::shutdown();
    }
    REQUIRE(fs::remove(earned));
    REQUIRE(write_atomic(disk.run / "test-rules.json", v2(kStarter)));
    {
        // English pinned: with ui_language auto the title follows the game's language, which otherwise comes from the host locale.
        ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 30\n[system]\nlanguage = AmericanEnglish\n");
        nxrt::services::profile_reload();
        nxrt::ach::init(kVersion);
        nxrt::ach::frame();
        CHECK(pump_until([] { return !overlay_notice().empty(); }, 500ms));
        CHECK_EQ(overlay_notice().text(), "From your save: First step");
        nxrt::ach::shutdown();
    }
    nxrt::services::profile_reload();
    REQUIRE(fs::remove(earned));
    {
        ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 0\nmessages = 0\n");
        nxrt::ach::init(kVersion);
        nxrt::ach::frame();
        CHECK(overlay_notice().empty());
        CHECK(fs::is_regular_file(earned));
    }
}

constexpr char kRecord[] =
    R"({"id":"rec","title":"Things done","cat":"World","spoiler":true,"tiers":[10,20,50],"value":{"op":"var","key":"1111111111111111"},"i18n":{"de":{"title":"Erledigtes"}}})";

std::string with_records(std::string text, std::string_view records) {
    return text.insert(1, "\"records\":" + std::string(records) + ",");
}

NXTEST(list_targets_records_and_values) {
    const auto rules = v2(std::string(kStarter) +
        R"(,{"id":"ten","event":"e","title":"Ten","desc":"Do ten.","cat":"example","expr":{"op":">=","lhs":{"op":"var","key":"1111111111111111"},"rhs":10}})"
        R"(,{"id":"more","event":"e","expr":{"op":">","lhs":{"op":"count","args":[{"op":"var","key":"1111111111111111"},{"op":"int","value":1}]},"rhs":1}})"
        R"(,{"id":"once","event":"e","expr":{"op":">=","lhs":{"op":"var","key":"1111111111111111"},"rhs":1}})");
    std::string error;
    std::vector<std::string> warnings;
    auto r = Rules::parse(with_records(rules, "[" + std::string(kRecord) + "]"), error, warnings);
    REQUIRE(r && warnings.empty());
    CHECK_EQ(r->size(), size_t{4});
    const auto list = r->list("de-AT");
    REQUIRE(list.size() == 5);
    CHECK_EQ(list[0].title, "Erster Schritt");
    CHECK(list[0].spoiler && !list[0].record && list[0].target == 0);
    CHECK_EQ(list[1].desc, "Do ten.");
    CHECK_EQ(list[1].category, "example");
    CHECK_EQ(list[1].target, uint64_t{10});
    CHECK_EQ(list[2].target, uint64_t{2});
    CHECK_EQ(list[3].target, uint64_t{0});   // one of one is done or open
    CHECK_EQ(list[4].title, "Erledigtes");
    CHECK(list[4].record && list[4].spoiler && list[4].tiers == std::vector<uint64_t>({10, 20, 50}));
    const auto english = r->list("en");
    CHECK_EQ(english[4].title, "Things done");

    Memory mem;
    r->start(0, 1, 0);
    Events out;
    r->frame(0, mem, [](const char*, const char*, bool, void*) {}, &out);
    const auto values = r->values(mem, nullptr);
    REQUIRE(values.size() == 5);
    CHECK(!values[0] && values[1] && values[4] && *values[1] == *values[4] && *values[4] != 0);
    CHECK(values[2] == std::optional<uint64_t>(2));
    CHECK(!values[3]);
}

NXTEST(bad_records_leave_the_rules_alone) {
    const auto parse_records = [](std::string_view records, size_t warned, size_t kept) {
        std::string error;
        std::vector<std::string> warnings;
        auto r = Rules::parse(with_records(v2(kStarter), records), error, warnings);
        REQUIRE(r);
        CHECK_EQ(r->size(), size_t{1});
        CHECK(!r->dropped_rules());
        CHECK_EQ(warnings.size(), warned);
        CHECK_EQ(r->list("en").size(), 1 + kept);
    };
    const std::string good = kRecord;
    const auto changed = [&](std::string_view from, std::string_view to) {
        auto text = good;
        return "[" + text.replace(text.find(from), from.size(), to) + "]";
    };
    parse_records("{}", 1, 0);
    parse_records("[" + good + "," + good + "]", 1, 1);
    parse_records(changed("\"rec\"", "\"starter\""), 1, 0);
    parse_records(changed("[10,20,50]", "[]"), 1, 0);
    parse_records(changed("[10,20,50]", "[10,10]"), 1, 0);
    parse_records(changed("[10,20,50]", "[0,10]"), 1, 0);
    parse_records(changed("[10,20,50]", "[10.5]"), 1, 0);
    parse_records(changed("\"op\":\"var\"", "\"op\":\"nope\""), 1, 0);
}

NXTEST(tallies_round_trip_and_bad_lines) {
    const Tallies tallies{{"b", {3, 12}}, {"a", {0, 5}}};
    CHECK_EQ(tallies_tsv(tallies), "# id\tcurrent\tbest\na\t0\t5\nb\t3\t12\n");
    CHECK(tallies_from_tsv(tallies_tsv(tallies)) == tallies);
    CHECK(tallies_from_tsv("a\t1\nb\tx\t2\nc\t7\t3\r\nd\t1\t2\t3\n\t1\t1") == Tallies({{"c", {7, 7}}}));
}

NXTEST(tracker_from_shipped_rules_keeps_the_best_value) {
    Scratch disk;
    disk.new_run();
    CHECK(!has_tracker() && !tracker());
    // The value is a literal here: a list entry counts what the rules say, wherever it comes from.
    const auto rules = [](int value) {
        return with_records(v2(kStarter), R"([{"id":"rec","title":"Things done","tiers":[10,20,50],"value":{"op":"int","value":)" +
                            std::to_string(value) + "}}]");
    };
    const auto file = disk.folder / "accounts/default/progress.tsv";
    const auto record = [] {
        const auto list = tracker();
        return list && list->size() == 2 ? list->back() : TrackerEntry{};
    };
    const auto play = [&](int value, uint64_t current, uint64_t best, uint32_t tiers, uint64_t target) {
        REQUIRE(write_atomic(disk.run / "data/achievements.json", rules(value)));
        ConfigScope ini("[achievements]\nsettle_ms = 0\ninterval_ms = 1\nmessages = 0\n[system]\nlanguage = AmericanEnglish\n");
        nxrt::services::profile_reload();
        nxrt::ach::init(kVersion);
        CHECK(has_tracker());
        CHECK(pump_until([&] { const auto r = record(); return r.current == current && r.best == best; }, 500ms));
        const auto r = record();
        CHECK(r.record && !r.done);
        CHECK_EQ(r.tiers, 3u);
        CHECK_EQ(r.tiers_done, tiers);
        CHECK_EQ(r.target, target);
        CHECK(tracker()->front().done);
        nxrt::ach::shutdown();   // writes what is left
        CHECK(!has_tracker());
        const auto text = read_file(file, 1024);
        REQUIRE(text);
        CHECK_EQ(*text, "# id\tcurrent\tbest\nrec\t" + std::to_string(current) + "\t" + std::to_string(best) + "\n");
    };
    play(25, 25, 25, 2, 50);
    play(4, 4, 25, 2, 50);    // an older save: the bar follows it, the tiers stay
    play(0, 4, 25, 2, 50);    // no save loaded: nothing is overwritten with zeros
    nxrt::services::profile_reload();
}

NXTEST(negative_values_count_as_zero) {
    std::string error;
    std::vector<std::string> warnings;
    auto r = Rules::parse(with_records(v2(kStarter), R"([{"id":"rec","title":"Things","tiers":[10],"value":{"op":"int","value":-1}}])"), error, warnings);
    REQUIRE(r && warnings.empty());
    Memory mem;
    CHECK(r->values(mem, nullptr).back() == std::optional<uint64_t>(0));
}

NXTEST(rules_for_another_build_leave_room_for_the_other_file) {
    const std::string other_build(40, 'f');
    const auto titled = [](std::string_view build, std::string_view title) {
        return with_records(v2(kStarter, build), R"([{"id":"rec","title":")" + std::string(title) + R"(","tiers":[10],"value":{"op":"int","value":3}}])");
    };
    const auto title = [] {
        const auto list = tracker();
        return list ? list->back().title : std::string("none");
    };
    ConfigScope ini("[achievements]\nrules =\nsettle_ms = 0\ninterval_ms = 1\nmessages = 0\n[system]\nlanguage = AmericanEnglish\n");
    nxrt::services::profile_reload();
    {
        Scratch disk;
        disk.new_run();
        REQUIRE(write_atomic(disk.run / "data/achievements.json", titled(kBuild, "shipped")));
        REQUIRE(write_atomic(disk.folder / "achievements.json", titled(kBuild, "own")));
        nxrt::ach::init(kVersion);
        main_loaded(kBuild);
        CHECK_EQ(title(), "shipped");   // also: an empty rules key means no override
        nxrt::ach::shutdown();
    }
    {
        Scratch disk;
        disk.new_run();
        REQUIRE(write_atomic(disk.run / "data/achievements.json", titled(other_build, "shipped")));
        REQUIRE(write_atomic(disk.folder / "achievements.json", titled(kBuild, "own")));
        nxrt::ach::init(kVersion);
        main_loaded(kBuild);
        CHECK_EQ(title(), "own");
        nxrt::ach::shutdown();
        REQUIRE(write_atomic(disk.folder / "achievements.json", titled(other_build, "own")));
        nxrt::ach::init(kVersion);
        main_loaded(kBuild);
        CHECK(!has_tracker());
        nxrt::ach::shutdown();
    }
    nxrt::services::profile_reload();
}

NXTEST(progress_file_is_merged_and_never_replaced_unread) {
    Scratch disk;
    disk.new_run();
    REQUIRE(write_atomic(disk.run / "data/achievements.json",
                         with_records(v2(kStarter), R"([{"id":"rec","title":"Things","tiers":[10],"value":{"op":"int","value":3}}])")));
    ConfigScope ini("[achievements]\nsettle_ms = 0\ninterval_ms = 1\nmessages = 0\n[system]\nlanguage = AmericanEnglish\n");
    nxrt::services::profile_reload();
    const auto file = disk.folder / "accounts/default/progress.tsv";
    const auto best = [] {
        const auto list = tracker();
        return list ? list->back().best : 0;
    };
    // There, but refused (too large): nothing is counted and nothing replaces it.
    const std::string unreadable(5u << 20, '#');
    REQUIRE(write_atomic(file, unreadable));
    nxrt::ach::init(kVersion);
    CHECK(!pump_until([&] { return best() != 0; }, 100ms));
    CHECK_EQ(fs::file_size(file), unreadable.size());
    // Readable again in the same run. Another game writes its own values before ours are saved.
    REQUIRE(write_atomic(file, "# id\tcurrent\tbest\nold\t2\t9\nrec\t1\t5\n"));
    CHECK(pump_until([&] { return best() == 5; }, 500ms));
    REQUIRE(write_atomic(file, "# id\tcurrent\tbest\nnew\t1\t1\nold\t2\t9\nrec\t1\t8\n"));
    nxrt::ach::shutdown();
    const auto text = read_file(file, 1024);
    REQUIRE(text);
    const auto stored = tallies_from_tsv(*text);
    CHECK(stored.contains("old") && stored.at("old").best == 9);
    CHECK(stored.contains("rec") && stored.at("rec").best >= 5);
    nxrt::services::profile_reload();
}

NXTEST(service_fetch_cache_and_refuses_mismatched_build) {
    Scratch disk;
    FakeHttp http;
    Sharing service(http, disk.folder, kService, kBuild, kVersion);
    const auto cache = disk.folder / "achievements.json";
    const auto old = v2(kMeta);
    REQUIRE(write_atomic(cache, old));
    http.get = {200, v2(kStarter, std::string(40, '1'))};
    CHECK(!service.fetch().rules);
    CHECK(read_file(cache, kRulesFileLimit) == old);
    http.get = {404, "{}"};
    CHECK(!service.fetch().rules);
    CHECK(read_file(cache, kRulesFileLimit) == old);

    http.get = {200, with_sound(v2(kStarter), R"({"romfs":"/Sound/test.opus"})")};
    auto downloaded = service.fetch();
    REQUIRE(downloaded.rules);
    CHECK_EQ(downloaded.rules->sound_path(), "/Sound/test.opus");
    CHECK(read_file(cache, kRulesFileLimit) == http.get.body);
    CHECK_EQ(http.urls.back(), std::string(kService) + "/api/rules?build=" + kBuild);
    CHECK(std::distance(fs::directory_iterator(disk.folder), fs::directory_iterator{}) == 1);

    http.get = {200, with_sound(v2(kStarter), R"({"romfs":"test.opus"})")};
    downloaded = service.fetch();
    REQUIRE(downloaded.rules);
    CHECK(downloaded.rules->sound_path().empty());
    CHECK(read_file(cache, kRulesFileLimit) == http.get.body);
    const auto accepted = http.get.body;
    http.get = {200, v2(std::string(kStarter) + R"(,{"id":"invalid"})")};
    CHECK(!service.fetch().rules);
    CHECK(read_file(cache, kRulesFileLimit) == accepted);

    auto legacy = json(kStarter);
    legacy.insert(1, R"("build":")" + std::string(kBuild) + "\",");
    http.get = {200, legacy};
    REQUIRE(service.fetch().rules);
    CHECK(read_file(cache, kRulesFileLimit) == legacy);
}

NXTEST(notice_delay_report_throttle_retry_and_payload) {
    Scratch disk;
    FakeHttp http;
    Sharing service(http, disk.folder, kService, kBuild, kVersion);
    ShareNotice notice(disk.folder);
    ReportData data{account_key(12, 34), kList, {}};
    const auto marker = disk.folder / "share-notice";
    const auto identity = disk.folder / "accounts" / data.account / "player.id";
    REQUIRE(notice.pending());
    CHECK(!notice.allow(999'999));
    notice.shown(1000);
    CHECK(!notice.pending());

    http.post = {200, R"({"players":20,"earned":{"starter":5}})"};
    const auto tick = [&](uint64_t time) {
        return notice.allow(time) ? service.report(time, data) : std::optional<Counts>{};
    };
    CHECK(!tick(10'999));
    CHECK(http.urls.empty());
    CHECK(!fs::exists(marker) && !fs::exists(identity));
    auto counts = tick(11'000);
    REQUIRE(counts);
    CHECK(fs::is_regular_file(marker));
    CHECK(ShareNotice(disk.folder).allow(0));   // next session sends without a second notice
    const auto player = read_file(identity, 64);
    REQUIRE(player && player->size() == 33);
    CHECK(lower_hex(std::string_view(*player).substr(0, 32), 32));
    CHECK_EQ(player->back(), '\n');
    CHECK_EQ(http.urls.back(), std::string(kService) + "/api/report");
    CHECK_EQ(http.bodies.front(), R"({"player":")" + player->substr(0, 32) + R"(","game":")" + kVersion +
                                     R"(","build":")" + kBuild + R"(","list":")" + kList + R"(","earned":[]})");
    const auto shared = read_file(disk.folder / "shared.tsv", 1024);
    REQUIRE(shared);
    CHECK_EQ(unlock_message("Title", "starter", Counts::from_tsv(*shared)).text(), "Achievement unlocked: Title, 25% of players have it");
    CHECK_EQ(unlock_message("Title", "bonus", *counts).text(), "Achievement unlocked: Title");
    CHECK(!tick(80'000));   // no changes since the session report
    data.earned.emplace("starter");
    CHECK(!tick(70'999));
    http.post = {429, R"({"players":21,"earned":{"starter":5}})"};
    REQUIRE(tick(71'000));
    CHECK_EQ(http.bodies.size(), 2u);
    CHECK(!tick(130'999));
    http.post.status = 200;
    REQUIRE(tick(131'000));
    CHECK_EQ(http.bodies.size(), 3u);
    CHECK(!tick(191'000));
    CHECK(read_file(identity, 64) == player);

    Sharing next_session(http, disk.folder, kService, kBuild, kVersion);
    CHECK(next_session.report(0, data));
    CHECK_EQ(http.bodies.size(), 4u);
}

NXTEST(refused_urls_and_disabled_init) {
    for (const char* url : {"http://example.test", "file:///local", "http://localhost", "http://localhost:0",
                            "http://127.0.0.1:8000@elsewhere.test", "https://", "https://example.test/#other",
                            "https://example.test\\path", "https://example.test:65536"})
        CHECK(!valid_service(url));
    for (const char* url : {"https://example.test/path", "http://localhost:8000", "http://127.0.0.1:8000/"})
        CHECK(valid_service(url));

    Scratch disk;
    FakeHttp http;
    Sharing refused(http, disk.folder, "http://example.test", kBuild, kVersion);
    CHECK(!refused.fetch().rules);
    CHECK(!refused.report(0, ReportData{"default", kList, {}}));
    CHECK(http.urls.empty());

    disk.new_run();
    REQUIRE(write_atomic(disk.run / "test-rules.json", v2(kStarter)));
    ConfigScope ini("[achievements]\nenable = 0\nrules = test-rules.json\nservice = http://localhost:1\n");
    nxrt::ach::init(kVersion);
    main_loaded(kBuild);
    nxrt::ach::frame();
    CHECK(overlay_notice().empty());
    CHECK(!fs::exists(disk.folder));
}

NXTEST(runtime_follows_the_open_account) {
    Scratch disk;
    disk.new_run();
    REQUIRE(write_atomic(disk.run / "test-rules.json", v2(kStarter)));
    ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 0\ninterval_ms = 1\n"
                    "[account]\nuid = 00000000000000010000000000000002\n");
    nxrt::services::reset_all();
    nxrt::ach::init(kVersion);
    const auto first = disk.folder / "accounts" / account_key(1, 2) / "earned.tsv";
    REQUIRE(pump_until([&] { return fs::is_regular_file(first); }, 500ms));
    const auto original = read_file(first, 1024);
    REQUIRE(original);
    nxrt::config_set("account", "uid", "00000000000000030000000000000004");
    nxrt::services::reset_all();
    const auto second = disk.folder / "accounts" / account_key(3, 4) / "earned.tsv";
    CHECK(pump_until([&] { return fs::is_regular_file(second); }, 500ms));
    CHECK(read_file(first, 1024) == original);
    CHECK(!fs::exists(disk.folder / "accounts/default"));
}

NXTEST(launcher_keeps_session_edges_with_existing_local_progress) {
    Scratch disk;
    disk.new_run();
    EnvScope no_launcher("RL_SESSION", "");
    EnvScope sdk_test("RL_ACH_TEST", "1");
    EnvScope sdk_log("RL_ACH_TEST_LOG", "sdk-test.log");
    ConfigScope ini("[achievements]\nsettle_ms = 10000\n"
                    "[account]\nuid = 00000000000000050000000000000006\n");
    nxrt::services::reset_all();
    REQUIRE(write_atomic(disk.run / "achievements.json", json(kStarter)));   // legacy launcher path
    REQUIRE(write_atomic(disk.folder / "achievements.json", v2(kStarter)));
    Progress progress(disk.folder);
    REQUIRE(progress.select(account_key(5, 6)));
    REQUIRE(progress.earn("starter", 123) == Progress::Earn::Added);
    nxrt::ach::init(kVersion);
    nxrt::ach::frame();
    nxrt::ach::shutdown();
    const auto log = read_file(disk.run / "sdk-test.log", 4096);
    REQUIRE(log);
    CHECK(log->find("Event \"test_starter\" (already had it: kept, never Ranked)") != std::string::npos);
    auto kept = read_file(disk.folder / "accounts" / account_key(5, 6) / "earned.tsv", 1024);
    REQUIRE(kept);
    CHECK_EQ(*kept, "# id\tunix time\nstarter\t123\n");
}

// Run against a local test server serving v2(kStarter) and returning {"players":1,"earned":{"starter":1}}.
NXTEST_CHILD(achievements_http) {
    if (argc != 1 && argc != 2) return 2;
    Scratch disk;
    disk.new_run();
    const bool disabled = argc == 2 && std::string_view(argv[1]) == "disabled";
    const std::string ini = std::string("[achievements]\ninterval_ms = 1\nsettle_ms = 0\nservice = ") + argv[0] +
                            (disabled ? "\nenable = 0\n" : "\n");
    ConfigScope config(ini.c_str());
    nxrt::ach::init(kVersion);
    main_loaded(kBuild);
    if (disabled) {
        pump_until([] { return false; }, 250ms);
        nxrt::ach::shutdown();
        return fs::exists(disk.folder) ? 3 : 0;
    }
    if (!pump_until([] { return overlay_notice() == kShareNotice; }, 5s)) return 4;
    overlay_notice_drawn(kShareNotice);
    if (pump_until([&] { return fs::exists(disk.folder / "share-notice"); }, 100ms)) return 5;
    if (!pump_until([&] { return fs::exists(disk.folder / "shared.tsv"); }, 15s)) return 6;
    auto counts = read_file(disk.folder / "shared.tsv", 1024);
    if (counts != "players\t1\nstarter\t1\n") return 7;
    if (!fs::is_regular_file(disk.folder / "achievements.json") ||
        !fs::is_regular_file(disk.folder / "accounts/default/earned.tsv")) return 8;
    return 0;
}

namespace {
// Keeps what the mixer forwards.
class CaptureSink final : public nxrt::audio::AudioSink {
public:
    bool open(uint32_t, uint32_t ch) override { channels = ch; return true; }
    void close() override {}
    uint32_t write(const int16_t* pcm, uint32_t frames) override {
        last.assign(pcm, pcm + static_cast<size_t>(frames) * channels);
        return frames;
    }
    uint32_t queued_frames() override { return 0; }
    const char* name() const override { return "capture"; }
    uint32_t channels = 2;
    std::vector<int16_t> last;
};

#if NXRT_HAVE_LIBOPUS
constexpr int kOpusFrames = 960;
constexpr size_t kOpusSkip = 120;

void put_u32(std::vector<uint8_t>& file, size_t offset, uint32_t value, bool big_endian = false) {
    for (unsigned byte = 0; byte < 4; ++byte)
        file.at(offset + byte) = static_cast<uint8_t>(value >> (8 * (big_endian ? 3 - byte : byte)));
}

std::vector<uint8_t> encode_opus_tone(uint8_t channels) {
    int status = OPUS_OK;
    std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> encoder(
        opus_encoder_create(48000, channels, OPUS_APPLICATION_AUDIO, &status), opus_encoder_destroy);
    if (!encoder) return {};
    std::vector<uint8_t> file(0x28);
    put_u32(file, 0x00, 0x80000001);
    put_u32(file, 0x04, 0x18);
    file[9] = channels;
    put_u32(file, 0x0c, 48000);
    put_u32(file, 0x10, 0x20);
    put_u32(file, 0x1c, kOpusSkip);
    put_u32(file, 0x20, 0x80000004);
    std::vector<float> pcm(kOpusFrames * channels);
    std::array<uint8_t, 4000> packet;
    for (int n = 0; n < 2; ++n) {
        for (int frame = 0; frame < kOpusFrames; ++frame) {
            for (uint8_t ch = 0; ch < channels; ++ch)
                pcm[frame * channels + ch] = 0.25f * std::sin((ch + 1) * (n * kOpusFrames + frame) * 0.05f);
        }
        const int size = opus_encode_float(encoder.get(), pcm.data(), kOpusFrames, packet.data(), static_cast<int32_t>(packet.size()));
        opus_uint32 range = 0;
        if (size <= 0 || opus_encoder_ctl(encoder.get(), OPUS_GET_FINAL_RANGE(&range)) != OPUS_OK) return {};
        const size_t offset = file.size();
        file.resize(offset + 8);
        put_u32(file, offset, size, true);
        put_u32(file, offset + 4, range, true);
        file.insert(file.end(), packet.begin(), packet.begin() + size);
    }
    put_u32(file, 0x24, static_cast<uint32_t>(file.size() - 0x28));
    return file;
}
#endif
}  // namespace

#if NXRT_HAVE_LIBOPUS
NXTEST(decode_nintendo_opus) {
    std::string error;
    std::vector<float> pcm, untrimmed;
    uint32_t channels = 0;
    for (const uint8_t input_channels : {1, 2}) {
        auto file = encode_opus_tone(input_channels);
        REQUIRE(!file.empty());
        file[0x1e] = 1;   // padding next to the pre-skip
        REQUIRE(nxrt::media::decode_nx_opus(file, pcm, channels, error));
        CHECK(error.empty());
        CHECK_EQ(channels, input_channels);
        CHECK_EQ(pcm.size(), (2 * kOpusFrames - kOpusSkip) * channels);
        CHECK(std::ranges::any_of(pcm, [](float s) { return std::abs(s) > 0.05f; }));
        file[0x1c] = 0;
        REQUIRE(nxrt::media::decode_nx_opus(file, untrimmed, channels, error));
        CHECK_EQ(untrimmed.size(), 2u * kOpusFrames * channels);
        CHECK(std::ranges::equal(pcm, std::span(untrimmed).subspan(kOpusSkip * channels)));
    }
}

NXTEST(reject_malformed_nintendo_opus) {
    const auto valid = encode_opus_tone(1);
    REQUIRE(!valid.empty());
    const auto reject = [](const std::vector<uint8_t>& file, std::string_view reason = {}) {
        std::string error;
        std::vector<float> pcm{1.0f};
        uint32_t channels = 1;
        CHECK(!nxrt::media::decode_nx_opus(file, pcm, channels, error));
        CHECK(!error.empty());
        CHECK(error.find(reason) != std::string::npos);
        CHECK(pcm.empty());
        CHECK_EQ(channels, 0u);
    };
    for (size_t size = 0; size < 0x28; ++size) reject({valid.begin(), valid.begin() + size});
    reject({valid.begin(), valid.end() - 1});
    for (size_t offset : {0x00, 0x04, 0x0c, 0x10, 0x20, 0x24, 0x28, 0x2c}) {
        auto file = valid;
        put_u32(file, offset, 0xffffffffu);
        reject(file);
    }
    auto file = valid;
    file[9] = 3;
    reject(file);
    file = valid;
    put_u32(file, 0x1c, 0xffffu);
    reject(file);
    file = valid;
    put_u32(file, 0x24, 7);
    reject(file);
    file = valid;
    put_u32(file, 0x28, 1, true);
    file[0x30] = 0xff;   // the TOC calls for a frame count byte which is missing
    reject(file);
    file = valid;
    file.resize(0x28);
    for (int packet = 0; packet < 1501; ++packet) {
        const size_t offset = file.size();
        file.resize(offset + 9);
        file[offset + 3] = 1;
        file[offset + 8] = 0xf8;   // 20 ms of Opus per packet
    }
    put_u32(file, 0x24, static_cast<uint32_t>(file.size() - 0x28));
    reject(file, "30 seconds");
    file.resize(nxrt::media::kNxOpusFileLimit + 1);
    reject(file, "8 MiB");
}

NXTEST(notice_plays_cached_romfs_sound_with_gain) {
    Scratch disk;
    disk.new_run();
    ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 0\n[fs]\nromfs = test-romfs\n");
    const auto file = encode_opus_tone(2);
    REQUIRE(!file.empty());
    std::vector<float> decoded;
    std::string error;
    uint32_t channels = 0;
    REQUIRE(nxrt::media::decode_nx_opus(file, decoded, channels, error));
    const auto path = disk.run / "test-romfs/Sound/test.opus";
    REQUIRE(write_atomic(path, std::string_view(reinterpret_cast<const char*>(file.data()), file.size())));
    REQUIRE(write_atomic(disk.run / "test-rules.json", with_sound(v2(kStarter), R"({"romfs":"/Sound/test.opus","gain":0.5})")));

    nxrt::services::reset_all();
    std::atomic<bool> ready{false};
    struct Cleanup {
        ~Cleanup() {
            nxrt::ach::shutdown();
            nxrt::log_set_sink(nullptr, nullptr);
            nxrt::services::reset_all();
        }
    } cleanup;
    nxrt::log_set_sink([](nxrt::LogLevel level, const char* text, void* user) {
        if (level == nxrt::LogLevel::Info && std::string_view(text).find("unlock sound from RomFS") != std::string_view::npos)
            static_cast<std::atomic<bool>*>(user)->store(true);
    }, &ready);
    nxrt::ach::init(kVersion);
    REQUIRE(pump_until([&] { return ready.load() && !overlay_notice().empty(); }, 2s));
    REQUIRE(fs::remove(path));   // playback uses the decoded samples after the source goes away

    auto capture = std::make_shared<CaptureSink>();
    auto mix = nxrt::audio::make_ui_mix(capture);
    REQUIRE(mix->open(48000, 2));
    nxrt::ach::overlay_notice_drawn(nxrt::ach::overlay_notice());
    std::vector<int16_t> silence(decoded.size() + 2 * 24000);
    mix->write(silence.data(), static_cast<uint32_t>(silence.size() / 2));
    CHECK(std::ranges::equal(decoded, std::span(capture->last).first(decoded.size()), [](float sample, int16_t actual) {
        return std::lrint(sample * 0.5 * 32767.0) == actual;
    }));
    CHECK(std::ranges::all_of(std::span(capture->last).subspan(decoded.size()), [](int16_t sample) { return sample == 0; }));
}
#endif

NXTEST(chime_and_ui_sound_mix) {
    const auto chime = nxrt::ach::make_chime();
    CHECK_EQ(chime.size(), size_t{105600});   // 2.2 s at 48 kHz
    float peak = 0.f;
    for (const float v : chime) peak = std::max(peak, std::abs(v));
    CHECK(peak > 0.549f && peak <= 0.5501f);

    // 5.1 at 48 kHz: the sound goes into front left and right only, on top of the game's samples; the rest stays as written
    auto capture = std::make_shared<CaptureSink>();
    auto mix = nxrt::audio::make_ui_mix(capture);
    REQUIRE(mix->open(48000, 6));
    nxrt::audio::play_ui_sound({0.f, 0.5f, -0.5f, 0.25f}, 1, 1.0f);
    std::vector<int16_t> pcm(6 * 4, 100);
    CHECK_EQ(mix->write(pcm.data(), 4), 4u);
    CHECK_EQ(capture->last[6 * 1 + 0], 100 + 16384);   // frame 1, front left: 100 + 0.5 * 32767
    CHECK_EQ(capture->last[6 * 1 + 1], 100 + 16384);
    CHECK_EQ(capture->last[6 * 1 + 2], 100);            // centre untouched
    CHECK_EQ(capture->last[6 * 2 + 0], 100 - 16384);
    CHECK_EQ(pcm[6 * 1 + 0], 100);                      // the caller's buffer is not changed
    // the sound is used up: the next write passes through unchanged
    CHECK_EQ(mix->write(pcm.data(), 4), 4u);
    CHECK_EQ(capture->last[6 * 1 + 0], 100);
    // saturation instead of wrap-around
    nxrt::audio::play_ui_sound({1.f, 1.f}, 1, 1.0f);
    std::vector<int16_t> loud(6 * 2, 30000);
    mix->write(loud.data(), 2);
    CHECK_EQ(capture->last[0], 32767);
}

NXTEST(stereo_ui_sound_ducks_game_audio) {
    auto capture = std::make_shared<CaptureSink>();
    auto mix = nxrt::audio::make_ui_mix(capture);
    REQUIRE(mix->open(24000, 6));
    constexpr uint32_t attack = 1920, release = 12000, length = 2400;
    constexpr int16_t game = 10000, quiet = 3500;
    constexpr int left = 8192, right = -4096;
    std::vector<float> stereo(length * 2 * 2);
    for (size_t i = 0; i < stereo.size(); i += 2) {
        stereo[i] = 0.25f;
        stereo[i + 1] = -0.125f;
    }
    nxrt::audio::play_ui_sound(std::move(stereo), 2);
    std::vector<int16_t> pcm(6 * (length - attack + release + 1), game);
    CHECK_EQ(mix->write(pcm.data(), attack), attack);
    CHECK_EQ(capture->last[0], game + left);
    CHECK_EQ(capture->last[1], game + right);
    CHECK_EQ(capture->last[6 * (attack / 2)], (game + quiet) / 2 + left);

    const uint32_t end = length - attack, frames = end + release + 1;
    CHECK_EQ(mix->write(pcm.data(), frames), frames);
    CHECK_EQ(capture->last[0], quiet + left);
    CHECK_EQ(capture->last[1], quiet + right);
    CHECK_EQ(capture->last[2], quiet);
    CHECK_EQ(capture->last[5], quiet);
    CHECK_EQ(capture->last[6 * (end - 1)], quiet + left);
    CHECK_EQ(capture->last[6 * end], quiet);
    CHECK_EQ(capture->last[6 * (end + release / 2)], (game + quiet) / 2);
    CHECK_EQ(capture->last[6 * (end + release)], game);
    CHECK_EQ(pcm[0], game);

    // At 96 kHz, interpolate both stereo channels independently and keep the last source frame.
    REQUIRE(mix->open(96000, 6));
    nxrt::audio::play_ui_sound({0.0f, 0.25f, 0.5f, -0.25f}, 2, 1.0f);
    std::vector<int16_t> silence(6 * 5);
    mix->write(silence.data(), 5);
    CHECK_EQ(capture->last[6], left);
    CHECK_EQ(capture->last[7], 0);
    CHECK_EQ(capture->last[6 * 3], 16384);
    CHECK_EQ(capture->last[6 * 3 + 1], -left);
    CHECK_EQ(capture->last[6 * 4], 0);
}

