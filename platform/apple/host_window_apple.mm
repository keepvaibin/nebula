// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The game window and input on macOS, in the system's own terms: an AppKit window whose view
// is a Metal layer, its events (size, focus, quit, keys, the mouse as the pointer), controllers through the Game
// Controller framework with their motion sensors, touch surface and haptics, the system's file panels. It gives the
// host and the renderer what the SDL host gives on other systems (sdl_host.h, host_window.h and the window functions
// of render_api.h); nothing of SDL is here.
//
// AppKit is the main thread's: the host's main loop pumps the events here (pump_events), and what other threads ask
// of the window is done on the main queue.
#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>  // the keyboard layout (TISCopyCurrentKeyboardLayoutInputSource, UCKeyTranslate)
#import <CoreHaptics/CoreHaptics.h>
#import <GameController/GameController.h>
#import <IOKit/pwr_mgt/IOPMLib.h>
#import <QuartzCore/CAMetalLayer.h>

#include "galaxy/render/display_outputs.h"
#include "galaxy/achievements.h"
#include "galaxy/benchmark.h"
#include "galaxy/bounded_call.h"
#include "galaxy/content_viewport.h"
#include "galaxy/controller_hid.h"
#include "galaxy/game_paths.h"
#include "galaxy/input/host_input.h"
#include "galaxy/input/impulses.h"
#include "galaxy/input/key_positions.h"
#include "galaxy/input/window_keys.h"
#include "galaxy/input_bindings.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/luma_system_platform.h"
#include "galaxy/mod_import.h"
#include "galaxy/menu_pads.h"
#include "galaxy/native_settings_pad.h"
#include "galaxy/rumble.h"
#include "galaxy/path_text.h"
#include "galaxy/platform_paths.h"
#include "galaxy/platform_time.h"
#include "galaxy/playstation_controller.h"
#include "galaxy/power_policy.h"
#include "galaxy/render/desktop_display.h"
#include "galaxy/render/display_modes.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/render_api.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/stats.h"
#include "galaxy/steam_controller.h"
#include "galaxy/host_text.h"
#include "galaxy/switch_controller.h"
#include "galaxy/ui/launcher.h"
#include "galaxy/virtual_keys.h"
#include "apple_host.h"
#include "sdl_host.h"

#import <ColorSync/ColorSync.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

@class NebulaView;

namespace galaxy::sdl {

// The device that gave input last (button_icons' Auto): none, the keyboard and mouse, or a controller: kLastPad plus
// its scheme.
constexpr std::uint32_t kLastNone = 0u;
constexpr std::uint32_t kLastKeyboard = 1u;
constexpr std::uint32_t kLastPad = 2u;
std::atomic<std::uint32_t> g_last_input{kLastNone};
std::atomic<std::uint32_t> g_last_pad_slot{0u};  // the place of g_last_input's controller in the list
// The icon model (input::ButtonIconModel) of the pad that gave input last, and that pad's id.
std::atomic<std::uint8_t> g_last_pad_icons{0};
std::atomic<std::uint32_t> g_last_pad{0};

namespace {

std::mutex g_input_mutex;
InputState g_input;  // guarded by g_input_mutex
NSWindow* g_window = nil;       // the main thread's
// The window cannot be seen (minimised, or no part of it visible on a screen): window_unseen, for the render thread.
std::atomic<bool> g_unseen{false};
NebulaView* g_view = nil;
id g_delegate = nil;
std::vector<std::filesystem::path> g_opened_early;  // files opened before the window (the main thread's)
std::atomic<void*> g_layer{nullptr};  // the view's CAMetalLayer, for the renderer's thread
std::atomic<bool> g_background{false};
// The system asked for memory (the memory pressure source's warning or critical level) since the host last took it.
std::atomic<bool> g_low_memory{false};
// The memory pressure source (start): kept for the process's life.
dispatch_source_t g_memory_pressure = nil;
std::atomic<bool> g_menu_context{false};
std::atomic<bool> g_title_screen{false};
std::atomic<bool> g_direct_touch{false};
std::thread::id g_main_thread;
// A system panel (the file picker, an alert) is up: the pointer is the system's meanwhile.
std::atomic<int> g_panels{0};
// When a controller last gave input (steady milliseconds; 0 never): the system does not count it as the user's activity.
std::atomic<std::int64_t> g_pad_input_ms{0};
// Held while someone plays with a controller in front (hold_display_for_pads; the main thread's).
IOPMAssertionID g_display_assertion = kIOPMNullAssertionID;
bool g_cursor_hidden = false;
// A mod's first-person look wants the mouse (set_mouse_look, any thread); the window holds it now (the main thread's):
// the cursor hidden and kept still, its moves the look's.
std::atomic<bool> g_mouse_look_wanted{false};
bool g_mouse_look_held = false;
// The display mode the window was last put in (RenderConfig::display_mode; ~0: none yet).
unsigned g_applied_mode = ~0u;
// The system refused the last change to full screen (the main thread's).
bool g_full_screen_owed = false;
// What the window was last placed for (the screen, and in a window the size), and whether it is on its way out of full
// screen to go to another screen (the main thread's).
std::optional<galaxy::render::desktop_display::Choice> g_placed;
bool g_moving_screens = false;
bool g_placing = false;  // the window is being placed by the settings: what it reports then is not the player's doing
std::pair<unsigned, unsigned> g_placed_client;  // the picture's size as placed, in pixels
// A size the player gives the window: taken once it has held a moment, as on Linux (desktop_display HandSize).
galaxy::render::desktop_display::HandSize g_hand_size;
void place_window_as_chosen();
void keep_hand_size();
double g_wheel_carry = 0.0;  // the wheel's turn short of a 120th of a notch (pump_events, the main thread)
// A GCMouse gives the look its motion in the device's own counts, unaccelerated, as Windows' raw input does (P-076).
// While one is connected the window's accelerated motion (NSEvent deltaX) is not the look's.
std::atomic<bool> g_raw_mouse{false};

// The screens as the main thread last read them (P-108: NSScreen is the main thread's): at start and at each change of
// the screens (NSApplicationDidChangeScreenParametersNotification). settings_monitors copies them from any thread.
struct ScreenFacts {
    std::string id;    // the display's UUID, the same across starts, two screens of one model apart (P-107)
    std::string name;  // shown: the screen's name, numbered when two screens share it
    unsigned width = 0, height = 0, refresh_hz = 0;
};
std::mutex g_screens_mutex;
std::vector<ScreenFacts> g_screens;  // guarded by g_screens_mutex
// The window's screen's potential EDR headroom (host_window.h metal_edr_headroom), read with the screens and at each
// move of the window to another screen.
std::atomic<float> g_edr_headroom{1.0f};

// Ends the main thread's wait for events at once, for a thread that left it a request (run_requests), as the SDL host
// does. Without it the request waits for the pump's bound, which the system stretches for an app in the background.
// AppKit takes posted events from any thread.
void wake_pump() noexcept {
    @autoreleasepool {
        if (NSApp == nil) {
            return;
        }
        NSEvent* const wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0
                                                timestamp:0.0 windowNumber:0 context:nil subtype:0 data1:0 data2:0];
        if (wake != nil) {
            [NSApp postEvent:wake atStart:NO];
        }
    }
}

// Keys the settings menu takes from other threads and from the pads, in order, on the main thread.
std::mutex g_menu_keys_mutex;
std::deque<std::uintptr_t> g_menu_keys;
galaxy::input::NativeSettingsPadState g_menu_pad{};
galaxy::input::MenuPads g_menu_pads;       // the pump's thread
galaxy::input::BindingWait g_binding_wait;  // g_input_mutex

// A controller in a slot: the system's object, the id the game knows it by, and its haptics.
struct Pad {
    GCController* controller = nil;
    std::uint64_t battery_due_ms = 0;  // when its battery is next read (steady milliseconds)
    std::uint32_t number = 0u;  // what the game knows it by
    galaxy::input::ControlScheme scheme = galaxy::input::ControlScheme::Xbox;
    galaxy::input::ButtonIconModel icons = galaxy::input::ButtonIconModel::Standard;
    bool nintendo = false;  // its face buttons are named by their labels: A is the right one
    bool has_gyro = false;
    bool has_accel = false;
    bool has_touch = false;
    std::uint64_t last_feed_us = 0u;
    std::uint64_t reported_us = 0u;
    std::uint64_t samples = 0u;
    bool touch_down = false;
    float touch_x = 0.0f, touch_y = 0.0f;
    CHHapticEngine* engine API_AVAILABLE(macos(11.0)) = nil;
    id<CHHapticPatternPlayer> player API_AVAILABLE(macos(11.0)) = nil;
    bool rumbling = false;
    GCColor* own_light API_AVAILABLE(macos(11.0)) = nil;  // its light before a mod chose one
};
std::array<Pad, kMaxPads> g_pads{};
// Keys, mouse buttons and controllers' buttons pressed since the game's last read (P-075): a press that comes and goes
// between two reads is down for the next one (take_input_state). Guarded by g_input_mutex.
galaxy::input::KeyboardMouseLevels g_keys_pressed{};
std::array<std::uint32_t, kMaxPads> g_pad_pressed{};
std::uint32_t g_next_pad_id = 1u;
std::array<galaxy::input::switch_hid::SwitchMotion, kMaxPads> g_motion{};
galaxy::input::rumble::MotorLevels g_motors;  // the players' (the second co-star mode's)
std::array<galaxy::input::rumble::MotorLevels::Level, galaxy::input::rumble::MotorLevels::kPlayers> g_motors_sent{};
// The lights mods chose for the players' pads (the pad's number, 0 for none), and what the pads were told of them (the main
// thread).
struct PadLight {
    std::uint32_t pad = 0u;
    std::array<std::uint8_t, 3> rgb{};
    friend bool operator==(const PadLight&, const PadLight&) = default;
};
std::mutex g_pad_lights_mutex;
std::array<PadLight, galaxy::input::rumble::MotorLevels::kPlayers> g_pad_lights{};
std::array<PadLight, galaxy::input::rumble::MotorLevels::kPlayers> g_pad_lights_sent{};
// A pad's haptic engine the system reset (sleep and wake, an audio route change), by slot (P-109). Its reset handler,
// on a system queue, only marks it; the main thread starts the engine again and sends the rumble anew (run_requests).
std::array<std::atomic<bool>, kMaxPads> g_haptics_reset{};

// A Mac keyboard's key codes (the hardware's, whatever the layout: NSEvent.keyCode) to the runtime's key numbering
// (virtual_keys.h): letters, digits, function keys and the keys the default keyboard layout binds.
int virtual_key(unsigned short code) noexcept {
    static constexpr struct {
        unsigned short code;
        int key;
    } kKeys[] = {
        {0x00, 'A'}, {0x0B, 'B'}, {0x08, 'C'}, {0x02, 'D'}, {0x0E, 'E'}, {0x03, 'F'}, {0x05, 'G'}, {0x04, 'H'}, {0x22, 'I'},
        {0x26, 'J'}, {0x28, 'K'}, {0x25, 'L'}, {0x2E, 'M'}, {0x2D, 'N'}, {0x1F, 'O'}, {0x23, 'P'}, {0x0C, 'Q'}, {0x0F, 'R'},
        {0x01, 'S'}, {0x11, 'T'}, {0x20, 'U'}, {0x09, 'V'}, {0x0D, 'W'}, {0x07, 'X'}, {0x10, 'Y'}, {0x06, 'Z'},
        {0x12, '1'}, {0x13, '2'}, {0x14, '3'}, {0x15, '4'}, {0x17, '5'}, {0x16, '6'}, {0x1A, '7'}, {0x1C, '8'}, {0x19, '9'},
        {0x1D, '0'},
        {0x7A, VK_F1}, {0x78, VK_F1 + 1}, {0x63, VK_F1 + 2}, {0x76, VK_F1 + 3}, {0x60, VK_F1 + 4}, {0x61, VK_F1 + 5},
        {0x62, VK_F1 + 6}, {0x64, VK_F1 + 7}, {0x65, VK_F1 + 8}, {0x6D, VK_F1 + 9}, {0x67, VK_F1 + 10}, {0x6F, VK_F1 + 11},
        {0x52, VK_NUMPAD0}, {0x53, VK_NUMPAD1}, {0x54, VK_NUMPAD1 + 1}, {0x55, VK_NUMPAD1 + 2}, {0x56, VK_NUMPAD1 + 3},
        {0x57, VK_NUMPAD1 + 4}, {0x58, VK_NUMPAD1 + 5}, {0x59, VK_NUMPAD1 + 6}, {0x5B, VK_NUMPAD1 + 7}, {0x5C, VK_NUMPAD1 + 8},
        {0x24, VK_RETURN}, {0x4C, VK_RETURN}, {0x35, VK_ESCAPE}, {0x33, VK_BACK}, {0x30, VK_TAB}, {0x31, VK_SPACE},
        {0x1B, VK_OEM_MINUS}, {0x18, VK_OEM_PLUS}, {0x21, VK_OEM_4}, {0x1E, VK_OEM_6}, {0x2A, VK_OEM_5}, {0x29, VK_OEM_1},
        {0x27, VK_OEM_7}, {0x32, VK_OEM_3}, {0x0A, VK_OEM_102}, {0x2B, VK_OEM_COMMA}, {0x2F, VK_OEM_PERIOD}, {0x2C, VK_OEM_2},
        {0x39, VK_CAPITAL}, {0x72, VK_INSERT}, {0x73, VK_HOME}, {0x74, VK_PRIOR}, {0x75, VK_DELETE}, {0x77, VK_END},
        {0x79, VK_NEXT}, {0x7C, VK_RIGHT}, {0x7B, VK_LEFT}, {0x7D, VK_DOWN}, {0x7E, VK_UP},
        {0x4B, VK_DIVIDE}, {0x43, VK_MULTIPLY}, {0x4E, VK_SUBTRACT}, {0x45, VK_ADD}, {0x41, VK_DECIMAL},
        {0x3B, VK_LCONTROL}, {0x38, VK_LSHIFT}, {0x3A, VK_LMENU}, {0x3E, VK_RCONTROL}, {0x3C, VK_RSHIFT}, {0x3D, VK_RMENU},
    };
    for (const auto& entry : kKeys) {
        if (entry.code == code) {
            return entry.key;
        }
    }
    return 0;
}

// What the keyboard layout in use prints on each letter and punctuation key, by the key at its place (key_character).
std::array<std::atomic<char16_t>, 256> g_key_characters{};

// Read on the main thread, which text input services ask for, at the start and each time the player picks a layout.
void read_key_characters() noexcept {
    std::array<char16_t, 256> found{};
    TISInputSourceRef const source = TISCopyCurrentKeyboardLayoutInputSource();
    if (source != nullptr) {
        CFDataRef const data = static_cast<CFDataRef>(TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData));
        const auto* const layout = data != nullptr ? reinterpret_cast<const UCKeyboardLayout*>(CFDataGetBytePtr(data)) : nullptr;
        for (unsigned short code = 0; layout != nullptr && code < 128u; ++code) {
            const int key = virtual_key(code);
            if (!((key >= 'A' && key <= 'Z') || (key >= 0xBA && key < 0x100))) {
                continue;  // the digits and named keys keep their names
            }
            UInt32 dead = 0;
            UniChar typed[4]{};
            UniCharCount length = 0;
            if (UCKeyTranslate(layout, code, kUCKeyActionDisplay, 0, LMGetKbdType(), kUCKeyTranslateNoDeadKeysMask, &dead, 4,
                               &length, typed) == noErr && length == 1u) {
                found[static_cast<std::size_t>(key)] = static_cast<char16_t>(typed[0]);
            }
        }
        CFRelease(source);
    }
    for (std::size_t i = 0; i < found.size(); ++i) {
        g_key_characters[i].store(found[i], std::memory_order_relaxed);
    }
}

// Called with g_input_mutex held. `position`: the letter at the key's place on a US keyboard (0: not a letter key), which
// is what the default layout binds movement to (input_bindings.h KeyPosition: W A S D are where the hand rests, whatever
// the keyboard's layout prints on them).
void set_key(int vk, int position, bool down) {
    galaxy::input::apply_key_event(g_input.keys, vk, position, down);
    if (down) {
        galaxy::input::apply_key_event(g_keys_pressed, vk, position, true);
        if (vk > 0 && vk <= 0xFF) g_last_input.store(kLastKeyboard, std::memory_order_relaxed);
    }
}

