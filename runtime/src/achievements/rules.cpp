// SPDX-License-Identifier: GPL-3.0-or-later
#include "rules.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <limits>
#include <optional>
#include <unordered_map>
#include <utility>

#include <cJSON.h>

namespace nxrt::ach {
namespace {
using Value = std::optional<uint64_t>;   // no value: a guest read failed
constexpr size_t kMaxRecords = 1000;     // the menu goes through all of them every frame
using Json = const cJSON*;

Json member(Json obj, const char* name) { return cJSON_GetObjectItemCaseSensitive(obj, name); }
const char* string(Json obj) { return cJSON_GetStringValue(obj); }
bool is(Json obj, std::string_view text) {
    const char* s = string(obj);
    return s && s == text;
}

template <class T>
bool number(std::string_view text, T& out, int radix = 10) {
    const char* end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, out, radix);
    return r.ec == std::errc{} && r.ptr == end;
}

bool digit(char c) { return c >= '0' && c <= '9'; }

// cJSON stores numbers as doubles. Keep their source tokens for lossless (and range-checked) integer parsing.
class Numbers {
public:
    bool index(Json root, std::string_view input) {
        size_t pos = 0;
        return index_nodes(root, input, pos);
    }

    template <class T>
    bool integer(Json node, T& out) const {
        const auto i = tokens_.find(node);
        return i != tokens_.end() && number(i->second, out);
    }

    bool offset(Json node, uint64_t& out) const {
        if (const char* s = string(node)) {
            const std::string_view text(s);
            return (text.starts_with("0x") || text.starts_with("0X")) && number(text.substr(2), out, 16);
        }
        return integer(node, out);
    }

private:
    bool index_nodes(Json node, std::string_view input, size_t& pos) {
        for (; node; node = node->next) {
            if (cJSON_IsNumber(node)) {
                if (!next_number(node, input, pos)) return false;
            } else if (node->child && !index_nodes(node->child, input, pos)) return false;
        }
        return true;
    }

    bool next_number(Json node, std::string_view s, size_t& i) {
        while (i < s.size() && s[i] != '-' && !digit(s[i])) {
            if (s[i++] != '"') continue;
            while (i < s.size() && s[i] != '"') {
                if (s[i++] == '\\' && i < s.size()) ++i;
            }
            if (i < s.size()) ++i;
        }
        const size_t start = i;
        if (i < s.size() && s[i] == '-') ++i;
        if (i == s.size() || !digit(s[i])) return false;
        if (s[i] == '0') ++i;
        else while (i < s.size() && digit(s[i])) ++i;
        const auto trailing_digits = [&] {
            const size_t first = i;
            while (i < s.size() && digit(s[i])) ++i;
            return i != first;
        };
        if (i < s.size() && s[i] == '.') {
            ++i;
            if (!trailing_digits()) return false;
        }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            ++i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
            if (!trailing_digits()) return false;
        }
        if (i < s.size() && std::string_view(" \t\r\n,]}").find(s[i]) == std::string_view::npos) return false;
        tokens_.emplace(node, s.substr(start, i - start));
        return true;
    }

    std::unordered_map<Json, std::string_view> tokens_;
};

struct Location {
    std::string module;
    uint64_t offset{};
    std::vector<uint64_t> path;
};
struct Field {
    Location location;
    unsigned size{};
};
struct Registry {
    Location table;
    uint64_t buckets{}, bucket_count{}, next{}, hash{}, key{}, value_ptr{}, value_offset{};
    unsigned value_size{};
};

bool location(Json obj, const Numbers& nums, Location& out) {
    const char* module = string(member(obj, "module"));
    const Json path = member(obj, "path");
    if (!module || !*module || !nums.offset(member(obj, "offset"), out.offset) || !cJSON_IsArray(path)) return false;
    out.module = module;
    for (Json off = path->child; off; off = off->next) {
        uint64_t n;
        if (!nums.offset(off, n)) return false;
        out.path.push_back(n);
    }
    return true;
}

bool width(Json obj, const Numbers& nums, unsigned& out) {
    return nums.integer(obj, out) && (out == 1 || out == 2 || out == 4 || out == 8);
}

