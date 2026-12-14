// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nxrt::media {

constexpr uint64_t kNxOpusFileLimit = 8ull << 20;

// Decodes a Nintendo Opus file to interleaved mono or stereo at 48 kHz, with pre-skip removed (up to 30 s).
// On failure clears both outputs and sets error, including when built without libopus.
bool decode_nx_opus(const std::vector<uint8_t>& file, std::vector<float>& interleaved, uint32_t& channels, std::string& error);

}  // namespace nxrt::media
