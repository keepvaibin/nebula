// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The mod list a mod may propose (mods.install 1.1, propose_stack): which mods are on and in what order, what that
// changes of the player's list, and how the player's own list is kept and brought back.
#pragma once

#include "galaxy/mods.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::mods {

// One line of a proposal: the mod's id, and whether it is on.
struct StackEntry {
    std::string id;
    bool on = false;
};

inline constexpr std::size_t kStackEntriesMost = 256u;

// A proposal's text: one mod a line from the top of the list, "+<id>" on, "-<id>" off; blank lines are passed over.
// None: a line of another form, an id twice, an id that is not 1 to 67 plain bytes, no line, or more than
// kStackEntriesMost.
[[nodiscard]] std::optional<std::vector<StackEntry>> parse_stack(std::string_view text);

// What a proposal does to `now` (the list as saved, in its order).
struct StackChange {
    enum class Kind { kOn, kOff, kMove, kMissing };
    Kind kind = Kind::kOn;
    std::string id;
    std::string name;  // the mod's, as its page shows it; a missing mod's id
};
struct StackPlan {
    std::vector<ModInfo> list;  // the list as it would be saved
    std::vector<StackChange> changes;
    // Something to change (missing mods alone change nothing).
    [[nodiscard]] bool changes_anything() const;
};
// The mods of the proposal first, in its order, on or off as it says; every other mod after them, off, in the order it
// has. Dev Mode's own mods (mandatory, shadowed) stay as they are and are not named.
[[nodiscard]] StackPlan plan_stack(std::span<const ModInfo> now, std::span<const StackEntry> entries);

// Writes `plan` as the player's list. The list it takes the place of is kept as the player's own (profile kOwnList),
// unless it is the list an earlier proposal left, which is not the player's own. `restore`: the start after the next
// brings the own list back (restore_own_stack). False: a file could not be written, and mods.ini is as it was.
bool apply_stack(const StackPlan& plan, std::span<const ModInfo> now, bool restore);

// The start's: called once, after the mods folder is set and before the list is read. After a restore was asked, the
// first start plays the proposal and the one after it gets the own list back. True when it was brought back now.
bool restore_own_stack();

}  // namespace galaxy::mods
