// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/game_step.h"
#include "galaxy/render/render_config.h"
#include "galaxy/runtime_settings.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::render {
struct NativeSettingsPicture;
}

namespace galaxy::ui {
using render::RenderConfig;
// The game's steps a second, and the half rate a frame-rate limit also offers. A display rate of 0 is unknown.
inline constexpr unsigned kStepRate = static_cast<unsigned>(kGameStepsPerSecond);
inline constexpr unsigned kHalfStepRate = kStepRate / 2u;
struct SettingsRow {
    std::string label;
    std::string value;
    std::function<void(RenderConfig&, int)> change;
    std::string help;
    bool heading = false;
    std::string key;  // names the row across rebuilds (a mod's buttons)
    std::uint8_t names = 0u;  // words shown as they are: 1 its label, 2 its value (a mod's own), 4 its help (already in the played language)
    // A row of buttons (nothing to change): their words, and what pressing the one at an index does. Left and right
    // move between them; A, Space or a click presses one (Right too when there is only one).
    std::vector<std::string> buttons;
    std::function<void(RenderConfig&, unsigned)> press;
    std::uint8_t list = 0u;  // the MODS page's lists: 1 off, 2 on (a mod, or the list's title)
    bool held = false;       // a mod picked up to move
    bool fault = false;      // a mod with errors (its line says what): shown red on the lists
    // A setting along a range (a slider): its steps from the first value and where it is.
    std::uint16_t slider_steps = 0u;
    std::uint16_t slider_at = 0u;
    // A slider the row moves itself to a step (a mod's number), in place of stepping there.
    std::function<void(RenderConfig&, unsigned)> slide;
    bool input = false;    // its value is a key, as a control's binding: changing it waits for one, Backspace clears it
    bool waiting = false;  // it waits for one now
    bool off = false;  // disabled (a mod option's enabled_when): dimmed, its help says why
    bool swatch = false;  // its button's word is a colour (#RRGGBB, #RRGGBBAA), shown beside it
    bool card = false;    // a choice with a picture, laid in the picker's grid of cards (card_grid.h)
    bool chosen = false;  // the card of the value the option has
    std::string mii;
    // A card's picture, before the row's button (a choice with value_images); `mii` is then the face drawn over it.
    std::shared_ptr<const galaxy::render::NativeSettingsPicture> thumb;      // a Mii's ID (16 hex digits) whose face is shown beside its button; "" none
};

SettingsRow button_row(std::string label, std::vector<std::string> buttons,
                       std::function<void(RenderConfig&, unsigned)> press, std::string help);
inline constexpr unsigned kNativeSettingsVisibleRows = 9u;
std::string game_language_name(std::string_view language);
unsigned native_settings_first_row(unsigned first, unsigned selected, unsigned count);
float step_gain(float current, int delta);
bool display_settings_differ(const RenderConfig& a, const RenderConfig& b);
std::string percent_text(float value);
std::string mods_ui_text(std::string_view text, std::size_t width);
std::string upper_ascii(std::string text);
unsigned settings_step(unsigned value, unsigned count, int delta);
enum class Interpolation : unsigned { kOff, kNative, kFrameGeneration, kFsrGeneration };
struct FrameRateCaps {
    unsigned refresh_hz = 0;
    bool generated_offered = false;
    bool generated_supported = false;
    bool generated_dynamic = false;
    unsigned generated_max = 0;
    bool fsr_generation_offered = false;
    // VSync off on a surface that can present before the refresh: native interpolation offers Unlimited
    // (render_config.h kUnlimitedFrameRate).
    bool unlimited = false;
    // The surface presents only at its refresh (render_config.h present_waits_for_refresh): VSync stays on.
    bool vsync_fixed = false;
    // The display varies its refresh with the presents: every rate shows evenly.
    bool variable_refresh = false;
    // No display clock runs, so interpolated frames are not timed to the display's refreshes (Linux until its clock
    // is fitted from the presents, I-005): the INTERPOLATION row says so.
    bool display_clock_missing = false;
};
// A frame-rate target as the settings list it: frames a second, 0 for the display's rate, kUnlimitedTarget for no cap.
inline constexpr unsigned kUnlimitedTarget = std::numeric_limits<unsigned>::max();
unsigned frame_rate_target(float max_fps);
float frame_rate_of_target(unsigned target);
// The choice and what the renderers read of it.
void set_frame_generation(RenderConfig& render, render::FrameGeneration mode);
Interpolation interpolation_of(const RenderConfig& render);
// The mode as the renderer runs it with these caps: a saved frame generation it does not offer is never read (Direct3D 11,
// Metal, or no DLSS frame generation installed), and Nebula's own frames run only where a target above the step rate is
// offered. The settings show and step from this mode, not from the saved one.
Interpolation interpolation_acting(const RenderConfig& render, const FrameRateCaps& caps);
std::vector<unsigned> interpolation_targets(Interpolation mode, const FrameRateCaps& caps);
std::vector<Interpolation> interpolation_modes(const FrameRateCaps& caps);
void normalize_interpolation(RenderConfig& render, const FrameRateCaps& caps);
}  // namespace galaxy::ui