bool registry(Json obj, const Numbers& nums, Registry& r) {
    return is(member(obj, "kind"), "u64_hash_map") && location(member(obj, "table"), nums, r.table) &&
           nums.offset(member(obj, "buckets"), r.buckets) && nums.offset(member(obj, "bucket_count"), r.bucket_count) &&
           nums.offset(member(obj, "node_next"), r.next) && nums.offset(member(obj, "node_hash"), r.hash) &&
           nums.offset(member(obj, "node_key"), r.key) && nums.offset(member(obj, "node_value_ptr"), r.value_ptr) &&
           nums.offset(member(obj, "value_offset"), r.value_offset) && width(member(obj, "value_size"), nums, r.value_size);
}

enum class Op { Var, Field, Int, Count, Ge, Gt, Le, Lt, Eq, Ne, Not, And, Or, Ach };
struct Expr {
    Op op{};
    uint64_t val{};     // var key, field index, or the bit pattern of an int literal / comparison RHS
    std::string id;    // only for ach
    std::vector<Expr> args;
};

bool expression(Json obj, const Numbers& nums, const std::unordered_map<std::string, size_t>& fields, Expr& out, unsigned depth = 0) {
    if (depth == 64 || !cJSON_IsObject(obj)) return false;
    const char* op = string(member(obj, "op"));
    if (!op) return false;
    const std::pair<std::string_view, Op> ops[] = {
        {"var", Op::Var}, {"field", Op::Field}, {"int", Op::Int}, {"count", Op::Count}, {">=", Op::Ge}, {">", Op::Gt},
        {"<=", Op::Le}, {"<", Op::Lt}, {"==", Op::Eq}, {"!=", Op::Ne}, {"not", Op::Not}, {"&", Op::And}, {"|", Op::Or}, {"ach", Op::Ach},
    };
    const auto entry = std::ranges::find(ops, std::string_view(op), &std::pair<std::string_view, Op>::first);
    if (entry == std::end(ops)) return false;
    out.op = entry->second;
    const auto child = [&](Json node) { return expression(node, nums, fields, out.args.emplace_back(), depth + 1); };
    switch (out.op) {
        case Op::Var: {
            const char* key = string(member(obj, "key"));
            return key && std::string_view(key).size() == 16 && number(std::string_view(key), out.val, 16);
        }
        case Op::Field: {
            const char* name = string(member(obj, "name"));
            if (!name) return false;
            const auto i = fields.find(name);
            if (i == fields.end()) return false;
            out.val = i->second;
            return true;
        }
        case Op::Ach: {
            const char* id = string(member(obj, "id"));
            if (!id || !*id) return false;
            out.id = id;
            return true;
        }
        case Op::Int: {
            int64_t n;
            if (!nums.integer(member(obj, "value"), n)) return false;
            out.val = static_cast<uint64_t>(n);
            return true;
        }
        case Op::Count: case Op::And: case Op::Or: {
            const Json args = member(obj, "args");
            if (!cJSON_IsArray(args)) return false;
            for (Json a = args->child; a; a = a->next)
                if (!child(a)) return false;
            return true;
        }
        case Op::Not:
            return child(member(obj, "arg"));
        default: {
            int64_t rhs;
            if (!nums.integer(member(obj, "rhs"), rhs) || !child(member(obj, "lhs"))) return false;
            out.val = static_cast<uint64_t>(rhs);
            return true;
        }
    }
}

using Translations = std::unordered_map<std::string, std::string>;

struct Rule {
    std::string id, event, title, desc, category;
    Translations titles, descs;
    Expr expr;
    bool meta{}, spoiler{}, last{}, fired{};
};
struct Record {
    std::string id, title, category;
    Translations titles;
    Expr value;
    std::vector<uint64_t> tiers;
    bool spoiler{};
};

// Exact code first ("pt-BR"), then its primary subtag ("pt"), then the file's own text.
const std::string& translated(const Translations& texts, const std::string& language, const std::string& fallback) {
    auto found = texts.find(language);
    if (found == texts.end()) {
        const auto dash = language.find('-');
        if (dash != std::string::npos) found = texts.find(language.substr(0, dash));
    }
    return found == texts.end() ? fallback : found->second;
}

void translations(Json i18n, const char* field, Translations& out) {
    if (!cJSON_IsObject(i18n)) return;
    for (Json lang = i18n->child; lang; lang = lang->next)
        if (const char* text = string(member(lang, field)); text && *text) out.emplace(lang->string, text);
}

