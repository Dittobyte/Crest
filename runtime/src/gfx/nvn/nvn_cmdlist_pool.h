// SPDX-License-Identifier: GPL-3.0-or-later
// Reused record storage of command lists (`[nvn] cmdlist_reuse`, off by default). Every recording makes a new CmdList and reserves its
// record vector at the size of the buffer's last list (up to 64 MiB); a large block is a fresh mapping under Wine (Proton on the Steam
// Deck), so its pages fault in and are zeroed again on the game thread every frame. With the switch on, a list's destructor hands its
// emptied vectors (capacity kept) to a small bounded pool and the next recording of a fitting size takes them back.
// Technique from Zonith (reuse command recording buffers); the code is new.
#pragma once
#include <cstddef>
#include <vector>

#include "nvn_core.h"

namespace nxrt::nvn::be {

// Recording start (nvnCommandBufferBeginRecording, under the buffer's lock): with the switch on, swaps a pooled pair into the new
// list's empty vectors when one fits want_bytes (the reserve the recording would make; 0 when it has no hint). Off: does nothing.
void cmdlist_pool_take(std::vector<uint8_t>& bytes, std::vector<Ref<Obj>>& held, size_t want_bytes);

// List destructor (any thread, when the last reference goes): with the switch on, empties both vectors (releasing the held objects
// first, outside the pool's lock) and keeps their storage when it fits the pool's bounds. Off: does nothing.
void cmdlist_pool_give(std::vector<uint8_t>& bytes, std::vector<Ref<Obj>>& held);

}  // namespace nxrt::nvn::be
