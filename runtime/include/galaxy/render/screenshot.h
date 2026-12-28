// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The player's screenshots (RuntimeSettings::screenshot_key on a computer, F2 at first). The window's thread asks
// (request), the render thread takes the request at a picture it presents and copies that picture out with the renderer's
// own capture path (take, deliver), and one thread of its own writes <data>/screenshots/nebula-YYYYMMDD-HHMMSS.png. The
// game draws the confirmation (notice, card_drawn), which no screenshot contains. A player who never presses the key pays a
// few atomic reads a present and a game frame: no lock, no allocation, no thread.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace galaxy::render::screenshot {

#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
inline constexpr bool kOffered = false;
#else
inline constexpr bool kOffered = true;
#endif

// A key (virtual-key code) that may be set to take screenshots: not Ctrl, Alt or Windows (with one held no press takes a
// picture), nor Escape and F1, which leave and open the settings, nor a mouse button.
[[nodiscard]] constexpr bool key_allowed(std::uintptr_t key) noexcept {
    const bool modifier = key == 0x11u || key == 0x12u || (key >= 0xA2u && key <= 0xA5u) || key == 0x5Bu || key == 0x5Cu;
    return key >= 0x08u && key <= 0xFEu && !modifier && key != 0x1Bu && key != 0x70u;
}

// One key going down, with what decides whether it takes a picture.
struct KeyPress {
    std::uintptr_t key = 0u;
    std::uintptr_t set = 0u;      // the player's screenshot key; 0: none
    bool held = false;            // the key's own repeat
    bool modified = false;        // Ctrl, Alt, Windows or Command held with it
    bool choosing_a_key = false;  // a row of the settings waits for a key, or a text is typed
    bool bound = false;           // the player's own keyboard bindings use it
    bool used_by_mod = false;     // a running mod's action is on it
    bool benchmark = false;       // a benchmark measures
};

[[nodiscard]] constexpr bool key_takes_picture(const KeyPress& press, bool offered = kOffered) noexcept {
    return offered && press.set != 0u && press.key == press.set && !press.held && !press.modified && !press.choosing_a_key && !press.bound &&
           !press.used_by_mod && !press.benchmark;
}

