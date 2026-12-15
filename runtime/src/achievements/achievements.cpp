// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/achievements.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

#include <windows.h>
#include <rl_achievements.h>

#include "nxrt/audio_sink.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/module.h"
#include "nxrt/services.h"
#include "nxrt/services_api.h"
#include "../media/nx_opus_file.h"
#include "chime.h"
#include "sharing.h"

namespace nxrt::ach {
namespace {
namespace fs = std::filesystem;
constexpr uint64_t kSaveDebounceMs = 1000;
constexpr uint64_t kTallyIntervalMs = 10000;   // how often the list's values are read while nobody looks at it
constexpr uint64_t kTallySaveMs = 10000;       // progress.tsv at most this often (a game that is ended loses no more)
constexpr uint64_t kTrackerAskedMs = 2000;     // the list counts as on screen this long after it was last asked for

std::atomic<bool> g_active{false};
std::atomic<uint64_t> g_save_at{0};   // time + 1, so that 0 means no save read yet
std::atomic<bool> g_test_tools{false};

uint64_t now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// Language for translated titles: [gfx] ui_language when it names one, else the game's language ([system] language, the
// launcher's pick or the host's display language; services::profile()), as its code ("de", "en-US", ...).
std::string title_language() {
    std::string ui = config_get_str("gfx", "ui_language", "auto");
    const auto first = ui.find_first_not_of(" \t"), last = ui.find_last_not_of(" \t");
    ui = first == std::string::npos ? std::string{} : ui.substr(first, last - first + 1);
    std::string lowered = ui;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (!ui.empty() && lowered != "auto") return ui;
    return services::language_code(services::profile().language);
}

std::atomic<uint64_t> g_notice_serial{0};

bool has_env(const char* key) {
    const char* value = std::getenv(key);
    return value && *value;
}

class GuestReader final : public Reader {
    uint64_t module_base(const char* name) override { return module_try_base(name); }

    bool read(uint64_t address, void* bytes, size_t size) override {
        // Only sample guest ranges. The guarded copy still checks the actual pages, which may change after the VM check.
        // Do not run guest fault handlers or make deferred GPU pages current just to check an achievement.
        if (!mem::vm_try_readable(address, size)) return false;
        const auto* src = reinterpret_cast<const void*>(address);
#if defined(_WIN32)
        SIZE_T got = 0;
        return ReadProcessMemory(GetCurrentProcess(), src, bytes, size, &got) && got == size;
#else
        // Unlike the POSIX ReadProcessMemory shim, this catches faults during the copy itself.
        return nxos_try_read_memory(bytes, src, size);
#endif
    }
};

DownloadedRules load_rules(const fs::path& path, bool required) {
    auto json = read_file(path, kRulesFileLimit);
    if (!json) {
        std::error_code ec;
        if (required || fs::exists(path, ec)) NXLOG_W("ach", "could not read the achievement rules file");
        return {};
    }
    std::string error;
    std::vector<std::string> warnings;
    auto rules = Rules::parse(*json, error, warnings);
    for (const auto& warning : warnings) NXLOG_W("ach", "%s", warning.c_str());
    if (!rules || !rules->size()) {
        NXLOG_W("ach", "achievement rules file rejected (%s)", rules ? "no usable rules" : error.c_str());
        return {};
    }
    return {std::move(rules), std::move(*json)};
}

class Worker {
public:
    Worker(const fs::path& folder, const std::string& service, const std::string& build, const std::string& version)
        : http_(system_http()), sharing_(*http_, folder, service, build, version),
          thread_([this](std::stop_token stop) { run(stop); }) {}

    ~Worker() {
        thread_.request_stop();
        wake_.notify_one();
    }

    void submit(std::optional<ReportData> data) {
        {
            std::lock_guard lock(mu_);
            report_ = data ? std::make_shared<const ReportData>(std::move(*data)) : nullptr;
        }
        wake_.notify_one();
    }

