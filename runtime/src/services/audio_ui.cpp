// SPDX-License-Identifier: GPL-3.0-or-later
// Short runtime sounds mixed into the game's own audio output (include/nxrt/audio_sink.h). A wrapper around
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
std::vector<float> g_sound;   // interleaved mono or stereo at 48 kHz
uint32_t g_sound_channels = 1;
double g_pos = 0.0;           // read position in g_sound (48 kHz frames)
double g_game_gain = 1.0, g_target_gain = 1.0, g_ramp_left = 0.0;
constexpr double kAttack = 0.080, kRelease = 0.500;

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
        if (!lk.owns_lock()) return inner_->write(pcm, frames);
        if ((g_sound.empty() && g_game_gain == 1.0) || !pcm || !frames || !rate_ || !channels_) {
            lk.unlock();
            return inner_->write(pcm, frames);
        }
        mixed_.assign(pcm, pcm + static_cast<size_t>(frames) * channels_);
        const double seconds = 1.0 / rate_, step = 48000.0 / rate_;
        const uint32_t front = std::min<uint32_t>(channels_, 2);   // left and right (front pair of a 5.1 layout)
        const size_t sound_frames = g_sound.size() / g_sound_channels;
        for (uint32_t f = 0; f < frames && (!g_sound.empty() || g_game_gain != 1.0); ++f) {
            int16_t* frame = mixed_.data() + static_cast<size_t>(f) * channels_;
            const bool playing = !g_sound.empty();
            const size_t i = static_cast<size_t>(g_pos);
            const size_t next = playing ? std::min(i + 1, sound_frames - 1) : 0;
            const float frac = static_cast<float>(g_pos - static_cast<double>(i));
            for (uint32_t c = 0; c < channels_; ++c) {
                double sample = frame[c] * g_game_gain;
                if (playing && c < front) {
                    const uint32_t ui_ch = g_sound_channels == 1 ? 0 : c;
                    const double a = g_sound[i * g_sound_channels + ui_ch], b = g_sound[next * g_sound_channels + ui_ch];
                    sample += (a + (b - a) * frac) * 32767.0;
                }
                frame[c] = static_cast<int16_t>(std::lrint(std::clamp(sample, -32768.0, 32767.0)));
            }
            if (g_ramp_left > seconds) {
                g_game_gain += (g_target_gain - g_game_gain) * seconds / g_ramp_left;
                g_ramp_left -= seconds;
            } else {
                g_game_gain = g_target_gain;
                g_ramp_left = 0.0;
            }
            if (playing && (g_pos += step) >= static_cast<double>(sound_frames)) {
                g_sound.clear();
                g_pos = 0.0;
                g_target_gain = 1.0;
                g_ramp_left = kRelease;
            }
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

void play_ui_sound(std::vector<float> interleaved_48k, uint32_t channels, float duck_level) {
    if ((channels != 1 && channels != 2) || interleaved_48k.empty() || interleaved_48k.size() % channels) return;
    std::lock_guard lk(g_mu);
    g_sound = std::move(interleaved_48k);   // a new sound replaces one still playing
    g_sound_channels = channels;
    g_pos = 0.0;
    g_target_gain = std::isfinite(duck_level) ? std::clamp(duck_level, 0.0f, 1.0f) : 1.0f;
    if (g_target_gain == 1.0) g_game_gain = 1.0;
    g_ramp_left = kAttack;
}

}  // namespace nxrt::audio
