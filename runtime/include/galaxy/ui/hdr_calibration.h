// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The settings menu's HDR calibration (the DISPLAY page's HDR CALIBRATION row): three steps over the game, as the HDR
// Gaming Interest Group's guidelines set them, each a slider whose level the last write shows at once
// (post_process_settings.h HdrCalibration). Peak brightness: a star at the level in a box whose surround is at the top
// of the PQ range, raised until the star vanishes (the display clips both alike). Black level: a star at the level on
// true black, lowered until it vanishes. Each starts where its star is plainly seen. Paper white: the game's own
// picture, its white set to taste: the player's scene held still under the menu where a file is in play (nothing of the
// game moves, resets or travels: Cancel leaves it exactly where it was), else (the boot, the title, the save select) the
// still the last write draws (post_process_settings.h hdr_still_picture). Every level shows at once through the same
// roll-off and PQ encode as play.
// Save keeps the three in the settings (applied and written at once); Cancel, closing the menu or the display no longer
// taking HDR keeps the settings as they were. A moment without the HDR swap chain (a resize, Alt+Tab, the swap chain made
// again) holds the calibration where it is. native_settings.cpp calls in under its own lock.

#include "galaxy/render/post_process_settings.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render_api.h"

#include <cstdint>
#include <functional>
#include <string>

namespace galaxy::ui::hdr_calibration {

enum class Step : unsigned { Peak = 1u, Black = 2u, PaperWhite = 3u };
inline constexpr unsigned kStepCount = 3u;
// The view's status_number (nebula_game_api.h NEBULA_HDR_*): the step in bits 0-3, the slider's place in bits 4-15, its
// last place in bits 16-27.
inline constexpr unsigned kStepMask = 0xFu;
inline constexpr unsigned kPlaceShift = 4u;
inline constexpr unsigned kLastShift = 16u;
inline constexpr unsigned kFieldMask = 0xFFFu;
[[nodiscard]] constexpr int status_number(Step step, unsigned place, unsigned last) noexcept {
    return static_cast<int>(static_cast<unsigned>(step) | (place & kFieldMask) << kPlaceShift | (last & kFieldMask) << kLastShift);
}

// The levels found: the peak in nits, the black as a step of hdr_black_nits, the paper white in nits.
struct Levels {
    unsigned peak_nits = 1000u;
    unsigned black = 0u;
    unsigned paper_white_nits = render::kPaperWhiteDefault;
    friend bool operator==(const Levels&, const Levels&) = default;
};
// The levels the calibration starts from, each on its slider's steps: the peak at half the display's report (200 nits
// without one) and the black at about 0.5 nits in its slider's middle, both stars plainly seen; the settings' paper white.
[[nodiscard]] Levels starting_levels(const render::RenderConfig& settings, const render::DisplayHdr& display) noexcept;
// A level as the slider shows it ("1000 NITS", "0.0031 NITS").
[[nodiscard]] std::string level_text(Step step, const Levels& levels);

// Whether a scene of the player's is under the menu (a file in play); without one the paper white step shows the still.
// The host sets it once; unset, the still.
void set_scene_check(std::function<bool()> check);
// Opens at the peak step from the settings' levels. `save` takes the levels found at Save.
void open(const render::RenderConfig& settings, const render::DisplayHdr& display, std::function<void(const Levels&)> save);
// It is up: the page under it waits.
[[nodiscard]] bool up() noexcept;
// The same from any thread (the achievement hook holds its events while it is up).
[[nodiscard]] bool up_any_thread() noexcept;
// A key while up(): Left and Right (the D-pad, a stick) move the slider a step, again while held; Enter, Space or A goes to
// the next step, or saves at the last; Backspace (X) goes back a step; Escape or F1 (B) cancels. True when taken.
bool key(std::uintptr_t key, bool was_down);
// The game's slider and answers: Change moves the slider `arg` steps, SetValue puts it at place `arg`; Apply, Revert
// and Close answer as Enter, Backspace and Escape. True when taken.
bool input(render::NativeSettingsInput input, int arg);
// The view's status while up(): false when nothing is up (or the display no longer takes HDR, which cancels it).
bool fill(render::NativeSettingsView& view);
// The menu closed: cancelled.
void close() noexcept;

}  // namespace galaxy::ui::hdr_calibration
