// SPDX-License-Identifier: GPL-3.0-or-later
// After Recompia (Dittobyte/Recompia, runtime/src/services/audio_sdl3.cpp at cc422cb3).
// Recompia's SDL3 sink is by mishap (a2f42a19), with PipeWire period tuning by Piktrip (27d66dd3).
#include "nxrt/audio_sink.h"

#if defined(NXRT_HAVE_SDL3_AUDIO)
#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>

#include "../linux/audio_sdl3.h"
#include "nxrt/config.h"
#include "nxrt/log.h"

namespace nxrt::audio {

bool Sdl3Volume::put(SDL_AudioStream* stream, const int16_t* pcm, uint32_t frames, uint32_t channels, uint32_t rate, float volume) {
    const float gain = std::min(volume, 1.0f);
    if (gain != stream_gain) {
        if (!SDL_SetAudioStreamGain(stream, gain)) return false;
        stream_gain = gain;
    }
    if (volume <= 1.0f) limiter = {};
    if (!frames) return true;
    const size_t samples = static_cast<size_t>(frames) * channels;
    const bool processed = post_active();   // night mode, crossfeed, balance, levels: after the boost, as the XAudio2 sink does
    if (volume > 1.0f || processed) {
        scratch.assign(pcm, pcm + samples);
        if (volume > 1.0f) apply_boost(scratch.data(), frames, channels, volume, rate, limiter);
        if (processed) apply_post_s16(scratch.data(), frames, channels, rate, post);
        pcm = scratch.data();
    }
    return SDL_PutAudioStreamData(stream, pcm, static_cast<int>(samples * sizeof(*pcm)));
}

namespace {

using Clock = std::chrono::steady_clock;

class Sdl3Sink final : public AudioSink {
public:
    ~Sdl3Sink() override { close(); }

    bool open(uint32_t sample_rate, uint32_t channels) override {
        std::lock_guard<std::mutex> lk(mu_);
        close_locked();
        if ((channels != 2 && channels != 6) || sample_rate < 1000 || sample_rate > 200000) {
            NXLOG_W("audio", "SDL3: unsupported format (%u Hz, %u channels)", sample_rate, channels);
            return false;
        }
        rate_ = sample_rate;
        channels_ = channels;
        stats_.sample_rate = rate_;
        next_device_check_ = Clock::now() + std::chrono::seconds(1);
        if (open_output(config_get_str("audio", "device", "default"), true)) return true;
        NXLOG_W("audio", "SDL3: no output device could be opened: %s", SDL_GetError());
        return false;
    }

    void close() override {
        std::lock_guard<std::mutex> lk(mu_);
        close_locked();
    }

    uint32_t write(const int16_t* pcm, uint32_t frames) override {
        std::lock_guard<std::mutex> lk(mu_);
        follow_device();
        stats_.frames_written += frames;
        uint32_t take = 0;
        if (pcm && frames && has_device_clock()) {
            // The renderer aims for about 40 ms. Cap the backlog at 250 ms if the device stops draining.
            const uint32_t max_frames = rate_ / 4;
            const uint32_t held = queued_locked();
            note_queue(held);
            take = std::min(frames, max_frames > held ? max_frames - held : 0);
            if (!volume_.put(stream_, pcm, take, channels_, rate_, effective_volume())) {
                NXLOG_W("audio", "SDL3: could not submit audio: %s", SDL_GetError());
                logical_id_.store(0);
                take = 0;
            }
            if (take) {
                empty_ = false;
                stats_.queued_peak_frames = std::max(stats_.queued_peak_frames, queued_locked());
            }
        }
        stats_.frames_accepted += take;
        stats_.frames_dropped += frames - take;
        return take;
    }

    uint32_t queued_frames() override {
        std::lock_guard<std::mutex> lk(mu_);
        if (!has_device_clock()) return 0;
        const uint32_t held = queued_locked();
        note_queue(held);
        return held;
    }

    bool has_device_clock() const override { return logical_id_.load() != 0; }
    const char* name() const override { return "sdl3"; }

    SinkStats stats() override {
        std::lock_guard<std::mutex> lk(mu_);
        return stats_;
    }

private:
    static bool SDLCALL device_event(void* ctx, SDL_Event* event) {
        if (event->type == SDL_EVENT_AUDIO_DEVICE_REMOVED && !event->adevice.recording) {
            auto& sink = *static_cast<Sdl3Sink*>(ctx);
            // A physical removal invalidates only an explicitly opened endpoint. SDL can migrate a default stream.
            // A logical removal invalidates the stream itself. Reopen on write, not here.
            const SDL_AudioDeviceID removed = event->adevice.which;
            SDL_AudioDeviceID logical = sink.logical_id_.load();
            if (removed && logical && (removed == logical || removed == sink.physical_id_.load())) {
                sink.logical_id_.compare_exchange_strong(logical, 0);
            }
        }
        return true;
    }

