// SPDX-License-Identifier: GPL-3.0-or-later
// Short runtime sounds (an achievement chime) mixed into the game's own audio output (include/nxrt/audio_sink.h). A wrapper around
// the host sink adds the pending sound to the frames the game writes, so it follows the master volume, the mute and the WAV tee.
#include <algorithm>
#include <cmath>
#include <mutex>
#include <utility>
#include <vector>

#include "nxrt/audio_sink.h"

namespace nxrt::audio {
namespace {

std::mutex g_mu;
std::vector<float> g_sound;   // mono, 48 kHz, -1..1
double g_pos = 0.0;           // read position in g_sound (48 kHz samples)

class UiMixSink final : public AudioSink {
public:
    explicit UiMixSink(std::shared_ptr<AudioSink> inner) : inner_(std::move(inner)) {}
    bool open(uint32_t sample_rate, uint32_t channels) override {
        rate_ = sample_rate;
        channels_ = channels;
        return inner_->open(sample_rate, channels);
    }
    void close() override { inner_->close(); }
    uint32_t write(const int16_t* pcm, uint32_t frames) override {
        std::unique_lock lk(g_mu, std::try_to_lock);   // never wait on the audio thread; a busy lock leaves the sound for the next write
        if (!lk.owns_lock() || g_sound.empty() || !pcm || !rate_ || !channels_) return inner_->write(pcm, frames);
        mixed_.assign(pcm, pcm + static_cast<size_t>(frames) * channels_);
        const double step = 48000.0 / static_cast<double>(rate_);
        const uint32_t front = std::min<uint32_t>(channels_, 2);   // left and right (front pair of a 5.1 layout)
        for (uint32_t f = 0; f < frames && g_pos + 1.0 < static_cast<double>(g_sound.size()); ++f, g_pos += step) {
            const size_t i = static_cast<size_t>(g_pos);
            const float frac = static_cast<float>(g_pos - static_cast<double>(i));
            const float v = (g_sound[i] + (g_sound[i + 1] - g_sound[i]) * frac) * 32767.0f;
            for (uint32_t c = 0; c < front; ++c) {
                int16_t& s = mixed_[static_cast<size_t>(f) * channels_ + c];
                s = static_cast<int16_t>(std::clamp(std::lrint(static_cast<float>(s) + v), -32768L, 32767L));
            }
        }
        if (g_pos + 1.0 >= static_cast<double>(g_sound.size())) {
            g_sound.clear();
            g_pos = 0.0;
        }
        lk.unlock();
        return inner_->write(mixed_.data(), frames);
    }
    uint32_t queued_frames() override { return inner_->queued_frames(); }
    bool has_device_clock() const override { return inner_->has_device_clock(); }
    const char* name() const override { return inner_->name(); }
    SinkStats stats() override { return inner_->stats(); }

private:
    std::shared_ptr<AudioSink> inner_;
    uint32_t rate_ = 0, channels_ = 0;
    std::vector<int16_t> mixed_;
};

}  // namespace

std::shared_ptr<AudioSink> make_ui_mix(std::shared_ptr<AudioSink> inner) { return std::make_shared<UiMixSink>(std::move(inner)); }

void play_ui_sound(std::vector<float> mono_48k) {
    std::lock_guard lk(g_mu);
    g_sound = std::move(mono_48k);   // a new sound replaces one still playing
    g_pos = 0.0;
}

}  // namespace nxrt::audio
