// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/ui/settings_access_page.h"

#include <algorithm>
#include <string>
#include <utility>

namespace galaxy::ui {
namespace {

// A setting in percent (or any whole number) from lo to hi by step, shown as a slider. `member` finds it in the settings.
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
    RuntimeSettings shown = runtime;
    row.slider_steps = static_cast<std::uint16_t>((hi - lo) / step);
    row.slider_at = static_cast<std::uint16_t>((std::clamp(member(shown), lo, hi) - lo) / step);
    return row;
}

template <class Member>
SettingsRow switch_row(std::string label, const char* off, const char* on, const RuntimeSettings& runtime, RuntimeSettings& draft,
                       Member member, std::string help) {
    RuntimeSettings shown = runtime;
    return {std::move(label), member(shown) ? on : off,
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
    rows.push_back({"SEEING", {}, nullptr, {}, true});
    {
        static constexpr const char* kFilters[] = {"OFF", "PROTANOPIA", "DEUTERANOPIA", "TRITANOPIA"};
        rows.push_back({"COLOUR FILTER", kFilters[std::min<std::size_t>(static_cast<std::size_t>(access.colour_filter), 3u)],
                        [&draft](RenderConfig&, int delta) {
                            draft.access.colour_filter =
                                static_cast<ColourFilter>(settings_step(static_cast<unsigned>(draft.access.colour_filter), 4u, delta));
                        },
                        "MOVES COLOURS APART THAT LOOK THE SAME: PROTANOPIA AND DEUTERANOPIA RED AND GREEN, TRITANOPIA BLUE AND YELLOW"});
    }
    if (access.colour_filter != ColourFilter::Off) {
        rows.push_back(slider_row("FILTER STRENGTH", percent(access.colour_strength), runtime, draft,
                                  [](RuntimeSettings& s) -> unsigned& { return s.access.colour_strength; }, 0u, 100u, 10u,
                                  "HOW FAR THE COLOURS MOVE"));
    }
    rows.push_back(switch_row("COMET SHAPES", "OFF", "ON", runtime, draft,
                              [](RuntimeSettings& s) -> bool& { return s.access.comet_badges; },
                              "EACH PRANKSTER COMET HAS A SHAPE OF ITS OWN BESIDE ITS COLOUR"));
    rows.push_back(switch_row("HIGH-CONTRAST POINTER", "OFF", "ON", runtime, draft,
                              [](RuntimeSettings& s) -> bool& { return s.access.clear_pointer; },
                              "THE STAR POINTER IN YELLOW AND BLACK, A LITTLE LARGER"));
    rows.push_back(slider_row("SCREEN SHAKE", access.screen_shake == 0u ? std::string("OFF") : percent(access.screen_shake), runtime, draft,
                              [](RuntimeSettings& s) -> unsigned& { return s.access.screen_shake; }, 0u, 100u, 10u,
                              "HOW FAR THE CAMERA SHAKES. OFF: IT HOLDS STILL"));
    rows.push_back({"DIALOGUE", {}, nullptr, {}, true});
    rows.push_back(slider_row("DIALOGUE SIZE", percent(access.subtitle_scale), runtime, draft,
                              [](RuntimeSettings& s) -> unsigned& { return s.access.subtitle_scale; }, 80u, 180u, 10u,
                              "THE LETTERS OF WHAT PEOPLE SAY AND OF THE STORY SCENES"));
    rows.push_back(slider_row("DIALOGUE BACKGROUND", access.subtitle_backing == 0u ? std::string("OFF") : percent(access.subtitle_backing),
                              runtime, draft, [](RuntimeSettings& s) -> unsigned& { return s.access.subtitle_backing; }, 0u, 100u, 10u,
                              "A DARK PLATE BEHIND THE STORY SCENES' TEXT"));
    rows.push_back(switch_row("SPEAKER NAMES", "OFF", "ON", runtime, draft,
                              [](RuntimeSettings& s) -> bool& { return s.access.speaker_names; },
                              "WHO IS SPEAKING, ABOVE WHAT THEY SAY"));
    rows.push_back({"PLAYING", {}, nullptr, {}, true});
    rows.push_back(switch_row("CROUCH", "HOLD", "TOGGLE", runtime, draft,
                              [](RuntimeSettings& s) -> bool& { return s.access.toggle_crouch; },
                              "TOGGLE: PRESS ONCE TO CROUCH, AGAIN TO STAND UP"));
    rows.push_back(switch_row("SPIN WHILE HELD", "OFF", "ON", runtime, draft,
                              [](RuntimeSettings& s) -> bool& { return s.access.hold_to_spin; },
                              "HOLD THE SPIN BUTTON AND MARIO SPINS AGAIN WHENEVER HE CAN"));
    rows.push_back(switch_row("SPIN HELP", "OFF", "ON", runtime, draft,
                              [](RuntimeSettings& s) -> bool& { return s.access.early_spin; },
                              "A SPIN PRESSED A LITTLE TOO EARLY STARTS AS SOON AS IT CAN"));
    rows.push_back({"HEARING", {}, nullptr, {}, true});
    rows.push_back(switch_row("MONO SOUND", "OFF", "ON", runtime, draft,
                              [](RuntimeSettings& s) -> bool& { return s.access.mono_audio; },
                              "BOTH SIDES PLAY THE SAME SOUND"));
    return rows;
}

std::vector<SettingsRow> hud_rows(const RuntimeSettings& runtime, RuntimeSettings& draft) {
    const HudSettings& hud = runtime.hud;
    std::vector<SettingsRow> rows;
    rows.push_back({"HUD", {}, nullptr, {}, true});
    {
        static constexpr const char* kShapes[] = {"MATCH THE PICTURE", "16:9", "21:9"};
        rows.push_back({"HUD SHAPE", kShapes[std::min<std::size_t>(static_cast<std::size_t>(hud.shape), 2u)],
                        [&draft](RenderConfig&, int delta) {
                            draft.hud.shape = static_cast<HudShape>(settings_step(static_cast<unsigned>(draft.hud.shape), 3u, delta));
                        },
                        "WHERE COINS, LIVES AND STARS SIT ON A WIDE PICTURE. 16:9 KEEPS THEM NEAR THE MIDDLE"});
    }
    rows.push_back(slider_row("HUD SIZE", percent(hud.scale), runtime, draft, [](RuntimeSettings& s) -> unsigned& { return s.hud.scale; }, 70u,
                              160u, 10u, "THE COUNTERS AND METERS IN THE CORNERS"));
    rows.push_back(slider_row("HUD MARGIN", percent(hud.margin), runtime, draft, [](RuntimeSettings& s) -> unsigned& { return s.hud.margin; }, 0u,
                              15u, 1u, "MOVES THE COUNTERS IN FROM THE EDGES. NOTCHES AND ROUNDED CORNERS ARE ALWAYS KEPT CLEAR"));
    {
        static constexpr const char* kSigns[] = {"OFF", "WHEN LOW", "ALWAYS"};
        rows.push_back({"CONTROLLER BATTERY", kSigns[std::min<std::size_t>(static_cast<std::size_t>(hud.battery), 2u)],
                        [&draft](RenderConfig&, int delta) {
                            draft.hud.battery = static_cast<BatterySign>(settings_step(static_cast<unsigned>(draft.hud.battery), 3u, delta));
                        },
                        "A SMALL BATTERY IN THE CORNER FOR A WIRELESS CONTROLLER"});
    }
    return rows;
}

}  // namespace galaxy::ui
