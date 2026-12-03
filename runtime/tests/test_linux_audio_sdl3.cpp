// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)
#include "test_framework.h"

#include "nxrt/audio_sink.h"
#include "nxrt/config.h"

#if defined(NXRT_HAVE_SDL3_AUDIO)
#include <SDL3/SDL.h>

#include <array>
#include <chrono>
#include <memory>
#include <thread>

#include "../src/linux/audio_sdl3.h"
#include "nxrt/platform.h"
#endif

NXTEST_GROUP(linux_audio_sdl3)

namespace {
using namespace nxrt::audio;

struct RestoreAudio {
    ~RestoreAudio() {
        set_sink(nullptr);
        nxrt::config_clear();
    }
};

#if defined(NXRT_HAVE_SDL3_AUDIO)
bool dummy_audio() {
    if (!SDL_WasInit(SDL_INIT_AUDIO)) SDL_SetHintWithPriority(SDL_HINT_AUDIO_DRIVER, "dummy", SDL_HINT_OVERRIDE);
    if (!init_sdl3_audio()) return false;
    if (std::string(SDL_GetCurrentAudioDriver()) == "dummy") return true;
    nxtest::skip("requires SDL_AUDIO_DRIVER=dummy before SDL audio is initialized");
    return false;
}
#endif
}  // namespace

