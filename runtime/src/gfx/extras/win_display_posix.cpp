// SPDX-License-Identifier: GPL-3.0-or-later
// After Recompia (Dittobyte/Recompia, runtime/src/gfx/extras/win_display_posix.cpp at cc422cb3).
// SDL reports the Wayland window's HDR headroom. Without that information, keep automatic output in SDR.
#include "extras/win_display.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <cmath>
#include <cstdio>

namespace nxrt::extras {
namespace {

std::atomic<SDL_PropertiesID> g_window_props{0};

}  // namespace

void set_display_hdr_window_properties(uint32_t properties) {
    g_window_props.store(properties, std::memory_order_release);
}

bool query_display_hdr(void*, DisplayHdrInfo* out) {
    if (!out) return false;
    *out = DisplayHdrInfo{};
    const SDL_PropertiesID props = g_window_props.load(std::memory_order_acquire);
    if (!props) {
        std::snprintf(out->how, sizeof out->how, "no SDL window");
        return false;
    }

    out->valid = true;
    std::snprintf(out->monitor, sizeof out->monitor, "of the window");
    out->hdr_enabled = SDL_GetBooleanProperty(props, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
    if (out->hdr_enabled) {
        constexpr float kScRgbWhiteNits = 80.0f;   // SDL reports SDR white in linear scRGB units.
        const float white = SDL_GetFloatProperty(props, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0f) * kScRgbWhiteNits;
        const float headroom = SDL_GetFloatProperty(props, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 1.0f);
        if (std::isfinite(white) && white > 0.0f) {
            out->sdr_white_nits = white;
            const float peak = headroom * white;
            if (headroom > 1.0f && std::isfinite(peak)) out->max_nits = peak;
        }
        std::snprintf(out->how, sizeof out->how, "SDL window HDR headroom %.2f", static_cast<double>(headroom));
    } else {
        std::snprintf(out->how, sizeof out->how, "SDL window does not report HDR");
    }
    return true;
}

}  // namespace nxrt::extras