// The picture's pixels along one point of the window: 2 on a Retina display. A hidden test window has 1 on every display, as on
// Windows and Linux (host_window_sdl.cpp), so a test's pictures have the size it names.
CGFloat pixels_per_point(NSWindow* window) {
    if (galaxy::render::host_window::hidden_window_mode_enabled() || window == nil || window.backingScaleFactor <= 0.0) {
        return 1.0;
    }
    return window.backingScaleFactor;
}

// The window's picture in pixels, and its place for the renderer (host_window.h).
void update_window_size() {
    if (g_view == nil) {
        return;
    }
    const NSSize points = ((NSView*)g_view).bounds.size;
    const CGFloat scale = pixels_per_point(((NSView*)g_view).window);
    const int width = static_cast<int>(std::lround(points.width * scale));
    const int height = static_cast<int>(std::lround(points.height * scale));
    if (width <= 0 || height <= 0) {
        return;
    }
    {
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        g_input.window_width = width;
        g_input.window_height = height;
    }
    galaxy::render::host_window::backbuffer_width = static_cast<unsigned>(width);
    galaxy::render::host_window::backbuffer_height = static_cast<unsigned>(height);
}

// The pointer's place from an event: the view's pixels, the origin at its top left.
void mouse_at(NSEvent* event) {
    if (g_view == nil || event.window != g_window) {
        return;
    }
    NSView* const view = (NSView*)g_view;
    const NSPoint place = [view convertPoint:event.locationInWindow fromView:nil];
    const CGFloat scale = pixels_per_point(view.window);
    const bool inside = NSPointInRect(place, view.bounds);
    const std::lock_guard<std::mutex> lock(g_input_mutex);
    if (g_mouse_look_held) {
        // Held for a first-person look: the cursor stays where it is; its motion is the look's (y down). A GCMouse gives
        // it unaccelerated (open_mouse); without one, the window's motion in points.
        if (!g_raw_mouse.load(std::memory_order_acquire)) {
            g_input.mouse_dx += static_cast<float>(event.deltaX);
            g_input.mouse_dy += static_cast<float>(event.deltaY);
        }
        g_input.mouse_pointer = true;
        g_input.mouse_inside = true;
        return;
    }
    g_input.finger_x = static_cast<float>(place.x * scale);
    g_input.finger_y = static_cast<float>((view.bounds.size.height - place.y) * scale);
    g_input.finger_ms = galaxy::steady_ms();
    g_input.mouse_pointer = true;
    g_input.mouse_inside = inside;
    galaxy::render::host_window::mod_mouse_at(g_input.finger_x, g_input.finger_y, inside);
    // A tablet's pen moves the mouse here (macOS), so this is its path too.
    if (inside) {
        galaxy::input::add_pointer_move(g_input.finger_x, g_input.finger_y, static_cast<int>(view.bounds.size.height * scale),
                                        static_cast<std::uint64_t>(event.timestamp * 1e6));
    }
}

// The system's pointer is hidden while it is over the game's picture and the game has the keyboard: the game draws
// its own (the star pointer, the menus' hand), as on Windows. It shows over a screenshot's card, which a click opens and
// which covers the game's pointer.
void update_cursor() {
    bool inside = false;
    bool focused = false;
    {
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        inside = g_input.mouse_inside &&
                 !galaxy::render::screenshot::on_card(static_cast<int>(g_input.finger_x), static_cast<int>(g_input.finger_y));
        focused = g_input.window_focused;
    }
    const bool front = focused && NSApp.active && g_panels.load(std::memory_order_relaxed) == 0 && g_window != nil &&
                       g_window.keyWindow;
    // A mod's first-person look holds the mouse while the window is in front: the cursor detached from the mouse.
    const bool hold = front && g_mouse_look_wanted.load(std::memory_order_acquire);
    if (hold != g_mouse_look_held) {
        g_mouse_look_held = hold;
        if (hold && g_view != nil) {
            // M-058: the cursor goes to the picture's middle before it is detached, so the look's clicks land in the
            // game wherever the cursor stood (the title bar, the menu bar, another display). Global display
            // coordinates run down from the main screen's top.
            NSView* const view = (NSView*)g_view;
            const NSRect on_screen = [g_window convertRectToScreen:[view convertRect:view.bounds toView:nil]];
            const CGFloat top = NSScreen.screens.firstObject.frame.size.height;
            (void)CGWarpMouseCursorPosition(CGPointMake(NSMidX(on_screen), top - NSMidY(on_screen)));
        }
        (void)CGAssociateMouseAndMouseCursorPosition(hold ? false : true);
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        g_input.mouse_dx = g_input.mouse_dy = 0.0f;
    }
    const bool hide = ((inside && front) || hold);
    if (hide != g_cursor_hidden) {
        g_cursor_hidden = hide;
        if (hide) {
            [NSCursor hide];
        } else {
            [NSCursor unhide];
        }
    }
}

// ---- controllers ----

galaxy::input::ControlScheme scheme_of(GCController* controller, bool& nintendo) noexcept {
    nintendo = false;
    GCExtendedGamepad* const pad = controller.extendedGamepad;
    NSString* const category = controller.productCategory ?: @"";
    if (@available(macOS 11.3, *)) {
        if ([pad isKindOfClass:GCDualSenseGamepad.class]) {
            return galaxy::input::ControlScheme::PlayStation;
        }
    }
    if (@available(macOS 11.0, *)) {
        if ([pad isKindOfClass:GCDualShockGamepad.class]) {
            return galaxy::input::ControlScheme::PlayStation;
        }
    }
    if ([category containsString:@"DualSense"] || [category containsString:@"DualShock"]) {
        return galaxy::input::ControlScheme::PlayStation;
    }
    if ([category containsString:@"Switch"] || [category containsString:@"Joy-Con"] || [category containsString:@"Nintendo"]) {
        nintendo = true;
        return galaxy::input::ControlScheme::SwitchPro;
    }
    return galaxy::input::ControlScheme::Xbox;
}

// One motion sample of pad `index` (gyro in radians a second, accelerometer in g) over dt seconds into its integrator
// and g_input.motion, as every host feeds its controllers' reports. Called with g_input_mutex held.
void feed_pad_motion(std::size_t index, const float (&gyro)[3], const float (&accel)[3], float dt, std::uint64_t now_us) {
    namespace sw = galaxy::input::switch_hid;
    sw::ImuSample imu{};
    for (int axis = 0; axis < 3; ++axis) {
        imu.gyro[axis] = gyro[axis];
        imu.accel[axis] = accel[axis];
    }
    const galaxy::input::SchemeTuning& tuning = galaxy::input::get_controls_config().tune(g_pads[index].scheme);
    sw::MotionSettings settings{};
    settings.shake = tuning.motion_shake != galaxy::input::MotionShake::Off;
    settings.shake_sensitivity = tuning.shake_sensitivity;
    settings.gyro_pointer = tuning.gyro_pointer;
    settings.gyro_sensitivity = tuning.gyro_sensitivity;
    std::copy_n(g_input.pads[index].axes.begin(), 4, settings.sticks.begin());
    const sw::SwitchMotion::Output out = g_motion[index].feed(imu, dt, now_us, settings);
    PadMotion& motion = g_input.motion[index];
    motion.imu_live = true;
    motion.gyro_x = std::clamp(motion.gyro_x + out.pointer_x, -4.0f, 4.0f);
    motion.gyro_y = std::clamp(motion.gyro_y + out.pointer_y, -4.0f, 4.0f);
    motion.gravity = g_motion[index].gravity();
    motion.gravity_valid = g_motion[index].gravity_ready();
    if (out.shake_started) {
        motion.shake_until_us = now_us + sw::SwitchMotion::kShakeHoldUs;
    }
    motion.raw = true;
    std::copy(std::begin(gyro), std::end(gyro), motion.gyro_rad.begin());
    std::copy(std::begin(accel), std::end(accel), motion.accel_g.begin());
    g_pads[index].last_feed_us = now_us;
}

// A pad's sensors and touch surface, as they stand at this pump. The framework gives a controller's motion in the
// frame the motion code takes on every system (x to the right, y up, z towards the player: GCEulerAngles has pitch,
// yaw and roll about x, y and z), so the rates go in as they are. Turned as SDL turns the same framework's (x, z, -y),
// the roll rate landed in yaw's place and a sideways tilt steered the pointer. Called with g_input_mutex held.
void sample_pad_motion(std::size_t index) {
    Pad& pad = g_pads[index];
    PadMotion& motion = g_input.motion[index];
    motion.has_gyro = pad.has_gyro || motion.imu_live;
    motion.has_accel = pad.has_accel || motion.imu_live;
    motion.has_touch = pad.has_touch;
    if (@available(macOS 11.0, *)) {
        GCMotion* const sensors = pad.controller.motion;
        if (sensors != nil && pad.has_gyro && (!sensors.sensorsRequireManualActivation || sensors.sensorsActive)) {
            const GCRotationRate rate = sensors.rotationRate;
            const GCAcceleration pull = sensors.acceleration;
            const float gyro[3] = {static_cast<float>(rate.x), static_cast<float>(rate.y), static_cast<float>(rate.z)};
            const float accel[3] = {static_cast<float>(-pull.x), static_cast<float>(-pull.y), static_cast<float>(-pull.z)};
            // A pad at rest always reads gravity: all zeros is no sample yet.
            if (!pad.has_accel || accel[0] != 0.0f || accel[1] != 0.0f || accel[2] != 0.0f) {
                const std::uint64_t now_us = galaxy::steady_us();
                const float dt = pad.last_feed_us != 0u && now_us > pad.last_feed_us
                                     ? std::min(0.1f, static_cast<float>(now_us - pad.last_feed_us) * 1e-6f)
                                     : 0.0f;
                feed_pad_motion(index, gyro, accel, dt, now_us);
                ++pad.samples;
            }
        }
        GCControllerDirectionPad* surface = nil;
        GCExtendedGamepad* const gamepad = pad.controller.extendedGamepad;
        if (@available(macOS 11.3, *)) {
            if ([gamepad isKindOfClass:GCDualSenseGamepad.class]) {
                surface = ((GCDualSenseGamepad*)gamepad).touchpadPrimary;
            }
        }
        if (surface == nil && [gamepad isKindOfClass:GCDualShockGamepad.class]) {
            surface = ((GCDualShockGamepad*)gamepad).touchpadPrimary;
        }
        if (surface != nil) {
            // The surface from -1 to 1 each way, both zero with no finger on it; the game takes its width and height
            // as 1 each, y downward.
            const float x = (surface.xAxis.value + 1.0f) * 0.5f;
            const float y = (1.0f - surface.yAxis.value) * 0.5f;
            const bool down = surface.xAxis.value != 0.0f || surface.yAxis.value != 0.0f;
            motion.touch_live = true;
            if (down && pad.touch_down) {
                motion.touch_dx = std::clamp(motion.touch_dx + x - pad.touch_x, -2.0f, 2.0f);
                motion.touch_dy = std::clamp(motion.touch_dy + y - pad.touch_y, -2.0f, 2.0f);
            }
            pad.touch_down = down;
            pad.touch_x = x;
            pad.touch_y = y;
            motion.touch_held = down;
            motion.touch_at = {x, y};
        }
    }
    // Every 10 s while a pad has sensors: whether its motion reaches the game.
    const std::uint64_t now_us = galaxy::steady_us();
    if ((pad.has_gyro || pad.has_accel) && (pad.reported_us == 0u || now_us - pad.reported_us >= 10'000'000u)) {
        pad.reported_us = now_us;
        std::fprintf(stderr, "[input-motion] pad %zu: %llu samples, live %d\n", index, static_cast<unsigned long long>(pad.samples),
                     motion.imu_live ? 1 : 0);
    }
}

// The unified layout's bits of a controller's buttons that are down.
std::uint32_t pad_buttons(const Pad& pad, GCExtendedGamepad* gamepad) {
    namespace pad_bits = galaxy::input::pad;
    std::uint32_t bits = 0;
    const auto set = [&bits](GCControllerButtonInput* button, unsigned bit) {
        if (button != nil && button.pressed) bits |= pad_bits::bit(bit);
    };
    set(gamepad.dpad.up, pad_bits::kDpadUpBit);
    set(gamepad.dpad.down, pad_bits::kDpadDownBit);
    set(gamepad.dpad.left, pad_bits::kDpadLeftBit);
    set(gamepad.dpad.right, pad_bits::kDpadRightBit);
    set(gamepad.buttonMenu, pad_bits::kStartBit);
    set(gamepad.buttonOptions, pad_bits::kBackBit);
    set(gamepad.leftThumbstickButton, pad_bits::kLeftStickBit);
    set(gamepad.rightThumbstickButton, pad_bits::kRightStickBit);
    set(gamepad.leftShoulder, pad_bits::kLeftShoulderBit);
    set(gamepad.rightShoulder, pad_bits::kRightShoulderBit);
    if (@available(macOS 11.0, *)) {
        set(gamepad.buttonHome, pad_bits::kHomeBit);
    }
    if (@available(macOS 12.0, *)) {
        if ([gamepad isKindOfClass:GCXboxGamepad.class]) {
            set(((GCXboxGamepad*)gamepad).buttonShare, pad_bits::kCaptureBit);
        }
    }
    // The unified layout names the face buttons by their places. The system names a Nintendo controller's by
    // their labels (its A is the right one), every other's by their places (A is the lower one).
    set(pad.nintendo ? gamepad.buttonB : gamepad.buttonA, pad_bits::kSouthBit);
    set(pad.nintendo ? gamepad.buttonA : gamepad.buttonB, pad_bits::kEastBit);
    set(pad.nintendo ? gamepad.buttonY : gamepad.buttonX, pad_bits::kWestBit);
    set(pad.nintendo ? gamepad.buttonX : gamepad.buttonY, pad_bits::kNorthBit);
    return bits;
}

// Called with g_input_mutex held.
// A mouse button pressed while a keyboard row waits is that row's, and neither the menu's click nor the game's. Never with
// g_input_mutex held: the menu asks this file for it with its own lock held.
void take_bound_mouse(unsigned pressed) {
    for (unsigned bit = 0u; bit < 5u; ++bit) {
        if (((pressed >> bit) & 1u) == 0u || !galaxy::render::native_settings_capture_mouse(static_cast<galaxy::input::MouseButton>(bit))) {
            continue;
        }
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        g_input.keys.mouse = static_cast<std::uint8_t>(g_input.keys.mouse & ~(1u << bit));
        g_keys_pressed.mouse = static_cast<std::uint8_t>(g_keys_pressed.mouse & ~(1u << bit));
        galaxy::render::host_window::mod_mouse_button(bit, false);
    }
}

// The controllers as the menu's step reads them, each by its place in the list of controllers.
std::array<galaxy::input::MenuPad, kMaxPads> menu_pads_of(const InputState& state) noexcept {
    std::array<galaxy::input::MenuPad, kMaxPads> pads{};
    for (std::size_t i = 0; i < kMaxPads; ++i) {
        pads[i] = {state.pads[i], static_cast<std::uint32_t>(i)};
    }
    return pads;
}

