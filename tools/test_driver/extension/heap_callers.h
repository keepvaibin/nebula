// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The C runtime heap's live blocks by the call stack that made them (P-343: what holds the blocks a soak's heap grows by).
#pragma once

#include <optional>
#include <string>

namespace harness {

// Windows: from now on, the C runtime's heap calls the main executable and this extension import (malloc, calloc,
// realloc, free, _aligned_malloc, _aligned_realloc, _aligned_free; operator new and delete come through them) go through
// a tally that keeps each live block's size and the 8 return addresses above the call. Blocks made before are not
// tallied (a free of one is passed on unseen). Once for the process; a plan's `memory ... callers` asks for it (each
// call then takes a stack walk and a lock: a diagnostic run only). False where it cannot be done (another system, or the
// tables could not be made).
bool track_heap_callers();

// The tally as a JSON array, the 48 stacks holding the most live bytes and the 48 holding the most live blocks (one list,
// largest bytes first): [count, bytes, [[module, rva in hex], ...]]; none if tracking is off.
std::optional<std::string> heap_callers_census();

}  // namespace harness