// N of a top-level "value >= N" (or > N - 1), when there is something to count up to.
uint64_t target(const Expr& e) {
    if (e.op != Op::Ge && e.op != Op::Gt) return 0;
    const Op lhs = e.args.front().op;
    const auto n = static_cast<int64_t>(e.val);
    if ((lhs != Op::Var && lhs != Op::Field && lhs != Op::Count) || n < 1 || n == std::numeric_limits<int64_t>::max()) return 0;
    const auto goal = static_cast<uint64_t>(n) + (e.op == Op::Gt);
    return goal > 1 ? goal : 0;
}

bool add(uint64_t a, uint64_t b, uint64_t& out) {
    if (b > std::numeric_limits<uint64_t>::max() - a) return false;
    out = a + b;
    return true;
}

Value read(Reader& mem, uint64_t base, uint64_t off, unsigned size = 8) {
    uint64_t addr;
    if (!base || !add(base, off, addr) || addr > std::numeric_limits<uint64_t>::max() - (size - 1)) return {};
    uint8_t bytes[8];
    if (!mem.read(addr, bytes, size)) return {};
    uint64_t n = 0;
    for (unsigned i = 0; i < size; ++i) n |= uint64_t(bytes[i]) << (8 * i);
    return n;
}

uint64_t resolve(Reader& mem, const Location& loc) {
    uint64_t p = mem.module_base(loc.module.c_str()), addr;
    if (!p || !add(p, loc.offset, addr)) return 0;
    for (uint64_t off : loc.path) {
        auto ptr = read(mem, addr, 0);
        if (!ptr || !*ptr || !add(*ptr, off, addr)) return 0;
    }
    return addr;
}

struct Table {
    uint64_t buckets, count;
};
std::optional<Table> open_table(Reader& mem, const Registry& r) {
    const uint64_t table = resolve(mem, r.table);
    const auto buckets = read(mem, table, r.buckets);
    const auto count = read(mem, table, r.bucket_count);
    if (!buckets || !count || (*count && !*buckets)) return {};
    return Table{*buckets, *count};
}

Value lookup(Reader& mem, const Registry& r, Table table, uint64_t key) {
    if (table.count == 0) return 0;
    const bool pow2 = std::has_single_bit(table.count);
    const auto idx = [&](uint64_t h) { return pow2 ? h & (table.count - 1) : h % table.count; };
    const uint64_t b = idx(key);
    if (b > std::numeric_limits<uint64_t>::max() / 8) return {};
    const auto pred = read(mem, table.buckets, 8 * b);
    if (!pred) return {};
    if (!*pred) return 0;
    auto node = read(mem, *pred, 0);
    for (unsigned steps = 0; steps < 10000; ++steps) {
        if (!node) return {};
        if (!*node) return 0;
        const auto next = read(mem, *node, r.next);
        const auto hash = read(mem, *node, r.hash);
        const auto k = read(mem, *node, r.key);
        if (!next || !hash || !k) return {};
        if (idx(*hash) != b) return 0;
        if (*hash == key && *k == key) {
            const auto ptr = read(mem, *node, r.value_ptr);
            return ptr ? read(mem, *ptr, r.value_offset, r.value_size) : Value{};
        }
        node = next;
    }
    return node && !*node ? Value{0} : Value{};   // an unterminated chain isn't evidence that the key is absent
}

struct Sample {
    bool read = false;
    Value value;
};

uint64_t deadline(uint64_t now, uint64_t delay) {
    uint64_t result;
    return add(now, delay, result) ? result : std::numeric_limits<uint64_t>::max();
}

}  // namespace

bool lower_hex(std::string_view text, size_t digits) {
    return text.size() == digits && std::ranges::all_of(text, [](char c) {
        return digit(c) || (c >= 'a' && c <= 'f');
    });
}

bool valid_id(std::string_view id) {
    return !id.empty() && id.front() != '#' && std::ranges::none_of(id, [](unsigned char c) { return c < 32 || c == 127; });
}

bool json_has_nul(std::string_view text) {
    // cJSON exposes strings as C strings. Refuse an escaped NUL before metadata checks can see a truncated value.
    for (size_t escape = text.find('\\'); escape != text.npos; escape = text.find('\\', escape + 2))
        if (text.substr(escape + 1, 5) == "u0000") return true;
    return false;
}