void sample_gamepads() {
    namespace pad_bits = galaxy::input::pad;
    for (std::size_t i = 0; i < kMaxPads; ++i) {
        Pad& pad = g_pads[i];
        galaxy::input::PadSample& sample = g_input.pads[i];
        sample = {};
        g_input.pad_ids[i] = 0;
        g_input.pad_icons[i] = galaxy::input::ButtonIconModel::Standard;
        GCExtendedGamepad* const gamepad = pad.controller != nil ? pad.controller.extendedGamepad : nil;
        if (gamepad == nil) {
            continue;
        }
        g_input.pad_ids[i] = pad.number;
        sample.connected = true;
        sample.scheme = pad.scheme;
        g_input.pad_icons[i] = pad.icons;
        if (const std::uint64_t now_ms = galaxy::steady_ms(); now_ms >= pad.battery_due_ms) {
            pad.battery_due_ms = now_ms + 1000u;
            galaxy::input::PadBattery battery;
            if (@available(macOS 11.0, *)) {
                GCDeviceBattery* const told = pad.controller.battery;
                if (told != nil && told.batteryState != GCDeviceBatteryStateUnknown) {
                    battery.percent = static_cast<std::uint8_t>(std::clamp(told.batteryLevel, 0.0f, 1.0f) * 100.0f + 0.5f);
                    battery.charging = told.batteryState == GCDeviceBatteryStateCharging;
                }
            }
            g_input.pad_batteries[i] = battery;
        }
        const std::uint32_t bits = pad_buttons(pad, gamepad);
        sample.buttons = bits;
        // The system's sticks grow upward, as the unified layout's.
        sample.axes[0] = std::clamp(gamepad.leftThumbstick.xAxis.value, -1.0f, 1.0f);
        sample.axes[1] = std::clamp(gamepad.leftThumbstick.yAxis.value, -1.0f, 1.0f);
        sample.axes[2] = std::clamp(gamepad.rightThumbstick.xAxis.value, -1.0f, 1.0f);
        sample.axes[3] = std::clamp(gamepad.rightThumbstick.yAxis.value, -1.0f, 1.0f);
        sample.axes[4] = std::clamp(gamepad.leftTrigger.value, 0.0f, 1.0f);
        sample.axes[5] = std::clamp(gamepad.rightTrigger.value, 0.0f, 1.0f);
        if (bits != 0u || std::any_of(std::begin(sample.axes), std::end(sample.axes), [](float a) { return std::abs(a) > 0.5f; })) {
            g_last_input.store(kLastPad + static_cast<std::uint32_t>(sample.scheme), std::memory_order_relaxed);
            g_last_pad_slot.store(static_cast<std::uint32_t>(i), std::memory_order_relaxed);
            g_last_pad_icons.store(static_cast<std::uint8_t>(g_input.pad_icons[i]), std::memory_order_relaxed);
            g_last_pad.store(pad.number, std::memory_order_relaxed);
            g_pad_input_ms.store(galaxy::steady_ms(), std::memory_order_relaxed);
        }
        sample_pad_motion(i);
    }
    // A binding row that waits takes its press here; the menu is told as the Windows host tells it.
    if (g_binding_wait.sample(g_menu_pads, menu_pads_of(g_input))) {
        const std::lock_guard<std::mutex> keys(g_menu_keys_mutex);
        g_menu_keys.push_back(galaxy::host::kBindingCaptureKey);
    }
}

void open_gamepad(GCController* controller) {
    if (controller.extendedGamepad == nil) {
        return;  // a remote or a micro gamepad: not a controller the game plays with
    }
    const std::lock_guard<std::mutex> lock(g_input_mutex);
    for (const Pad& pad : g_pads) {
        if (pad.controller == controller) {
            return;
        }
    }
    for (std::size_t index = 0; index < kMaxPads; ++index) {
        Pad& pad = g_pads[index];
        if (pad.controller != nil) {
            continue;
        }
        pad = Pad{};
        pad.controller = controller;
        // Its HOME (and any other button the system takes for a gesture, as Launchpad) is the game's: the system's
        // gesture is turned off for as long as Nebula is in front (GCControllerElement, macOS 11).
        if (@available(macOS 11.0, *)) {
            for (GCControllerButtonInput* button in controller.physicalInputProfile.allButtons) {
                if (button.boundToSystemGesture) {
                    button.preferredSystemGestureState = GCSystemGestureStateDisabled;
                }
            }
        }
        pad.number = g_next_pad_id++;
        pad.scheme = scheme_of(controller, pad.nintendo);
        NSString* const category = controller.productCategory ?: @"";
        pad.icons = [category containsString:@"Edge"] && pad.scheme == galaxy::input::ControlScheme::PlayStation
                        ? galaxy::input::ButtonIconModel::DualSenseEdge
                        : galaxy::input::ButtonIconModel::Standard;
        // A new controller's motion starts from rest, never from the last one in this slot.
        g_motion[index] = {};
        g_input.motion[index] = {};
        g_pad_pressed[index] = 0u;
        // Every change of its buttons, in order: one pressed and let go between two reads is down for the next.
        // The handler lives on the controller's own gamepad: held strongly it would hold the controller back (a cycle).
        __weak GCController* const weak_controller = controller;
        controller.extendedGamepad.valueChangedHandler = ^(GCExtendedGamepad* changed, GCControllerElement*) {
            const std::lock_guard<std::mutex> changed_lock(g_input_mutex);
            if (weak_controller != nil && g_pads[index].controller == weak_controller) {
                g_pad_pressed[index] |= pad_buttons(g_pads[index], changed);
            }
        };
        if (@available(macOS 11.0, *)) {
            GCMotion* const sensors = controller.motion;
            if (sensors != nil) {
                if (sensors.sensorsRequireManualActivation) {
                    sensors.sensorsActive = YES;
                }
                pad.has_gyro = sensors.hasRotationRate;
                pad.has_accel = sensors.hasGravityAndUserAcceleration;
            }
            GCExtendedGamepad* const gamepad = controller.extendedGamepad;
            pad.has_touch = [gamepad isKindOfClass:GCDualShockGamepad.class];
            if (@available(macOS 11.3, *)) {
                pad.has_touch = pad.has_touch || [gamepad isKindOfClass:GCDualSenseGamepad.class];
            }
        }
        // The system says no more of a controller's link than that it is one of the device's own (isAttachedToDevice).
        g_input.hardware[index] = {};
        g_input.hardware[index].call(controller.vendorName.UTF8String);
        if (@available(macOS 11.0, *)) {
            g_input.hardware[index].light = controller.light != nil;
            g_input.hardware[index].motors = controller.haptics != nil;
        }
        std::fprintf(stderr, "[input] controller \"%s\" (%s) scheme %u connected; gyro %d, accelerometer %d, touch surface %d\n",
                     (controller.vendorName ?: @"").UTF8String, category.UTF8String, static_cast<unsigned>(pad.scheme),
                     pad.has_gyro ? 1 : 0, pad.has_accel ? 1 : 0, pad.has_touch ? 1 : 0);
        return;
    }
}

void close_gamepad(GCController* controller) {
    const std::lock_guard<std::mutex> lock(g_input_mutex);
    for (Pad& pad : g_pads) {
        if (pad.controller != controller) {
            continue;
        }
        if (g_last_pad.load(std::memory_order_relaxed) == pad.number && g_last_input.load(std::memory_order_relaxed) >= kLastPad) {
            g_last_input.store(kLastNone, std::memory_order_relaxed);
        }
        if (@available(macOS 11.0, *)) {
            [pad.player stopAtTime:0 error:nil];
            pad.engine.resetHandler = ^{};  // the handler is never null; this one holds nothing
            [pad.engine stopWithCompletionHandler:nil];
        }
        controller.extendedGamepad.valueChangedHandler = nil;
        pad = Pad{};
    }
}

// The pad's motor at `level` of 65535 (0: still): one continuous haptic event whose intensity follows the game.
void set_rumble(Pad& pad, std::uint32_t level) {
    if (@available(macOS 11.0, *)) {
        if (level == 0u) {
            if (pad.rumbling) {
                [pad.player stopAtTime:0 error:nil];
                pad.rumbling = false;
            }
            return;
        }
        NSError* error = nil;
        if (pad.engine == nil) {
            GCDeviceHaptics* const haptics = pad.controller.haptics;
            if (haptics == nil) {
                return;
            }
            pad.engine = [haptics createEngineWithLocality:GCHapticsLocalityDefault];
            // Rumble only: the engine starts no audio of its own on the controller (a controller with a speaker and
            // a microphone is an audio device too, and audio started on it is what has the system ask for the
            // microphone).
            pad.engine.playsHapticsOnly = YES;
            if (pad.engine == nil || ![pad.engine startAndReturnError:&error]) {
                pad.engine = nil;
                return;
            }
            const std::size_t slot = static_cast<std::size_t>(&pad - g_pads.data());
            pad.engine.resetHandler = ^{
                g_haptics_reset[slot].store(true, std::memory_order_release);
            };
        }
        if (pad.player == nil) {
            CHHapticEventParameter* const full =
                [[CHHapticEventParameter alloc] initWithParameterID:CHHapticEventParameterIDHapticIntensity value:1.0f];
            CHHapticEvent* const event = [[CHHapticEvent alloc] initWithEventType:CHHapticEventTypeHapticContinuous
                                                                       parameters:@[full]
                                                                     relativeTime:0
                                                                         duration:GCHapticDurationInfinite];
            CHHapticPattern* const pattern = [[CHHapticPattern alloc] initWithEvents:@[event] parameters:@[] error:&error];
            pad.player = pattern != nil ? [pad.engine createPlayerWithPattern:pattern error:&error] : nil;
            if (pad.player == nil) {
                return;
            }
        }
        CHHapticDynamicParameter* const strength =
            [[CHHapticDynamicParameter alloc] initWithParameterID:CHHapticDynamicParameterIDHapticIntensityControl
                                                            value:static_cast<float>(level) / 65535.0f
                                                     relativeTime:0];
        [pad.player sendParameters:@[strength] atTime:0 error:&error];
        if (!pad.rumbling) {
            pad.rumbling = [pad.player startAtTime:0 error:&error];
        }
    }
}

// The pads' lights as mods chose them; one no mod lights any more has its own again.
void light_pads() {
    auto wanted = g_pad_lights_sent;
    {
        const std::lock_guard<std::mutex> lock(g_pad_lights_mutex);
        wanted = g_pad_lights;
    }
    if (wanted == g_pad_lights_sent) {
        return;
    }
    if (@available(macOS 11.0, *)) {
        for (Pad& pad : g_pads) {
            GCDeviceLight* const lamp = pad.controller != nil ? pad.controller.light : nil;
            if (lamp == nil) {
                continue;
            }
            const auto now = std::find_if(wanted.begin(), wanted.end(), [&pad](const PadLight& light) { return light.pad == pad.number; });
            if (now != wanted.end()) {
                if (pad.own_light == nil) {
                    pad.own_light = lamp.color;
                }
                lamp.color = [[GCColor alloc] initWithRed:static_cast<float>(now->rgb[0]) / 255.0f
                                                    green:static_cast<float>(now->rgb[1]) / 255.0f
                                                     blue:static_cast<float>(now->rgb[2]) / 255.0f];
            } else if (pad.own_light != nil) {
                lamp.color = pad.own_light;
                pad.own_light = nil;
            }
        }
    }
    g_pad_lights_sent = wanted;
}

// Requests from other threads (menu keys, rumble, lights) and the settings the window follows, on the main thread.
void run_requests() {
    light_pads();
    for (;;) {
        std::uintptr_t key = 0u;
        {
            const std::lock_guard<std::mutex> lock(g_menu_keys_mutex);
            if (g_menu_keys.empty()) {
                break;
            }
            key = g_menu_keys.front();
            g_menu_keys.pop_front();
        }
        if ((key & galaxy::render::kMenuKeyKeyboard) != 0u) {
            const std::uintptr_t vk = key & ~galaxy::render::kMenuKeyKeyboard;
            (void)galaxy::render::native_settings_handle_window_key(vk, false, static_cast<std::uint32_t>(vk));
        } else {
            (void)galaxy::render::native_settings_pad_key(key);
        }
    }
    // A haptic engine the system reset: started again, its player made anew, and the level sent again, as no level the
    // game sends is ~0 (P-109).
    for (std::size_t slot = 0; slot < g_pads.size(); ++slot) {
        if (!g_haptics_reset[slot].exchange(false, std::memory_order_acq_rel)) {
            continue;
        }
        if (@available(macOS 11.0, *)) {
            Pad& pad = g_pads[slot];
            if (pad.engine != nil && ![pad.engine startAndReturnError:nil]) {
                pad.engine = nil;  // made again at the next rumble
            }
            pad.player = nil;
            pad.rumbling = false;
        }
        for (auto& sent : g_motors_sent) {
            sent.low = ~0u;
        }
    }
    // Off out of sight, without the focus and when the game stops.
    bool in_front = !g_background.load(std::memory_order_acquire);
    {
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        in_front = in_front && g_input.window_focused;
    }
    auto motors = g_motors_sent;
    for (std::size_t player = 0; player < motors.size(); ++player) {
        motors[player] = g_motors.now(player, in_front, galaxy::steady_us());
    }
    // Each player's controller at its player's level (co-star mode's player 2 too); one more players name at the strongest.
    // The system's one haptic event runs both of a controller's motors: the stronger of a mod's two (input.rumble_ex).
    if (motors != g_motors_sent) {
        for (Pad& pad : g_pads) {
            bool named = false;
            std::uint32_t level = 0u;
            for (std::size_t player = 0; player < motors.size() && pad.controller != nil; ++player) {
                named = named || pad.number == motors[player].pad || pad.number == g_motors_sent[player].pad;
                if (pad.number == motors[player].pad) {
                    level = std::max({level, motors[player].low, motors[player].high});
                }
            }
            if (named) {
                set_rumble(pad, level);
            }
        }
        g_motors_sent = motors;
    }
    place_window_as_chosen();
    keep_hand_size();
    // DISPLAY MODE: windowed, or the window on a space of its own (the system's full screen) for the other two.
    if (g_window != nil) {
        const unsigned mode = galaxy::render::get_render_config().display_mode;
        if (mode != g_applied_mode && g_window.visible) {
            const bool wanted = mode != 0u;
            const bool full = (g_window.styleMask & NSWindowStyleMaskFullScreen) != 0u;
            if (wanted && !full && !g_window.isKeyWindow) {
                // The system takes no window to full screen for an app that is not active (macOS 14's activation
                // rules give a start from another program's window none until the player picks it, and a locked
                // screen none): asked then, the window went to the screen's size and back, and stayed small, behind,
                // with nothing of it composited. It is asked when the window is first in front (windowDidBecomeKey).
                std::fprintf(stderr, "[window] display mode %u: to full screen once the window is in front\n", mode);
                g_full_screen_owed = true;
                g_applied_mode = mode;
            } else {
                std::fprintf(stderr, "[window] display mode %u: %s\n", mode,
                             wanted == full ? "as the window is" : wanted ? "to full screen" : "to a window");
                if (wanted != full) {
                    [g_window toggleFullScreen:nil];
                }
                g_applied_mode = mode;
            }
        }
    }
    update_cursor();
}

// A screen's id for the settings: its display's UUID, which stays the same across starts and tells two screens of one
// model apart (P-107); its name where the system gives no UUID.
std::string screen_id(NSScreen* screen) {
    NSNumber* const number = screen.deviceDescription[@"NSScreenNumber"];
    if (number != nil) {
        const CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(static_cast<CGDirectDisplayID>(number.unsignedIntValue));
        if (uuid != nullptr) {
            NSString* const text = (__bridge_transfer NSString*)CFUUIDCreateString(kCFAllocatorDefault, uuid);
            CFRelease(uuid);
            if (text != nil && text.UTF8String != nullptr) {
                return text.UTF8String;
            }
        }
    }
    return screen.localizedName.UTF8String ?: "display";
}

// The EDR headroom of the window's screen (the main screen before there is a window). Main thread.
void read_edr_headroom() {
    @autoreleasepool {
        NSScreen* const screen = g_window != nil && g_window.screen != nil ? g_window.screen : NSScreen.mainScreen;
        const float headroom = screen != nil ? static_cast<float>(screen.maximumPotentialExtendedDynamicRangeColorComponentValue) : 1.0f;
        const float was = g_edr_headroom.exchange(std::max(headroom, 1.0f), std::memory_order_acq_rel);
        if (was != std::max(headroom, 1.0f)) {
            std::fprintf(stderr, "[display] EDR headroom %.2f\n", static_cast<double>(std::max(headroom, 1.0f)));
        }
    }
}