    void results(DownloadedRules& rules, std::optional<Counts>& counts) {
        if (!ready_.load(std::memory_order_acquire)) return;
        std::lock_guard lock(mu_);
        rules = std::move(rules_);
        counts.swap(counts_);
        ready_.store(false, std::memory_order_release);
    }

private:
    void run(std::stop_token stop) {
        if (stop.stop_requested()) return;
        auto download = sharing_.fetch();
        std::unique_lock lock(mu_);
        if (download.rules) {
            rules_ = std::move(download);
            ready_.store(true, std::memory_order_release);
        }
        while (!stop.stop_requested()) {
            const auto report = report_;
            if (!report || !sharing_.needs_report(*report)) {
                wake_.wait(lock, stop, [&] { return report_ != report; });
                continue;
            }
            const auto now = now_ms();
            if (const auto due = sharing_.next_report(); now < due) {
                wake_.wait_for(lock, stop, std::chrono::milliseconds(due - now), [&] { return report_ != report; });
                continue;
            }
            lock.unlock();
            auto result = sharing_.report(now, *report);
            lock.lock();
            if (result) {
                counts_ = std::move(result);
                ready_.store(true, std::memory_order_release);
            }
        }
    }

    std::unique_ptr<Http> http_;
    Sharing sharing_;
    std::mutex mu_;
    std::condition_variable_any wake_;
    std::atomic<bool> ready_{};
    std::shared_ptr<const ReportData> report_;
    DownloadedRules rules_;
    std::optional<Counts> counts_;
    std::jthread thread_;   // joins before the objects the worker uses are destroyed
};

// Reads a progress file: empty when there is none, no value when it is there but can't be read now.
std::optional<Tallies> read_tallies(const fs::path& path) {
    if (const auto text = read_file(path, kRulesFileLimit)) return tallies_from_tsv(*text);
    std::error_code ec;
    if (fs::exists(path, ec) || ec) return {};
    return Tallies{};
}

// Writes the progress file off the render thread. The newest values of each path win; what is left is written before it ends. Best values
// already in the file stay, also those another running game wrote. A failed write is tried again.
class Saver {
public:
    Saver() : thread_([this](std::stop_token stop) { run(stop); }) {}

    void save(fs::path path, Tallies tallies) {
        {
            std::lock_guard lock(mu_);
            files_.insert_or_assign(std::move(path), std::move(tallies));
        }
        wake_.notify_one();
    }

private:
    void run(std::stop_token stop) {
        std::unique_lock lock(mu_);
        for (;;) {
            wake_.wait(lock, stop, [&] { return !files_.empty(); });
            if (files_.empty()) return;   // asked to stop, nothing left
            auto files = std::exchange(files_, {});
            lock.unlock();
            std::erase_if(files, [](auto& file) { return write(file.first, file.second); });
            lock.lock();
            if (files.empty()) continue;
            if (!std::exchange(warned_, true)) NXLOG_W("ach", "could not write the achievement progress, trying again");
            files_.merge(files);   // newer values queued meanwhile stay
            if (stop.stop_requested()) return;
            wake_.wait_for(lock, stop, std::chrono::milliseconds(kTallySaveMs), [] { return false; });
        }
    }

    static bool write(const fs::path& path, Tallies& tallies) {
        const auto stored = read_tallies(path);
        if (!stored) return false;
        for (const auto& [id, old] : *stored) {
            auto& t = tallies.try_emplace(id, old).first->second;
            t.best = std::max(t.best, old.best);
        }
        return write_atomic(path, tallies_tsv(tallies));
    }

    std::mutex mu_;
    std::condition_variable_any wake_;
    std::map<fs::path, Tallies> files_;
    bool warned_ = false;
    std::jthread thread_;   // writes the rest and joins before the members above are destroyed
};

class UnlockSound {
public:
    UnlockSound(std::string path, float gain)
        : thread_([this, path = std::move(path), gain](std::stop_token stop) { load(stop, path, gain); }) {}