#if defined(NXRT_HAVE_SDL3_AUDIO)
NXTEST(dummy_playback_device_ids_map_back_to_endpoints) {
    if (!dummy_audio()) {
        REQUIRE(SDL_WasInit(SDL_INIT_AUDIO));
        return;
    }
    const auto devices = list_output_devices();
    REQUIRE(devices.size() == 1);
    const auto& d = devices.front();
    CHECK(!d.name.empty());
    CHECK(d.is_default);
    CHECK(default_output_id() == d.id);
    const auto id = find_sdl3_output_device(d.name);
    CHECK(SDL_IsAudioDevicePhysical(id));
    CHECK(sdl3_output_device_present(id));
    CHECK(d.id == std::to_wstring(id));
    CHECK_EQ(find_sdl3_output_device("  " + std::to_string(id) + " "), id);
    CHECK_EQ(find_sdl3_output_device("not a playback device"), 0u);
    CHECK_EQ(find_sdl3_output_device(" Default "), SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    CHECK_EQ(find_sdl3_output_device(""), SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
}

NXTEST(stream_gain_and_boost_limit_the_pcm_sent_to_sdl) {
    // Read back converted PCM from an unbound stream, with no audio thread to consume it first.
    constexpr SDL_AudioSpec spec{SDL_AUDIO_S16, 2, 48000};
    const std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> stream(SDL_CreateAudioStream(&spec, &spec), SDL_DestroyAudioStream);
    REQUIRE(stream);
    Sdl3Volume volume;
    std::array<int16_t, 4> quiet{};
    quiet.fill(2000);
    std::array<int16_t, 4> out{};
    REQUIRE(volume.put(stream.get(), quiet.data(), 2, 2, 48000, 0.5f));
    CHECK_EQ(SDL_GetAudioStreamData(stream.get(), out.data(), sizeof(out)), static_cast<int>(sizeof(out)));
    CHECK_EQ(out[0], 1000);

    // A quiet lead-in lets the limiter release to the boost. A following peak must apply one gain to both channels of a frame.
    std::vector<int16_t> lead_in(48000 * 2, 2000);
    REQUIRE(volume.put(stream.get(), lead_in.data(), 48000, 2, 48000, 2.0f));
    REQUIRE(SDL_GetAudioStreamData(stream.get(), lead_in.data(), lead_in.size() * sizeof(int16_t)) ==
            static_cast<int>(lead_in.size() * sizeof(int16_t)));
    CHECK(lead_in.back() >= 3995);
    const std::array<int16_t, 4> loud{30000, -15000, -32768, 16384};
    REQUIRE(volume.put(stream.get(), loud.data(), 2, 2, 48000, 2.0f));
    CHECK_EQ(SDL_GetAudioStreamData(stream.get(), out.data(), sizeof(out)), static_cast<int>(sizeof(out)));
    CHECK_EQ(out[0], 32000);
    CHECK_EQ(out[1], -16000);
    CHECK_EQ(out[2], -32000);
    CHECK_EQ(out[3], 16000);
    CHECK_EQ(loud[0], 30000);

    REQUIRE(volume.put(stream.get(), quiet.data(), 2, 2, 48000, 0.0f));
    CHECK_EQ(SDL_GetAudioStreamData(stream.get(), out.data(), sizeof(out)), static_cast<int>(sizeof(out)));
    CHECK((out == std::array<int16_t, 4>{}));
    CHECK_EQ(volume.limiter.gain, 1.0f);
}

NXTEST(host_aliases_open_and_dummy_clock_drains_the_bounded_queue) {
    if (!dummy_audio()) {
        REQUIRE(SDL_WasInit(SDL_INIT_AUDIO));
        return;
    }
    const RestoreAudio restore;
    nxrt::config_set("audio", "stats_interval", "0");
    for (const char* alias : {"auto", "xaudio2"}) {
        nxrt::config_set("audio", "sink", alias);
        nxrt::config_set("audio", "device", alias[0] == 'a' ? "default" : "missing output device");
        auto host = sink();
        CHECK_EQ(std::string(host->name()), "sdl3");
        REQUIRE(host->open(48000, 2));
        CHECK(host->has_device_clock());
        CHECK_EQ(host->queued_frames(), 0u);
        CHECK_EQ(host->stats().underruns, 0u);

        const std::vector<int16_t> pcm(48000 * 2, 0);
        CHECK_EQ(host->write(pcm.data(), 48000), 12000u);
        CHECK_EQ(host->stats().frames_dropped, 36000u);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (host->queued_frames() != 0 && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK_EQ(host->queued_frames(), 0u);
        CHECK_EQ(host->stats().underruns, 1u);

        REQUIRE(host->open(48000, 6));
        CHECK_EQ(host->write(pcm.data(), 240), 240u);
        CHECK_EQ(host->stats().frames_accepted, 12240u);
        host->close();
        CHECK(!host->has_device_clock());
        set_sink(nullptr);
    }
}

NXTEST(named_stream_reopens_on_the_default_after_a_removal_event) {
    if (!dummy_audio()) {
        REQUIRE(SDL_WasInit(SDL_INIT_AUDIO));
        return;
    }
    const RestoreAudio restore;
    const auto devices = list_output_devices();
    REQUIRE(devices.size() == 1);
    const auto id = find_sdl3_output_device(devices.front().name);
    REQUIRE(id != 0 && id != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK);
    nxrt::config_set("audio", "device", std::to_string(id).c_str());
    auto host = make_sdl3_sink();
    REQUIRE(host->open(48000, 2));

    SDL_Event removed{};
    removed.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
    removed.adevice.which = id;
    REQUIRE(SDL_PushEvent(&removed));
    CHECK(!host->has_device_clock());

    // The dummy endpoint still exists, so ask the sink to reopen on the system default rather than on the same numeric id.
    nxrt::config_set("audio", "device", "default");
    const std::array<int16_t, 480> pcm{};
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!host->has_device_clock() && std::chrono::steady_clock::now() < until) {
        host->write(pcm.data(), 240);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(host->has_device_clock());
    CHECK_EQ(host->write(pcm.data(), 240), 240u);
    REQUIRE(SDL_PushEvent(&removed));
    CHECK(host->has_device_clock());   // the default-following stream leaves physical migration to SDL
    SDL_FlushEvent(SDL_EVENT_AUDIO_DEVICE_REMOVED);
}

NXTEST(platform_shutdown_leaves_a_live_audio_stream_running) {
    if (!dummy_audio()) {
        REQUIRE(SDL_WasInit(SDL_INIT_AUDIO));
        return;
    }
    const RestoreAudio restore;
    nxrt::config_set("audio", "device", "default");
    auto host = make_sdl3_sink();
    REQUIRE(host->open(48000, 2));
    nxrt::platform::InitOptions options{};
    options.gamepads = false;
    REQUIRE(nxrt::platform::init(options));
    nxrt::platform::shutdown();
    CHECK(!SDL_WasInit(SDL_INIT_VIDEO));
    REQUIRE(SDL_WasInit(SDL_INIT_AUDIO));
    const std::array<int16_t, 480> pcm{};
    CHECK_EQ(host->write(pcm.data(), 240), 240u);
}
#else
NXTEST(core_build_keeps_the_null_sink_and_empty_device_list) {
    const RestoreAudio restore;
    nxrt::config_set("audio", "stats_interval", "0");
    CHECK(!make_sdl3_sink());
    CHECK(list_output_devices().empty());
    CHECK(default_output_id().empty());
    for (const char* alias : {"auto", "xaudio2"}) {
        nxrt::config_set("audio", "sink", alias);
        CHECK_EQ(std::string(sink()->name()), "null");
        set_sink(nullptr);
    }
}
#endif
#endif