// The screens read again (P-108). Main thread.
void read_screens() {
    read_edr_headroom();
    std::vector<ScreenFacts> screens;
    @autoreleasepool {
        for (NSScreen* screen in NSScreen.screens) {
            const NSSize pixels = [screen convertRectToBacking:screen.frame].size;
            ScreenFacts facts;
            facts.id = screen_id(screen);
            facts.name = screen.localizedName.UTF8String ?: "Display";
            facts.width = static_cast<unsigned>(std::lround(pixels.width));
            facts.height = static_cast<unsigned>(std::lround(pixels.height));
            facts.refresh_hz = static_cast<unsigned>(screen.maximumFramesPerSecond);
            screens.push_back(std::move(facts));
        }
    }
    // Two screens of one model have one name: numbered, so the DISPLAY page tells them apart.
    std::vector<std::string> names;
    names.reserve(screens.size());
    for (const ScreenFacts& facts : screens) names.push_back(facts.name);
    for (std::size_t i = 0; i < screens.size(); ++i) {
        unsigned same = 0u;
        unsigned number = 0u;
        for (std::size_t j = 0; j < names.size(); ++j) {
            if (names[j] != names[i]) continue;
            ++same;
            if (j <= i) ++number;
        }
        if (same > 1u) screens[i].name += " " + std::to_string(number);
    }
    const std::lock_guard<std::mutex> lock(g_screens_mutex);
    g_screens = std::move(screens);
}

// A mouse the system names (GameController): its motion, unaccelerated, is the look's while the look holds the mouse
// (P-076). Its handler runs on the main queue, with the window's events.
void open_mouse(GCMouse* mouse) API_AVAILABLE(macos(11.0)) {
    GCMouseInput* const input = mouse.mouseInput;
    if (input == nil) {
        return;
    }
    mouse.handlerQueue = dispatch_get_main_queue();
    input.mouseMovedHandler = ^(GCMouseInput* moved, float delta_x, float delta_y) {
        (void)moved;
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        if (!g_mouse_look_held) {
            return;
        }
        // The device's counts, as Windows' raw input gives them; GameController's y is up, the look's down.
        g_input.mouse_dx += delta_x;
        g_input.mouse_dy -= delta_y;
        g_input.mouse_pointer = true;
        g_input.mouse_inside = true;
    };
    g_raw_mouse.store(true, std::memory_order_release);
}

void mice_changed() {
    if (@available(macOS 11.0, *)) {
        g_raw_mouse.store(GCMouse.mice.count != 0u, std::memory_order_release);
    }
}

// The window entered or left full screen: the DISPLAY setting follows when the system did it (the green button, the
// Window menu, Cmd+Ctrl+F, Escape), so the page shows what runs and the next start opens so (P-105).
void note_display_mode(bool full) {
    const unsigned chosen = galaxy::render::get_render_config().display_mode;
    if ((chosen != galaxy::render::kDisplayWindowed) != full) {
        galaxy::render::native_settings_display_mode_changed(full ? galaxy::render::kDisplayBorderless
                                                                  : galaxy::render::kDisplayWindowed);
    }
    g_applied_mode = galaxy::render::get_render_config().display_mode;
}

// The window's picture in pixels as it is now.
std::pair<unsigned, unsigned> picture_pixels() {
    update_window_size();
    const std::lock_guard<std::mutex> lock(g_input_mutex);
    return {static_cast<unsigned>(std::max(g_input.window_width, 0)), static_cast<unsigned>(std::max(g_input.window_height, 0))};
}

// The screen the settings name, else the main one.
NSScreen* chosen_screen(const std::string& wanted) {
    NSScreen* named = nil;
    for (NSScreen* candidate in NSScreen.screens) {
        if (wanted.empty()) {
            break;
        }
        if (wanted == screen_id(candidate)) {
            return candidate;
        }
        // A setting written before screens had ids names the screen.
        if (named == nil && candidate.localizedName.UTF8String != nullptr && wanted == candidate.localizedName.UTF8String) {
            named = candidate;
        }
    }
    return named != nil ? named : NSScreen.mainScreen;
}

constexpr NSWindowStyleMask kWindowStyle = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;

// The window's content, in points, for a picture of `width` x `height` pixels on `screen`: the settings' sizes are pixels,
// as on Windows, and a Retina screen has two to the point. A window someone sees fits the screen; a hidden test window is
// made as large as the test asks, a pixel to the point (pixels_per_point).
NSSize content_points(NSScreen* screen, int width, int height) {
    if (galaxy::render::host_window::hidden_window_mode_enabled()) {
        return NSMakeSize(std::max(width, 320), std::max(height, 240));
    }
    const CGFloat scale = screen.backingScaleFactor > 0.0 ? screen.backingScaleFactor : 1.0;
    const NSSize usable = screen.visibleFrame.size;
    const CGFloat title = [NSWindow frameRectForContentRect:NSZeroRect styleMask:kWindowStyle].size.height;
    const auto [w, h] = galaxy::render::windowed_client_size(
        std::lround(usable.width * scale), std::lround(usable.height * scale), 0, std::lround(title * scale),
        static_cast<unsigned>(std::max(width, 0)), static_cast<unsigned>(std::max(height, 0)));
    return NSMakeSize(static_cast<CGFloat>(w) / scale, static_cast<CGFloat>(h) / scale);
}

void centre_on(NSWindow* window, NSScreen* screen) {
    const NSRect visible = screen.visibleFrame;
    const NSRect frame = window.frame;
    [window setFrameOrigin:NSMakePoint(NSMidX(visible) - frame.size.width / 2.0, NSMidY(visible) - frame.size.height / 2.0)];
}

// A resolution or a screen chosen while the game runs acts at once, as on Windows (display_modes: reconcile). A window
// goes to the screen at the size; in full screen only the screen counts, and the window comes out, goes there and goes in
// again. Main thread, before the display mode is put in.
void place_window_as_chosen() {
    namespace desktop = galaxy::render::desktop_display;
    if (g_window == nil || g_moving_screens || g_window.inLiveResize) {
        return;
    }
    const bool hidden = galaxy::render::host_window::hidden_window_mode_enabled();
    if (!hidden && !g_window.visible) {
        return;
    }
    const desktop::Choice wanted = desktop::choice_of(galaxy::render::get_render_config(), hidden);
    if (!desktop::must_place(g_placed, wanted, false)) {
        return;
    }
    if ((g_window.styleMask & NSWindowStyleMaskFullScreen) != 0u) {
        if (g_placed && g_placed->monitor != wanted.monitor && chosen_screen(wanted.monitor) != g_window.screen) {
            std::fprintf(stderr, "[window] the chosen screen: out of full screen to go there\n");
            g_moving_screens = true;
            [g_window toggleFullScreen:nil];
        } else {
            g_placed = wanted;
        }
        return;
    }
    NSScreen* const screen = chosen_screen(wanted.monitor);
    const bool moved = !g_placed || g_placed->monitor != wanted.monitor;
    g_placing = true;
    [g_window setContentSize:content_points(screen, static_cast<int>(wanted.window_width), static_cast<int>(wanted.window_height))];
    if (moved || g_window.screen == screen) {
        centre_on(g_window, screen);
    }
    g_placing = false;
    g_placed = wanted;
    g_placed_client = picture_pixels();
    std::fprintf(stderr, "[window] placed: %u x %u on %s\n", wanted.window_width, wanted.window_height,
                 screen.localizedName.UTF8String ?: "display");
}

// A size the player gave the window and kept (dragged, or tiled by the system) becomes the windowed size, saved, as on
// Windows and Linux (P-111, P-356). Main thread, at each pass of the pump.
void keep_hand_size() {
    namespace desktop = galaxy::render::desktop_display;
    if (g_window == nil || !g_placed || g_placed->mode != galaxy::render::kDisplayWindowed || g_moving_screens ||
        galaxy::render::host_window::hidden_window_mode_enabled()) {
        return;
    }
    const auto [width, height] = picture_pixels();
    const bool free = (g_window.styleMask & NSWindowStyleMaskFullScreen) == 0u && !g_window.zoomed && !g_window.miniaturized &&
                      !g_window.inLiveResize;
    if (const auto kept = g_hand_size.step(galaxy::steady_ms(), width, height, g_placed_client.first, g_placed_client.second, free)) {
        galaxy::render::native_settings_window_resized(kept->first, kept->second, "");
        g_placed->window_width = kept->first;
        g_placed->window_height = kept->second;
        g_placed_client = *kept;
        std::fprintf(stderr, "[window] the player's window size %u x %u pixels kept\n", kept->first, kept->second);
    }
}

// The player dragged the window to another screen: that one is the DISPLAY setting's now.
void keep_hand_screen() {
    if (g_window == nil || g_placing || g_moving_screens || g_window.screen == nil ||
        (g_window.styleMask & NSWindowStyleMaskFullScreen) != 0u || galaxy::render::host_window::hidden_window_mode_enabled()) {
        return;
    }
    const auto [width, height] = picture_pixels();
    if (width == 0u || height == 0u) {
        return;
    }
    galaxy::render::native_settings_window_resized(width, height, screen_id(g_window.screen).c_str());
    g_placed = galaxy::render::desktop_display::choice_of(galaxy::render::get_render_config(), false);
    g_placed_client = {width, height};
}

// What `block` does to the window, on the main thread: now when this is it, else queued for its next pump.
void on_main(dispatch_block_t block) {
    if (std::this_thread::get_id() == g_main_thread) {
        block();
    } else {
        dispatch_async(dispatch_get_main_queue(), block);
    }
}

}  // namespace
// Files dropped on the window or opened with Nebula (the main thread): to the importer once the window is up.
void files_opened(NSArray<NSURL*>* urls) {
    std::vector<std::filesystem::path> files;
    for (NSURL* url in urls) {
        if (url.isFileURL && url.fileSystemRepresentation != nullptr) {
            files.emplace_back(url.fileSystemRepresentation);
        } else if ([url.scheme.lowercaseString isEqualToString:@"nebula"] && url.absoluteString.UTF8String != nullptr) {
            // A nebula: link (Info.plist's scheme): no file, it goes as it was given (native_settings.cpp reads it).
            files.emplace_back(url.absoluteString.UTF8String);
        }
    }
    if (files.empty()) {
        return;
    }
    if (g_window == nil) {
        g_opened_early.insert(g_opened_early.end(), files.begin(), files.end());
        return;
    }
    galaxy::render::native_settings_files_dropped(std::move(files));
}

}  // namespace galaxy::sdl

namespace galaxy::sdl {
namespace {

// Text typed while a field takes text (text_wanted): a LumaCore text request open takes it first, else the settings'
// field, as the SDL host hands SDL's text events on.
void typed_text(const char* utf8) {
    if (utf8 == nullptr || utf8[0] == '\0') {
        return;
    }
    if (galaxy::luma_input::text_open()) {
        galaxy::luma_input::text_utf8(utf8);
    } else {
        (void)galaxy::render::native_settings_handle_window_text(utf8);
    }
}

// A settings field or a LumaCore text request takes typed text now.
bool text_wanted() {
    return galaxy::render::native_settings_text_wanted() || galaxy::luma_input::text_open();
}

}  // namespace
}  // namespace galaxy::sdl

// The window's view: a Metal layer the size of the window in pixels. It is also the text the system's input methods
// type into (NSTextInputClient): while a field takes text, key presses go through interpretKeyEvents (pump_events), and
// a composition (Japanese, Chinese, accents held down) is kept here until the input method commits it. The input method
// draws no composition for a view that takes marked text, so the view shows it (underlined, as the system's own text
// fields do) where the candidate window opens; the field gets the text when it is committed.
@interface NebulaView : NSView <NSTextInputClient>
// The field closed while a composition was under way: it is dropped untyped, and no longer shown.
- (void)dropComposition;
@end

@implementation NebulaView {
    NSString* _marked;  // the input method's composition, not yet typed
    NSTextField* _composing;  // _marked shown over the picture while there is one
}

// Where a composition is shown and the candidate window opens: the bottom middle of the picture, where the settings'
// fields sit (view coordinates).
- (NSRect)compositionRect {
    const NSRect bounds = self.bounds;
    return NSMakeRect(NSMidX(bounds), NSMinY(bounds) + bounds.size.height * 0.25, 1.0, 20.0);
}

