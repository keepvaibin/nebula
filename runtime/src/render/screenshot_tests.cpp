// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The player's screenshots (galaxy/render/screenshot.h): which key press takes one, the file's name and size, how it is
// written, how many may wait, that no picture holds the confirmation, and the key's way through the settings menu.
#include "galaxy/content_viewport.h"
#include "galaxy/input/mod_actions.h"
#include "galaxy/input_bindings.h"
#include "galaxy/path_text.h"
#include "galaxy/render/renderer_check.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/native_settings_pad.h"
#include "galaxy/render_api.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/ui/settings_threads.h"
#include "galaxy/ui/device_sign.h"

#include <nebula_game_api.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <string>
#include <thread>
#include <vector>

// Allocations counted while `g_count` is on, for the rule that nothing happens without a press.
std::atomic<bool> g_count{false};
std::atomic<unsigned> g_allocations{0u};

void* operator new(std::size_t size) {
    if (g_count.load(std::memory_order_relaxed)) g_allocations.fetch_add(1u, std::memory_order_relaxed);
    if (void* const memory = std::malloc(size != 0u ? size : 1u)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {
namespace screenshot = galaxy::render::screenshot;

// One frame and its present, as a renderer does them.
bool take(std::uint64_t picture) {
    const bool composed = screenshot::frame_begins();
    return screenshot::take(picture, composed);
}
using screenshot::KeyPress;
using screenshot::Size;

int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    }
}

constexpr std::uintptr_t kF2 = 0x71u;

void key_rule() {
    const KeyPress plain{kF2, kF2};
    expect(screenshot::key_takes_picture(plain, true), "F2 alone takes a picture");
    expect(!screenshot::key_takes_picture(plain, false), "not on a phone or a tablet");
    expect(!screenshot::key_takes_picture({'P', kF2}, true), "another key takes none");
    expect(screenshot::key_takes_picture({'P', 'P'}, true) && !screenshot::key_takes_picture({kF2, 'P'}, true),
           "the key that is set takes it, and F2 no more");
    expect(!screenshot::key_takes_picture({kF2, 0u}, true) && !screenshot::key_takes_picture({0u, 0u}, true), "no key set, no picture");
    for (const std::uintptr_t key : {0x11u, 0x12u, 0xA2u, 0xA3u, 0xA4u, 0xA5u, 0x5Bu, 0x5Cu, 0x1Bu, 0x70u, 0x01u, 0x00u}) {
        expect(!screenshot::key_allowed(key), "not to be set: " + std::to_string(key));
    }
    for (const std::uintptr_t key : {0x71u, 0x7Bu, 0x50u, 0x20u, 0xA0u, 0x6Bu, 0xDEu}) {
        expect(screenshot::key_allowed(key), "may be set: " + std::to_string(key));
    }
    const auto with = [&](bool KeyPress::*flag) {
        KeyPress press = plain;
        press.*flag = true;
        return screenshot::key_takes_picture(press, true);
    };
    expect(!with(&KeyPress::held), "a held key takes one picture");
    expect(!with(&KeyPress::modified), "not with Ctrl, Alt or Windows");
    expect(!with(&KeyPress::choosing_a_key), "not while a key is chosen for a binding");
    expect(!with(&KeyPress::bound), "not when the player's binding uses F2");
    expect(!with(&KeyPress::used_by_mod), "not when a mod uses F2");
    expect(!with(&KeyPress::benchmark), "not while a benchmark measures");
}

// Run first: what the renderers, the game's frame and the menu's keys call when F2 was never pressed.
void never_pressed() {
    (void)galaxy::render::native_settings_handle_window_key(0x41u, false);  // any other key, once, to warm its own path
    g_allocations = 0u;
    g_count = true;
    bool quiet = true;
    for (std::uint64_t picture = 0u; picture < 1000u; ++picture) {
        screenshot::set_in_between((picture & 1u) != 0u);
        quiet = quiet && !take(picture) && !screenshot::pending() && !galaxy::render::screenshot_notice() && !screenshot::on_card(5, 5) &&
                !galaxy::render::screenshot_card_click(true, 5, 5) && !galaxy::render::screenshot_card_click(false, 5, 5) &&
                galaxy::ui::device_sign(NEBULA_SIGN_SCREENSHOT).empty();
        screenshot::abandon_all();
        screenshot::wait();
    }
    g_count = false;
    screenshot::set_in_between(false);
    expect(quiet, "nothing to take or show without a press");
    expect(g_allocations.load() == 0u, "no allocation without a press: " + std::to_string(g_allocations.load()));
    expect(screenshot::threads_started() == 0u, "no thread without a press");
}

void sizes() {
    const auto size = [](Size rendered, Size view, Size wanted, const char* what) {
        const Size got = screenshot::picture_size(rendered, view);
        expect(got.width == wanted.width && got.height == wanted.height,
               std::string(what) + ": " + std::to_string(got.width) + 'x' + std::to_string(got.height));
    };
    size({3840, 2160}, {1280, 720}, {3840, 2160}, "a picture larger than the window keeps its size");
    size({2560, 1440}, {1280, 720}, {2560, 1440}, "200 % of a 720p window");
    size({1280, 720}, {1920, 1080}, {1920, 1080}, "never smaller than the screen");
    size({1920, 1080}, {1920, 1080}, {1920, 1080}, "as the window");
    size({640, 528}, {960, 720}, {960, 720}, "a picture of other pixels takes the screen's shape");
    size({1440, 1080}, {960, 720}, {1440, 1080}, "4:3 above the window");
    size({2560, 1440}, {1279, 720}, {2560, 1440}, "a pixel of rounding is no resampling");
    size({1707, 960}, {0, 0}, {1707, 960}, "no window: the picture");
}

void files(const std::filesystem::path& root) {
    std::tm when{};
    when.tm_year = 126;
    when.tm_mon = 0;
    when.tm_mday = 2;
    when.tm_hour = 3;
    when.tm_min = 4;
    when.tm_sec = 5;
    const std::filesystem::path folder = root / "screenshots";
    std::vector<std::uint8_t> pixels(2u * 2u * 4u, 0x40u);
    expect(!std::filesystem::exists(folder), "no folder before the first picture");
    const std::filesystem::path first = screenshot::save(folder, when, 2u, 2u, pixels);
    expect(first == folder / "nebula-20260102-030405.png", "the name is the local time: " + galaxy::path_text(first));
    expect(pixels[3] == 0xffu && pixels[15] == 0xffu && pixels[0] == 0x40u, "opaque, the colours kept");
    char head[8]{};
    std::ifstream(first, std::ios::binary).read(head, 8);
    expect(std::string(head + 1, 3) == "PNG", "a PNG");
    const std::filesystem::path second = screenshot::save(folder, when, 2u, 2u, pixels);
    const std::filesystem::path third = screenshot::save(folder, when, 2u, 2u, pixels);
    expect(second.filename() == "nebula-20260102-030405-2.png" && third.filename() == "nebula-20260102-030405-3.png",
           "two in one second: " + galaxy::path_text(second.filename()) + ' ' + galaxy::path_text(third.filename()));
    // The temporary name cannot be written: nothing is left under the picture's name.
    std::filesystem::create_directory(folder / "nebula-20260102-030405-4.png.part");
    expect(screenshot::save(folder, when, 2u, 2u, pixels).empty(), "a write that fails says so");
    expect(!std::filesystem::exists(folder / "nebula-20260102-030405-4.png"), "written under a temporary name first");
    std::ofstream(root / "file") << "x";
    expect(screenshot::save(root / "file" / "screenshots", when, 2u, 2u, pixels).empty(), "no folder to be had");
    expect(screenshot::save({}, when, 2u, 2u, pixels).empty(), "no data folder");
}

void queue_and_notice(const std::filesystem::path& root) {
    screenshot::reset_for_test();
    screenshot::set_folder(root / "queue");
    expect(!take(1u), "nothing asked, nothing taken");
    // Where the internal resolution is larger than the window, the picture's frame is composed at it.
    const screenshot::Size inner = screenshot::compose_size({1280u, 720u}, {3840u, 2160u});
    expect(inner.width == 3840u && inner.height == 2160u, "a window of 720 lines, 4K inside: composed at 4K");
    const screenshot::Size wide = screenshot::compose_size({2560u, 1080u}, {5120u, 2160u});
    expect(wide.width == 5120u && wide.height == 2160u, "21:9 keeps its shape");
    expect(screenshot::compose_size({3840u, 2160u}, {3840u, 2160u}).width == 0u &&
               screenshot::compose_size({3840u, 2160u}, {1920u, 1080u}).width == 0u,
           "no larger inside: the frame as every other");
    // A press that arrives in the middle of a frame waits for the next one, which is composed for it.
    screenshot::reset_for_test();
    screenshot::set_folder(root / "queue");
    const bool under_way = screenshot::frame_begins();
    expect(screenshot::request() && !under_way && !screenshot::take(1u, under_way), "not the frame already under way");
    // Nor that older picture presented again by a later frame that made none.
    expect(screenshot::frame_begins() && !screenshot::take(1u, under_way), "not the older picture shown again");
    expect(screenshot::take(2u, true), "the next one, composed for it");
    screenshot::abandon();
    screenshot::reset_for_test();
    screenshot::set_folder(root / "queue");
    for (unsigned i = 0u; i < screenshot::kMost; ++i) expect(screenshot::request(), "a few quick presses are kept");
    expect(!screenshot::request(), "past the limit a press is refused");
    for (unsigned i = 0u; i < screenshot::kMost; ++i) expect(take(2u + i), "each press takes a picture");
    expect(!screenshot::request(), "pictures being copied count against the limit");
    screenshot::abandon_all();
    expect(screenshot::notice() && !screenshot::notice()->saved, "a picture that could not be copied is said");

    screenshot::reset_for_test();
    expect(screenshot::request() && take(10u), "asked and taken");
    const std::vector<std::uint8_t> rows(3u * 16u, 0x22u);
    screenshot::deliver(2u, 3u, rows.data(), 16u);
    screenshot::wait();
    const auto saved = screenshot::notice();
    expect(saved && saved->saved && std::filesystem::is_regular_file(root / "queue" / saved->file), "saved and said");

    // A folder that cannot be written (the same way a full disk ends): said, and nothing under the picture's name.
    screenshot::reset_for_test();
    std::ofstream(root / "not-a-folder") << "x";
    screenshot::set_folder(root / "not-a-folder" / "screenshots");
    expect(screenshot::request() && take(12u), "asked for a folder that cannot be");
    screenshot::deliver(2u, 3u, rows.data(), 16u);
    screenshot::wait();
    const auto lost = screenshot::notice();
    expect(lost && !lost->saved, "a picture that cannot be written is said");
    screenshot::set_folder(root / "queue");

    // Two presses in quick succession give two files, and quitting waits for a picture that is being written.
    screenshot::reset_for_test();
    screenshot::set_folder(root / "quit");
    std::vector<std::uint8_t> large(3840u * 2160u * 4u);
    for (std::size_t i = 0u; i < large.size(); ++i) large[i] = static_cast<std::uint8_t>((i * 2654435761u) >> 13u);
    expect(screenshot::request() && screenshot::request() && take(14u) && take(15u), "pressed twice");
    expect(screenshot::copying(), "taken, the card still holds them: quitting fetches them first");
    screenshot::deliver(3840u, 2160u, large.data(), 3840u * 4u);
    screenshot::deliver(3840u, 2160u, large.data(), 3840u * 4u);
    expect(!screenshot::wait(std::chrono::milliseconds(0)), "a wait has its limit");
    expect(!screenshot::copying(), "handed over");
    expect(screenshot::wait(), "quitting waits for the writing");
    std::size_t written = 0u;
    for (const auto& file : std::filesystem::directory_iterator(root / "quit")) {
        written += file.path().extension() == ".png" && file.file_size() > 1024u ? 1u : 0u;
    }
    expect(written == 2u, "two files, whole, once the wait is over: " + std::to_string(written));
    screenshot::set_folder(root / "queue");
    expect(screenshot::notice().has_value(), "and said on the screen");

    // The confirmation is on the screen: the next press waits for pictures that do not have it.
    const screenshot::Card card{0.7f, 0.8f, 0.95f, 0.95f, true};
    expect(screenshot::card_drawn(card), "the card is drawn");
    expect(screenshot::request(), "pressed again");
    expect(!screenshot::notice() && !screenshot::card_drawn(card), "no confirmation while a picture waits");
    expect(!take(20u) && !take(21u) && !take(21u) && !take(22u) &&
               !take(23u),
           "the pictures drawn with the confirmation are left");
    expect(!screenshot::card_drawn(card) && take(24u), "the first picture without it is taken, asked for the card or not");
    // Taken, not yet a file: the card before it does not come back for a moment, this picture's own follows.
    expect(!screenshot::pending() && !screenshot::notice(), "none between two pictures");
    screenshot::abandon();
    expect(screenshot::notice() && !screenshot::notice()->saved && screenshot::notice()->file.empty(), "then its own");

    // A mod's own picture, which is no file and says nothing: the card is away for it alone, and there again after it.
    screenshot::reset_for_test();
    expect(screenshot::request() && take(25u), "a player's");
    screenshot::abandon();
    const auto before = screenshot::notice();
    expect(before && screenshot::card_drawn(card), "said on the card");
    expect(screenshot::request([](std::uint32_t, std::uint32_t, std::vector<std::uint8_t>) {}, false), "a mod's");
    expect(!screenshot::card_drawn(card) && !take(26u), "not with the card in it");
    for (std::uint64_t picture = 27u; picture < 30u; ++picture) (void)(screenshot::card_drawn(card) || take(picture));
    expect(!screenshot::card_drawn(card) && take(30u), "soon taken without it");
    expect(screenshot::notice() && before && screenshot::notice()->id == before->id && screenshot::card_drawn(card),
           "the player's card is still there, and no other");
    screenshot::abandon();
    expect(screenshot::notice()->id == before->id, "a mod's picture says nothing to the player");

    screenshot::reset_for_test();
    screenshot::set_in_between(true);
    expect(screenshot::request() && !take(30u), "an in-between picture is left");
    screenshot::set_in_between(false);
    expect(take(31u), "the next real one is taken");
    screenshot::abandon();
    screenshot::reset_for_test();
    screenshot::set_in_between(true);
    expect(screenshot::request(), "asked");
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    expect(take(40u), "a display that shows nothing else gets its picture after a moment");
    screenshot::abandon();
    screenshot::reset_for_test();
}

// The card: which notice it shows, whether it opens the folder, and which clicks are its own.
void the_card(const std::filesystem::path& root) {
    using screenshot::CardClick;
    const std::vector<std::uint8_t> rows(3u * 16u, 0x22u);
    screenshot::reset_for_test();
    screenshot::set_folder(root / "card");
    const auto shot = [&](std::uint64_t picture) {
        // (The pictures with the card before it in them are left.)
        bool taken = false;
        expect(screenshot::request(), "asked");
        for (std::uint64_t next = picture; next < picture + 8u && !taken; ++next) taken = take(next);
        expect(taken, "taken");
        screenshot::deliver(2u, 3u, rows.data(), 16u);
        screenshot::wait();
        return screenshot::notice().value_or(screenshot::Notice{});
    };
    // Failed before there was a folder, then saved, then failed with the folder there.
    expect(screenshot::request() && take(50u), "taken");
    screenshot::abandon();
    const auto first = screenshot::notice();
    expect(first && first->id != 0u && !first->saved && !first->folder, "failed, and no folder to open");
    const auto saved = shot(51u);
    expect(saved.saved && saved.folder && !saved.opened && saved.id != first->id, "saved: another card, whose folder is there");
    expect(screenshot::notice()->id == saved.id, "the same one until the next");
    expect(screenshot::request() && take(52u), "taken");
    screenshot::abandon();
    expect(!screenshot::notice()->saved && screenshot::notice()->folder && screenshot::notice()->id != saved.id, "failed, with a folder");

    // A picture of 4:3 between black bars in a window of 1920 by 1080, the card in its lower right corner.
    galaxy::ContentViewport picture{240, 0, 1440, 1080};
    expect(galaxy::g_presentation_content.publish(1920, 1080, picture), "the picture's place in the window");
    const screenshot::Card card{0.75f, 0.8f, 0.99f, 0.98f, true};  // 1320 to 1665.6 across, 864 to 1058.4 down
    const auto press = [](int x, int y) { return screenshot::click_card(true, x, y); };
    const auto release = [](int x, int y) { return screenshot::click_card(false, x, y); };
    expect(press(1500, 1000) == CardClick::Passed && release(1500, 1000) == CardClick::Passed, "no card on the screen: the click is the game's");
    const auto shown = shot(60u);
    expect(screenshot::card_drawn(card), "on the screen");
    const struct {
        int x, y;
        bool on;
    } places[] = {{1500, 1000, true},  {1320, 864, true},   {1665, 1057, true},  {1319, 1000, false}, {1666, 1000, false},
                  {1500, 863, false},  {1500, 1058, false}, {1700, 1000, false}, {100, 1000, false},  {960, 540, false}};
    for (const auto& place : places) {
        expect(screenshot::on_card(place.x, place.y) == place.on, "the pixel " + std::to_string(place.x) + ' ' + std::to_string(place.y));
    }
    expect(press(1319, 1000) == CardClick::Passed && release(1500, 1000) == CardClick::Passed && !screenshot::notice()->opened,
           "pressed beside it and let go over it: the game's, both");
    expect(press(1500, 1000) == CardClick::Open && screenshot::notice()->opened && screenshot::notice()->id == shown.id, "a click opens the folder");
    expect(release(100, 100) == CardClick::Taken && release(100, 100) == CardClick::Passed, "its release is the card's too, wherever, and once");
    expect(screenshot::card_drawn(card) && press(1500, 1000) == CardClick::Taken && release(1500, 1000) == CardClick::Taken,
           "a second click on the leaving card opens nothing more and is not the game's");
    screenshot::card_gone();
    expect(press(1500, 1000) == CardClick::Passed && release(1500, 1000) == CardClick::Passed, "gone: the game's again");
    (void)shot(70u);
    expect(screenshot::card_drawn(card) && press(1500, 1000) == CardClick::Open && release(1500, 1000) == CardClick::Taken, "the next card opens it again");
    // A card that opens nothing (no folder, a phone) takes no click.
    screenshot::Card plain = card;
    plain.opens = false;
    expect(screenshot::card_drawn(plain) && press(1500, 1000) == CardClick::Passed && release(1500, 1000) == CardClick::Passed, "nothing to open: the game's");
    // The whole window's picture.
    expect(galaxy::g_presentation_content.publish(1920, 1080, {0, 0, 1920, 1080}) && screenshot::card_drawn(card) &&
               !screenshot::on_card(1439, 1000) && screenshot::on_card(1440, 1000) && screenshot::on_card(1900, 1000),
           "the card follows the picture's place");
    screenshot::reset_for_test();
    expect(!screenshot::on_card(1500, 1000), "and is gone with it");
}

// A key through the window's keys as the hosts hand them over.
bool pressed(bool was_down = false, bool modified = false, std::uintptr_t key = kF2) {
    screenshot::reset_for_test();
    (void)galaxy::render::native_settings_handle_window_key(key, was_down, static_cast<std::uint32_t>(key), false, modified);
    const bool asked = screenshot::pending();
    screenshot::reset_for_test();
    return asked;
}

void the_key() {
    using namespace galaxy::input;
    expect(pressed(), "F2 asks for a picture");
    expect(!pressed(true), "its repeat does not");
    expect(!pressed(false, true), "nor with a modifier");

    const ControlsConfig kept = get_controls_config();
    ControlsConfig bound = kept;
    bound.table(ControlScheme::Keyboard)[GameInput::A][0] = {SourceKind::Key, static_cast<std::uint8_t>(kF2)};
    set_controls_config(bound);
    expect(!pressed(), "the player's F2 stays the player's");
    set_controls_config(kept);
    expect(pressed(), "and is free again");

    mod_actions::Declared action;
    action.mod_id = "shot-test";
    action.id = "photo";
    action.key = {SourceKind::Key, static_cast<std::uint8_t>(kF2)};
    mod_actions::declare({action}, nullptr);
    expect(!pressed(), "a mod's default F2 stays the mod's");
    TargetBindings moved{};
    moved[0] = {SourceKind::Key, 'O'};
    (void)mod_actions::bind(ControlScheme::Keyboard, "shot-test", "photo", moved);
    expect(pressed(), "moved off F2 by the player: free");
    mod_actions::declare({}, nullptr);

    // Another key, with every rule asked for that one: F2 is a key as any other.
    const auto set_key = [](std::uint8_t key) {
        galaxy::RuntimeSettings settings = galaxy::get_runtime_settings();
        settings.screenshot_key = key;
        galaxy::set_runtime_settings(settings);
    };
    const auto with_o = [](bool was_down = false, bool modified = false) { return pressed(was_down, modified, 'O'); };
    set_key('O');
    expect(with_o() && !pressed(), "O is set: O takes the picture, F2 none");
    expect(!with_o(true) && !with_o(false, true), "nor O's repeat, nor with a modifier");
    bound = kept;
    bound.table(ControlScheme::Keyboard)[GameInput::A][0] = {SourceKind::Key, static_cast<std::uint8_t>(kF2)};
    set_controls_config(bound);
    expect(with_o(), "a control on F2 is no matter to O");
    bound.table(ControlScheme::Keyboard)[GameInput::A][0] = {SourceKind::Key, 'O'};
    set_controls_config(bound);
    expect(!with_o(), "a control on O is");
    set_controls_config(kept);
    mod_actions::declare({action}, nullptr);  // the mod's default is F2, moved to O above
    expect(!with_o(), "as is a mod's action on O");
    mod_actions::declare({}, nullptr);
    set_key(0u);
    expect(!pressed() && !with_o() && !pressed(false, false, 0u), "no key set: none takes a picture");
    set_key(static_cast<std::uint8_t>(kF2));
    expect(pressed(), "F2 again");

    // While CONTROLS waits for a key, F2 is a key to choose.
    using galaxy::render::NativeSettingsInput;
    galaxy::render::native_settings_input(NativeSettingsInput::Open, 0);
    // The menu starts its renderer check on a worker: ended before the program ends.
    for (int waited = 0; waited < 6000 && !galaxy::render::renderer_check().done; waited++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const auto view = [] { return galaxy::render::native_settings_view(); };
    galaxy::render::native_settings_input(NativeSettingsInput::SelectPage, static_cast<int>(view().controls_page));
    const auto rows = view().rows;
    std::size_t row = 0;
    while (row < rows.size() && !rows[row].inputs) ++row;
    expect(row < rows.size(), "a binding row");
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(row));
    (void)view();
    (void)galaxy::render::native_settings_handle_window_key(0x20u, false);  // Space: add an input
    expect(view().rows[row].value == "PRESS AN INPUT", "the row waits: " + view().rows[row].value);
    expect(!pressed(), "no picture while a key is chosen");
    expect(view().rows[row].value != "PRESS AN INPUT", "and F2 was chosen");

    // The wheel: outside a wait it is the menu's scroll; while a row waits, a notch is the input chosen, its parts added up.
    const std::string before = view().rows[row].value;
    (void)galaxy::render::native_settings_wheel(120);
    expect(view().rows[row].value == before, "a notch outside a wait binds nothing: " + view().rows[row].value);
    for (const bool up : {true, false}) {
        (void)galaxy::render::native_settings_handle_window_key(0x20u, false);
        expect(view().rows[row].value == "PRESS AN INPUT", "the row waits for the wheel: " + view().rows[row].value);
        expect(galaxy::render::native_settings_wheel(up ? 60 : -60) && view().rows[row].value == "PRESS AN INPUT",
               "half a notch waits on: " + view().rows[row].value);
        expect(galaxy::render::native_settings_wheel(up ? 60 : -60), "the second half is taken");
        const std::string shown = view().rows[row].value;
        expect(shown.find(up ? "MouseWheelUp" : "MouseWheelDown") != std::string::npos, "the wheel is bound: " + shown);
    }

    // General's own row for the key: chosen as a binding is, one key in place of the one before, or none.
    galaxy::render::native_settings_input(NativeSettingsInput::Revert, 0);
    const std::vector<std::string> pages = view().pages;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectPage,
                                          static_cast<int>(std::find(pages.begin(), pages.end(), "GENERAL") - pages.begin()));
    const auto key_row = [&] {
        const auto shown = view().rows;
        return static_cast<std::size_t>(
            std::find_if(shown.begin(), shown.end(), [](const auto& each) { return each.label == "SCREENSHOT KEY"; }) - shown.begin());
    };
    const std::size_t at = key_row();
    expect(at < view().rows.size() && view().rows[at].inputs && view().rows[at].value == "F2", "General's row shows F2 as a key");
    if (at >= view().rows.size()) return;
    galaxy::render::native_settings_input(NativeSettingsInput::SelectRow, static_cast<int>(at));
    const auto key = [](std::uintptr_t code) {
        (void)galaxy::render::native_settings_handle_window_key(code, false, static_cast<std::uint32_t>(code));
        (void)galaxy::render::native_settings_view();
    };
    const auto value = [&] { return view().rows[at].value; };
    key(0x20u);
    expect(value() == "PRESS AN INPUT", "Space: the row waits: " + value());
    expect(!pressed(), "the key's own press while the row waits takes no picture");
    expect(value() == "F2", "F2 stays: " + value());
    key(0x20u);
    key('O');
    expect(value() == "O", "O chosen: " + value());
    key(0x20u);
    key(0x70u);  // F1 opens and closes the settings: no key for a picture, nor an answer here
    expect(value() == "PRESS AN INPUT" && view().open, "F1 is not taken, the row waits on: " + value());
    key(0xA2u);
    expect(value() == "O", "Ctrl cannot be the key: " + value());
    key(0x20u);
    key(0x1Bu);
    expect(value() == "O" && view().open, "Escape ends the wait, the key stays and the menu too: " + value());
    // A click is no key: the row waits on.
    key(0x20u);
    expect(!galaxy::render::native_settings_capture_mouse(MouseButton::Left) && value() == "PRESS AN INPUT", "a click is the menu's");
    key('O');
    // With a controller the row is walked past, and A on it waits for a key as well.
    (void)galaxy::render::native_settings_pad_key(0x28u);
    expect(view().selected == at + 1u, "a controller walks past the row: " + std::to_string(view().selected));
    (void)galaxy::render::native_settings_pad_key(0x26u);
    expect(view().selected == at, "and back onto it");
    (void)galaxy::render::native_settings_pad_key(galaxy::input::settings_pad::kKeyAccept);
    expect(value() == "PRESS AN INPUT", "A: the row waits: " + value());
    (void)galaxy::render::native_settings_pad_key(0x1Bu);
    expect(value() == "O" && view().open, "B ends the wait");
    // Apply takes effect frames after its press, once the files are written.
    const auto applied = [&](std::uint8_t wanted) {
        galaxy::render::native_settings_input(NativeSettingsInput::Apply, 0);
        for (int waited = 0; waited < 1000 && galaxy::get_runtime_settings().screenshot_key != wanted; waited++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            (void)view();
        }
        return galaxy::get_runtime_settings().screenshot_key == wanted;
    };
    expect(applied('O'), "applied: " + std::to_string(galaxy::get_runtime_settings().screenshot_key));
    key(0x08u);
    expect(value() == "None", "Backspace: no key: " + value());
    expect(applied(0u), "applied: none");
    expect(!pressed() && !with_o(), "and no press takes a picture");
    set_key(static_cast<std::uint8_t>(kF2));
}
}  // namespace

int main(int argc, char** argv) {
    // The menu asks which renderers start by starting this program again: no answer here, and no second test.
    if (argc > 1 && std::strcmp(argv[1], galaxy::render::kRendererCheckSwitch) == 0) return 1;
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "nebula-screenshot-tests";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root);
    never_pressed();
    key_rule();
    sizes();
    files(root);
    queue_and_notice(root);
    the_card(root);
    the_key();
    // As the game ends: the menu shut and the settings' threads joined before the program's statics go.
    galaxy::render::native_settings_input(galaxy::render::NativeSettingsInput::CloseUnseen, 0);
    galaxy::ui::finish_settings_threads(5000);
    std::filesystem::remove_all(root, error);
    if (failures == 0) std::puts("screenshot: every case holds");
    return failures == 0 ? 0 : 1;
}
