// SPDX-License-Identifier: GPL-3.0-or-later
// No vendor frame generation on Linux until L11. Leave the game's pacing and Vulkan swapchain alone.
#include "extras/framegen.h"
#include "extras/framegen_ffx.h"
#include "nvn_framegen.h"
#include "nxrt/config.h"
#include "nxrt/log.h"

#include <strings.h>

namespace nxrt::extras {

int framegen_mode() {
    static const int off = [] {
        const std::string mode = config_get_str("dlss", "frame_gen", "0");
        if (!mode.empty() && mode != "0" && strcasecmp(mode.c_str(), "off") != 0)
            NXLOG_W("framegen", "[dlss] frame_gen = %s: frame generation not available on Linux (L11); off", mode.c_str());
        return 0;
    }();
    return off;
}

bool framegen_requested() { return framegen_mode() != 0; }
bool framegen_dlss() { return false; }
bool framegen_support_override(int) { return false; }
bool framegen_running() { return false; }
uint64_t framegen_take_sleep_ns() { return 0; }
double framegen_pace(double game_fps, bool, float) { return game_fps; }
bool framegen_vsync_paused() { return false; }
void* sl_frame_token() { return nullptr; }
void framegen_inputs(void*, VkCommandBuffer, const FramegenInputs&) {}
void framegen_hudless(VkCommandBuffer, VkImage, VkImageView, VkFormat, VkExtent2D) {}
void framegen_present_begin(VkCommandBuffer, VkExtent2D, VkExtent2D, const int32_t[4], bool, bool) {}
void framegen_present_end() {}
void framegen_swapchain_reset() {}
void framegen_shutdown(void*) {}
float framegen_shown_ratio() { return 0; }

bool ffx_fg_wanted() { return framegen_mode() == 3; }
bool ffx_fg_files() { return false; }
uint32_t ffx_fg_extra_queues(uint32_t) {
    framegen_mode();
    return 0;
}
void ffx_fg_install(gfx::Device&, uint32_t) {}
bool ffx_fg_frame(VkCommandBuffer, const FfxFgFrame&) { return false; }
uint64_t ffx_fg_present_count() { return 0; }
bool ffx_fg_owns_swapchain() { return false; }

}  // namespace nxrt::extras

namespace nxrt::nvn::be::gpu {

bool fg_hudless_on() { return false; }
void fg_note_eval(VkExtent2D) {}
bool fg_hudless_candidate(Texture*, bool) { return false; }
void fg_hudless_capture(Frame&, Texture*) {}
void fg_hudless_present(Window*, Texture*, Frame&, VkExtent2D, VkFormat, bool, const int32_t[4], const FgPictureDraw&) {}

}  // namespace nxrt::nvn::be::gpu