- (void)showComposition {
    if (_marked == nil) {
        _composing.hidden = YES;
        return;
    }
    if (_composing == nil) {
        _composing = [NSTextField labelWithString:@""];
        _composing.font = [NSFont systemFontOfSize:18.0];
        _composing.textColor = NSColor.whiteColor;
        _composing.drawsBackground = YES;
        _composing.backgroundColor = [NSColor colorWithWhite:0.0 alpha:0.75];
        _composing.wantsLayer = YES;
        [self addSubview:_composing];
    }
    _composing.attributedStringValue = [[NSAttributedString alloc]
        initWithString:_marked
            attributes:@{NSUnderlineStyleAttributeName : @(NSUnderlineStyleSingle), NSForegroundColorAttributeName : NSColor.whiteColor,
                         NSFontAttributeName : _composing.font}];
    [_composing sizeToFit];
    const NSRect at = [self compositionRect];
    NSSize size = _composing.frame.size;
    size.width = std::min<CGFloat>(size.width + 8.0, self.bounds.size.width);
    _composing.frame = NSMakeRect(std::max<CGFloat>(NSMinX(self.bounds), NSMidX(at) - size.width / 2.0), NSMinY(at), size.width, size.height);
    _composing.hidden = NO;
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    NSString* const text = [string isKindOfClass:NSAttributedString.class] ? [(NSAttributedString*)string string] : (NSString*)string;
    _marked = nil;
    [self showComposition];
    galaxy::sdl::typed_text(text.UTF8String);
}
// The editing commands (Return, Delete, the arrows) are taken by their keys in pump_events; nothing beeps.
- (void)doCommandBySelector:(SEL)selector {
}
- (void)setMarkedText:(id)string selectedRange:(NSRange)selectedRange replacementRange:(NSRange)replacementRange {
    NSString* const text = [string isKindOfClass:NSAttributedString.class] ? [(NSAttributedString*)string string] : (NSString*)string;
    _marked = text.length != 0u ? [text copy] : nil;
    [self showComposition];
}
- (void)dropComposition {
    if (_marked == nil) {
        return;
    }
    _marked = nil;
    [self.inputContext discardMarkedText];
    [self showComposition];
}
- (void)unmarkText {
    NSString* const text = _marked;
    _marked = nil;
    [self showComposition];
    galaxy::sdl::typed_text(text.UTF8String);
}
- (NSRange)selectedRange {
    return NSMakeRange(NSNotFound, 0);
}
- (NSRange)markedRange {
    return _marked != nil ? NSMakeRange(0, _marked.length) : NSMakeRange(NSNotFound, 0);
}
- (BOOL)hasMarkedText {
    return _marked != nil;
}
- (NSAttributedString*)attributedSubstringForProposedRange:(NSRange)range actualRange:(NSRangePointer)actualRange {
    return nil;
}
- (NSArray<NSAttributedStringKey>*)validAttributesForMarkedText {
    return @[];
}
// The input method's candidate window opens just under the composition shown.
- (NSRect)firstRectForCharacterRange:(NSRange)range actualRange:(NSRangePointer)actualRange {
    const NSRect in_view = [self compositionRect];
    return self.window != nil ? [self.window convertRectToScreen:[self convertRect:in_view toView:nil]] : NSZeroRect;
}
- (NSUInteger)characterIndexForPoint:(NSPoint)point {
    return NSNotFound;
}
// Edit > Paste (Command-V): the pasteboard's text typed into the field that takes text.
- (void)paste:(id)sender {
    NSString* const text = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
    if (text != nil && galaxy::sdl::text_wanted()) {
        galaxy::sdl::typed_text(text.UTF8String);
    }
}
- (BOOL)validateMenuItem:(NSMenuItem*)item {
    if (item.action == @selector(paste:)) {
        return galaxy::sdl::text_wanted() && [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString] != nil;
    }
    return YES;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self != nil) {
        [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
        self.wantsLayer = YES;
        self.layerContentsRedrawPolicy = NSViewLayerContentsRedrawNever;
        [self addTrackingArea:[[NSTrackingArea alloc]
                                  initWithRect:NSZeroRect
                                       options:NSTrackingMouseEnteredAndExited | NSTrackingMouseMoved | NSTrackingActiveAlways |
                                               NSTrackingInVisibleRect
                                         owner:self
                                      userInfo:nil]];
    }
    return self;
}
- (CALayer*)makeBackingLayer {
    CAMetalLayer* const layer = [CAMetalLayer layer];
    layer.opaque = YES;
    layer.backgroundColor = CGColorGetConstantColor(kCGColorBlack);
    return layer;
}
- (BOOL)wantsUpdateLayer {
    return YES;
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    return YES;
}
- (void)mouseEntered:(NSEvent*)event {
    {
        const std::lock_guard<std::mutex> lock(galaxy::sdl::g_input_mutex);
        galaxy::sdl::g_input.mouse_inside = true;
    }
    galaxy::sdl::update_cursor();
}
- (void)mouseExited:(NSEvent*)event {
    {
        const std::lock_guard<std::mutex> lock(galaxy::sdl::g_input_mutex);
        galaxy::sdl::g_input.mouse_inside = false;
    }
    galaxy::sdl::update_cursor();
}
- (void)viewDidChangeBackingProperties {
    [super viewDidChangeBackingProperties];
    self.layer.contentsScale = galaxy::sdl::pixels_per_point(self.window);
}
// Files dropped on the window: a save to the save import, mods to the importer, Mii files to the Mii import
// (native_settings_files_dropped).
// Only files are taken: a drag of text, a link or a picture is refused at once (no copy cursor over the window).
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    const BOOL files = [sender.draggingPasteboard canReadObjectForClasses:@[ NSURL.class ]
                                                                  options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    return files ? NSDragOperationCopy : NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSArray<NSURL*>* const urls = [sender.draggingPasteboard readObjectsForClasses:@[ NSURL.class ]
                                                                           options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    galaxy::sdl::files_opened(urls);
    return urls.count != 0u;
}
// Keys are the game's: none is passed on to beep.
- (void)keyDown:(NSEvent*)event {
}
- (void)keyUp:(NSEvent*)event {
}
@end

// The window's and the app's delegate.
@interface NebulaDelegate : NSObject <NSWindowDelegate, NSApplicationDelegate>
@end

@implementation NebulaDelegate
- (void)sizeChanged {
    using namespace galaxy::sdl;
    update_window_size();
    read_edr_headroom();  // the window may be on another screen
    const InputState state = input_state();
    galaxy::render::host_window::pending_resize_extent.store(
        (static_cast<std::uint64_t>(state.window_width) << 32u) | static_cast<std::uint32_t>(state.window_height),
        std::memory_order_release);
    [self lumaDisplayChanged];
}
// LumaCore's display snapshot (services-system 4).
- (void)lumaDisplayChanged {
    galaxy::luma_system::apple_window_changed((__bridge void*)galaxy::sdl::g_window);
}
- (BOOL)windowShouldClose:(NSWindow*)sender {
    galaxy::render::host_window::quit_request.store(true, std::memory_order_release);
    return NO;  // the host closes it as the game ends
}
// "Open With" Nebula, or a .luma opened in Finder (Info.plist's document type).
- (void)application:(NSApplication*)application openURLs:(NSArray<NSURL*>*)urls {
    galaxy::sdl::files_opened(urls);
}
- (void)windowDidResize:(NSNotification*)notification {
    [self sizeChanged];
}
- (void)windowDidChangeBackingProperties:(NSNotification*)notification {
    [self sizeChanged];
}
- (void)windowDidChangeScreen:(NSNotification*)notification {
    [self sizeChanged];
    if ((NSEvent.pressedMouseButtons & 1u) != 0u) {
        galaxy::sdl::keep_hand_screen();  // dragged there by the player
    }
}
- (void)windowWillStartLiveResize:(NSNotification*)notification {
    galaxy::render::host_window::move_size_active.store(true, std::memory_order_release);
}
- (void)windowDidEndLiveResize:(NSNotification*)notification {
    galaxy::render::host_window::move_size_active.store(false, std::memory_order_release);
    [self sizeChanged];
}
- (void)windowDidEnterFullScreen:(NSNotification*)notification {
    galaxy::render::host_window::borderless_active.store(true, std::memory_order_relaxed);
    std::fprintf(stderr, "[window] full screen\n");
    galaxy::sdl::note_display_mode(true);
    galaxy::render::g_display_recheck.store(true, std::memory_order_release);  // G2.3.5 point 5 (a)
    [self sizeChanged];
}
- (void)windowDidExitFullScreen:(NSNotification*)notification {
    galaxy::render::host_window::borderless_active.store(false, std::memory_order_relaxed);
    std::fprintf(stderr, "[window] left full screen\n");
    if (std::exchange(galaxy::sdl::g_moving_screens, false)) {
        // Out only to change screens: the setting stands, and the next pump places the window and goes in again.
        galaxy::sdl::g_applied_mode = ~0u;
        galaxy::sdl::g_placed.reset();
    } else {
        galaxy::sdl::note_display_mode(false);
    }
    galaxy::render::g_display_recheck.store(true, std::memory_order_release);  // G2.3.5 point 5 (a)
    [self sizeChanged];
}
- (void)windowDidFailToEnterFullScreen:(NSWindow*)window {
    // The system takes no window to full screen while the screen is locked or another such change is under way. The
    // mode is still the one asked for: it is put in again when the window next comes to the front.
    std::fprintf(stderr, "[window] the system did not take the window to full screen\n");
    galaxy::sdl::g_full_screen_owed = true;
    [self sizeChanged];
}
// A minimised window: the host stops the game's clocks and sound as for an app out of sight.
- (void)windowDidMiniaturize:(NSNotification*)notification {
    galaxy::sdl::g_background.store(true, std::memory_order_release);
    galaxy::sdl::g_unseen.store(true, std::memory_order_release);
    [self lumaDisplayChanged];
}
- (void)windowDidDeminiaturize:(NSNotification*)notification {
    galaxy::sdl::g_background.store(false, std::memory_order_release);
    galaxy::sdl::g_unseen.store(!(galaxy::sdl::g_window.occlusionState & NSWindowOcclusionStateVisible), std::memory_order_release);
    [self lumaDisplayChanged];
}
- (void)windowDidChangeOcclusionState:(NSNotification*)notification {
    galaxy::sdl::g_unseen.store(galaxy::sdl::g_window.isMiniaturized || !(galaxy::sdl::g_window.occlusionState & NSWindowOcclusionStateVisible),
                   std::memory_order_release);
}
- (void)windowDidBecomeKey:(NSNotification*)notification {
    bool focused = false;
    {
        const std::lock_guard<std::mutex> lock(galaxy::sdl::g_input_mutex);
        focused = std::exchange(galaxy::sdl::g_input.window_focused, true);
    }
    if (!focused) {  // not back from a mod's display (svc.display), which left the game its focus
        galaxy::render::g_display_recheck.store(true, std::memory_order_release);  // G2.3.5 point 5 (b)
    }
    if (std::exchange(galaxy::sdl::g_full_screen_owed, false)) {
        galaxy::sdl::g_applied_mode = ~0u;  // the next pump puts the display mode in again
    }
    galaxy::sdl::update_cursor();
    [self lumaDisplayChanged];
}
- (void)windowDidResignKey:(NSNotification*)notification {
    // svc.display: the keys stay the game's while the focus goes to one of its own display windows. Which window has the
    // focus is known once the move is over.
    if (galaxy::display::outputs().any()) {
        dispatch_async(dispatch_get_main_queue(), ^{
            NSWindow* const key = NSApp.keyWindow;
            if (key == nil || (key != galaxy::sdl::g_window && ![key isKindOfClass:NSClassFromString(@"NebulaOutputWindow")])) {
                [self focusLost];
            }
        });
        return;
    }
    [self focusLost];
}
- (void)focusLost {
    {
        const std::lock_guard<std::mutex> lock(galaxy::sdl::g_input_mutex);
        galaxy::sdl::g_input.window_focused = false;
        // Held and pressed alike: a key the window no longer sees come up is not given to the game after it.
        galaxy::sdl::g_input.keys = {};
        galaxy::sdl::g_keys_pressed = {};
    }
    galaxy::luma_input::text_focus_lost();
    galaxy::render::native_settings_focus_lost();
    galaxy::render::g_display_recheck.store(true, std::memory_order_release);  // G2.3.5 point 5 (b)
    galaxy::sdl::update_cursor();
    [self lumaDisplayChanged];
}
- (NSApplicationTerminateReply)applicationShouldTerminate:(NSApplication*)sender {
    // Quit from the menu, the Dock or a script. While the first start's setup window is up it is that window's Quit (it
    // stops an import under way first); else the host ends the game and leaves by itself, through its own end. A
    // logout, restart or shut down is not cancelled: the 'quit' Apple event loginwindow sends names its reason in the
    // 'why?' attribute (absent for a player's or a script's quit). Saves are already on disk as they are made; the
    // achievements and stats are written (at most 1.5 s) and the app ends now. (NSTerminateLater would hold this
    // thread, which is the game's host loop, in AppKit's modal run loop until a reply that loop could then never send.)
    if (NSWindow* const modal = NSApp.modalWindow; modal != nil) {
        [modal performClose:nil];
        return NSTerminateCancel;
    }
    NSAppleEventDescriptor* const quit = NSAppleEventManager.sharedAppleEventManager.currentAppleEvent;
    constexpr AEKeyword kQuitReason = 0x7768793Fu;  // 'why?' (kEventParamReason)
    const OSType reason = quit != nil ? [quit attributeDescriptorForKeyword:kQuitReason].typeCodeValue : 0;
    if (reason == kAEQuitAll || reason == kAEShutDown || reason == kAERestart || reason == kAEReallyLogOut) {
        static galaxy::BoundedCall s_flush{[] {
            galaxy::achievements::flush();
            galaxy::stats::flush();
        }};
        const bool written = galaxy::call_bounded(s_flush, 1500u);
        std::fprintf(stderr, "[host] the system is %s: achievements and stats %s; Nebula ends now\n",
                     reason == kAEShutDown ? "shutting down" : reason == kAERestart ? "restarting" : "logging out",
                     written ? "written" : "not all written in time");
        std::fflush(stderr);
        return NSTerminateNow;
    }
    galaxy::render::host_window::quit_request.store(true, std::memory_order_release);
    return NSTerminateCancel;
}
// Hidden (Command-H, Hide Others from another app): as minimised, the game's clocks and sound stop until it shows.
- (void)applicationDidHide:(NSNotification*)notification {
    galaxy::sdl::g_background.store(true, std::memory_order_release);
    galaxy::sdl::g_unseen.store(true, std::memory_order_release);
    std::fprintf(stderr, "[window] hidden: the game holds\n");
}
- (void)applicationDidUnhide:(NSNotification*)notification {
    galaxy::sdl::g_background.store(galaxy::sdl::g_window != nil && galaxy::sdl::g_window.isMiniaturized, std::memory_order_release);
    galaxy::sdl::g_unseen.store(galaxy::sdl::g_window == nil || galaxy::sdl::g_window.isMiniaturized ||
                                    !(galaxy::sdl::g_window.occlusionState & NSWindowOcclusionStateVisible),
                                std::memory_order_release);
    [self lumaDisplayChanged];
}
- (BOOL)applicationSupportsSecureRestorableState:(NSApplication*)app {
    return YES;
}
- (void)controllerConnected:(NSNotification*)notification {
    galaxy::sdl::open_gamepad((GCController*)notification.object);
}
- (void)controllerDisconnected:(NSNotification*)notification {
    galaxy::sdl::close_gamepad((GCController*)notification.object);
}
- (void)screensChanged:(NSNotification*)notification {
    galaxy::sdl::read_screens();
}
- (void)keyboardLayoutChanged:(NSNotification*)notification {
    galaxy::sdl::read_key_characters();
}
- (void)mouseConnected:(NSNotification*)notification {
    if (@available(macOS 11.0, *)) {
        galaxy::sdl::open_mouse((GCMouse*)notification.object);
    }
}
- (void)mouseDisconnected:(NSNotification*)notification {
    galaxy::sdl::mice_changed();
}
@end

namespace galaxy::sdl {

namespace {

// A host text in the player's language (galaxy/host_text.h), for AppKit.
NSString* said(std::string_view english) {
    const std::string_view text = galaxy::host_text(english);
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

// The app's menus: its own (About, Hide, Quit) and Window (Minimise, Zoom, Enter Full Screen).
void make_menus() {
    NSMenu* const bar = [NSMenu new];
    NSMenuItem* const app_item = [bar addItemWithTitle:@"" action:nil keyEquivalent:@""];
    NSMenu* const app_menu = [NSMenu new];
    [app_menu addItemWithTitle:said("About Nebula") action:@selector(orderFrontStandardAboutPanel:) keyEquivalent:@""];
    [app_menu addItem:[NSMenuItem separatorItem]];
    [app_menu addItemWithTitle:said("Hide Nebula") action:@selector(hide:) keyEquivalent:@"h"];
    NSMenuItem* const others = [app_menu addItemWithTitle:said("Hide Others") action:@selector(hideOtherApplications:) keyEquivalent:@"h"];
    others.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagOption;
    [app_menu addItemWithTitle:said("Show All") action:@selector(unhideAllApplications:) keyEquivalent:@""];
    [app_menu addItem:[NSMenuItem separatorItem]];
    [app_menu addItemWithTitle:said("Quit Nebula") action:@selector(terminate:) keyEquivalent:@"q"];
    app_item.submenu = app_menu;
    // File: Close Window (Command-W); the game's window closing ends the game (windowShouldClose).
    NSMenuItem* const file_item = [bar addItemWithTitle:said("File") action:nil keyEquivalent:@""];
    NSMenu* const file_menu = [[NSMenu alloc] initWithTitle:said("File")];
    [file_menu addItemWithTitle:said("Close Window") action:@selector(performClose:) keyEquivalent:@"w"];
    file_item.submenu = file_menu;
    // Edit: the standard items. Paste types the pasteboard's text into a field that takes text (NebulaView paste:);
    // the others have no responder in the game and stay greyed, as AppKit shows an action nothing answers.
    NSMenuItem* const edit_item = [bar addItemWithTitle:said("Edit") action:nil keyEquivalent:@""];
    NSMenu* const edit_menu = [[NSMenu alloc] initWithTitle:said("Edit")];
    [edit_menu addItemWithTitle:said("Undo") action:@selector(undo:) keyEquivalent:@"z"];
    [edit_menu addItem:[NSMenuItem separatorItem]];
    [edit_menu addItemWithTitle:said("Cut") action:@selector(cut:) keyEquivalent:@"x"];
    [edit_menu addItemWithTitle:said("Copy") action:@selector(copy:) keyEquivalent:@"c"];
    [edit_menu addItemWithTitle:said("Paste") action:@selector(paste:) keyEquivalent:@"v"];
    [edit_menu addItemWithTitle:said("Select All") action:@selector(selectAll:) keyEquivalent:@"a"];
    edit_item.submenu = edit_menu;
    NSMenuItem* const window_item = [bar addItemWithTitle:said("Window") action:nil keyEquivalent:@""];
    NSMenu* const window_menu = [[NSMenu alloc] initWithTitle:said("Window")];
    [window_menu addItemWithTitle:said("Minimize") action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [window_menu addItemWithTitle:said("Zoom") action:@selector(performZoom:) keyEquivalent:@""];
    NSMenuItem* const full = [window_menu addItemWithTitle:said("Enter Full Screen") action:@selector(toggleFullScreen:) keyEquivalent:@"f"];
    full.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagControl;
    window_item.submenu = window_menu;
    NSApp.mainMenu = bar;
    NSApp.windowsMenu = window_menu;
}

// A key's event: the game's, unless Command is held (the menus' shortcuts).
// A key event's key in the runtime's numbering, named as on every host (logical_key_of): by the letter or mark the keyboard's
// layout prints on it (an AZERTY keyboard's A is the key a US keyboard calls Q, and its M the one a US keyboard calls ;), else
// by its place. The name a key went down with is the one it comes up with.
int layout_key(NSEvent* event, int position) {
    static std::array<std::uint8_t, 128> s_down{};
    const unsigned short code = event.keyCode;
    if (code >= s_down.size()) {
        return position;
    }
    if (event.type == NSEventTypeKeyUp && s_down[code] != 0u) {
        return std::exchange(s_down[code], std::uint8_t{0});
    }
    int key = position;
    if (@available(macOS 10.15, *)) {
        NSString* const plain = [event charactersByApplyingModifiers:0];
        if (plain.length == 1u) {
            key = galaxy::input::logical_key_of(position, [plain characterAtIndex:0]);
        }
    }
    if (event.type == NSEventTypeKeyDown) {
        s_down[code] = static_cast<std::uint8_t>(key);
    }
    return key;
}

bool key_event(NSEvent* event, std::vector<std::tuple<int, bool, bool, int>>& menu_keys) {
    if (event.type == NSEventTypeFlagsChanged) {
        // A modifier key went down or came up: which one by its code, which way by its own bit of the flags.
        static constexpr struct {
            unsigned short code;
            NSUInteger bit;
        } kModifiers[] = {{0x38, 0x2}, {0x3C, 0x4}, {0x3B, 0x1}, {0x3E, 0x2000}, {0x3A, 0x20}, {0x3D, 0x40}};
        for (const auto& modifier : kModifiers) {
            if (modifier.code == event.keyCode) {
                menu_keys.emplace_back(virtual_key(event.keyCode), (event.modifierFlags & modifier.bit) != 0u, false, 0);
            }
        }
        if (event.keyCode == 0x39) {  // Caps Lock: a press each time it changes, never held while the lock is on
            menu_keys.emplace_back(VK_CAPITAL, true, false, 0);
            menu_keys.emplace_back(VK_CAPITAL, false, false, 0);
        }
        return false;
    }
    if ((event.modifierFlags & NSEventModifierFlagCommand) != 0u && event.type == NSEventTypeKeyDown) {
        return false;  // the app's menus take it; a key let go while Command is held still comes up in the game
    }
    // The table's letter is the key's place (a Mac's key codes are the hardware's).
    const int place = virtual_key(event.keyCode);
    const int position = place >= 'A' && place <= 'Z' ? place : 0;
    menu_keys.emplace_back(position != 0 ? layout_key(event, position) : place, event.type == NSEventTypeKeyDown,
                           event.type == NSEventTypeKeyDown && event.ARepeat, position);
    return true;
}

}  // namespace

bool start() noexcept {
    g_main_thread = std::this_thread::get_id();
    galaxy::apple::start_app();
    @autoreleasepool {
        NSNotificationCenter* const center = NSNotificationCenter.defaultCenter;
        [center addObserver:g_delegate selector:@selector(controllerConnected:) name:GCControllerDidConnectNotification object:nil];
        [center addObserver:g_delegate
                   selector:@selector(controllerDisconnected:)
                       name:GCControllerDidDisconnectNotification
                     object:nil];
        // Controllers keep reaching the game with another app in front, as on Windows (the default since macOS 11.3 is
        // none): the player's ON LOSING FOCUS setting decides whether the game runs on meanwhile.
        if (@available(macOS 11.3, *)) {
            GCController.shouldMonitorBackgroundEvents = YES;
        }
        for (GCController* controller in GCController.controllers) {
            open_gamepad(controller);
        }
        [center addObserver:g_delegate
                   selector:@selector(screensChanged:)
                       name:NSApplicationDidChangeScreenParametersNotification
                     object:nil];
        read_screens();
        read_key_characters();
        [center addObserver:g_delegate
                   selector:@selector(keyboardLayoutChanged:)
                       name:NSTextInputContextKeyboardSelectionDidChangeNotification
                     object:nil];
        if (@available(macOS 11.0, *)) {
            [center addObserver:g_delegate selector:@selector(mouseConnected:) name:GCMouseDidConnectNotification object:nil];
            [center addObserver:g_delegate selector:@selector(mouseDisconnected:) name:GCMouseDidDisconnectNotification object:nil];
            for (GCMouse* mouse in GCMouse.mice) {
                open_mouse(mouse);
            }
        }
    }
    // The system's memory pressure, as Android's onTrimMemory: the host lets go of what comes back by itself
    // (take_low_memory). The source's handler runs on a global queue and only sets the flag.
    if (g_memory_pressure == nil) {
        g_memory_pressure = dispatch_source_create(DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                                   DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
                                                   dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
        if (g_memory_pressure != nil) {
            dispatch_source_set_event_handler(g_memory_pressure, ^{
                g_low_memory.store(true, std::memory_order_release);
            });
            dispatch_resume(g_memory_pressure);
        }
    }
    return true;
}

}  // namespace galaxy::sdl

namespace galaxy::apple {

void start_app() noexcept {
    static bool started = false;
    if (started) {
        return;
    }
    started = true;
    @autoreleasepool {
        // The delegate is the app's before anything of AppKit runs: it is asked at the app's first moments whether
        // the windows' saved state is kept by secure coding, and AppKit stops a process whose answer changes after it
        // has started without one (as when the first start's setup window came up before the game's delegate).
        // Nothing of a window is restored at the next start either: the game opens its own as its settings say.
        [NSUserDefaults.standardUserDefaults registerDefaults:@{@"NSQuitAlwaysKeepsWindows" : @NO}];
        [NSApplication sharedApplication];
        galaxy::sdl::g_delegate = [NebulaDelegate new];
        NSApp.delegate = galaxy::sdl::g_delegate;
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        galaxy::sdl::make_menus();
        [NSApp finishLaunching];
    }
}

// The game window is made transparent and shown by the renderer once its first picture reached it (show_window). Main thread.
bool window_has_picture() noexcept {
    return galaxy::sdl::g_window == nil || galaxy::sdl::g_window.alphaValue > 0.5;
}

// A start that has shown nothing for a while: the window is made visible (the system's full screen and the window's own
// picture aside) and a message sheet says so, with the window still closable. Main thread; the game goes on behind it.
void show_stalled_start(const char* title, const char* text) noexcept {
    @autoreleasepool {
        NSWindow* const window = galaxy::sdl::g_window;
        if (window != nil) {
            [window setAlphaValue:1.0];
        }
        std::fprintf(stderr, "[start] %s: %s\n", title, text);
        NSAlert* const alert = [NSAlert new];
        alert.alertStyle = NSAlertStyleWarning;
        alert.messageText = @(title);
        alert.informativeText = @(text);
        if (window != nil) {
            [alert beginSheetModalForWindow:window completionHandler:nil];
        } else {
            [alert runModal];
        }
    }
}

void show_note(const char* title, const char* text) noexcept {
    @autoreleasepool {
        NSWindow* const window = galaxy::sdl::g_window;
        if (window == nil) {
            return;  // no window to tell it over (a hidden start)
        }
        std::fprintf(stderr, "[start] %s: %s\n", title, text);
        NSAlert* const alert = [NSAlert new];
        alert.alertStyle = NSAlertStyleInformational;
        alert.messageText = @(title);
        alert.informativeText = @(text);
        [alert beginSheetModalForWindow:window completionHandler:nil];
    }
}

}  // namespace galaxy::apple

namespace galaxy::sdl {

namespace {
// The keyboard and mouse are the system's user activity; a controller is not, and the display would dim and sleep
// under a player. While a controller has given input within the playing window (power_policy.h) and the window is in
// front and visible, the display is held on, as Windows' power policy holds it.
void hold_display_for_pads() {
    const std::int64_t last = g_pad_input_ms.load(std::memory_order_relaxed);
    const bool front = g_window != nil && g_window.isKeyWindow && !g_window.isMiniaturized &&
                       (g_window.occlusionState & NSWindowOcclusionStateVisible) != 0;
    const bool hold = front && last != 0 && galaxy::steady_ms() - last < galaxy::host::kPowerPlayingMs;
    if (hold == (g_display_assertion != kIOPMNullAssertionID)) {
        return;
    }
    if (hold) {
        if (IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleDisplaySleep, kIOPMAssertionLevelOn,
                                        CFSTR("Playing with a controller"), &g_display_assertion) != kIOReturnSuccess) {
            g_display_assertion = kIOPMNullAssertionID;
        }
    } else {
        (void)IOPMAssertionRelease(g_display_assertion);
        g_display_assertion = kIOPMNullAssertionID;
    }
}
}  // namespace

// A key going down while a LumaCore text request is open (and no composition is under way): its editing key, as the
// SDL host takes them by their keys. False for any other key.
static bool request_text_key(NSEvent* event) {
    using galaxy::luma_input::TextKey;
    if (!galaxy::luma_input::text_open() || [g_view hasMarkedText]) {
        return false;
    }
    switch (event.keyCode) {
    case 0x24:  // Return
    case 0x4C:  // keypad Enter
        galaxy::luma_input::text_key(TextKey::Enter);
        return true;
    case 0x35: galaxy::luma_input::text_key(TextKey::Escape); return true;
    case 0x33: galaxy::luma_input::text_key(TextKey::Backspace); return true;  // Delete
    case 0x75: galaxy::luma_input::text_key(TextKey::Delete); return true;  // forward delete
    case 0x7B: galaxy::luma_input::text_key(TextKey::Left); return true;
    case 0x7C: galaxy::luma_input::text_key(TextKey::Right); return true;
    case 0x73: galaxy::luma_input::text_key(TextKey::Home); return true;
    case 0x77: galaxy::luma_input::text_key(TextKey::End); return true;
    default: return false;
    }
}

void pump_events(int timeout_ms) noexcept {
    std::vector<std::tuple<int, bool, bool, int>> menu_keys;  // key, down, repeat, the letter at its place
    int menu_wheel = 0;
    unsigned menu_mouse = 0u;  // the mouse buttons pressed in this pump, for a binding row
    if (g_view != nil && [g_view hasMarkedText] && !text_wanted()) {
        [g_view dropComposition];
    }
    @autoreleasepool {
        NSDate* const until = [NSDate dateWithTimeIntervalSinceNow:static_cast<double>(std::max(timeout_ms, 0)) / 1000.0];
        NSEvent* event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until inMode:NSDefaultRunLoopMode dequeue:YES];
        // svc.display's windows (display_backend_mac.mm), looked for only while a mod has an output.
        const Class output_window =
            galaxy::display::outputs().any() ? NSClassFromString(@"NebulaOutputWindow") : nil;
        while (event != nil) {
            bool taken = false;
            // A display window's pointer is its own, never the game window's; its keys are the game's as any.
            const bool displays_pointer = event.window != nil && [event.window isKindOfClass:output_window] &&
                                          event.type != NSEventTypeKeyDown && event.type != NSEventTypeKeyUp &&
                                          event.type != NSEventTypeFlagsChanged;
            switch (displays_pointer ? NSEventTypeApplicationDefined : event.type) {
            case NSEventTypeKeyDown:
            case NSEventTypeKeyUp:
            case NSEventTypeFlagsChanged:
                // A field taking text: the key goes through the system's input methods for its text (NebulaView's
                // insertText). An open text request owns the keys going down; a settings field still has them as the
                // menu's keys (its own editing), as the SDL host does.
                if (event.type == NSEventTypeKeyDown && (event.modifierFlags & NSEventModifierFlagCommand) == 0u &&
                    g_view != nil && text_wanted()) {
                    if (request_text_key(event)) {
                        taken = true;
                        break;
                    }
                    const bool composing = [g_view hasMarkedText];
                    [g_view interpretKeyEvents:@[ event ]];
                    if (composing || [g_view hasMarkedText] || galaxy::luma_input::text_open()) {
                        taken = true;
                        break;
                    }
                }
                taken = key_event(event, menu_keys);
                break;
            case NSEventTypeMouseMoved:
            case NSEventTypeLeftMouseDragged:
            case NSEventTypeRightMouseDragged:
            case NSEventTypeOtherMouseDragged:
                mouse_at(event);
                break;
            case NSEventTypeLeftMouseDown:
            case NSEventTypeLeftMouseUp:
            case NSEventTypeRightMouseDown:
            case NSEventTypeRightMouseUp:
            case NSEventTypeOtherMouseDown:
            case NSEventTypeOtherMouseUp: {
                mouse_at(event);
                const bool down = event.type == NSEventTypeLeftMouseDown || event.type == NSEventTypeRightMouseDown ||
                                  event.type == NSEventTypeOtherMouseDown;
                const NSInteger number = event.buttonNumber;
                const unsigned bit = number == 0 ? 0u : number == 1 ? 1u : number == 2 ? 2u : number == 3 ? 3u : 4u;
                int x = 0;
                int y = 0;
                bool here = false;
                {
                    const std::lock_guard<std::mutex> lock(g_input_mutex);
                    x = static_cast<int>(g_input.finger_x);
                    y = static_cast<int>(g_input.finger_y);
                    here = event.window == g_window && g_input.mouse_inside && !g_mouse_look_held;
                }
                // (A press outside the picture is not on the card, wherever the pointer was last.)
                if (bit == 0u && (here || !down) && galaxy::render::screenshot_card_click(down, x, y)) {
                    break;
                }
                const std::lock_guard<std::mutex> lock(g_input_mutex);
                // A press outside the picture (the title bar, another window) is the system's; a release always counts.
                if (!down || (event.window == g_window && g_input.mouse_inside)) {
                    g_input.keys.mouse = static_cast<std::uint8_t>(down ? (g_input.keys.mouse | (1u << bit))
                                                                        : (g_input.keys.mouse & ~(1u << bit)));
                    if (down) {
                        g_keys_pressed.mouse = static_cast<std::uint8_t>(g_keys_pressed.mouse | (1u << bit));
                        g_last_input.store(kLastKeyboard, std::memory_order_relaxed);
                        menu_mouse |= 1u << bit;
                    }
                    galaxy::render::host_window::mod_mouse_button(bit, down);
                }
                break;
            }
            case NSEventTypeScrollWheel: {
                // In 120ths of a notch, positive scrolling back up the page (Windows' WHEEL_DELTA), as the game takes
                // it: a wheel's lines, or a trackpad's points at ten to a notch. The turn as the system gives it: with
                // natural scrolling on the list moves the way every other page does. Parts of a notch add up (the carry).
                const double notches = event.hasPreciseScrollingDeltas ? event.scrollingDeltaY / 10.0 : event.scrollingDeltaY;
                g_wheel_carry += notches * 120.0;
                const double whole = std::trunc(g_wheel_carry);
                g_wheel_carry -= whole;
                menu_wheel += static_cast<int>(whole);
                break;
            }
            default:
                break;
            }
            if (!taken) {
                [NSApp sendEvent:event];
            }
            event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:nil inMode:NSDefaultRunLoopMode dequeue:YES];
        }
        {
            const std::lock_guard<std::mutex> lock(g_input_mutex);
            sample_gamepads();
        }
    }
    // The controllers drive the menu, all of them as one, as on Windows; not while a binding row waits for a press.
    {
        bool waiting = false;
        {
            const std::lock_guard<std::mutex> lock(g_input_mutex);
            waiting = g_binding_wait.waiting();
        }
        // The unified buttons are the menu's, by their labels (Nintendo's A is the right face button).
        const galaxy::input::MenuPadWord pads = g_menu_pads.word(waiting, menu_pads_of(input_state()));
        galaxy::input::MenuPadHold hold{};
        if (pads.connected) {
            const galaxy::input::NativeSettingsPadStep step = galaxy::input::native_settings_pad_step(
                g_menu_pad, pads.buttons, pads.stick_x, pads.stick_y,
                galaxy::render::native_settings_overlay_visible() || galaxy::render::home_menu_visible() ||
                    galaxy::ui::launcher_visible() || galaxy::bench::running(),
                galaxy::steady_ms(), pads.right_y);
            for (std::size_t i = 0; i < step.key_count; ++i) {
                galaxy::render::native_settings_post_key(step.keys[i] | (((step.repeats >> i) & 1u) != 0u ? galaxy::render::kMenuKeyRepeat : 0u));
            }
            hold = galaxy::input::menu_pad_hold(pads, step.game_buttons, step.game_neutral);
        }
        // For the game's reads; a press kept for one of them (P-075) that is the menu's is dropped.
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        g_input.pad_hold = hold;
        for (std::size_t i = 0; i < kMaxPads; ++i) {
            g_pad_pressed[i] &= ~galaxy::input::unified_from_settings_pad(g_input.pads[i].scheme, hold.buttons, 0u);
        }
    }
    hold_display_for_pads();
    take_bound_mouse(menu_mouse);
    if (menu_wheel != 0 && !galaxy::render::native_settings_wheel(menu_wheel)) {
        galaxy::render::host_window::pointer_wheel.fetch_add(menu_wheel, std::memory_order_relaxed);
        // A notch the settings menu did not take is a binding's too (input/impulses.h).
        galaxy::input::g_binding_wheel.fetch_add(menu_wheel, std::memory_order_relaxed);
        galaxy::render::host_window::mod_wheel.fetch_add(menu_wheel, std::memory_order_relaxed);
        galaxy::render::host_window::mod_mouse_seen.store(true, std::memory_order_relaxed);
    }
    for (const auto& [key, down, repeat, position] : menu_keys) {
        // Control, Option or Command held: F2 then takes no screenshot.
        constexpr NSEventModifierFlags kModified =
            NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagCommand;
        const bool taken = down && galaxy::render::native_settings_handle_window_key(static_cast<std::uintptr_t>(key), repeat,
                                                                                    static_cast<std::uint32_t>(key), false,
                                                                                    (NSEvent.modifierFlags & kModified) != 0u);
        static galaxy::input::MenuTakenKeys s_menu_keys;
        const bool kept = s_menu_keys.keeps(static_cast<std::uint32_t>(key), repeat, taken);
        // A release always reaches the game: a key the menu took going down is not left held when the menu closes on it.
        if (!kept || !down) {
            const std::lock_guard<std::mutex> lock(g_input_mutex);
            set_key(key, position, down && !kept);
        }
    }
    @autoreleasepool {
        run_requests();
    }
}

void show_fatal(const char* message) noexcept {
    if (const std::filesystem::path data = galaxy::nebula_data_directory(); !data.empty()) {
        if (std::FILE* file = galaxy::open_path(data / "last_error.txt", "w")) {
            std::fputs(message, file);
            std::fclose(file);
        }
    }
    std::fprintf(stderr, "[fatal] %s\n", message);
    // An alert is the main thread's; from another the log and the file say it.
    if (std::this_thread::get_id() == g_main_thread && NSApp != nil) {
        @autoreleasepool {
            g_panels.fetch_add(1, std::memory_order_relaxed);
            update_cursor();
            NSAlert* const alert = [NSAlert new];
            alert.alertStyle = NSAlertStyleCritical;
            alert.messageText = @"Nebula";
            alert.informativeText = @(message);
            [NSApp activateIgnoringOtherApps:YES];
            [alert runModal];
            g_panels.fetch_sub(1, std::memory_order_relaxed);
        }
    }
}

int ask(const char* title, const char* text, const char* yes, const char* no) noexcept {
    // An alert is the main thread's.
    if (std::this_thread::get_id() != g_main_thread || NSApp == nil) {
        return -1;
    }
    @autoreleasepool {
        g_panels.fetch_add(1, std::memory_order_relaxed);
        update_cursor();
        NSAlert* const alert = [NSAlert new];
        alert.alertStyle = NSAlertStyleWarning;
        alert.messageText = @(title);
        alert.informativeText = @(text);
        [alert addButtonWithTitle:@(yes)];
        [alert addButtonWithTitle:@(no)];
        [NSApp activateIgnoringOtherApps:YES];
        const NSModalResponse response = [alert runModal];
        g_panels.fetch_sub(1, std::memory_order_relaxed);
        return response == NSAlertFirstButtonReturn ? 1 : 0;
    }
}

void set_title_screen(bool title) noexcept {
    g_title_screen.store(title, std::memory_order_relaxed);
}

void set_menu_context(bool menu) noexcept {
    g_menu_context.store(menu, std::memory_order_relaxed);
}

void set_direct_touch(bool direct) noexcept {
    g_direct_touch.store(direct, std::memory_order_relaxed);
}

bool in_background() noexcept {
    return g_background.load(std::memory_order_acquire);
}

bool take_low_memory() noexcept {
    return g_low_memory.exchange(false, std::memory_order_acq_rel);
}

// The levels with the presses since the last take (P-075). Called with g_input_mutex held.
InputState with_presses() {
    InputState state = g_input;
    state.keys.add(g_keys_pressed);
    for (std::size_t i = 0; i < kMaxPads; ++i) {
        if (state.pads[i].connected) state.pads[i].buttons |= g_pad_pressed[i];
    }
    return state;
}

InputState input_state() noexcept {
    const std::lock_guard<std::mutex> lock(g_input_mutex);
    return with_presses();
}

InputState take_input_state() noexcept {
    const std::lock_guard<std::mutex> lock(g_input_mutex);
    const InputState state = with_presses();
    g_keys_pressed = {};
    g_pad_pressed.fill(0u);
    for (PadMotion& motion : g_input.motion) {
        motion.gyro_x = motion.gyro_y = 0.0f;
        motion.touch_dx = motion.touch_dy = 0.0f;
    }
    g_input.mouse_dx = g_input.mouse_dy = 0.0f;
    return state;
}

void set_mouse_look(bool hold) noexcept {
    g_mouse_look_wanted.store(hold, std::memory_order_release);
}

void rumble(std::size_t player, std::uint32_t pad_id, float low, float high) noexcept {
    if (player < g_motors_sent.size() && g_motors.publish(player, pad_id, low, high, galaxy::steady_us())) {
        wake_pump();  // a new rumble is sent at once (run_requests), not at the pump's bound
    }
}

void pad_light(std::size_t player, std::uint32_t pad_id, const std::array<std::uint8_t, 3>& rgb) noexcept {
    const PadLight light = pad_id != 0u ? PadLight{pad_id, rgb} : PadLight{};
    {
        const std::lock_guard<std::mutex> lock(g_pad_lights_mutex);
        if (player >= g_pad_lights.size() || g_pad_lights[player] == light) {
            return;
        }
        g_pad_lights[player] = light;
    }
    wake_pump();
}

void start_thread_sampler() noexcept {}

}  // namespace galaxy::sdl

// The window as the renderer and the settings menu ask for it (host_window.h).
namespace galaxy::render::host_window {

SharedDimension backbuffer_width{0u};
SharedDimension backbuffer_height{0u};
std::atomic<bool> borderless_active{false};
std::atomic<bool> move_size_active{false};
std::atomic<bool> quit_request{false};
std::atomic<std::uint64_t> pending_resize_extent{0u};
std::atomic<bool> surface_withdrawn{false};
std::timed_mutex surface_use;
std::atomic<bool> surface_overdue{false};  // never set on Apple

namespace {

// The window, `width` x `height` points of picture, on the screen the settings name (else the main one). Main thread.
void make_window(int width, int height) {
    using namespace galaxy::sdl;
    NSScreen* const screen = chosen_screen(get_render_config().monitor.data());
    const NSSize size = content_points(screen, width, height);
    const NSRect content = NSMakeRect(0, 0, size.width, size.height);
    const NSWindowStyleMask style = kWindowStyle;
    NSWindow* const window = [[NSWindow alloc] initWithContentRect:content styleMask:style backing:NSBackingStoreBuffered defer:NO
                                                            screen:screen];
    window.releasedWhenClosed = NO;
    window.restorable = NO;  // the settings say how the game's window opens, not the last run's
    window.title = @"Nebula";
    window.contentMinSize = NSMakeSize(320, 240);
    window.collectionBehavior = NSWindowCollectionBehaviorFullScreenPrimary;
    window.acceptsMouseMovedEvents = YES;
    window.backgroundColor = NSColor.blackColor;
    window.tabbingMode = NSWindowTabbingModeDisallowed;
    NebulaView* const view = [[NebulaView alloc] initWithFrame:content];
    window.contentView = (NSView*)view;
    window.delegate = (id<NSWindowDelegate>)g_delegate;
    [window makeFirstResponder:(NSView*)view];
    centre_on(window, screen);  // in the middle of the screen's free area
    g_placed = galaxy::render::desktop_display::choice_of(get_render_config(), hidden_window_mode_enabled());
    ((NSView*)view).layer.contentsScale = pixels_per_point(window);
    g_window = window;
    g_view = view;
    g_layer.store((__bridge void*)((NSView*)view).layer, std::memory_order_release);
    update_window_size();
    g_placed_client = picture_pixels();
    // LumaCore's text requests: this window takes typed text (NebulaView, NSTextInputClient).
    {
        const std::lock_guard<std::mutex> lock(g_input_mutex);
        galaxy::luma_input::set_text_entry_available(true);
    }
    // LumaCore's pasteboard and links on Apple's systems, and the first display snapshot (services-system 4 to 6).
    galaxy::luma_system::set_platform(galaxy::luma_system::apple_platform());
    galaxy::luma_system::apple_window_changed((__bridge void*)window);
    // What the command line opened Nebula with (--import FILE, a nebula:// link), as the other hosts take it: where a
    // drop goes, with the files opened before the window was up (Nebula started by opening a .luma).
    for (std::filesystem::path& opened : galaxy::render::native_settings_take_launch_imports()) {
        g_opened_early.push_back(std::move(opened));
    }
    if (!g_opened_early.empty()) {
        galaxy::render::native_settings_files_dropped(std::move(g_opened_early));
        g_opened_early.clear();
    }
}

}  // namespace

OpenedWindow open_game_window(WindowOwner& owner, int window_width, int window_height) {
    using namespace galaxy::sdl;
    const bool hidden = hidden_window_mode_enabled();
    const auto make = [&] {
        @autoreleasepool {
            make_window(window_width, window_height);
            if (!hidden) {
                // In front and focused at once, transparent until its first picture (show_window).
                [g_window setAlphaValue:0.0];
                [g_window makeKeyAndOrderFront:nil];
                [NSApp activateIgnoringOtherApps:YES];
            }
        }
    };
    if (std::this_thread::get_id() == g_main_thread) {
        make();
    } else {
        // The renderer starts on a thread of its own: the main thread, which waits for it, runs its queue meanwhile.
        dispatch_sync(dispatch_get_main_queue(), make);
    }
    if (g_window == nil) {
        std::fprintf(stderr, "[window] the window could not be made\n");
        return {};
    }
    owner.window = (__bridge void*)g_window;
    return {(__bridge void*)g_window, false};
}

void close_game_window(WindowOwner& owner) noexcept {
    using namespace galaxy::sdl;
    owner.window = nullptr;
    g_layer.store(nullptr, std::memory_order_release);
    on_main(^{
        if (g_cursor_hidden) {
            [NSCursor unhide];
            g_cursor_hidden = false;
        }
        [g_window orderOut:nil];
        g_window.delegate = nil;
        g_window = nil;
        g_view = nil;
    });
}

void show_window(NativeWindow) noexcept {
    using namespace galaxy::sdl;
    on_main(^{
        [g_window setAlphaValue:1.0];
    });
}

bool window_unseen(NativeWindow window) noexcept {
    return window == nullptr || galaxy::sdl::g_unseen.load(std::memory_order_acquire);
}

// The display link's rate where it is known (display_clock_apple.mm), to the whole Hz; else the screen's own.
double display_refresh_hz(NativeWindow) noexcept {
    if (const double vsync = galaxy::sdl::display_refresh_hz(); vsync > 1.0) {
        return std::round(vsync);
    }
    return 0.0;
}

double display_mode_hz(NativeWindow window) noexcept {
    return display_refresh_hz(window);
}

// The screen's refresh-interval range (display_clock_apple.mm; G2.3.5).
RefreshKind system_refresh_kind(NativeWindow, double* shortest_s) noexcept {
    return galaxy::sdl::apple_refresh_kind(shortest_s);
}

void set_state_wake(void*) noexcept {}

bool vblank_grid_known(std::int64_t& vblank, std::int64_t& period) noexcept {
    return vblank_grid(nullptr, vblank, period);
}

// The display link gives the vblanks: a present's time adds nothing.
void note_present_shown(std::int64_t, bool) noexcept {}

bool vblank_grid(NativeWindow, std::int64_t& vblank, std::int64_t& period) noexcept {
    return galaxy::sdl::vsync_grid(vblank, period);
}

bool present_grid(std::int64_t& slot_ns, std::int64_t& period_ns, std::int64_t& vsync_ns, std::int64_t& now_ns) noexcept {
    return galaxy::sdl::display_grid(slot_ns, period_ns, vsync_ns, now_ns);
}

// The screens, for the settings menu's DISPLAY page: each one's pixels and fastest rate.
std::vector<SettingsMonitor> settings_monitors() {
    // The main thread's list (P-108); read afresh when the main thread asks.
    if (std::this_thread::get_id() == galaxy::sdl::g_main_thread) {
        galaxy::sdl::read_screens();
    }
    std::vector<galaxy::sdl::ScreenFacts> screens;
    {
        const std::lock_guard<std::mutex> lock(galaxy::sdl::g_screens_mutex);
        screens = galaxy::sdl::g_screens;
    }
    std::vector<SettingsMonitor> monitors;
    bool first = true;
    for (const galaxy::sdl::ScreenFacts& screen : screens) {
        SettingsMonitor monitor;
        monitor.id = screen.id;
        monitor.name = screen.name;
        monitor.width = screen.width;
        monitor.height = screen.height;
        monitor.refresh_hz = screen.refresh_hz;
        monitor.max_client_width = static_cast<int>(monitor.width);
        monitor.max_client_height = static_cast<int>(monitor.height);
        monitor.primary = first;
        monitor.resolutions.emplace_back(monitor.width, monitor.height);
        monitors.push_back(std::move(monitor));
        first = false;
    }
    if (monitors.empty()) {
        const galaxy::sdl::InputState state = galaxy::sdl::input_state();
        SettingsMonitor monitor;
        monitor.id = "display";
        monitor.name = "Display";
        monitor.width = static_cast<unsigned>(state.window_width);
        monitor.height = static_cast<unsigned>(state.window_height);
        monitor.primary = true;
        monitor.resolutions.emplace_back(monitor.width, monitor.height);
        monitors.push_back(std::move(monitor));
    }
    return monitors;
}

bool window_modal_active() noexcept {
    return galaxy::sdl::g_panels.load(std::memory_order_relaxed) != 0;
}

void resize_window_client(unsigned width, unsigned height) noexcept {
    using namespace galaxy::sdl;
    on_main(^{
        if (g_window != nil && g_view != nil) {
            const CGFloat scale = pixels_per_point(g_window);
            [g_window setContentSize:NSMakeSize(static_cast<CGFloat>(width) / scale, static_cast<CGFloat>(height) / scale)];
        }
    });
}

// The system's open panel, answered on the main thread.
void pick_files(FilePick kind, std::function<void(galaxy::PickedFiles)> done) {
    using namespace galaxy::sdl;
    auto shared = std::make_shared<std::function<void(galaxy::PickedFiles)>>(std::move(done));
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            NSOpenPanel* const panel = [NSOpenPanel openPanel];
            panel.allowsMultipleSelection = YES;
            panel.canChooseDirectories = kind == FilePick::ModFolders;
            panel.canChooseFiles = kind != FilePick::ModFolders;
            panel.allowsMultipleSelection = kind != FilePick::Saves;
            panel.message = kind == FilePick::Miis         ? said("Choose Mii files")
                            : kind == FilePick::ModFolders ? said("Choose mod folders")
                            : kind == FilePick::Saves      ? said("Choose a save to import")
                                                           : said("Choose mods or texture packs");
            g_panels.fetch_add(1, std::memory_order_relaxed);
            update_cursor();
            const auto finished = ^(NSModalResponse result) {
                std::vector<std::filesystem::path> chosen;
                if (result == NSModalResponseOK) {
                    for (NSURL* url in panel.URLs) {
                        if (url.fileSystemRepresentation != nullptr) {
                            chosen.emplace_back(url.fileSystemRepresentation);
                        }
                    }
                }
                g_panels.fetch_sub(1, std::memory_order_relaxed);
                (*shared)(std::move(chosen));
            };
            if (g_window != nil) {
                [panel beginSheetModalForWindow:g_window completionHandler:finished];
            } else {
                [panel beginWithCompletionHandler:finished];
            }
        }
    });
}

