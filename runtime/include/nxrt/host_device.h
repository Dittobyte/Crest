// SPDX-License-Identifier: GPL-3.0-or-later
// The machine the runtime runs on, where it changes a default (src/host_device.cpp).
#pragma once

namespace nxrt {

// A gaming handheld played with its own controls: a Steam Deck (LCD or OLED) or a Lenovo Legion Go (Go, Go S, Go 2), under
// SteamOS/Proton, native Linux or Windows. Detected from Steam's SteamDeck=1 in the environment or the board (SMBIOS product name
// Jupiter or Galileo, family "Legion Go ..."), read from the registry's BIOS key (Windows, and Wine fills it from SMBIOS), else /sys/class/dmi/id (Wine's Z: drive, or directly
// on native Linux). [host] handheld = auto (default) | on | off overrides it. What it changes: [prompts] style auto keeps controller
// prompts when the trackpad, touchscreen or on-screen keyboard send mouse or keyboard input, and [nvn] compute_shadows defaults to auto.
bool host_is_handheld();

}  // namespace nxrt
