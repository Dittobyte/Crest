// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/audio_sink.h"

namespace nxrt::audio {

// There are no selectable host output devices until the SDL3 sink arrives (L7).
std::vector<OutputDevice> list_output_devices() { return {}; }

}  // namespace nxrt::audio