// The system's save panel, answered on the main thread; the file is copied where the player chose.
void save_copy(const std::filesystem::path& file, SaveKind kind, std::function<void(SaveCopy)> done) {
    using namespace galaxy::sdl;
    auto shared = std::make_shared<std::function<void(SaveCopy)>>(std::move(done));
    const std::filesystem::path source = file;
    const std::string name = galaxy::path_text(file.filename());
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            NSSavePanel* const panel = [NSSavePanel savePanel];
            panel.nameFieldStringValue = @(name.c_str());
            panel.message = said(kind == SaveKind::Modpack ? "Export modpack" : "Export saves");
            g_panels.fetch_add(1, std::memory_order_relaxed);
            update_cursor();
            const auto finished = ^(NSModalResponse result) {
                SaveCopy outcome = SaveCopy::Cancelled;
                if (result == NSModalResponseOK && panel.URL.fileSystemRepresentation != nullptr) {
                    std::error_code error;
                    std::filesystem::copy_file(source, std::filesystem::path(panel.URL.fileSystemRepresentation),
                                               std::filesystem::copy_options::overwrite_existing, error);
                    outcome = error ? SaveCopy::Failed : SaveCopy::Saved;
                }
                g_panels.fetch_sub(1, std::memory_order_relaxed);
                (*shared)(outcome);
            };
            if (g_window != nil) {
                [panel beginSheetModalForWindow:g_window completionHandler:finished];
            } else {
                [panel beginWithCompletionHandler:finished];
            }
        }
    });
}