    bool play() {
        std::unique_lock lock(mu_);
        if (samples_.empty()) {
            first_notice_ = true;
            lock.unlock();
            wake_.notify_one();
            return false;
        }
        audio::play_ui_sound(samples_, channels_);
        return true;
    }

private:
    bool read(const std::string& path, float gain, std::string& error) {
        std::vector<uint8_t> file;
        std::vector<float> samples;
        uint32_t channels = 0;
        try {
            if (!services::read_romfs_file(path, file, media::kNxOpusFileLimit)) {
                error = "RomFS file missing, unreadable, or larger than 8 MiB";
                return false;
            }
            if (!media::decode_nx_opus(file, samples, channels, error)) return false;
        } catch (const std::exception&) {
            error = "could not read or decode the RomFS file";
            return false;
        }
        for (auto& sample : samples) sample *= gain;
        const double seconds = samples.size() / (48000.0 * channels);
        {
            std::lock_guard lock(mu_);
            samples_ = std::move(samples);
            channels_ = channels;
        }
        NXLOG_I("achievements", "unlock sound from RomFS (%.1f s, %u ch)", seconds, channels);
        return true;
    }

    void load(std::stop_token stop, const std::string& path, float gain) {
        std::string error;
        if (stop.stop_requested() || read(path, gain, error)) return;
        std::unique_lock lock(mu_);
        wake_.wait(lock, stop, [&] { return first_notice_; });
        lock.unlock();
        if (!stop.stop_requested() && !read(path, gain, error))
            NXLOG_W("achievements", "unlock sound unavailable (%s), using the chime", error.c_str());
    }

    std::mutex mu_;
    std::condition_variable_any wake_;
    bool first_notice_ = false;
    std::vector<float> samples_;
    uint32_t channels_ = 0;
    std::jthread thread_;   // stops and joins before the cached sound is destroyed
};

struct Session {
    fs::path folder;
    Progress progress;
    std::string version, language, service, build;   // language: resolved on the first unlock (title_language)
    uint64_t interval, settle;
    bool messages, share, sound;
    std::vector<float> chime;   // made once at start when [achievements] sound is on
    std::unique_ptr<UnlockSound> unlock_sound;
    bool sound_started = false;
    bool cache_source = false;
    bool rl_enabled = has_env("RL_SESSION") || has_env("RL_ACH_TEST");
    bool rl_casual = false, rl_cache_source = false;
    std::unique_ptr<Rules> rules, rl_rules;
    std::deque<fs::path> sources;   // rules files not tried yet, best first
    std::unique_ptr<Worker> worker;
    std::optional<ShareNotice> consent;
    Counts counts;
    uint64_t saved_at{};
    uint64_t account_retry_at{};
    std::unordered_map<std::string, std::unordered_map<std::string, bool>> pending_unlocks;
    std::vector<std::string> save_titles;
    std::deque<Notice> notices;
    std::optional<uint64_t> notice_at, share_shown_at;
    bool submitted = false;
    bool progress_warning = false;
    // The list with progress (the F1 menu's Achievements tab, progress.tsv).
    std::vector<ListEntry> entries;                     // filled on first use: the title language is known only then
    std::unordered_map<std::string, Tallies> tallies;   // by account
    std::shared_ptr<const Tracker> tracker;             // null: to be built again
    std::optional<Saver> saver;                         // from the first write on
    uint64_t tally_due{}, tally_save_due{}, tracker_asked{};
    bool tally_changed = false;

