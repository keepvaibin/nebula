// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>

namespace galaxy::ui {

enum class LauncherAction { Previous, Next, Up, Down, Accept, Back, Ignore };

// The home screen of launcher mode: Play, Settings, Benchmark and Quit, and over them the update notice's page while one
// is offered. The window, game and renderer share this state. Mutations hold mutex.
struct LauncherModel {
    // In the game's order too (cLauncherRows, NebulaSettingsMenu.cpp).
    enum Row : unsigned { RowPlay, RowSettings, RowBenchmark, RowQuit, RowNum };
    static constexpr int kChoicePlay = 0;
    static constexpr int kChoiceQuit = 1;
    static constexpr int kChoiceBenchmark = 2;  // the host runs the benchmark in the game (bench::Options::here)
    static constexpr int kChoiceUpdate = 3;     // the notice's Update: the game leaves as for Quit; the host's Setup updates
    // view(): the selected answer in bits 0-7, the page in bits 8-15, kLauncherView (the HOME Menu's views never have
    // it) and kNoBenchmark where the host cannot start the benchmark (no restart: iOS, Android's own launcher): the rows
    // are then Play, Settings, Quit. Pages: 0 the rows, 1 the notice's. The notice's page has kNoticeInstall where this
    // install updates itself (its answers Update, Skip this version, Later; else the last two), and in the 8 bits from
    // kNotesShift the steps Up and Down have moved its notes, down positive, modulo 256: the game, which lays the notes
    // out, takes the change since the last view and holds it to the text's ends.
    static constexpr unsigned kNoticePage = 1u << 8;
    static constexpr unsigned kLauncherView = 1u << 16;
    static constexpr unsigned kNoBenchmark = 1u << 17;
    static constexpr unsigned kNoticeInstall = 1u << 18;
    static constexpr unsigned kNotesShift = 19u;
    // The notice's answers, in the game's order too (cLauncherNotice, NebulaSettingsMenu.cpp); no Update where the install
    // does not update itself.
    enum Notice : unsigned { NoticeUpdate, NoticeSkip, NoticeLater, NoticeNum };

    // What an answer asks beyond the model, done by the caller with the lock released. SkipVersion: the offered version is
    // not offered at a start again (update::skip); the notice is left as by Later.
    enum class Effect { None, OpenSettings, SkipVersion };

    std::mutex mutex;
    std::atomic<bool> visible{false};
    std::atomic<int> choice{-1};
    unsigned row = RowPlay;  // the selected answer's place among the rows shown
    bool notice_page = false;
    bool notice_held = false;
    bool installs = false;  // the notice offers Update (set with the offer)
    unsigned notice_answer = 0u;  // the selected answer's place among the notice's shown
    unsigned notes_steps = 0u;  // Up's and Down's on the notice's notes (view)
    bool notice_only = false;  // the notice shows alone (open_notice): leaving it goes on with the game
    bool benchmark = true;     // set before the screen opens

    void open() {
        const std::lock_guard<std::mutex> lock(mutex);
        row = RowPlay;
        notice_only = false;
        notice_page = notice_held;
        notice_answer = first_answer();
        choice.store(-1, std::memory_order_relaxed);
        visible.store(true, std::memory_order_release);
    }

    // The offered update's notice alone, over the game (the title's press): Update leaves as on the home screen; Later and
    // Skip this version close it as Play does. False with no offer or while it shows.
    bool open_notice() {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!notice_held || visible.load(std::memory_order_relaxed)) return false;
        notice_only = true;
        notice_page = true;
        notice_answer = first_answer();
        choice.store(-1, std::memory_order_relaxed);
        visible.store(true, std::memory_order_release);
        return true;
    }

    int poll() const { return choice.load(std::memory_order_acquire); }