namespace {

bool valid_sound_path(std::string_view path) {
    if (!path.starts_with('/') || std::ranges::any_of(path, [](unsigned char c) { return c < 32 || c == 127 || c == '\\'; }))
        return false;
    for (;;) {
        path.remove_prefix(1);
        const auto slash = path.find('/');
        const auto name = path.substr(0, slash);
        if (name.empty() || name == "." || name == "..") return false;
        if (slash == path.npos) return true;
        path.remove_prefix(slash);
    }
}

}  // namespace

struct Rules::Impl {
    std::string game_id = "crest";
    std::string build, list, sound_path;
    float sound_gain = 1.0f;
    bool dropped_rules = false;
    Registry reg;
    std::vector<Field> fields;
    std::vector<Rule> rules;
    std::vector<Record> records;
    std::unordered_map<std::string, size_t> by_id;

    // Cache reads (including failures) for this pass only. Meta and ordinary rules see the same samples.
    bool table_open{};
    std::optional<Table> table;
    std::unordered_map<uint64_t, Sample> vars;
    std::vector<Sample> field_values;
    uint64_t interval{}, settle{}, next_pass{}, quiet_until{};

    void remember_vars(const Expr& e) {
        if (e.op == Op::Var) vars.try_emplace(e.val);
        for (const auto& a : e.args) remember_vars(a);
    }

    Value eval(const Expr& e, Reader& mem, const EarnedIds* earned) {
        switch (e.op) {
            case Op::Var: {
                auto& s = vars.at(e.val);
                if (!s.read) {
                    if (!table_open) {
                        table = open_table(mem, reg);
                        table_open = true;
                    }
                    s.value = table ? lookup(mem, reg, *table, e.val) : Value{};
                    s.read = true;
                }
                return s.value;
            }
            case Op::Field: {
                auto& s = field_values[e.val];
                if (!s.read) {
                    const Field& f = fields[e.val];
                    s.value = read(mem, resolve(mem, f.location), 0, f.size);
                    s.read = true;
                }
                return s.value;
            }
            case Op::Int:
                return e.val;
            case Op::Ach: {
                if (earned) return earned->contains(e.id);
                const auto i = by_id.find(e.id);
                return i != by_id.end() && rules[i->second].fired;
            }
            case Op::Count: case Op::And: case Op::Or: {
                uint64_t count = 0;
                for (const auto& a : e.args) {
                    const auto v = eval(a, mem, earned);
                    if (!v) return {};   // a failed read is unknown even if another operand determines the truth value
                    count += *v != 0;
                }
                if (e.op == Op::And) return count == e.args.size();
                if (e.op == Op::Or) return count != 0;
                return count;
            }
            case Op::Not: {
                const auto v = eval(e.args.front(), mem, earned);
                return v ? Value{*v == 0} : Value{};
            }
            default: {
                const auto v = eval(e.args.front(), mem, earned);
                if (!v) return {};
                const int64_t lhs = static_cast<int64_t>(*v), rhs = static_cast<int64_t>(e.val);
                switch (e.op) {
                    case Op::Ge: return lhs >= rhs;
                    case Op::Gt: return lhs > rhs;
                    case Op::Le: return lhs <= rhs;
                    case Op::Lt: return lhs < rhs;
                    case Op::Eq: return lhs == rhs;
                    case Op::Ne: return lhs != rhs;
                    default: return {};
                }
            }
        }
    }
};

Rules::Rules() : impl_(std::make_unique<Impl>()) {}
Rules::~Rules() = default;

