// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_framework.h"
#include "test_platform.h"

#include <array>
#include <chrono>
#include <cstring>
#include <initializer_list>
#include <thread>
#include <utility>

#include "nxrt/achievements.h"
#include "nxrt/config.h"
#include "nxrt/services.h"
#include "../src/achievements/chime.h"
#include "../src/achievements/sharing.h"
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
    CHECK_EQ(r->title("starter", "en"), "First step");
    CHECK(!Rules::parse(v2(kStarter, "ABC"), error, warnings));
    CHECK(!Rules::parse(v2(kStarter, std::string(kBuild) + R"(\u0000extra)"), error, warnings));

    r = Rules::parse(json(kStarter), error, warnings);
    REQUIRE(r && warnings.empty());
    CHECK_EQ(r->title("starter", "de"), "starter");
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
        ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 30\n");
        nxrt::ach::init(kVersion);
        nxrt::ach::frame();
        CHECK(pump_until([] { return !overlay_notice().empty(); }, 500ms));
        CHECK_EQ(overlay_notice().text(), "From your save: First step");
        nxrt::ach::shutdown();
    }
    REQUIRE(fs::remove(earned));
    {
        ConfigScope ini("[achievements]\nrules = test-rules.json\nsettle_ms = 0\nmessages = 0\n");
        nxrt::ach::init(kVersion);
        nxrt::ach::frame();
        CHECK(overlay_notice().empty());
        CHECK(fs::is_regular_file(earned));
    }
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

    http.get = {200, v2(kStarter)};
    REQUIRE(service.fetch().rules);
    CHECK(read_file(cache, kRulesFileLimit) == http.get.body);
    CHECK_EQ(http.urls.back(), std::string(kService) + "/api/rules?build=" + kBuild);
    CHECK(std::distance(fs::directory_iterator(disk.folder), fs::directory_iterator{}) == 1);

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
    bool open(uint32_t, uint32_t) override { return true; }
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
}  // namespace

NXTEST(chime_and_ui_sound_mix) {
    const auto chime = nxrt::ach::make_chime();
    CHECK_EQ(chime.size(), size_t{105600});   // 2.2 s at 48 kHz
    float peak = 0.f;
    for (const float v : chime) peak = std::max(peak, std::abs(v));
    CHECK(peak > 0.549f && peak <= 0.5501f);

    // 5.1 at 48 kHz: the sound goes into front left and right only, on top of the game's samples; the rest stays as written
    auto capture = std::make_shared<CaptureSink>();
    capture->channels = 6;
    auto mix = nxrt::audio::make_ui_mix(capture);
    REQUIRE(mix->open(48000, 6));
    nxrt::audio::play_ui_sound({0.f, 0.5f, -0.5f, 0.25f, 0.f});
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
    nxrt::audio::play_ui_sound({1.f, 1.f, 1.f});
    std::vector<int16_t> loud(6 * 2, 30000);
    mix->write(loud.data(), 2);
    CHECK_EQ(capture->last[0], 32767);
}

