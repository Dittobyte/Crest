// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)
#include "test_framework.h"
#include "extras/win_display.h"

#include <SDL3/SDL.h>

NXTEST_GROUP(linux_hdr)

NXTEST(headroom_is_relative_to_sdr_white) {
    namespace extras = nxrt::extras;
    const struct Properties {
        SDL_PropertiesID id = SDL_CreateProperties();
        ~Properties() {
            extras::set_display_hdr_window_properties(0);
            SDL_DestroyProperties(id);
        }
    } props;
    REQUIRE(props.id);
    extras::set_display_hdr_window_properties(props.id);
    REQUIRE(SDL_SetBooleanProperty(props.id, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, true));
    REQUIRE(SDL_SetFloatProperty(props.id, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 10.0f));
    REQUIRE(SDL_SetFloatProperty(props.id, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1.0f));
    extras::DisplayHdrInfo hdr;
    REQUIRE(extras::query_display_hdr(nullptr, &hdr));
    CHECK(hdr.hdr_enabled);
    CHECK_EQ(hdr.sdr_white_nits, 80.0f);
    CHECK_EQ(hdr.max_nits, 800.0f);

    REQUIRE(SDL_SetFloatProperty(props.id, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 5.0f));
    REQUIRE(SDL_SetFloatProperty(props.id, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 2.0f));
    REQUIRE(extras::query_display_hdr(nullptr, &hdr));
    CHECK_EQ(hdr.sdr_white_nits, 160.0f);
    CHECK_EQ(hdr.max_nits, 800.0f);
}
#endif