    // An update was found: its page shows over the rows (now, when they show).
    void offer_notice(bool can_install) {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!notice_held) {
            installs = can_install;
            notice_answer = first_answer();
            notice_held = true;
            notice_page = true;
        }
    }

    int view() {
        if (!visible.load(std::memory_order_acquire)) return -1;
        const std::lock_guard<std::mutex> lock(mutex);
        const unsigned shown =
            notice_page ? kNoticePage | (installs ? kNoticeInstall : 0u) | notice_answer | (notes_steps & 0xFFu) << kNotesShift : row;
        return static_cast<int>(shown | kLauncherView | (benchmark ? 0u : kNoBenchmark));
    }

    void point(unsigned answer) {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!visible.load(std::memory_order_relaxed) || answer >= answers()) return;
        selected() = answer;
    }

    Effect click(unsigned answer) {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!visible.load(std::memory_order_relaxed) || answer >= answers()) {
            return Effect::None;
        }
        selected() = answer;
        return accept();
    }

    Effect key(LauncherAction action, bool was_down) {
        const bool moves = action != LauncherAction::Accept && action != LauncherAction::Back;
        if (was_down && !moves) return Effect::None;
        const std::lock_guard<std::mutex> lock(mutex);
        if (!visible.load(std::memory_order_relaxed)) return Effect::None;
        // Up and Down go along the rows; on the notice's page, whose answers are side by side, they move its notes.
        if (action == LauncherAction::Up || action == LauncherAction::Down) {
            if (notice_page) {
                notes_steps += action == LauncherAction::Down ? 1u : ~0u;
                return Effect::None;
            }
            action = action == LauncherAction::Up ? LauncherAction::Previous : LauncherAction::Next;
        }
        switch (action) {
        case LauncherAction::Previous:
            selected() = (selected() + answers() - 1u) % answers();
            return Effect::None;
        case LauncherAction::Next:
            selected() = (selected() + 1u) % answers();
            return Effect::None;
        case LauncherAction::Accept: return accept();
        case LauncherAction::Back: return leave_page();  // the rows have nothing to go back to
        default: return Effect::None;
        }
        return Effect::None;
    }

    // The rows shown, and the row at a place among them.
    unsigned rows() const { return benchmark ? unsigned{RowNum} : unsigned{RowNum} - 1u; }
    Row row_at(unsigned place) const {
        return static_cast<Row>(!benchmark && place >= RowBenchmark ? place + 1u : place);
    }
    // The notice's answers shown, and the answer at a place among them.
    unsigned notice_answers() const { return installs ? unsigned{NoticeNum} : unsigned{NoticeNum} - 1u; }
    Notice notice_at(unsigned place) const { return static_cast<Notice>(installs ? place : place + 1u); }

private:
    unsigned answers() const { return notice_page ? notice_answers() : rows(); }
    unsigned& selected() { return notice_page ? notice_answer : row; }
    // The notice opens on Update, or on Later where it has none: never on Skip this version.
    unsigned first_answer() const { return installs ? 0u : notice_answers() - 1u; }

    // Later, Skip this version and Back: the notice's page goes to the rows, or, shown alone, the game goes on.
    Effect leave_page() {
        notice_page = false;
        if (notice_only) close(kChoicePlay);
        return Effect::None;
    }

    Effect accept() {
        if (notice_page) {
            switch (notice_at(notice_answer)) {
            case NoticeUpdate: close(kChoiceUpdate); return Effect::None;
            case NoticeSkip: leave_page(); return Effect::SkipVersion;
            default: return leave_page();
            }
        }
        switch (row_at(row)) {
        case RowPlay: close(kChoicePlay); return Effect::None;
        case RowSettings: return Effect::OpenSettings;
        case RowBenchmark: close(kChoiceBenchmark); return Effect::None;
        default: close(kChoiceQuit); return Effect::None;
        }
    }

    void close(int result) {
        choice.store(result, std::memory_order_release);
        visible.store(false, std::memory_order_release);
    }
};

// The notes the update notice holds and scrolls, in UTF-16 units and lines: the update check keeps as many (update.cpp),
// the game has the room (cLauncherNotesUnits, NebulaSettingsMenu.cpp), and tools/release_check.ps1 holds each release's
// summary to them.
inline constexpr std::size_t kNotesUnits = 1500u;
inline constexpr std::size_t kNotesLines = 48u;