// The Finder at the folder (made first, as on Windows).
void open_folder(const std::filesystem::path& folder) {
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    const std::string path = galaxy::path_text(std::filesystem::absolute(folder, error));
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:@(path.c_str()) isDirectory:YES]];
        }
    });
}

bool folders_open() noexcept {
    return true;
}

// The other systems' vendor upscalers and frame generation are not here: MetalFX is the system's own (always there).
UpscalerCaps upscaler_caps() noexcept {
    return UpscalerCaps{};
}

unsigned dlss_min_width(unsigned, unsigned, unsigned) noexcept {
    return 0u;
}

bool dlss_files_present() {
    return false;
}

bool dlss_rr_files_present() {
    return false;
}

bool frame_generation_files_present() {
    return false;
}

bool xess_files_present() {
    return false;
}

unsigned vendor_megabytes(unsigned) {
    return 0u;
}

unsigned vendor_missing_megabytes(unsigned) {
    return 0u;
}

bool start_vendor_install(unsigned) {
    return false;
}

void cancel_vendor_install() {}

VendorInstall poll_vendor_install(unsigned& percent) {
    percent = 0u;
    return VendorInstall::Failed;
}

void fetch_vendor_license(unsigned) {}

VendorLicense vendor_license(std::string&) {
    return VendorLicense::Failed;
}

