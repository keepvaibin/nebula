// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_access_page.h"

#include <algorithm>
#include <string>
#include <utility>

namespace galaxy::ui {
namespace {

// A setting in percent (or any whole number) from lo to hi by step, shown as a slider. `member` finds it in the settings,
// the draft's or the shown ones.
template <class Member>
SettingsRow slider_row(std::string label, std::string value, const RuntimeSettings& runtime, RuntimeSettings& draft, Member member,
                       unsigned lo, unsigned hi, unsigned step, std::string help) {
    SettingsRow row{std::move(label), std::move(value),
                    [&draft, member, lo, hi, step](RenderConfig&, int delta) {
                        const int now = static_cast<int>(std::clamp(member(draft), lo, hi));
                        member(draft) = static_cast<unsigned>(
                            std::clamp(now + delta * static_cast<int>(step), static_cast<int>(lo), static_cast<int>(hi)));
                    },
                    std::move(help)};
    row.slider_steps = static_cast<std::uint16_t>((hi - lo) / step);
    row.slider_at = static_cast<std::uint16_t>((std::clamp(member(runtime), lo, hi) - lo) / step);
    return row;
}

template <class Member>
SettingsRow switch_row(std::string label, const char* off, const char* on, const RuntimeSettings& runtime, RuntimeSettings& draft,
                       Member member, std::string help) {
    return {std::move(label), member(runtime) ? on : off,
            [&draft, member](RenderConfig&, int delta) {
                if (delta != 0) member(draft) = !member(draft);
            },
            std::move(help)};
}

std::string percent(unsigned value) { return std::to_string(value) + "%"; }

}  // namespace

std::vector<SettingsRow> access_page(const RuntimeSettings& runtime, RuntimeSettings& draft) {
    const AccessSettings& access = runtime.access;
    std::vector<SettingsRow> rows;
    rows.push_back({"VISION", {}, nullptr, {}, true});
    {
        static constexpr const char* kFilters[] = {"OFF", "PROTANOPIA", "DEUTERANOPIA", "TRITANOPIA"};
        rows.push_back({"COLOUR FILTER", kFilters[std::min<std::size_t>(static_cast<std::size_t>(access.colour_filter), 3u)],
                        [&draft](RenderConfig&, int delta) {
                            draft.access.colour_filter =
                                static_cast<ColourFilter>(settings_step(static_cast<unsigned>(draft.access.colour_filter), 4u, delta));
                        },
                        "SEPARATES COLORS THAT ARE HARD TO TELL APART. PROTANOPIA AND DEUTERANOPIA FOR RED AND GREEN, TRITANOPIA FOR BLUE AND YELLOW"});
    }
    if (access.colour_filter != ColourFilter::Off) {
        rows.push_back(slider_row("FILTER STRENGTH", percent(access.colour_strength), runtime, draft,
                                  [](auto& s) -> auto& { return s.access.colour_strength; }, 0u, 100u, 10u,
                                  "HOW STRONGLY THE COLORS ARE SHIFTED"));
    }
    rows.push_back(switch_row("COMET SHAPES", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.comet_badges; },
                              "GIVES EACH PRANKSTER COMET A SHAPE AS WELL AS A COLOR"));
    rows.push_back(switch_row("HIGH-CONTRAST POINTER", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.clear_pointer; },
                              "A LARGER STAR POINTER IN YELLOW AND BLACK"));
    rows.push_back(slider_row("SCREEN SHAKE", access.screen_shake == 0u ? std::string("OFF") : percent(access.screen_shake), runtime, draft,
                              [](auto& s) -> auto& { return s.access.screen_shake; }, 0u, 100u, 10u,
                              "HOW MUCH THE CAMERA SHAKES. OFF KEEPS IT STILL"));
    rows.push_back(switch_row("REDUCE MOTION", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.reduce_motion; },
                              "MENUS FADE IN AND OUT AND CHANGE PAGES AT ONCE, WITHOUT SLIDING"));
    rows.push_back(switch_row("HIGH CONTRAST", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.high_contrast; },
                              "DARKER TEXT AND MARKS IN THE MENUS, EASIER TO READ"));
    rows.push_back({"DIALOGUE", {}, nullptr, {}, true});
    rows.push_back(slider_row("DIALOGUE SIZE", percent(access.subtitle_scale), runtime, draft,
                              [](auto& s) -> auto& { return s.access.subtitle_scale; }, 80u, 180u, 10u,
                              "THE TEXT SIZE OF DIALOGUE AND STORY SCENES"));
    rows.push_back(slider_row("DIALOGUE BACKGROUND", access.subtitle_backing == 0u ? std::string("OFF") : percent(access.subtitle_backing),
                              runtime, draft, [](auto& s) -> auto& { return s.access.subtitle_backing; }, 0u, 100u, 10u,
                              "A DARK BACKGROUND BEHIND STORY SCENE TEXT"));
    rows.push_back(switch_row("SPEAKER NAMES", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.speaker_names; },
                              "SHOWS WHO IS SPEAKING ABOVE THEIR LINES"));
    rows.push_back({"GAMEPLAY", {}, nullptr, {}, true});
    rows.push_back(switch_row("CROUCH", "HOLD", "TOGGLE", runtime, draft,
                              [](auto& s) -> auto& { return s.access.toggle_crouch; },
                              "TOGGLE CROUCHES ON ONE PRESS AND STANDS UP ON THE NEXT"));
    rows.push_back(switch_row("SPIN WHILE HELD", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.hold_to_spin; },
                              "HOLD THE SPIN BUTTON TO KEEP SPINNING"));
    rows.push_back(switch_row("SPIN HELP", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.early_spin; },
                              "A SPIN PRESSED SLIGHTLY TOO EARLY STILL HAPPENS"));
    rows.push_back(switch_row("ASSIST MODE", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.assist_mode; },
                              "SIX MAX HEALTH AND AUTOMATIC HEALTH RECOVERY WHILE STANDING STILL"));
    rows.push_back({"HEARING", {}, nullptr, {}, true});
    rows.push_back(switch_row("MONO SOUND", "OFF", "ON", runtime, draft,
                              [](auto& s) -> auto& { return s.access.mono_audio; },
                              "PLAYS THE SAME SOUND FROM BOTH SIDES"));
    return rows;
}

