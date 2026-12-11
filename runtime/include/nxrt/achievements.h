// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>

namespace nxrt::ach {

void init(const char* version);   // after config and log setup, before guest execution
void main_loaded(const std::string& build_id);   // after the main NSO has been mapped
void shutdown();
void frame();                    // once per new game present, on the render thread
void save_read();                // successful read from a save volume; any guest thread
void test_tools_used();           // developer script or memory write; any thread
std::string overlay_notice();    // current overlay text, empty when idle
void overlay_notice_drawn(const std::string& text);   // starts the timer for the text actually drawn

}  // namespace nxrt::ach
