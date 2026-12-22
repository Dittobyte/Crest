// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <SDL3/SDL_audio.h>

#include "nxrt/audio_post.h"
#include "nxrt/audio_sink.h"

namespace nxrt::audio {

bool init_sdl3_audio();
SDL_AudioDeviceID find_sdl3_output_device(const std::string& want);
bool sdl3_output_device_present(SDL_AudioDeviceID id);

// Gain up to unity belongs to the stream (including mute on already queued PCM). Boost only the new PCM.
struct Sdl3Volume {
    bool put(SDL_AudioStream* stream, const int16_t* pcm, uint32_t frames, uint32_t channels, uint32_t rate, float volume);

    BoostLimiter limiter;
    std::vector<int16_t> scratch;
    float stream_gain = -1.0f;
    PostState post;   // [audio] night_mode, crossfeed, balance, levels (audio_post.h)
};

}  // namespace nxrt::audio
