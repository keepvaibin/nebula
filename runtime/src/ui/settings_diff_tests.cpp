// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The leave question's list and the rows' marks (ui/settings_diff.h), and the menus' one input map (ui/menu_keys.h): which
// rows count as changed, what the list says of each, its pages, and which keys move a list how far.
#include "galaxy/ui/menu_keys.h"
#include "galaxy/ui/settings_diff.h"
#include "galaxy/ui/settings_tabs.h"

#include <cstdio>

namespace {
int s_failures = 0;
void expect(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    ++s_failures;
}
using galaxy::ui::SettingChange;
using galaxy::ui::SettingLine;

SettingLine line(const char* label, const char* value, unsigned at = 0u) {
    SettingLine out;
    out.label = label;
    out.value = value;
    out.at = at;
    return out;
}
}  // namespace

int main() {
    namespace pad = galaxy::input::settings_pad;
    SettingLine heading = line("SOUND", "");
    heading.setting = false;
    const std::vector<SettingLine> before{heading, line("VOLUME", "80%", 8u), line("OUTPUT", "STEREO"), line("MUTE", "OFF"), line("LEVEL", "LOW"), line("LEVEL", "LOW")};
    std::vector<SettingLine> now = before;
    expect(galaxy::ui::changed_lines(before, now) == std::vector<bool>(6u, false), "nothing changed: no row is marked");
    now[0].value = "X";
    now[1].at = 7u;  // a slider whose words round to the same value
    now[2].value = "SURROUND";
    now.insert(now.begin() + 3, line("SPEAKERS", "AUTO"));  // shown because of OUTPUT's change
    now[6].value = "HIGH";                                  // the second of two rows of one name
    expect(galaxy::ui::changed_lines(before, now) == std::vector<bool>{false, true, true, false, false, false, true},
           "the rows with another value are marked: never a heading, a row another one brought in, or a namesake");
    std::vector<SettingChange> list;
    galaxy::ui::add_changes(list, before, now);
    galaxy::ui::add_changes(list, before, now);  // the same setting on another page
    expect(list.size() == 3u && list[1].label == "OUTPUT" && list[1].before == "STEREO" && list[1].now == "SURROUND",
           "each change is listed once, with its value before and now");
    list[2].words = SettingLine::kLabelName;
    list[2].label = "My\tMod\n";
    expect(galaxy::ui::changes_text(list, 0u, 8u) == "0\tVOLUME\t80%\t80%\n0\tOUTPUT\tSTEREO\tSURROUND\n1\tMy Mod \tLOW\tHIGH",
           "the list as the view carries it: a line a change, a name's own tabs and breaks taken out");
    expect(galaxy::ui::changes_text(list, 1u, 2u) == "1\tMy Mod \tLOW\tHIGH" && galaxy::ui::changes_text(list, 2u, 2u).empty(),
           "its second page starts where the first ends");
    expect(galaxy::ui::change_pages(0u, 8u) == 1u && galaxy::ui::change_pages(8u, 8u) == 1u && galaxy::ui::change_pages(9u, 8u) == 2u,
           "as many pages as the changes take");

    // The input map: a controller's right stick and the keyboard's Home and End move the list, its own home button not.
    const auto move = galaxy::ui::menu_move;
    expect(move(pad::kKeyRowsBack, true).steps == galaxy::ui::kMenuScreenful && move(pad::kKeyRowsBack, true).back, "the right stick up moves a screenful back");
    expect(move(pad::kKeyRowsOn, true).steps == galaxy::ui::kMenuScreenful && !move(pad::kKeyRowsOn, true).back, "the right stick down moves a screenful on");
    expect(move(pad::kKeyHome, false).steps > 1000u && move(pad::kKeyHome, false).back && move(pad::kKeyHome, true).steps == 0u,
           "Home goes to the first row; a controller's home button does not");
    for (const std::uintptr_t key : {pad::kKeyUp, pad::kKeyDown, pad::kKeyLeft, pad::kKeyRight, pad::kKeyApply, pad::kKeyRevert, pad::kKeyClose,
                                     pad::kKeyPreviousPage, pad::kKeyNextPage, pad::kKeyAccept, pad::kKeyMenu}) {
        expect(move(key, true).steps == 0u && move(key, false).steps == 0u, "every other key keeps its own meaning");
        expect(key != pad::kKeyRowsBack && key != pad::kKeyRowsOn, "no key has two meanings");
    }
    expect(galaxy::ui::settings_tab_key_step(pad::kKeyNextPage, false) == 1 && galaxy::ui::settings_tab_key_step(pad::kKeyPreviousPage, false) == -1,
           "the shoulders turn the pages");

    // The stick, through the pad's step: one press, then repeats while held; nothing while the menu is closed.
    galaxy::input::NativeSettingsPadState state;
    const auto stick = [&state](float y, bool open, std::uint64_t ms) {
        return galaxy::input::native_settings_pad_step(state, 0u, 0.0f, 0.0f, open, ms, y);
    };
    expect(stick(-1.0f, false, 0u).key_count == 0u, "the closed menu takes no stick");
    (void)stick(0.0f, true, 5u);
    auto step = stick(-1.0f, true, 10u);
    expect(step.key_count == 1u && step.keys[0] == pad::kKeyRowsOn && step.repeats == 0u, "the right stick down is a screenful on");
    expect(stick(-1.0f, true, 20u).key_count == 0u, "held, it waits");
    step = stick(-1.0f, true, 10u + pad::kRepeatDelayMs);
    expect(step.key_count == 1u && step.keys[0] == pad::kKeyRowsOn && step.repeats == 1u, "then goes on");
    // Held on, the steps come faster: every 110 ms, then every 40 ms after 1.5 s.
    std::uint64_t at = 10u + pad::kRepeatDelayMs;
    unsigned slow = 0u, fast = 0u;
    for (std::uint64_t ms = at + 1u; ms <= 10u + 3000u; ++ms) {
        if (stick(-1.0f, true, ms).key_count == 1u) {
            (ms - 10u < pad::kRepeatFastAfterMs ? slow : fast)++;
            expect(ms - at == (at - 10u >= pad::kRepeatFastAfterMs ? pad::kRepeatFastIntervalMs : pad::kRepeatIntervalMs), "each step after its own wait");
            at = ms;
        }
    }
    expect(slow == 9u && fast == 38u, "9 steps 110 ms apart until 1.5 s from the press, then 38 steps 40 ms apart until 3 s");
    (void)stick(0.0f, true, 5000u);
    step = stick(-1.0f, true, 5010u);
    expect(step.key_count == 1u && stick(-1.0f, true, 5010u + pad::kRepeatDelayMs).key_count == 1u &&
               stick(-1.0f, true, 5010u + pad::kRepeatDelayMs + pad::kRepeatFastIntervalMs).key_count == 0u,
           "a new press starts slow again");
    (void)stick(0.0f, true, 6000u);
    step = stick(1.0f, true, 6010u);
    expect(step.key_count == 1u && step.keys[0] == pad::kKeyRowsBack, "up is a screenful back");
    // A left stick's press is no right stick (XInput's word has it in the same bit).
    galaxy::input::NativeSettingsPadState other;
    expect(galaxy::input::native_settings_pad_step(other, 0x0040u, 0.0f, 0.0f, true, 0u).key_count == 0u, "the left stick's press moves nothing");
    if (s_failures == 0) std::puts("settings diff tests passed");
    return s_failures == 0 ? 0 : 1;
}
