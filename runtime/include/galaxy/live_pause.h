// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A mod's live pause (luma_system.h set_live_pause, docs/modding/reference/services/system.md section 3): while any mod
// holds it, the settings menu does not hold the scene (NebulaSettingsView.scene_live 1) and its sound plays on; the
// local controls give the game nothing while the menu is open (a mod's injected input still reaches it). Off at start.
// A mod's hold ends with the mod (its stop, its crash or its take-out: forget), and every hold ends at the title or
// when no file is in play (end_all). A benchmark is never started under one, and none is taken during one.

#include <cstdint>

namespace galaxy::live_pause {

enum class Answer { Ok, Busy };
// Game thread. `owner` is the mod (any pointer that names it); on: holds, off: lets go (letting go of none held is Ok).
// Busy: a benchmark runs (the benchmark check), and nothing changes. Off is never refused.
Answer set(const void* owner, bool on);
// Game thread: the owner's hold ends (the mod is gone).
void forget(const void* owner);
// Game thread: every hold ends (the title, no file in play). True when one was held.
bool end_all();
// Any thread: whether any mod holds it.
[[nodiscard]] bool active() noexcept;
// Whether `owner` holds it (game thread).
[[nodiscard]] bool held_by(const void* owner);
// The benchmark's question: true while one runs (null: never). Set once by the host.
void set_benchmark_check(bool (*running)()) noexcept;

}  // namespace galaxy::live_pause
