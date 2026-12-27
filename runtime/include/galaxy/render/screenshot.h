// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The player's screenshots (F2 on a computer). The window's thread asks (request), the render thread takes the request
// at a picture it presents and copies that picture out with the renderer's own capture path (take, deliver), and one
// thread of its own writes <data>/screenshots/nebula-YYYYMMDD-HHMMSS.png. The game draws the confirmation (notice),
// which no screenshot contains. A player who never
// presses the key pays a few atomic reads a present and a game frame: no lock, no allocation, no thread.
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

inline constexpr std::uintptr_t kKey = 0x71u;  // VK_F2

// One key going down, with what decides whether it takes a picture.
struct KeyPress {
    std::uintptr_t key = 0u;
    bool held = false;            // the key's own repeat
    bool modified = false;        // Ctrl, Alt, Windows or Command held with it
    bool choosing_a_key = false;  // Controls waits for a binding
    bool bound = false;           // the player's own keyboard bindings use it
    bool used_by_mod = false;     // a running mod's action is on it
    bool benchmark = false;       // a benchmark measures
};

[[nodiscard]] constexpr bool key_takes_picture(const KeyPress& press, bool offered = kOffered) noexcept {
    return offered && press.key == kKey && !press.held && !press.modified && !press.choosing_a_key && !press.bound &&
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
    bool saved = false;
    std::string file;  // the file's name; empty when it could not be saved
};
// What the game shows now: nothing while a picture is waiting to be taken. Game thread, once a drawn frame.
[[nodiscard]] std::optional<Notice> notice();

// For the tests: everything forgotten.
void reset_for_test();
// Writing threads started since the program began (a test's: none without a press).
[[nodiscard]] unsigned threads_started();

}  // namespace galaxy::render::screenshot
