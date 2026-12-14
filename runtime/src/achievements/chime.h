// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <vector>

namespace nxrt::ach {

// The achievement chime: a rising plucked-bell arpeggio (A major, four notes, about 2.2 s), synthesized here (no sample file).
// Mono, 48 kHz, peak 0.55.
std::vector<float> make_chime();

}  // namespace nxrt::ach