std::unique_ptr<Rules> Rules::parse(const std::string& json, std::string& error, std::vector<std::string>& warnings) {
    error.clear();
    warnings.clear();
    if (json_has_nul(json)) {
        error = "invalid JSON string";
        return nullptr;
    }
    const char* end = nullptr;
    const std::unique_ptr<cJSON, decltype(&cJSON_Delete)> root(cJSON_ParseWithLengthOpts(json.c_str(), json.size() + 1, &end, true), cJSON_Delete);
    Numbers nums;
    if (!root || end != json.data() + json.size() || !nums.index(root.get(), json)) {
        error = "invalid JSON";
        return nullptr;
    }
    const Json format = member(root.get(), "format");
    const bool v2 = is(format, "crest-achievement-rules/2");
    if (!v2 && !is(format, "crest-achievement-rules/1")) {
        error = "expected crest-achievement-rules/1 or /2";
        return nullptr;
    }
    const Json entries = member(root.get(), "rules"), reader = member(root.get(), "reader"), fields = member(reader, "fields");
    auto result = std::unique_ptr<Rules>(new Rules);
    auto& p = *result->impl_;
    if (!cJSON_IsArray(entries) || !cJSON_IsObject(fields) || !registry(member(reader, "registry"), nums, p.reg)) {
        error = "invalid reader or rules array";
        return nullptr;
    }
    if (const Json id = member(root.get(), "game_id")) {
        const char* name = string(id);
        if (!name || !*name) {
            error = "invalid game_id";
            return nullptr;
        }
        p.game_id = name;
    }
    const char* build = string(member(root.get(), "build"));
    const char* list = string(member(root.get(), "list_version"));
    if (v2 && (!is(member(root.get(), "game_id"), "crest") || !build || !lower_hex(build, 40) ||
               !list || !lower_hex(list, 12))) {
        error = "invalid game_id, build or list_version";
        return nullptr;
    }
    if (build && lower_hex(build, 40)) p.build = build;
    if (list && lower_hex(list, 12)) p.list = list;
    if (const Json sound = v2 ? member(root.get(), "sound") : nullptr) {
        const char* path = string(member(sound, "romfs"));
        const Json gain = member(sound, "gain");
        const double level = gain ? cJSON_GetNumberValue(gain) : 1.0;
        if (cJSON_IsObject(sound) && path && valid_sound_path(path) && level >= 0.0 && level <= 2.0) {
            p.sound_path = path;
            p.sound_gain = static_cast<float>(level);
        } else {
            warnings.emplace_back("ignored sound: expected an absolute RomFS file path and optional gain in [0, 2]");
        }
    }
    std::unordered_map<std::string, size_t> field_indices;
    for (Json f = fields->child; f; f = f->next) {
        Field item;
        if (!f->string || !*f->string || !location(f, nums, item.location) || !width(member(f, "size"), nums, item.size) ||
            !field_indices.emplace(f->string, p.fields.size()).second) {
            error = "invalid reader field";
            return nullptr;
        }
        p.fields.push_back(std::move(item));
    }
    p.field_values.resize(p.fields.size());
    size_t index = 0;
    for (Json r = entries->child; r; r = r->next, ++index) {
        const char* id = string(member(r, "id")), *event = string(member(r, "event"));
        const Json meta = member(r, "meta");
        Rule rule;
        if (!id || !*id || (v2 && !valid_id(id)) || !event || !*event || (meta && !cJSON_IsBool(meta)) ||
            !expression(member(r, "expr"), nums, field_indices, rule.expr) || p.by_id.contains(id)) {
            warnings.push_back("dropped rules[" + std::to_string(index) + "]: invalid or duplicate rule");
            continue;
        }
        rule.id = id;
        rule.event = event;
        rule.meta = cJSON_IsTrue(meta);
        rule.title = id;
        if (v2) {
            const char* title = string(member(r, "title")), *desc = string(member(r, "desc")), *category = string(member(r, "cat"));
            if (title && *title) rule.title = title;
            if (desc) rule.desc = desc;
            if (category) rule.category = category;
            rule.spoiler = cJSON_IsTrue(member(r, "spoiler"));
            translations(member(r, "i18n"), "title", rule.titles);
            translations(member(r, "i18n"), "desc", rule.descs);
        }
        p.by_id.emplace(id, p.rules.size());
        p.remember_vars(rule.expr);
        p.rules.push_back(std::move(rule));
    }
    p.dropped_rules = p.rules.size() != index;
    const Json records = v2 ? member(root.get(), "records") : nullptr;
    if (records && !cJSON_IsArray(records)) warnings.emplace_back("ignored records: expected an array");
    index = 0;
    std::unordered_set<std::string> record_ids;
    for (Json r = cJSON_IsArray(records) ? records->child : nullptr; r; r = r->next, ++index) {
        if (p.records.size() == kMaxRecords) {
            warnings.push_back("ignored records after the first " + std::to_string(kMaxRecords));
            break;
        }
        const char* id = string(member(r, "id")), *title = string(member(r, "title")), *category = string(member(r, "cat"));
        const Json tiers = member(r, "tiers");
        Record record;
        bool ok = id && valid_id(id) && title && *title && cJSON_IsArray(tiers) && tiers->child &&
                  expression(member(r, "value"), nums, field_indices, record.value) && !p.by_id.contains(id) && !record_ids.contains(id);
        for (Json t = ok ? tiers->child : nullptr; t && ok; t = t->next) {
            int64_t n = 0;
            ok = nums.integer(t, n) && n > 0 && (record.tiers.empty() || static_cast<uint64_t>(n) > record.tiers.back());
            record.tiers.push_back(static_cast<uint64_t>(n));
        }
        if (!ok) {
            warnings.push_back("dropped records[" + std::to_string(index) + "]: invalid or duplicate record");
            continue;
        }
        record.id = id;
        record.title = title;
        if (category) record.category = category;
        record.spoiler = cJSON_IsTrue(member(r, "spoiler"));
        translations(member(r, "i18n"), "title", record.titles);
        record_ids.insert(record.id);
        p.remember_vars(record.value);
        p.records.push_back(std::move(record));
    }
    return result;
}

