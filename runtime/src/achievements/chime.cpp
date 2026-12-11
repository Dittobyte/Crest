// SPDX-License-Identifier: GPL-3.0-or-later
#include "chime.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace nxrt::ach {

std::vector<float> make_chime() {
    constexpr double kRate = 48000.0, kLength = 1.7;
    struct Note { double start, freq, gain; };
    constexpr Note kNotes[] = {{0.000, 440.00, 0.80}, {0.075, 554.37, 0.80}, {0.150, 659.26, 0.85}, {0.225, 880.00, 1.00}};
    const size_t n = static_cast<size_t>(kRate * kLength);
    std::vector<double> out(n, 0.0);
    const auto add = [&](double start, double freq, double gain, double attack, double decay) {
        const size_t s0 = static_cast<size_t>(start * kRate);
        const double w = 2.0 * std::numbers::pi * freq / kRate;
        for (size_t i = 0; s0 + i < n; ++i) {
            const double t = static_cast<double>(i) / kRate;
            const double env = std::min(1.0, t / attack) * std::exp(-decay * t);
            if (env < 1e-4 && t > 0.01) break;
            out[s0 + i] += gain * env * std::sin(w * static_cast<double>(i));
        }
    };
    // each note: six slightly stretched partials, the higher ones quieter and shorter (a plucked string or a small bell)
    for (const auto& note : kNotes)
        for (int k = 1; k <= 6; ++k)
            add(note.start, k * note.freq * (1.0 + 0.0007 * k * k), note.gain / std::pow(k, 1.4), 0.004, 2.2 + 2.8 * k);
    add(0.225, 1760.0 * 1.002, 0.06, 0.02, 4.0);   // a soft shimmer over the last note
    const size_t fade = static_cast<size_t>(0.15 * kRate);
    for (size_t i = 0; i < fade; ++i) out[n - 1 - i] *= static_cast<double>(i) / static_cast<double>(fade);
    double peak = 0.0;
    for (const double v : out) peak = std::max(peak, std::abs(v));
    std::vector<float> chime(n);
    for (size_t i = 0; i < n; ++i) chime[i] = static_cast<float>(out[i] / peak * 0.3);
    return chime;
}

}  // namespace nxrt::ach
