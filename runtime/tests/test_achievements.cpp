// SPDX-License-Identifier: GPL-3.0-or-later
#include "test_framework.h"

#include <array>
#include <cstring>
#include <initializer_list>
#include <utility>

#include "../src/achievements/rules.h"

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