    Session(fs::path run, const char* app_version)
        : folder(std::move(run) / "achievements"), progress(folder), version(app_version),
          service(config_get_str("achievements", "service")),
          interval(std::max<int64_t>(1, config_get_int("achievements", "interval_ms", 1000))),
          settle(std::max<int64_t>(0, config_get_int("achievements", "settle_ms", 10000))),
          messages(config_get_bool("achievements", "messages", true)), share(config_get_bool("achievements", "share", true)),
          sound(config_get_bool("achievements", "sound", true)) {
        if (sound && messages) chime = make_chime();
        if (!service.empty() && !valid_service(service)) {
            NXLOG_W("ach", "achievement service must use HTTPS or a loopback HTTP address with a port");
            service.clear();
        }
        const auto override = config_get_str("achievements", "rules");
        cache_source = override.empty();
        DownloadedRules loaded;
        if (cache_source) {
            // A release may ship the rules as data/achievements.json. Not in achievements/: an updater removes what it doesn't know from
            // a folder of the package, and the players' progress is there. With a service the downloaded copy is the newer one.
            sources = {folder.parent_path() / "data" / "achievements.json", folder / "achievements.json"};
            if (!service.empty()) std::swap(sources.front(), sources.back());
            loaded = next_rules();
        } else {
            loaded = load_rules(folder.parent_path() / fs::path(std::u8string(override.begin(), override.end())), true);
        }
        if (rl_enabled) {
            // Keep the SDK's original rules path and session-local edges when launched through RecompLauncher.
            auto legacy = cache_source ? load_rules(folder.parent_path() / "achievements.json", false) : DownloadedRules{};
            rl_cache_source = cache_source && !legacy.rules;
            if (legacy.rules) start_rl(std::move(legacy.rules));
            else start_rl_copy(loaded.json);
        }
        start_local(std::move(loaded.rules));
        if (rules) {
            if (auto text = read_file(folder / "shared.tsv", kHttpLimit)) counts = Counts::from_tsv(*text);
        }
    }

    DownloadedRules next_rules() {
        DownloadedRules loaded;
        while (!loaded.rules && !sources.empty()) {
            loaded = load_rules(sources.front(), false);
            sources.pop_front();
        }
        return loaded;
    }

    bool other_build(const std::unique_ptr<Rules>& loaded) const { return loaded && !loaded->build().empty() && loaded->build() != build; }

    void start_local(std::unique_ptr<Rules> loaded) {
        if (!loaded) return;
        loaded->start(now_ms(), interval, settle);
        if (saved_at) loaded->save_loaded(saved_at - 1);
        NXLOG_I("ach", "achievement rules loaded: %zu", loaded->size());
        rules = std::move(loaded);
    }

    void start_unlock_sound() {
        if (chime.empty() || !rules || rules->sound_path().empty() || std::exchange(sound_started, true)) return;
#if NXRT_HAVE_LIBOPUS
        try {
            unlock_sound = std::make_unique<UnlockSound>(rules->sound_path(), rules->sound_gain());
        } catch (const std::exception&) {
            NXLOG_W("achievements", "could not start the RomFS unlock sound worker, using the chime");
        }
#else
        NXLOG_W("achievements", "unlock sound unavailable (built without libopus), using the chime");
#endif
    }

    void start_rl(std::unique_ptr<Rules> loaded) {
        // Events-only integration with elripalda's Recomp Achievements SDK (see third_party/rl_achievements/VERSION).
        rl_ach_set_info(loaded->game_id(), version.c_str());
        rl_ach_init("", nullptr, nullptr);
        loaded->start(now_ms(), interval, settle);
        if (saved_at) {
            loaded->save_loaded(saved_at - 1);
            rl_ach_save_loaded();
        }
        rl_rules = std::move(loaded);
    }

    void start_rl_copy(const std::string& json) {
        if (json.empty()) return;
        std::string error;
        std::vector<std::string> warnings;
        if (auto copy = Rules::parse(json, error, warnings)) start_rl(std::move(copy));
    }

    void main_loaded(const std::string& build_id) {
        build = build_id;
        // A cache from another executable must never be used to sample this one's memory. The other file may still be for this one.
        DownloadedRules other;
        if (cache_source && other_build(rules)) {
            rules.reset();
            entries.clear();
            tracker.reset();
            unlock_sound.reset();
            sound_started = false;
            do other = next_rules();
            while (other_build(other.rules));
        }
        if (rl_cache_source && other_build(rl_rules)) {
            rl_rules.reset();
            rl_ach_shutdown();
            start_rl_copy(other.json);
        }
        start_local(std::move(other.rules));
        if (service.empty() || worker || !lower_hex(build, 40)) return;
        worker = std::make_unique<Worker>(folder, service, build, version);
        if (share) consent.emplace(folder);
    }

