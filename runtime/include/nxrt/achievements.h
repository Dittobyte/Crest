// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace nxrt::ach {

void init(const char* version);   // after config and log setup, before guest execution
void frame();                    // once per new game present, on the render thread
void save_read();                // successful read from a save volume; any guest thread
void test_tools_used();           // developer script or memory write; any thread

}  // namespace nxrt::ach