namespace {
std::atomic<int> restart_request{0};  // restart_wanted: 0 none, else a Restart's value
}  // namespace

// The game ends as for Quit, and the host starts it again as it leaves (host_main finish_and_exit: an exec of this
// executable), with the arguments of the start `kind` asks for.
bool restart_game(Restart kind) {
    restart_request.store(static_cast<int>(kind), std::memory_order_release);
    quit_request.store(true, std::memory_order_release);
    return true;
}

int restart_wanted() noexcept {
    return restart_request.load(std::memory_order_acquire);
}

bool can_restart() noexcept {
    return true;
}

void quit_game() noexcept {
    quit_request.store(true, std::memory_order_release);
}

void* metal_layer(NativeWindow) {
    return galaxy::sdl::g_layer.load(std::memory_order_acquire);
}

float metal_edr_headroom() noexcept {
    return galaxy::sdl::g_edr_headroom.load(std::memory_order_acquire);
}

void metal_link_layer(void* layer) noexcept {
    galaxy::sdl::metal_link_layer(layer);
}

bool metal_link_drawable(void*& drawable, double& shown_at, std::int64_t wait_ns) noexcept {
    return galaxy::sdl::metal_link_drawable(drawable, shown_at, wait_ns);
}
void metal_link_give_back(void* drawable, double shown_at) noexcept {
    galaxy::sdl::metal_link_give_back(drawable, shown_at);
}

bool metal_link_runs() noexcept {
    return galaxy::sdl::metal_link_runs();
}

void set_display_fills(bool fills) noexcept {
    galaxy::sdl::set_display_fills(fills);
}

}  // namespace galaxy::render::host_window

// The window functions the host and the backend call (render_api.h).
namespace galaxy::render {

HostClientExtent current_host_client_extent() noexcept {
    const galaxy::sdl::InputState state = galaxy::sdl::input_state();
    return {state.window_width, state.window_height};
}

HostPointerState poll_host_pointer_state() noexcept {
    const galaxy::sdl::InputState state = galaxy::sdl::input_state();
    HostPointerState pointer{};
    pointer.window_focused = state.window_focused;
    pointer.inside_client = state.mouse_inside;
    pointer.absolute_valid = state.mouse_pointer;
    pointer.left_button = (state.keys.mouse & 1u) != 0u;
    pointer.right_button = (state.keys.mouse & 2u) != 0u;
    pointer.client_x = static_cast<int>(state.finger_x);
    pointer.client_y = static_cast<int>(state.finger_y);
    pointer.client_width = state.window_width;
    pointer.client_height = state.window_height;
    pointer.absolute_acquired_ms = state.finger_ms;
    return pointer;
}

host::HostPointerTransitionPoll poll_host_pointer_transition(std::uint64_t) noexcept {
    return {};
}

void native_settings_post_key(std::uintptr_t virtual_key) noexcept {
    {
        const std::lock_guard<std::mutex> lock(galaxy::sdl::g_menu_keys_mutex);
        galaxy::sdl::g_menu_keys.push_back(virtual_key);
    }
    galaxy::sdl::wake_pump();
}

void native_settings_post_keyboard_key(std::uintptr_t virtual_key) noexcept {
    {
        const std::lock_guard<std::mutex> lock(galaxy::sdl::g_menu_keys_mutex);
        galaxy::sdl::g_menu_keys.push_back(virtual_key | kMenuKeyKeyboard);
    }
    galaxy::sdl::wake_pump();
}

}  // namespace galaxy::render

namespace galaxy::host {

// What the settings menu's CONTROLS page asks of the host.
std::size_t connected_controllers(std::span<input::ControllerInfo> out) noexcept {
    const galaxy::sdl::InputState state = galaxy::sdl::input_state();
    std::size_t count = 0u;
    for (std::size_t i = 0; i < galaxy::sdl::kMaxPads && count < out.size(); ++i) {
        if (state.pads[i].connected) {
            input::ControllerInfo info;
            info.scheme = state.pads[i].scheme;
            info.slot = static_cast<std::uint8_t>(i);
            info.icons = state.pad_icons[i];
            info.battery = state.pad_batteries[i];
            // The kind's name in the player's language (a view of a static string ended by a 0).
            info.model = galaxy::host_text(state.pads[i].scheme == input::ControlScheme::PlayStation ? "PlayStation controller"
                                           : state.pads[i].scheme == input::ControlScheme::SwitchPro  ? "Switch controller"
                                                                                                      : "Game controller")
                             .data();
            info.gyro = state.motion[i].has_gyro;
            info.sensors = state.motion[i].has_gyro || state.motion[i].has_accel;
            info.touch = state.motion[i].has_touch;
            out[count++] = info;
        }
    }
    return count;
}

std::optional<input::DeviceKey> last_input_device() noexcept {
    const std::uint32_t last = galaxy::sdl::g_last_input.load(std::memory_order_relaxed);
    if (last == galaxy::sdl::kLastKeyboard) {
        return input::DeviceKey{input::ControlScheme::Keyboard, input::kKeyboardSlot};
    }
    if (last >= galaxy::sdl::kLastPad) {
        return input::DeviceKey{static_cast<input::ControlScheme>(last - galaxy::sdl::kLastPad),
                                galaxy::sdl::g_last_pad_slot.load(std::memory_order_relaxed)};
    }
    return std::nullopt;
}

void arm_controller_binding_capture(input::ControlScheme scheme, std::uint32_t slot) noexcept {
    const std::lock_guard<std::mutex> lock(galaxy::sdl::g_input_mutex);
    galaxy::sdl::g_binding_wait.arm(input::DeviceKey{scheme, slot});
}

void cancel_controller_binding_capture() noexcept {
    const std::lock_guard<std::mutex> lock(galaxy::sdl::g_input_mutex);
    galaxy::sdl::g_binding_wait.cancel();
}

std::optional<input::InputSource> take_controller_binding_capture() noexcept {
    const std::lock_guard<std::mutex> lock(galaxy::sdl::g_input_mutex);
    return galaxy::sdl::g_binding_wait.take();
}

// The style Auto shows now (button_icons sets it, the settings menu reads it).
std::atomic<input::ButtonIconStyle> g_auto_icon_style{input::ButtonIconStyle::Game};

input::ButtonIconStyle button_icons_auto_style() noexcept {
    return g_auto_icon_style.load(std::memory_order_relaxed);
}

void note_keyboard_input() noexcept {
    galaxy::sdl::g_last_input.store(galaxy::sdl::kLastKeyboard, std::memory_order_relaxed);
}

// The host's virtual keys are physical places (virtual_key: a letter key is the letter at its place on a US keyboard),
// as SDL's are, so a letter place is its own key.
char16_t key_character(input::InputSource source) noexcept {
    // A Key binding of a letter names the layout's letter already (logical_key_of); everything else names a place.
    if (source.kind == input::SourceKind::Key && source.code >= 'A' && source.code <= 'Z') return source.code;
    return galaxy::sdl::g_key_characters[source.code].load(std::memory_order_relaxed);
}

bool key_opens_home(std::uintptr_t virtual_key) noexcept {
    if (virtual_key == 0u || virtual_key > 0xFFu) return false;
    const input::BindingTable keys = input::key_position_labels(
        input::get_controls_config().table(input::ControlScheme::Keyboard), input::KeyPositionMap{});
    return input::bindings_take_key(keys[input::GameInput::Home], static_cast<std::uint8_t>(virtual_key));
}

namespace {
std::atomic<bool> g_input_missing_shown{false};
}  // namespace

void set_input_missing_shown(bool shown) noexcept {
    g_input_missing_shown.store(shown, std::memory_order_relaxed);
}

bool input_missing_shown() noexcept {
    return g_input_missing_shown.load(std::memory_order_relaxed);
}

void real_wiimote_taken(bool) noexcept {}

// A Mac has no on-screen controls: a keyboard, a mouse or a controller plays.
void arrange_touch_controls() noexcept {}

bool touch_arranging() noexcept {
    return false;
}

void finish_arranging_touch_controls(bool) noexcept {}

void reset_arranged_touch_controls() noexcept {}

void input_mode_changed() noexcept {}

bool touch_controls_present() noexcept {
    return false;
}

TouchControlsSettings touch_controls_settings() noexcept {
    return {};
}

void set_touch_controls_settings(const TouchControlsSettings&) noexcept {}

void reset_touch_controls_places() noexcept {}

// The picture's width in points, as the system counts a window.
unsigned window_width_dp() noexcept {
    const galaxy::sdl::InputState state = galaxy::sdl::input_state();
    const unsigned pixels = static_cast<unsigned>(std::max(state.window_width, 0));
    const unsigned backing = galaxy::render::host_window::backbuffer_width;
    (void)backing;
    // Two pixels a point on a Retina display: the layer's scale is the window's.
    CAMetalLayer* const layer = (__bridge CAMetalLayer*)galaxy::sdl::g_layer.load(std::memory_order_acquire);
    const double scale = layer != nil && layer.contentsScale > 0.0 ? layer.contentsScale : 1.0;
    return static_cast<unsigned>(static_cast<double>(pixels) / scale);
}

bool keyboard_or_mouse_attached() noexcept {
    return true;
}

// Asked only once a mouse or trackpad moved the pointer (InputState::mouse_pointer).
bool mouse_attached() noexcept {
    return true;
}

JoyConStatus joycon_status() noexcept {
    return {};
}

void set_joycon_pairing(bool) noexcept {}

// The game's button icons (the Windows host's rules): the ButtonIcons setting; Auto's the keyboard's after a key or
// mouse button, and from the start while nothing has given input yet (a Mac has its keyboard at hand), always in the
// keyboard and mouse input mode, never in the controller one; a controller's family after its input while it stays
// attached.
input::ButtonIconSpec button_icons(bool menu) noexcept {
    using input::ButtonIconStyle;
    using input::ControlScheme;
    const std::uint32_t last = galaxy::sdl::g_last_input.load(std::memory_order_relaxed);
    const std::optional<ControlScheme> pad =
        last >= galaxy::sdl::kLastPad ? std::optional<ControlScheme>(static_cast<ControlScheme>(last - galaxy::sdl::kLastPad))
                                      : std::nullopt;
    const RuntimeInputMode mode = get_runtime_settings().input_mode;
    const input::LastInput kind = last == galaxy::sdl::kLastKeyboard ? input::LastInput::Keyboard
                                  : pad.has_value()                  ? input::LastInput::Pad
                                                                     : input::LastInput::None;
    ButtonIconStyle style = input::auto_icon_style(kind, pad, true, mode == RuntimeInputMode::KeyboardMouse,
                                                   mode == RuntimeInputMode::Controller);
    g_auto_icon_style.store(style, std::memory_order_relaxed);
    switch (get_runtime_settings().button_icons) {
    case ButtonIcons::Auto: break;
    case ButtonIcons::Game: style = ButtonIconStyle::Game; break;
    case ButtonIcons::Xbox: style = ButtonIconStyle::Xbox; break;
    case ButtonIcons::Nintendo: style = ButtonIconStyle::Nintendo; break;
    case ButtonIcons::PlayStation: style = ButtonIconStyle::PlayStation; break;
    case ButtonIcons::Keyboard: style = ButtonIconStyle::Keyboard; break;
    }
    // The bindings of the controller in use; a style chosen without one takes its own family's.
    const ControlScheme scheme = style == ButtonIconStyle::Keyboard      ? ControlScheme::Keyboard
                                 : pad.has_value()                       ? *pad
                                 : style == ButtonIconStyle::Nintendo    ? ControlScheme::SwitchPro
                                 : style == ButtonIconStyle::PlayStation ? ControlScheme::PlayStation
                                                                         : ControlScheme::Xbox;
    // The game's thread asks each frame: worked out again only when the bindings, the style, the controller or the
    // context change.
    static std::uint64_t s_generation = ~std::uint64_t{0};
    static ButtonIconStyle s_style = ButtonIconStyle::Game;
    static ControlScheme s_scheme = ControlScheme::Keyboard;
    static input::ButtonIconModel s_model = input::ButtonIconModel::Standard;
    static bool s_menu = false;
    static input::ButtonIconSpec s_spec;
    const input::ButtonIconModel model =
        pad.has_value() ? static_cast<input::ButtonIconModel>(galaxy::sdl::g_last_pad_icons.load(std::memory_order_relaxed))
                        : input::ButtonIconModel::Standard;
    const std::uint64_t generation = input::controls_config_generation();
    if (generation != s_generation || style != s_style || scheme != s_scheme || model != s_model || menu != s_menu) {
        s_generation = generation;
        s_style = style;
        s_scheme = scheme;
        s_model = model;
        s_menu = menu;
        s_spec = input::button_icon_spec(style, input::get_controls_config().table(scheme), menu, model);
    }
    return s_spec;
}

}  // namespace galaxy::host

#if !defined(NEBULA_MOD_IMPORT)
// A build without the importer: mods come in through the app there.
namespace galaxy::mods {

bool is_mod_archive(const std::filesystem::path&) {
    return false;
}

ImportResult import_mod(const std::filesystem::path&, const std::filesystem::path&, const std::function<void(const ImportProgress&)>&,
                        const std::atomic<bool>*) {
    ImportResult result;
    result.message = "MODS ARE ADDED FROM THE APP ON THIS SYSTEM";
    return result;
}

}  // namespace galaxy::mods
#endif