size_t Rules::size() const { return impl_->rules.size(); }
bool Rules::dropped_rules() const { return impl_->dropped_rules; }
const char* Rules::game_id() const { return impl_->game_id.c_str(); }
const std::string& Rules::build() const { return impl_->build; }
const std::string& Rules::list_version() const { return impl_->list; }
const std::string& Rules::sound_path() const { return impl_->sound_path; }
float Rules::sound_gain() const { return impl_->sound_gain; }
const std::string& Rules::title(const char* id, const std::string& language) const {
    const auto& rule = impl_->rules[impl_->by_id.at(id)];
    return translated(rule.titles, language, rule.title);
}

std::vector<ListEntry> Rules::list(const std::string& language) const {
    std::vector<ListEntry> entries;
    entries.reserve(impl_->rules.size() + impl_->records.size());
    for (const auto& r : impl_->rules)
        entries.push_back({r.id, translated(r.titles, language, r.title), translated(r.descs, language, r.desc), r.category, false,
                           r.spoiler, r.meta, target(r.expr), {}});
    for (const auto& r : impl_->records)
        entries.push_back({r.id, translated(r.titles, language, r.title), {}, r.category, true, r.spoiler, false, 0, r.tiers});
    return entries;
}

std::vector<std::optional<uint64_t>> Rules::values(Reader& memory, const EarnedIds* earned) {
    auto& p = *impl_;
    std::vector<std::optional<uint64_t>> result;
    result.reserve(p.rules.size() + p.records.size());
    for (const auto& r : p.rules)
        result.push_back(target(r.expr) ? p.eval(r.expr.args.front(), memory, earned) : std::nullopt);
    for (const auto& r : p.records) result.push_back(p.eval(r.value, memory, earned));
    for (auto& value : result)
        if (value && static_cast<int64_t>(*value) < 0) value = 0;   // the rules compare signed
    return result;
}

void Rules::start(uint64_t now, uint64_t interval, uint64_t settle) {
    impl_->interval = interval;
    impl_->settle = settle;
    impl_->next_pass = now;
    impl_->quiet_until = deadline(now, settle);
    for (auto& r : impl_->rules) r.last = r.fired = false;
}

void Rules::save_loaded(uint64_t now) {
    impl_->quiet_until = std::max(impl_->quiet_until, deadline(now, impl_->settle));
}

uint64_t Rules::quiet_until() const { return impl_->quiet_until; }
bool Rules::due(uint64_t now) const { return now >= impl_->next_pass; }
void Rules::frame(uint64_t now, Reader& memory, Report report, void* user, const EarnedIds* earned) {
    auto& p = *impl_;
    if (now < p.next_pass) return;
    p.next_pass = deadline(now, p.interval);
    p.table_open = false;
    for (auto& [key, sample] : p.vars) sample.read = false;
    for (auto& sample : p.field_values) sample.read = false;
    for (bool meta : {false, true}) {
        for (auto& r : p.rules) {
            if (r.meta != meta || (earned && earned->contains(r.id))) continue;
            const auto value = p.eval(r.expr, memory, earned);
            if (!value) continue;
            const bool truth = *value != 0;
            if (truth && (!r.last || earned)) {
                r.fired = true;
                report(r.id.c_str(), r.event.c_str(), now < p.quiet_until, user);
            }
            r.last = truth;
        }
    }
}

}  // namespace nxrt::ach
