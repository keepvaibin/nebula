// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The ACCESSIBILITY page and the HUD rows of DISPLAY: every row changes its own setting and only it, a slider stops at its
// ends, a filter's strength is shown with the filter, and nothing is changed but the draft.
#include "galaxy/ui/settings_access_page.h"

#include <algorithm>
#include <iostream>
#include <string_view>

namespace {
using namespace galaxy;
using galaxy::ui::SettingsRow;
int failures = 0;
void expect(bool ok, std::string_view what) {
    if (!ok) {
        ++failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}
SettingsRow* find(std::vector<SettingsRow>& rows, std::string_view label) {
    const auto at = std::find_if(rows.begin(), rows.end(), [label](const SettingsRow& row) { return !row.heading && row.label == label; });
    if (at == rows.end()) {
        expect(false, label);
        return nullptr;
    }
    return &*at;
}
// `times` steps of a row, the page made anew after each as the menu does.
template <class Page>
std::string stepped(Page page, RuntimeSettings& draft, std::string_view label, int delta, int times) {
    render::RenderConfig render{};
    for (int i = 0; i < times; ++i) {
        std::vector<SettingsRow> rows = page(draft, draft);
        if (SettingsRow* row = find(rows, label)) row->change(render, delta);
    }
    std::vector<SettingsRow> rows = page(draft, draft);
    const SettingsRow* row = find(rows, label);
    return row != nullptr ? row->value : std::string();
}
}  // namespace

int main() {
    const auto access = [](const RuntimeSettings& shown, RuntimeSettings& draft) { return ui::access_page(shown, draft); };
    const auto hud = [](const RuntimeSettings& shown, RuntimeSettings& draft) { return ui::hud_rows(shown, draft); };
    {
        RuntimeSettings draft;
        std::vector<SettingsRow> rows = access(draft, draft);
        expect(std::none_of(rows.begin(), rows.end(), [](const SettingsRow& r) { return r.label == "FILTER STRENGTH"; }),
               "no strength without a filter");
        expect(stepped(access, draft, "COLOUR FILTER", 1, 2) == "DEUTERANOPIA" && draft.access.colour_filter == ColourFilter::Deuteranopia,
               "the filter steps");
        expect(stepped(access, draft, "FILTER STRENGTH", -1, 30) == "0%" && draft.access.colour_strength == 0u, "the strength stops at 0");
        expect(stepped(access, draft, "FILTER STRENGTH", 1, 30) == "100%", "the strength stops at 100");
        expect(stepped(access, draft, "COLOUR FILTER", -1, 9) == "OFF", "the filter back to off");
    }
    {
        RuntimeSettings draft;
        expect(stepped(access, draft, "SCREEN SHAKE", -1, 10) == "OFF" && draft.access.screen_shake == 0u, "no shake is OFF");
        expect(stepped(access, draft, "DIALOGUE SIZE", 1, 99) == "180%" && stepped(access, draft, "DIALOGUE SIZE", -1, 99) == "80%",
               "the dialogue from 80% to 180%");
        expect(stepped(access, draft, "CROUCH", 1, 1) == "TOGGLE" && draft.access.toggle_crouch, "crouch toggles");
        expect(stepped(access, draft, "MONO SOUND", 1, 1) == "ON" && draft.access.mono_audio, "mono");
        expect(stepped(access, draft, "REDUCE MOTION", 1, 1) == "ON" && draft.access.reduce_motion && draft.access.screen_shake == 0u,
               "reduced motion is its own switch, the shake left as it was");
        expect(stepped(access, draft, "HIGH CONTRAST", 1, 1) == "ON" && draft.access.high_contrast && draft.access.reduce_motion,
               "high contrast is its own switch, reduced motion left as it was");
        expect(stepped(access, draft, "SPIN WHILE HELD", 1, 1) == "ON" && draft.access.hold_to_spin && !draft.access.early_spin,
               "holding a spin is its own switch");
        // A value written by hand past its ends shows its end and steps back inside.
        draft.access.subtitle_scale = 4000u;
        expect(stepped(access, draft, "DIALOGUE SIZE", -1, 1) == "170%", "a value off its range comes back into it");
    }
    {
        RuntimeSettings draft;
        expect(stepped(hud, draft, "HUD SHAPE", 1, 1) == "16:9" && draft.hud.shape == HudShape::Wide16x9, "the HUD's shape");
        expect(stepped(hud, draft, "HUD MARGIN", 1, 99) == "15%" && stepped(hud, draft, "HUD SIZE", -1, 99) == "70%", "margin and size stop");
        expect(stepped(hud, draft, "CONTROLLER BATTERY", 1, 1) == "ALWAYS", "the battery sign's choice");
    }
    {
        // The rows change the draft given, never what is shown (Apply publishes it).
        const RuntimeSettings shown;
        RuntimeSettings draft;
        render::RenderConfig render{};
        for (SettingsRow& row : ui::access_page(shown, draft)) {
            if (row.change) row.change(render, 1);
            if (!row.heading) expect(!row.help.empty(), row.label);
        }
        for (SettingsRow& row : ui::hud_rows(shown, draft)) {
            if (row.change) row.change(render, 1);
        }
        expect(draft.access.comet_badges && draft.access.clear_pointer && draft.hud.margin == 1u && shown == RuntimeSettings{},
               "only the draft moves");
    }
    if (failures == 0) std::cout << "settings access page: all passed\n";
    return failures == 0 ? 0 : 1;
}
