#include "galaxy/ui/launcher_model.h"

#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}
}

int main() {
    using galaxy::ui::LauncherAction;
    using Model = galaxy::ui::LauncherModel;
    try {
        Model menu;
        check(menu.view() == -1 && menu.poll() == -1, "closed until opened");
        menu.open();
        check(menu.view() == static_cast<int>(Model::kLauncherView), "opens on Play");
        menu.key(LauncherAction::Previous, false);
        check(menu.row == Model::RowQuit, "rows wrap backwards");
        menu.key(LauncherAction::Next, true);
        check(menu.row == Model::RowPlay, "navigation repeats and wraps");
        menu.key(LauncherAction::Next, false);
        check(menu.key(LauncherAction::Accept, true) == Model::Effect::None, "accept does not repeat");
        check(menu.key(LauncherAction::Accept, false) == Model::Effect::OpenSettings && menu.visible,
              "settings opens over the rows");
        menu.key(LauncherAction::Back, false);
        check(menu.row == Model::RowSettings && menu.visible, "back on the rows does nothing");

        menu.offer_notice(false);
        check(menu.view() == static_cast<int>(1u | Model::kNoticePage | Model::kLauncherView),
              "a notice shows its page at once");
        menu.key(LauncherAction::Next, false);
        menu.point(2);
        check(menu.row == Model::RowSettings, "the notice's page keeps the row");
        check(menu.key(LauncherAction::Back, false) == Model::Effect::None &&
                  menu.view() == static_cast<int>(Model::RowSettings | Model::kLauncherView) && menu.notice_held,
              "Back returns to the rows, the notice still held");
        menu.offer_notice(false);
        check(!menu.notice_page, "a notice shows its page once");
        check(menu.click(5) == Model::Effect::None && menu.visible, "a click past the rows does nothing");
        menu.click(Model::RowQuit);
        check(menu.poll() == Model::kChoiceQuit && !menu.visible && menu.view() == -1, "quit closes");
        check(menu.key(LauncherAction::Accept, false) == Model::Effect::None && menu.poll() == Model::kChoiceQuit,
              "a closed screen takes no keys");

        Model play;
        play.offer_notice(false);
        play.open();
        check(play.notice_page, "a notice found before the screen opens shows first");
        play.key(LauncherAction::Back, false);
        play.point(1);
        play.point(0);
        play.key(LauncherAction::Accept, false);
        check(play.poll() == Model::kChoicePlay && !play.visible, "play closes");
        play.open();
        check(play.poll() == -1 && play.row == Model::RowPlay && play.notice_page, "open starts again, notice first");

        Model bench;
        bench.open();
        bench.key(LauncherAction::Next, false);
        bench.key(LauncherAction::Next, false);
        check(bench.row == Model::RowBenchmark, "benchmark is the row after settings");
        check(bench.key(LauncherAction::Accept, false) == Model::Effect::None && bench.poll() == Model::kChoiceBenchmark &&
                  !bench.visible,
              "benchmark closes with its own choice");
        bench.open();
        bench.click(Model::RowBenchmark);
        check(bench.poll() == Model::kChoiceBenchmark, "a click on benchmark chooses it");

        Model three;
        three.benchmark = false;
        three.open();
        check(three.view() == static_cast<int>(Model::kLauncherView | Model::kNoBenchmark), "no benchmark: the view says so");
        three.key(LauncherAction::Previous, false);
        check(three.row == 2u && three.row_at(three.row) == Model::RowQuit, "no benchmark: three rows, quit last");
        three.click(2u);
        check(three.poll() == Model::kChoiceQuit, "no benchmark: the third answer quits");
        three.open();
        check(three.click(3u) == Model::Effect::None && three.visible, "no benchmark: no fourth answer");

        // An install that updates itself: the notice's Update, Skip this version and Later.
        Model update;
        update.offer_notice(true);
        update.open();
        check(update.view() == static_cast<int>(Model::kNoticePage | Model::kNoticeInstall | Model::NoticeUpdate | Model::kLauncherView),
              "the notice opens on Update");
        for (const Model::Notice next : {Model::NoticeSkip, Model::NoticeLater, Model::NoticeUpdate}) {
            update.key(LauncherAction::Next, false);
            check(update.view() == static_cast<int>(Model::kNoticePage | Model::kNoticeInstall | next | Model::kLauncherView),
                  "Next goes Update, Skip this version, Later and round");
        }
        for (const Model::Notice next : {Model::NoticeLater, Model::NoticeSkip, Model::NoticeUpdate}) {
            update.key(LauncherAction::Previous, false);
            check(update.notice_at(update.notice_answer) == next, "Previous goes the other way round");
        }
        check(update.key(LauncherAction::Accept, false) == Model::Effect::None && update.poll() == Model::kChoiceUpdate &&
                  !update.visible,
              "Update leaves the home screen with kChoiceUpdate");
        Model later;
        later.offer_notice(true);
        later.open();
        check(later.click(Model::NoticeLater) == Model::Effect::None, "Later skips nothing");
        check(later.poll() == -1 && later.view() == static_cast<int>(Model::kLauncherView), "Later goes to the rows");
        // Skip this version leaves the notice as Later does, by a key and by the pointer, over the rows and alone.
        for (const bool installs : {true, false}) {
            for (const bool pointer : {true, false}) {
                for (const bool alone : {true, false}) {
                    Model skips;
                    skips.offer_notice(installs);
                    if (alone) {
                        check(skips.open_notice(), "the notice alone");
                    } else {
                        skips.open();
                    }
                    const unsigned place = installs ? 1u : 0u;
                    check(skips.notice_at(place) == Model::NoticeSkip && skips.notice_answer != place, "it is never selected first");
                    if (pointer) {
                        skips.point(place);
                        check(skips.notice_answer == place && skips.visible, "the pointer over it selects it");
                    } else {
                        skips.key(installs ? LauncherAction::Next : LauncherAction::Previous, false);
                        check(skips.key(LauncherAction::Accept, true) == Model::Effect::None && skips.notice_page, "a held key skips nothing");
                    }
                    check((pointer ? skips.click(place) : skips.key(LauncherAction::Accept, false)) == Model::Effect::SkipVersion,
                          "Skip this version asks for the skip");
                    check(alone ? skips.poll() == Model::kChoicePlay && !skips.visible
                                : skips.poll() == -1 && skips.view() == static_cast<int>(Model::kLauncherView),
                          "and leaves the notice as Later does");
                }
            }
        }
        Model backed;
        backed.offer_notice(true);
        backed.open();
        check(backed.key(LauncherAction::Back, false) == Model::Effect::None && backed.poll() == -1 &&
                  backed.view() == static_cast<int>(Model::kLauncherView),
              "Back on the notice is Later");
        backed.open();
        backed.key(LauncherAction::Next, false);
        check(backed.key(LauncherAction::Back, false) == Model::Effect::None && !backed.notice_page, "Back is Later on Skip this version too");
        Model tells;
        tells.offer_notice(false);
        tells.open();
        check(tells.view() == static_cast<int>(1u | Model::kNoticePage | Model::kLauncherView) && tells.notice_at(1u) == Model::NoticeLater,
              "without install: Skip this version and Later, on Later");
        check(tells.click(2u) == Model::Effect::None && tells.notice_page, "and no third answer");
        check(tells.key(LauncherAction::Accept, false) == Model::Effect::None && tells.poll() == -1 && !tells.notice_page, "Later goes back");

        // Up and Down go along the rows; on the notice they move its notes and leave the chosen answer as it is.
        Model reads;
        reads.offer_notice(true);
        reads.open();
        const auto notes = [&reads] { return static_cast<unsigned>(reads.view()) >> Model::kNotesShift; };
        const auto answer = [&reads] { return static_cast<unsigned>(reads.view()) & 0xFFu; };
        check(notes() == 0u && answer() == Model::NoticeUpdate, "the notice opens with its notes at their top");
        reads.key(LauncherAction::Next, false);
        check(answer() == Model::NoticeSkip && notes() == 0u, "Right goes on by one answer and leaves the notes");
        reads.key(LauncherAction::Down, false);
        reads.key(LauncherAction::Down, true);
        reads.key(LauncherAction::Down, true);
        check(notes() == 3u && answer() == Model::NoticeSkip, "Down moves the notes, held down too, and keeps the answer");
        reads.key(LauncherAction::Up, false);
        check(notes() == 2u && answer() == Model::NoticeSkip, "Up moves them back");
        for (int i = 0; i < 3; ++i) reads.key(LauncherAction::Up, true);
        check(notes() == 0xFFu && reads.view() > 0, "a step above none is 255, and the view stays a view");
        reads.key(LauncherAction::Previous, false);
        check(answer() == Model::NoticeUpdate && notes() == 0xFFu, "Left chooses Update and leaves the notes");
        reads.key(LauncherAction::Back, false);
        check(reads.view() == static_cast<int>(Model::kLauncherView), "the rows' view has no notes");
        reads.key(LauncherAction::Down, false);
        check(reads.row == Model::RowSettings, "Down goes along the rows");
        reads.key(LauncherAction::Up, false);
        reads.key(LauncherAction::Up, true);
        check(reads.row == Model::RowQuit, "Up goes along the rows and wraps");
        Model reads_back;
        reads_back.offer_notice(false);
        reads_back.open();
        reads_back.key(LauncherAction::Down, false);
        check(reads_back.view() == static_cast<int>(1u | Model::kNoticePage | Model::kLauncherView | 1u << Model::kNotesShift),
              "a notice without Update scrolls as well");

        // The notice's notes: whole up to their limits, and past them ended where a line, a sentence or a word ends.
        using galaxy::ui::notice_code_points;
        using galaxy::ui::notice_notes;
        check(galaxy::ui::kNotesUnits == 1500u && galaxy::ui::kNotesLines == 48u, "the notice holds 1500 units in 48 lines (release_check.ps1)");
        const std::string end = "\n\xE2\x80\xA6";
        const auto lines_of = [](int count) {
            std::string text;
            for (int i = 1; i <= count; ++i) text += (i == 1 ? "" : "\n") + ("- Change " + std::to_string(i));
            return text;
        };
        for (const int count : {0, 1, 7, 8, 9, 48}) {
            const std::string text = lines_of(count);
            check(notice_notes(text, 1500, 48) == text, "0, 1, 7, 8, 9 and 48 lines are shown whole");
            check(notice_code_points(text, 1500, 48).size() == text.size(), "and reach the game whole");
        }
        check(notice_notes(lines_of(49), 1500, 48) == lines_of(47) + end, "49 lines: 47 whole ones and the ellipsis on the 48th");
        check(notice_notes(std::string(1500, 'a'), 1500, 48) == std::string(1500, 'a'), "1500 units are shown whole");
        check(notice_notes(std::string(1501, 'a'), 1500, 48) == std::string(1498, 'a') + end, "one long word fills the room");
        check(notice_notes("One ends here. Two is cut off", 26, 48) == "One ends here." + end, "cut after a sentence");
        check(notice_notes("Nebula 2.0.2 mends three things", 26, 48) == "Nebula 2.0.2 mends three" + end, "a number's point ends no sentence");
        check(notice_notes("See https://example.org/a.b for it", 30, 48) == "See https://example.org/a.b" + end, "no address is cut");
        check(notice_notes("(It ends.) And more words", 20, 48) == "(It ends.)" + end, "a closing bracket stays with its sentence");
        check(notice_notes("First line\nSecond line goes on", 26, 48) == "First line" + end, "cut after a line");
        // Six and more Japanese characters without a space; U+3002 ends a sentence.
        const std::string first = "\xE6\x98\x9F\xE3\x81\x8C\xE5\x87\xBA\xE3\x82\x8B\xE3\x80\x82";  // five characters
        const std::string more = "\xE6\xB0\xB4\xE3\x81\x8C\xE6\xB5\x81\xE3\x82\x8C\xE3\x82\x8B";      // five without an end
        check(notice_notes(first + more, 9, 48) == first + end, "Japanese is cut after its full stop");
        check(notice_notes(more + more, 8, 48) == (more + more).substr(0, 18) + end, "and without one after a whole character");
        const std::string emoji = "\xF0\x9F\x98\x80";
        check(notice_notes(emoji + emoji + emoji + emoji, 7, 48) == emoji + emoji + end, "an emoji is never cut in two");
        for (std::size_t limit = 3; limit < 40; ++limit) {
            const std::string cut = notice_notes("One. Two three " + emoji + first + " four\nfive six seven eight", limit, 3);
            check(notice_code_points(cut, limit, 3) == notice_code_points(cut, 1500, 48), "what was cut fits its room");
        }

        // The notice's text reaches the game as whole code points (launcher_text), counted in the game's UTF-16 units.
        check(notice_code_points("A\xF0\x9F\x98\x80" "B", 8, 1) == U"A\U0001F600B", "a code point past U+FFFF is one");
        check(notice_code_points("A\xF0\x9F\x98\x80" "B", 2, 1) == U"A", "one that does not fit the room ends the text");
        check(notice_code_points("a\x01" "b\nc\nd", 16, 2) == U"ab\nc", "control characters out; the lines' limit");
        check(notice_code_points("\xC0\x80\xED\xA0\x80" "x", 16, 1) == U"�����x",
              "an overlong form and a surrogate are U+FFFD a byte");
    } catch (const std::exception& failure) {
        std::cerr << "launcher_model_tests: " << failure.what() << '\n';
        return 1;
    }
    std::cout << "launcher_model_tests: ok\n";
    return 0;
}