    uint32_t queued_locked() const {
        // SDL reports unconsumed input bytes, not the converted bytes sent to the device.
        const int bytes = SDL_GetAudioStreamQueued(stream_);
        return bytes > 0 ? static_cast<uint32_t>(bytes) / (channels_ * sizeof(int16_t)) : 0;
    }

    void note_queue(uint32_t held) {
        if (!held && !empty_) ++stats_.underruns;
        empty_ = held == 0;
        if (held && (!stats_.queued_low_frames || held < stats_.queued_low_frames)) stats_.queued_low_frames = held;
    }

    bool open_output(const std::string& want, bool log_fallback) {
        opened_want_ = want;
        if (!init_sdl3_audio()) return false;
        // Shorter PipeWire periods let a small guest audout buffer pool refill before a burst of returned buffers drains it.
        const char* driver = SDL_GetCurrentAudioDriver();
        if (driver && SDL_strcmp(driver, "pipewire") == 0) {
            SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512", SDL_HINT_DEFAULT);
        }
        const SDL_AudioDeviceID device = find_sdl3_output_device(want);
        if (device != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) {
            if (device && start_stream(device)) return true;
            if (log_fallback) {
                if (device) NXLOG_W("audio", "SDL3: device '%s' did not open (%s), using the default device", want.c_str(), SDL_GetError());
                else NXLOG_W("audio", "SDL3: no output device matches '%s', using the default device", want.c_str());
            }
        }
        return start_stream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    }

    bool start_stream(SDL_AudioDeviceID device) {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, static_cast<int>(channels_), static_cast<int>(rate_)};
        auto* next = SDL_OpenAudioDeviceStream(device, &spec, nullptr, nullptr);
        if (!next) return false;
        if (!SDL_ResumeAudioStreamDevice(next)) {
            SDL_DestroyAudioStream(next);
            return false;
        }
        // Keep a working fallback until its replacement has opened and started.
        stop_stream();
        stream_ = next;
        // The default stream follows system default changes without losing its SDL queue.
        const SDL_AudioDeviceID physical = device == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK ? 0 : device;
        physical_id_.store(physical);
        logical_id_.store(SDL_GetAudioStreamDevice(stream_));
        watching_ = SDL_AddEventWatch(device_event, this);
        const char* name = physical ? SDL_GetAudioDeviceName(physical) : nullptr;
        NXLOG_I("audio", "SDL3: opened %u Hz, %u channels, %s", rate_, channels_, name ? name : "system default");
        set_output_roles(roles_for(channels_), channels_);   // the speaker test's list and the overlay's output line
        set_output_status(std::string("SDL3, ") + (channels_ == 6 ? "5.1" : "stereo") + ", " + (name ? name : "default device"));
        return true;
    }

    void follow_device() {
        if (!rate_) return;
        const auto now = Clock::now();
        if (now < next_device_check_) return;
        next_device_check_ = now + std::chrono::seconds(1);
        const std::string want = config_get_str("audio", "device", "default");
        const bool changed = want != opened_want_;
        // The physical list also detects a lost named device when no window is pumping SDL events.
        const SDL_AudioDeviceID physical = physical_id_.load();
        const bool lost = stream_ && (!has_device_clock() || (physical && !sdl3_output_device_present(physical)));
        if (!changed && stream_ && !lost) {
            if (!physical) {
                const SDL_AudioDeviceID preferred = find_sdl3_output_device(want);
                if (preferred && preferred != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK) start_stream(preferred);
            }
            return;
        }
        if (changed || lost) NXLOG_I("audio", "SDL3: %s, reopening the output", changed ? "another device was chosen" : "device lost");
        stop_stream();
        open_output(want, changed || lost);
    }

    void stop_stream() {
        logical_id_.store(0);
        if (watching_) SDL_RemoveEventWatch(device_event, this);
        watching_ = false;
        if (stream_) SDL_DestroyAudioStream(stream_);
        stream_ = nullptr;
        physical_id_ = 0;
        empty_ = true;
        volume_.limiter = {};
        volume_.stream_gain = -1.0f;
        volume_.post = PostState{};
    }

    void close_locked() {
        if (stream_) NXLOG_I("audio", "%s", format_stats(name(), stats_).c_str());
        rate_ = 0;
        stop_stream();
    }

    std::mutex mu_;
    SDL_AudioStream* stream_ = nullptr;
    std::atomic<SDL_AudioDeviceID> logical_id_{0};
    std::atomic<SDL_AudioDeviceID> physical_id_{0};   // zero for a default-following stream
    std::string opened_want_;
    Clock::time_point next_device_check_{};
    uint32_t rate_ = 0;
    uint32_t channels_ = 0;
    bool watching_ = false;
    bool empty_ = true;
    Sdl3Volume volume_;
    SinkStats stats_{};
};

}  // namespace

std::shared_ptr<AudioSink> make_sdl3_sink() { return std::make_shared<Sdl3Sink>(); }

}  // namespace nxrt::audio

#else

namespace nxrt::audio {

std::shared_ptr<AudioSink> make_sdl3_sink() { return nullptr; }

}  // namespace nxrt::audio

#endif