// The code point of the UTF-8 `text` at `at`, which goes past it; a byte of a malformed sequence is U+FFFD.
inline char32_t notice_code_point(std::string_view text, std::size_t& at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    const std::size_t length = lead < 0x80u ? 1u : (lead >> 5) == 0x6u ? 2u : (lead >> 4) == 0xEu ? 3u : (lead >> 3) == 0x1Eu ? 4u : 0u;
    char32_t code = length == 1u ? lead : length == 2u ? (lead & 0x1Fu) : length == 3u ? (lead & 0x0Fu) : (lead & 0x07u);
    bool valid = length != 0u && at + length <= text.size();
    for (std::size_t k = 1; valid && k < length; ++k) {
        const auto next = static_cast<unsigned char>(text[at + k]);
        valid = (next & 0xC0u) == 0x80u;
        code = (code << 6) | (next & 0x3Fu);
    }
    constexpr char32_t kLeast[] = {0, 0, 0x80, 0x800, 0x10000};
    valid = valid && code >= kLeast[length] && code <= 0x10FFFFu && (code < 0xD800u || code > 0xDFFFu);
    at += valid ? length : 1u;
    return valid ? code : char32_t{0xFFFDu};
}

// The update notice's text for the game (launcher_text): UTF-8 as code points, at most `limit` UTF-16 units of them
// (the game's room) and `lines` lines, without control characters but line breaks; a malformed sequence becomes U+FFFD.
inline std::u32string notice_code_points(std::string_view text, std::size_t limit, std::size_t lines) {
    std::u32string out;
    std::size_t units = 0;
    std::size_t breaks = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        const char32_t code = notice_code_point(text, i);
        if (code < 0x20u && code != u'\n') {
            continue;  // control characters: the game's text writer reads U+001A as a tag's start
        }
        const std::size_t width = code > 0xFFFFu ? 2u : 1u;
        if (units + width > limit || (code == u'\n' && ++breaks >= lines)) {
            break;
        }
        units += width;
        out.push_back(code);
    }
    return out;
}

// A release's notes (UTF-8) as the notice shows them: whole within `limit` UTF-16 units and `lines` lines. Longer ones end
// where a line or a sentence does, then an ellipsis on a line of its own; a text with neither ends after a word.
inline std::string notice_notes(std::string_view text, std::size_t limit, std::size_t lines) {
    constexpr std::string_view kEllipsis = "\n\xE2\x80\xA6";  // two units and a line
    std::size_t units = 0;
    std::size_t line = 1;
    std::size_t fits = 0;     // the bytes that leave the ellipsis its room
    std::size_t whole = 0;    // of those, up to the last line's or sentence's end
    std::size_t word = 0;     // and up to the last word's
    bool sentence = false;    // the character before ends one, and closing marks after it
    char32_t before = 0;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t at = i;
        const char32_t code = notice_code_point(text, i);
        if (code < 0x20u && code != U'\n') continue;  // never shown (notice_code_points)
        if (units + 2u <= limit && line < lines) {
            fits = at;
            if (code == U'\n' || (sentence && (code == U' ' || before >= 0x3000u))) whole = at;
            if (code == U'\n' || code == U' ') word = at;
        }
        units += code > 0xFFFFu ? 2u : 1u;
        line += code == U'\n' ? 1u : 0u;
        if (units > limit || line > lines) {
            std::string cut(text.substr(0, whole != 0u ? whole : word != 0u ? word : fits));
            while (!cut.empty() && (cut.back() == '\n' || cut.back() == ' ')) cut.pop_back();
            return cut.append(kEllipsis);
        }
        // A number's point ends no sentence ("1. First").
        const bool stop = code == U'!' || code == U'?' || code == 0x3002u || code == 0xFF01u || code == 0xFF1Fu ||
                          (code == U'.' && !(before >= U'0' && before <= U'9'));
        sentence = stop || (sentence && (code == U'"' || code == U')' || code == 0x201Du || code == 0x300Du || code == 0xFF09u));
        before = code;
    }
    return std::string(text);
}

}  // namespace galaxy::ui
