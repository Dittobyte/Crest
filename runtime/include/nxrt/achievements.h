// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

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

// One row of the achievement list in the F1 menu.
struct TrackerEntry {
    std::string id, title, desc, category;
    bool record = false;             // a record group (tiers) instead of an achievement
    bool hidden = false;             // a spoiler: an open achievement hides its description, a record nobody started is left out
    bool done = false;
    uint64_t current = 0, best = 0;  // the save last played, and the highest value seen for this account
    uint64_t target = 0;             // what `current` counts up to: an achievement's goal or the next tier; 0: only done or open
    uint32_t tiers = 0, tiers_done = 0;
};
using Tracker = std::vector<TrackerEntry>;

void init(const char* version);   // after config and log setup, before guest execution
void main_loaded(const std::string& build_id);   // after the main NSO has been mapped
void shutdown();
void frame();                    // once per new game present, on the render thread
void save_read();                // successful read from a save volume; any guest thread
void test_tools_used();           // developer script or memory write; any thread
Notice overlay_notice();         // current overlay message, empty when idle
void overlay_notice_drawn(const Notice& notice);   // starts the timer for the message actually drawn

bool has_tracker();              // a usable list is loaded
std::shared_ptr<const Tracker> tracker();   // the list as of the last check, null without one; asking keeps it up to date

}  // namespace nxrt::ach