std::vector<SettingsRow> hud_rows(const RuntimeSettings& runtime, RuntimeSettings& draft) {
    const HudSettings& hud = runtime.hud;
    std::vector<SettingsRow> rows;
    rows.push_back({"HUD", {}, nullptr, {}, true});
    {
        static constexpr const char* kShapes[] = {"MATCH SCREEN", "16:9", "21:9"};
        rows.push_back({"HUD SHAPE", kShapes[std::min<std::size_t>(static_cast<std::size_t>(hud.shape), 2u)],
                        [&draft](RenderConfig&, int delta) {
                            draft.hud.shape = static_cast<HudShape>(settings_step(static_cast<unsigned>(draft.hud.shape), 3u, delta));
                        },
                        "WHERE THE HUD SITS ON A WIDE SCREEN. 16:9 KEEPS IT NEAR THE MIDDLE"});
    }
    rows.push_back(slider_row("HUD SIZE", percent(hud.scale), runtime, draft, [](auto& s) -> auto& { return s.hud.scale; }, 70u,
                              160u, 10u, "THE SIZE OF THE COUNTERS AND METERS"));
    rows.push_back(slider_row("HUD MARGIN", percent(hud.margin), runtime, draft, [](auto& s) -> auto& { return s.hud.margin; }, 0u,
                              15u, 1u, "MOVES THE HUD AWAY FROM THE SCREEN EDGES. NOTCHES AND ROUNDED CORNERS ARE ALWAYS AVOIDED"));
    {
        static constexpr const char* kSigns[] = {"OFF", "WHEN LOW", "ALWAYS"};
        rows.push_back({"CONTROLLER BATTERY", kSigns[std::min<std::size_t>(static_cast<std::size_t>(hud.battery), 2u)],
                        [&draft](RenderConfig&, int delta) {
                            draft.hud.battery = static_cast<BatterySign>(settings_step(static_cast<unsigned>(draft.hud.battery), 3u, delta));
                        },
                        "SHOWS A WIRELESS CONTROLLER'S BATTERY LEVEL IN THE CORNER"});
    }
    rows.push_back(switch_row("CUTSCENE LETTERBOX", "ON", "OFF", runtime, draft,
                              [](auto& s) -> auto& { return s.access.no_cutscene_letterbox; },
                              "HIDES THE TOP AND BOTTOM BLACK BARS DURING IN-ENGINE CUTSCENES"));
    return rows;
}

}  // namespace galaxy::ui