struct Size {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

// The picture's size: the content's shape on the screen (`view`, the window without its black bars), enlarged until
// neither side is below what the game rendered (`rendered`: the finished picture, the upscaler's output). Never smaller
// than the screen's.
[[nodiscard]] Size picture_size(Size rendered, Size view) noexcept;

// The size one frame is composed at for a screenshot: the internal resolution where it is larger than the picture on the
// screen (`window`), else nothing (the frame as every other).
[[nodiscard]] Size compose_size(Size window, Size internal) noexcept;
// What a frame composed at that size takes on the card, for each of its pixels, at most (the targets and the copies).
inline constexpr std::uint64_t kBytesPerPixel = 48u;

// nebula-YYYYMMDD-HHMMSS.png in `folder` for `when` (local time), or -2, -3, ... when that one is there.
[[nodiscard]] std::filesystem::path free_name(const std::filesystem::path& folder, const std::tm& when);

// Writes `rgba` (width x height, alpha made opaque) into `folder`, made if it is not there, under a temporary name that
// is then renamed. The file's path; empty when it could not be written (nothing is left behind).
[[nodiscard]] std::filesystem::path save(const std::filesystem::path& folder, const std::tm& when, std::uint32_t width,
                                         std::uint32_t height, std::vector<std::uint8_t>& rgba);

// Where screenshots go: <data>/screenshots. Set once, before the first request.
void set_folder(std::filesystem::path folder);

// At most this many pictures asked and not yet written; past it a press is refused.
inline constexpr unsigned kMost = 4u;

// The key was pressed. Any thread. False: refused.
bool request();

// A mod's picture (system.screenshot): the next picture taken, as RGBA rows with no gap, alpha opaque, given to `done`
// on the screenshot thread; width and height 0 when none could be copied. `save`: also written and said as a press's.
// Any thread. False: refused.
using Captured = std::function<void(std::uint32_t width, std::uint32_t height, std::vector<std::uint8_t> rgba)>;
bool request(Captured done, bool save);

// Render thread: the pictures presented from here on are in-between ones (interpolation), left for the next real one.
void set_in_between(bool in_between) noexcept;
// Render thread, as a frame begins: true when the picture this frame makes is to be copied out, so that the whole frame
// is composed for it. The renderer marks that picture (DisplayTexture::for_screenshot): a press that arrives later
// waits for the next one, however many times the older one is still presented.
[[nodiscard]] bool frame_begins() noexcept;
// Render thread, once for each picture about to be presented: true when this picture is to be copied out, then exactly
// one of deliver or abandon follows. `picture` is the game's picture's number (a repeated present has the same one).
// `composed`: the picture was made by a frame for which frame_begins said true.
[[nodiscard]] bool take(std::uint64_t picture, bool composed);
// A request is waiting (a renderer that draws nothing into a hidden window draws this once).
[[nodiscard]] bool pending() noexcept;
// The oldest picture taken, as RGBA rows `pitch` bytes apart (`bgra`: its red and blue swapped), copied here and written
// by the screenshot thread.
void deliver(std::uint32_t width, std::uint32_t height, const std::uint8_t* rows, std::size_t pitch, bool bgra = false);
// The oldest picture taken could not be copied out: the player is told.
void abandon();
// The device is gone, and every copy under way with it.
void abandon_all();
// A picture is taken and its copy not yet handed over (deliver): the graphics card still holds it.
[[nodiscard]] bool copying() noexcept;
// The end of the game: the pictures already copied are written before this returns, at most `limit` (quitting). False: one is still being written.
bool wait(std::chrono::milliseconds limit = std::chrono::seconds(10));

struct Notice {
    std::uint32_t id = 0u;  // another for each picture, never 0
    bool saved = false;
    bool folder = false;    // the pictures' folder is there
    bool opened = false;    // its card was clicked
    std::string file;       // the file's name; empty when it could not be saved
};
// What became of the last picture: the game shows each once (by its id). Nothing before the first, nor while another one is
// on its way, whose own notice follows. Any thread.
[[nodiscard]] std::optional<Notice> notice();

// The confirmation's card on the screen: its sides across and down the game's picture, 0 to 1.
struct Card {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    bool opens = false;  // a click on it opens the pictures' folder
};
// The game is about to draw the card into its picture: false while a picture waits to be taken, and it is not drawn.
// Game thread.
[[nodiscard]] bool card_drawn(const Card& card);
// The card is off the screen.
void card_gone();
// The pixel x, y of the window is on a card that opens the folder (not in the black bars beside the picture). Any thread.
[[nodiscard]] bool on_card(int x, int y);
// The left mouse button went down or up there. Not Passed: the click is the card's, and neither its press nor its release
// goes to the game. Open: the folder is to be opened, once for each card. The window's thread.
enum class CardClick : std::uint8_t { Passed, Taken, Open };
[[nodiscard]] CardClick click_card(bool down, int x, int y);

// For the tests: everything forgotten.
void reset_for_test();
// Writing threads started since the program began (a test's: none without a press).
[[nodiscard]] unsigned threads_started();

}  // namespace galaxy::render::screenshot

namespace galaxy::render {
// For the game's card (NebulaHostServices::screenshot_notice): the notice whose folder can be opened from here only where
// the platform shows folders.
[[nodiscard]] std::optional<screenshot::Notice> screenshot_notice();
// The left mouse button went down or up at the window's pixel x, y: true when that is the card's, whose click opens the
// pictures' folder. The window's thread.
[[nodiscard]] bool screenshot_card_click(bool down, int x, int y);
}  // namespace galaxy::render
