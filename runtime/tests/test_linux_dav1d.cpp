// SPDX-License-Identifier: GPL-3.0-or-later
#if !defined(_WIN32)

#include "test_framework.h"

NXTEST_GROUP(linux_dav1d)

#if defined(NXRT_HAVE_DAV1D)
#include <dav1d/dav1d.h>

#include <algorithm>

namespace {
// The L1 smoke frame. Generate it with ffmpeg -f lavfi -i color=c=red:s=64x64
// -frames:v 1 -c:v libaom-av1 -cpu-used 8 -threads 1 -f obu frame.obu.
constexpr uint8_t kRedFrame[] = {
    0x12, 0x00, 0x0a, 0x0a, 0x00, 0x00, 0x00, 0x02, 0xaf, 0xff, 0x9b, 0x5f,
    0x30, 0x08, 0x32, 0x14, 0x10, 0x00, 0xc0, 0x00, 0x00, 0x02, 0x80, 0x00,
    0x00, 0x0a, 0x05, 0x79, 0x52, 0x6e, 0x43, 0xd9, 0x3a, 0x46, 0x02, 0x28,
};

struct Decode {
    Dav1dContext* ctx = nullptr;
    Dav1dData data{};
    Dav1dPicture pic{};
    ~Decode() {
        dav1d_picture_unref(&pic);
        dav1d_data_unref(&data);
        dav1d_close(&ctx);
    }
};

bool matches_plane(const Dav1dPicture& pic, int plane, int size, uint8_t expected) {
    const auto* row = static_cast<const uint8_t*>(pic.data[plane]);
    for (int y = 0; y < size; ++y, row += pic.stride[plane != 0])
        if (!std::all_of(row, row + size, [expected](uint8_t pixel) { return pixel == expected; }))
            return false;
    return true;
}
}  // namespace

NXTEST(decodes_synthetic_av1) {
    Dav1dSettings settings;
    dav1d_default_settings(&settings);
    settings.n_threads = 2;
    settings.max_frame_delay = 1;
    Decode d;
    REQUIRE(dav1d_open(&d.ctx, &settings) == 0);
    REQUIRE(dav1d_data_wrap(&d.data, kRedFrame, sizeof kRedFrame, [](const uint8_t*, void*) {}, nullptr) == 0);
    REQUIRE(dav1d_send_data(d.ctx, &d.data) == 0);
    REQUIRE(dav1d_get_picture(d.ctx, &d.pic) == 0);
    REQUIRE(d.pic.p.w == 64 && d.pic.p.h == 64);
    REQUIRE(d.pic.p.bpc == 8 && d.pic.p.layout == DAV1D_PIXEL_LAYOUT_I420);
    CHECK(matches_plane(d.pic, 0, 64, 81));
    CHECK(matches_plane(d.pic, 1, 32, 90));
    CHECK(matches_plane(d.pic, 2, 32, 240));
}
#else
NXTEST(decodes_synthetic_av1) { nxtest::skip("built without dav1d (NXRT_DAV1D=OFF)"); }
#endif

#endif
