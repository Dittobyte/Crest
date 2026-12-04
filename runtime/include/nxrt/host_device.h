// SPDX-License-Identifier: GPL-3.0-or-later
// The machine the runtime runs on, where it changes a default (src/host_device.cpp).
#pragma once

#include <string>

namespace nxrt {

// A gaming handheld played with its own controls: a Steam Deck (LCD or OLED), a Lenovo Legion Go (Go, Go S, Go 2) or an ASUS ROG Ally /
// Ally X, under SteamOS/Proton, native Linux or Windows. Detected from Steam's SteamDeck=1 in the environment or the board (SMBIOS product
// name Jupiter or Galileo, family "Legion Go ...", product or family "ROG Ally ..."), read from the registry's BIOS key (Windows, and Wine
// fills it from SMBIOS), Wine's Z:\sys\class\dmi or, natively, /sys/class/dmi/id.
// [host] handheld = auto (default) | on | off overrides it. What it changes: [display] render_scale auto renders at the window's
// size instead of at least 1920x1080 (a handheld's GPU), and [prompts] style auto keeps controller prompts when the trackpad,
// touchscreen or on-screen keyboard send mouse or keyboard input.
bool host_is_handheld();
// Running under Wine or Proton (ntdll exports wine_get_version). Read once.
bool host_is_wine();

// The board rule of host_is_handheld(), on the lower-cased SMBIOS product name and family (for tests).
bool host_board_is_handheld(const std::string& product, const std::string& family);

}  // namespace nxrt
