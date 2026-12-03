// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdint>

#include "nxrt/extras.h"

// Core-only builds have no HDR output or screenshot worker. The graphics shell supplies the real functions (L4).
namespace nxrt::extras {

HdrState hdr_state() { return {}; }
void hdr_note_layer_luminance(bool, unsigned, unsigned) {}

}  // namespace nxrt::extras

namespace nxrt::gfx {

void wait_screenshot_writes() {}

}  // namespace nxrt::gfx

namespace nxrt::nvn::be::gpu {

// The AV1 player can recycle decoded frames immediately because no GPU work was submitted.
uint64_t last_serial() { return 0; }
bool serial_done(uint64_t) { return true; }

}  // namespace nxrt::nvn::be::gpu
