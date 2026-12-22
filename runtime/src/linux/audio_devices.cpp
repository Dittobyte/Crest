// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/audio_sink.h"

#if defined(NXRT_HAVE_SDL3_AUDIO)
// After Recompia (Dittobyte/Recompia, runtime/src/services/audio_sdl3.cpp at cc422cb3).
#include <SDL3/SDL.h>

#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>

#include "audio_sdl3.h"
#include "nxrt/log.h"
#endif

namespace nxrt::audio {

#if defined(NXRT_HAVE_SDL3_AUDIO)
namespace {

struct Device {
    SDL_AudioDeviceID id;
    std::string name;
};

using PlaybackIds = std::unique_ptr<SDL_AudioDeviceID[], decltype(&SDL_free)>;

std::vector<Device> playback_devices() {
    int count = 0;
    const PlaybackIds ids(SDL_GetAudioPlaybackDevices(&count), SDL_free);
    std::vector<Device> devices;
    for (int i = 0; i < count; ++i) {
        // A device can disappear between enumeration and lookup.
        if (const char* name = SDL_GetAudioDeviceName(ids[i])) devices.push_back({ids[i], name});
    }
    return devices;
}

std::string lower_trim(std::string s) {
    const size_t first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    s = s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

}  // namespace

bool init_sdl3_audio() {
    // The settings page and the sink share one audio subsystem for the process. Do not take a ref on each refresh or reopen.
    static std::mutex mu;
    static bool warned = false;
    std::lock_guard<std::mutex> lk(mu);
    if (SDL_WasInit(SDL_INIT_AUDIO) || SDL_InitSubSystem(SDL_INIT_AUDIO)) return true;
    if (!warned) {
        NXLOG_W("audio", "SDL3 audio does not initialize: %s", SDL_GetError());
        warned = true;
    }
    return false;
}

SDL_AudioDeviceID find_sdl3_output_device(const std::string& want) {
    const std::string key = lower_trim(want);
    if (key.empty() || key == "default") return SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    const auto devices = playback_devices();
    for (const Device& d : devices) if (std::to_string(d.id) == key) return d.id;
    for (const Device& d : devices) if (lower_trim(d.name) == key) return d.id;
    for (const Device& d : devices) if (lower_trim(d.name).find(key) != std::string::npos) return d.id;
    return 0;
}

bool sdl3_output_device_present(SDL_AudioDeviceID id) {
    int count = 0;
    const PlaybackIds ids(SDL_GetAudioPlaybackDevices(&count), SDL_free);
    if (!ids) return true;   // enumeration failed, not evidence that the device went away
    return std::find(ids.get(), ids.get() + count, id) != ids.get() + count;
}

std::vector<OutputDevice> list_output_devices() {
    if (!init_sdl3_audio()) return {};
    const char* def = SDL_GetAudioDeviceName(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    const std::string default_name = def ? def : "";
    std::vector<OutputDevice> out;
    bool marked_default = false;
    for (const Device& d : playback_devices()) {
        // SDL exposes the current default's name, not its physical id. If names collide, mark the first match.
        const bool is_default = !marked_default && !default_name.empty() && d.name == default_name;
        // id_utf8 is what the menus store in [audio] device: the name, since SDL3's numeric ids only hold for this run (the name
        // is matched again at the next start, as the menus of older versions stored it).
        const std::string name = d.name.empty() ? "Audio device" : d.name;
        OutputDevice o;
        o.id = std::to_wstring(d.id);
        o.id_utf8 = name;
        o.name = name;
        o.is_default = is_default;
        out.push_back(std::move(o));
        marked_default |= is_default;
    }
    return out;
}

std::wstring default_output_id() {
    for (const OutputDevice& d : list_output_devices()) if (d.is_default) return d.id;
    return {};
}
#else
// Core-only builds do not link SDL3 and have no host output devices.
std::vector<OutputDevice> list_output_devices() { return {}; }
std::wstring default_output_id() { return {}; }
#endif

}  // namespace nxrt::audio