    void queue(Notice notice) {
        notice.serial = ++g_notice_serial;   // process-wide, so a later session never repeats the serial still on screen
        notices.push_back(std::move(notice));
    }

    void flush_save() {
        if (save_titles.empty()) return;
        if (save_titles.size() == 1) queue({"From your save", save_titles.front(), {}, kUnlockNoticeMs});
        else queue({"From your save", std::to_string(save_titles.size()) + " achievements", {}, kUnlockNoticeMs});
        save_titles.clear();
    }

    const std::string& titles_in() {
        // Resolved on first use, not at init: the game profile behind it is cached then, after the host's last config_set.
        if (language.empty()) language = title_language();
        return language;
    }

    bool unlock(const std::string& id, bool earlier) {
        using namespace std::chrono;
        const auto seconds = duration_cast<std::chrono::seconds>(system_clock::now().time_since_epoch()).count();
        const auto result = progress.earn(id, std::max<int64_t>(0, seconds));
        if (result == Progress::Earn::Failed) {
            if (!std::exchange(progress_warning, true)) NXLOG_W("ach", "could not append earned achievement");
            return false;
        }
        if (result == Progress::Earn::Added && messages) {
            const auto& title = rules->title(id.c_str(), titles_in());
            if (earlier) save_titles.push_back(title);
            else queue(unlock_message(title, id, counts));
        }
        return true;
    }

    static void local_unlock(const char* id, const char*, bool earlier, void* user) {
        if (!valid_id(id)) return;   // legacy SDK-only IDs can contain characters reserved by the ledger
        auto& self = *static_cast<Session*>(user);
        const auto pending = self.pending_unlocks.find(self.progress.key());
        if (pending != self.pending_unlocks.end() && pending->second.contains(id)) return;
        if (!self.unlock(id, earlier)) self.pending_unlocks[self.progress.key()].emplace(id, earlier);
    }

    void frame(uint64_t now) {
        if (worker) {
            DownloadedRules downloaded;
            std::optional<Counts> shared;
            worker->results(downloaded, shared);
            if (shared) counts = std::move(*shared);
            if (!rules && downloaded.rules) {
                if (rl_enabled && !rl_rules) start_rl_copy(downloaded.json);
                start_local(std::move(downloaded.rules));
            }
        }
        // Reading can build and cache the RomFS image, so wait for the game's first frame and its final paths and mods.
        start_unlock_sound();
        if (rl_rules) {
            rl_ach_frame();
            if (!rl_casual && g_test_tools.load(std::memory_order_relaxed)) {
                rl_ach_casual("test_tools");
                rl_casual = true;
            }
        }
        const auto saved = g_save_at.load(std::memory_order_relaxed);
        if (saved && saved != saved_at) {
            saved_at = saved;
            if (rules) {
                if (saved - 1 >= rules->quiet_until()) flush_save();
                rules->save_loaded(saved - 1);
            }
            if (rl_rules) {
                rl_rules->save_loaded(saved - 1);
                rl_ach_save_loaded();
            }
        }
        GuestReader reader;
        if (rl_rules) {
            rl_rules->frame(now, reader, [](const char*, const char* event, bool earlier, void*) {
                if (earlier) rl_ach_event_earlier(event);
                else rl_ach_event(event);
            }, nullptr);
        }

        if (!rules) return;
        if (now >= rules->quiet_until()) flush_save();
        if (!rules->due(now)) {
            submit_report(now, false);
            return;
        }
        uint64_t hi = 0, lo = 0;
        services::accapi::opened_user_uid(hi, lo);
        auto account = account_key(hi, lo);
        const bool changed = account != progress.key();
        if (changed) {
            flush_save();
            save_tallies();
            if (worker && submitted) worker->submit({});
            submitted = false;
            if (now < account_retry_at) return;
            if (!progress.select(std::move(account))) {
                if (!std::exchange(progress_warning, true)) NXLOG_W("ach", "could not read earned achievements");
                account_retry_at = now + interval;
                return;
            }
            tally_due = 0;
            tracker.reset();
        }
        const auto size = progress.earned().size();
        if (const auto pending = pending_unlocks.find(progress.key()); pending != pending_unlocks.end()) {
            std::erase_if(pending->second, [&](const auto& entry) { return unlock(entry.first, entry.second); });
            if (pending->second.empty()) pending_unlocks.erase(pending);
        }
        rules->frame(now, reader, local_unlock, this, &progress.earned());
        if (size != progress.earned().size()) tracker.reset();
        // Every check while the list is on screen, else now and then for the file.
        if (now >= tally_due || (tracker_asked && now - tracker_asked < kTrackerAskedMs)) update_tallies(now, reader);
        submit_report(now, size != progress.earned().size());
    }

