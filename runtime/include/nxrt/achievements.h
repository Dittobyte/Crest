// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

namespace nxrt::ach {

// One message for the overlay: a small heading, the main line and an optional detail line.
struct Notice {
    std::string label;          // e.g. "Achievement unlocked"
    std::string title;          // e.g. the achievement's title
    std::string detail;         // e.g. "25% of players have it"; may be empty
    uint32_t duration_ms = 0;   // how long the engine keeps it up once drawn (the overlay fades it out at the end)
    uint64_t serial = 0;        // set when queued: two messages with the same text still count as two (the overlay restarts its fade)
    bool empty() const { return title.empty(); }
    std::string text() const;   // the three parts on one line ("label: title, detail"), for logs and tests
    bool operator==(const Notice&) const = default;
};

void init(const char* version);   // after config and log setup, before guest execution
void main_loaded(const std::string& build_id);   // after the main NSO has been mapped
void shutdown();
void frame();                    // once per new game present, on the render thread
void save_read();                // successful read from a save volume; any guest thread
void test_tools_used();           // developer script or memory write; any thread
Notice overlay_notice();         // current overlay message, empty when idle
void overlay_notice_drawn(const Notice& notice);   // starts the timer for the message actually drawn

}  // namespace nxrt::ach
