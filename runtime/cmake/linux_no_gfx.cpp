// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstdint>

#include "nxrt/extras.h"
#include "nxrt/gpu_capture.h"

// Core-only builds have no HDR output or screenshot worker. The graphics shell supplies the real functions (L4).
namespace nxrt::extras {

HdrState hdr_state() { return {}; }
void hdr_note_layer_luminance(bool, unsigned, unsigned) {}

}  // namespace nxrt::extras

namespace nxrt::gfx {

void wait_screenshot_writes() {}

}  // namespace nxrt::gfx

// No renderer, so no RenderDoc capture: a test's @capture step fails with the reason (src/testtools/tt_runner.cpp).
namespace nxrt::gpu_capture {

void preinit() {}
bool active() { return false; }
bool trigger(const std::string&, std::string* why_not) {
    if (why_not) *why_not = "no graphics in this build";
    return false;
}
void layer_check(bool) {}
uint32_t frames() { return 0; }
uint32_t captures_written() { return 0; }
std::string last_capture_path() { return {}; }

}  // namespace nxrt::gpu_capture

namespace nxrt::nvn::be::gpu {

// The AV1 player can recycle decoded frames immediately because no GPU work was submitted.
uint64_t last_serial() { return 0; }
bool serial_done(uint64_t) { return true; }

}  // namespace nxrt::nvn::be::gpu