    fs::path tally_path() const { return folder / "accounts" / progress.key() / "progress.tsv"; }

    const std::vector<ListEntry>& list() {
        if (entries.empty() && rules) entries = rules->list(titles_in());
        return entries;
    }

    void update_tallies(uint64_t now, Reader& reader) {
        tally_due = now + kTallyIntervalMs;
        if (!tallies.contains(progress.key())) {
            auto stored = read_tallies(tally_path());
            if (!stored) return;   // there but unreadable now: try again later
            tallies.emplace(progress.key(), std::move(*stored));
            tracker.reset();
        }
        const auto values = rules->values(reader, &progress.earned());
        const auto& items = list();
        // Without a loaded save every counter reads 0: keep what the last save said.
        bool playing = false;
        for (size_t i = 0; i < items.size(); ++i) playing |= !items[i].meta && values[i].value_or(0) != 0;
        if (playing) {
            auto& mine = tallies[progress.key()];
            for (size_t i = 0; i < items.size(); ++i) {
                if (!values[i]) continue;
                const auto found = mine.find(items[i].id);
                const Tally before = found == mine.end() ? Tally{} : found->second;
                const Tally after{*values[i], std::max(before.best, *values[i])};
                if (after == before || !valid_id(items[i].id)) continue;
                mine.insert_or_assign(items[i].id, after);
                tally_changed = true;
                tracker.reset();
            }
        }
        if (tally_changed && now >= tally_save_due) {
            save_tallies();
            tally_save_due = now + kTallySaveMs;
        }
    }

    void save_tallies() {
        if (!std::exchange(tally_changed, false) || progress.key().empty()) return;
        if (!saver) saver.emplace();
        saver->save(tally_path(), tallies[progress.key()]);
    }

    std::shared_ptr<const Tracker> track(uint64_t now) {
        tracker_asked = now;
        if (!rules) return {};
        if (tracker) return tracker;
        const auto mine = tallies.find(progress.key());
        auto rows = std::make_shared<Tracker>();
        for (const auto& item : list()) {
            TrackerEntry row{item.id, item.title, item.desc, item.category, item.record, item.spoiler};
            if (mine != tallies.end()) {
                if (const auto tally = mine->second.find(item.id); tally != mine->second.end()) {
                    row.current = tally->second.current;
                    row.best = tally->second.best;
                }
            }
            if (item.record) {
                const auto next = std::ranges::upper_bound(item.tiers, row.best);
                row.tiers = static_cast<uint32_t>(item.tiers.size());
                row.tiers_done = static_cast<uint32_t>(next - item.tiers.begin());
                row.done = next == item.tiers.end();
                row.target = row.done ? item.tiers.back() : *next;
            } else {
                row.done = progress.earned().contains(item.id);
                row.target = item.target;
            }
            rows->push_back(std::move(row));
        }
        tracker = std::move(rows);
        return tracker;
    }

    void submit_report(uint64_t now, bool earned_more) {
        if ((!submitted || earned_more) && !progress.key().empty() && can_share() && consent->allow(now)) {
            worker->submit(ReportData{progress.key(), rules->list_version(), progress.earned()});
            submitted = true;
        }
    }

    bool can_share() const {
        return consent && rules && rules->build() == build && !rules->list_version().empty();
    }

