// SPDX-License-Identifier: GPL-3.0-or-later
#include "nxrt/movie.h"

namespace nxrt::media {

// The Switch 1 Media Foundation HLE stays Windows-only. Switch 2 uses separate decoder paths (L5).
bool install_movie_hle() { return false; }
// Timestep logs these Switch 1 counters. The Switch 2 AV1 decoder logs its own stats.
MovieStats movie_stats() { return {}; }

}  // namespace nxrt::media