    bool sharing_visible(uint64_t now) const {
        return can_share() && (consent->pending() || (share_shown_at && now - *share_shown_at < kNoticeDelayMs));
    }

    Notice overlay(uint64_t now) {
        if (sharing_visible(now)) return kShareNotice;
        if (notice_at && !notices.empty() && now - *notice_at >= notices.front().duration_ms) {
            notices.pop_front();
            notice_at.reset();
        }
        return notices.empty() ? Notice{} : notices.front();
    }

    void drawn(const Notice& text, uint64_t now) {
        if (text == kShareNotice) {
            if (can_share() && consent->pending()) {
                consent->shown(now);
                share_shown_at = now;
            }
        } else if (!notices.empty() && notices.front() == text && !notice_at) {
            notice_at = now;
            if (!chime.empty() && (!unlock_sound || !unlock_sound->play())) audio::play_ui_sound(chime, 1);
        }
    }
};

std::mutex g_session_mu;
std::unique_ptr<Session> g_session;

}  // namespace

void init(const char* version) {
    if (!config_get_bool("achievements", "enable", true)) return;
    std::lock_guard lock(g_session_mu);
    if (g_session) return;
    g_save_at.store(0, std::memory_order_relaxed);
    g_test_tools.store(false, std::memory_order_relaxed);
    try {
        auto session = std::make_unique<Session>(fs::current_path(), version ? version : "");
        if (!session->rules && !session->rl_rules && session->service.empty()) return;
        g_session = std::move(session);
        g_active.store(true, std::memory_order_release);
    } catch (const std::exception&) {
        NXLOG_W("ach", "could not initialize achievements");
    }
}

void main_loaded(const std::string& build_id) {
    std::lock_guard lock(g_session_mu);
    if (g_session) {
        try {
            g_session->main_loaded(build_id);
        } catch (const std::exception&) {
            NXLOG_W("ach", "could not start the achievement service worker");
        }
    }
}

void shutdown() {
    std::unique_ptr<Session> session;
    {
        std::lock_guard lock(g_session_mu);
        g_active.store(false, std::memory_order_release);
        session = std::move(g_session);
    }
    if (!session) return;
    session->worker.reset();
    session->save_tallies();
    if (session->rl_rules) rl_ach_shutdown();
}

void frame() {
    if (!g_active.load(std::memory_order_acquire)) return;
    std::lock_guard lock(g_session_mu);
    if (g_session) g_session->frame(now_ms());
}

std::string Notice::text() const {
    std::string line = label.empty() ? title : label + ": " + title;
    if (!detail.empty()) line += ", " + detail;
    return line;
}

Notice overlay_notice() {
    if (!g_active.load(std::memory_order_acquire)) return {};
    std::lock_guard lock(g_session_mu);
    return g_session ? g_session->overlay(now_ms()) : Notice{};
}

void overlay_notice_drawn(const Notice& text) {
    std::lock_guard lock(g_session_mu);
    if (g_session) g_session->drawn(text, now_ms());
}

bool has_tracker() {
    if (!g_active.load(std::memory_order_acquire)) return false;
    std::lock_guard lock(g_session_mu);
    return g_session && g_session->rules;
}

std::shared_ptr<const Tracker> tracker() {
    if (!g_active.load(std::memory_order_acquire)) return {};
    std::lock_guard lock(g_session_mu);
    return g_session ? g_session->track(now_ms()) : nullptr;
}

void save_read() {
    if (!g_active.load(std::memory_order_relaxed)) return;
    const uint64_t now = now_ms() + 1;
    auto last = g_save_at.load(std::memory_order_relaxed);
    while (!last || (now >= last && now - last >= kSaveDebounceMs)) {
        if (g_save_at.compare_exchange_weak(last, now, std::memory_order_relaxed)) return;
    }
}

void test_tools_used() {
    if (g_active.load(std::memory_order_relaxed)) g_test_tools.store(true, std::memory_order_relaxed);
}

}  // namespace nxrt::ach
