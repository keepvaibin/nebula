// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The native game's host services on SDL3 platforms (native_host.h, native_audio.h): the game's sound through SDL's
// audio stream, player 1's input from the on-screen controls, the finger on the picture, keys and gamepads (through the
// shared live controls, as on Windows), vibration, and the device data the game reads.

#include "galaxy/render_api.h"
#include "sdl_host.h"
#include "co_star_mouse_sdl.h"
#include "input_mode_sdl.h"
#include "rumble_level_sdl.h"

#include "galaxy/content_viewport.h"
#include "galaxy/input/co_star.h"
#include "galaxy/input/device_motion.h"
#include "galaxy/input/extension_devices.h"
#include "galaxy/input/haptics_bus.h"
#include "galaxy/input/host_input.h"
#include "galaxy/input/live_controls_engine.h"
#include "galaxy/input/impulses.h"
#include "galaxy/input/stick_shape.h"
#include "galaxy/input_bindings.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/audio_mixer.h"
#include "galaxy/native_audio.h"
#include "galaxy/game_paths.h"
#include "galaxy/native_input.h"
#include "galaxy/platform_time.h"
#include "galaxy/pointer_control.h"
#include "galaxy/runtime_settings.h"
#include "galaxy/tilt.h"

#include <luma_input.h>
#if !defined(NEBULA_HOST_NATIVE_APPLE)
#include <SDL3/SDL.h>
#endif
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <span>
#include <sstream>
#include <vector>

namespace galaxy::host {
namespace {

namespace in = galaxy::input;

// The finger's pointer stays where it was lifted this long, so the cursor does not blink between touches.
constexpr std::uint64_t kTouchPointerHoldMs = 1500;
// A tap in a menu is A, counted in the game's frames so it lands at any frame rate: the game takes A on what the pointer
// is over, which it finds some frames after the pointer arrives (InputPointer wants five valid samples, then the menu
// its hover), and reads the remote once a frame.
constexpr std::uint64_t kTapHoverFrames = 8;
constexpr std::uint64_t kTapPressFrames = 3;
// An on-screen button's press reaches the game for at least this many of its frames, however quick the finger.
constexpr std::uint64_t kTouchPressFrames = 3;
// The game's star pointer mode while the pointer is on something A grabs (StarPointerMode_BlueStarReady).
constexpr std::int32_t kStarPointerModeBlueStarReady = 21;
// Targets the game stopped reporting are gone after this long; input comes more often than the game's frames.
constexpr std::uint64_t kTouchTargetHoldMs = 100;
// After a finger lands on a target the game has this long to say that the pointer is on it (InputPointer's five, a nerve or two).
constexpr std::uint64_t kGrabArmFrames = 30;
// Around a target a finger still lands on it, in density-independent units: a fingertip hides more than the target.
constexpr float kTouchTargetPadDp = 24.0f;
// The game's star pointer mode on the title (StarPointerMode_Title): its prompt asks for A and B, so the controls stay.
constexpr std::int32_t kStarPointerModeTitle = 4;

const in::ControlsConfig& live_controls() {
#if defined(__ANDROID__)
    // With the device lending its sensors, the borrower's family plays by them (device_motion.h).
    const int lent = in::g_lent_scheme.load(std::memory_order_relaxed);
#else
    constexpr int lent = -1;
#endif
    static int was_lent = lent;
    static in::ControlsConfig config = in::device_motion_controls(lent, in::get_controls_config());
    static std::uint64_t generation = in::controls_config_generation();
    if (const std::uint64_t now = in::controls_config_generation(); now != generation || lent != was_lent) {
        config = in::device_motion_controls(lent, in::get_controls_config());
        generation = now;
        was_lent = lent;
    }
    return config;
}

// The on-screen controls as the bindings' output.
in::LogicalInput touch_logic(const sdl::InputState& state) {
    in::LogicalInput logic{};
    const auto press = [&logic](in::GameInput target) { logic.pressed |= in::game_input_bit(target); };
    const std::uint32_t b = state.touch_buttons;
    if (b & sdl::kTouchA) press(in::GameInput::A);
    if (b & sdl::kTouchB) press(in::GameInput::B);
    if (b & sdl::kTouchZ) press(in::GameInput::Z);
    if (b & sdl::kTouchC) press(in::GameInput::C);
    if (b & sdl::kTouchShake) press(in::GameInput::Shake);
    if (b & sdl::kTouchMinus) press(in::GameInput::Minus);
    if (b & sdl::kTouchPlus) press(in::GameInput::Plus);
    if (b & sdl::kTouchHome) press(in::GameInput::Home);
    if (b & sdl::kTouchOne) press(in::GameInput::One);
    if (b & sdl::kTouchTwo) press(in::GameInput::Two);
    if (b & sdl::kTouchUp) press(in::GameInput::DpadUp);
    if (b & sdl::kTouchDown) press(in::GameInput::DpadDown);
    if (b & sdl::kTouchLeft) press(in::GameInput::DpadLeft);
    if (b & sdl::kTouchRight) press(in::GameInput::DpadRight);
    logic.stick_x = state.touch_stick_x;
    logic.stick_y = state.touch_stick_y;
    return logic;
}

// A first-person look's motion at controller read `read` (below), worked out only when the controls ask (M-069).
controls::LookSample look_sample(const sdl::InputState& state, std::uint64_t read);

// The shared live controls' window services: the finger (or the mouse) is the absolute pointer, as the mouse is on
// Windows; nothing is injected.
class SdlControlsHost final : public controls::LiveControlsHost {
public:
    SdlControlsHost(const controls::PointerSample& finger, const sdl::InputState& state, std::uint64_t read,
                    std::uint64_t now_ms, std::uint64_t now_us)
        : finger_(finger), state_(state), read_(read), now_ms_(now_ms), now_us_(now_us) {}
    std::uint64_t now_ms() override { return now_ms_; }
    std::uint64_t now_us() override { return now_us_; }
    bool injected(bool) override { return false; }
    controls::PointerSample pointer(bool, bool) override { return finger_; }
    in::NativeMousePointerProjection cursor() override { return {}; }
    controls::LookSample look() override { return look_sample(state_, read_); }
    PresentCursor present_cursor() override { return &::galaxy::host::present_cursor; }
    PresentCursor present_gyro() override { return &::galaxy::host::present_gyro; }
    PresentFinger present_finger() override { return &::galaxy::host::menu_finger; }

private:
    controls::PointerSample finger_;
    const sdl::InputState& state_;
    std::uint64_t read_;
    std::uint64_t now_ms_;
    std::uint64_t now_us_;
};

// A point in window pixels as the pointer (-1..1 across the picture, y down), through the rectangle the picture was last drawn in.
// A circle on the picture: x, y as the pointer's (-1..1, down positive); the radius in the picture's heights.
struct TouchTarget {
    float x = 0.0f;
    float y = 0.0f;
    float radius = 0.0f;
};

// As many as the game names (P-192: 32, the rest dropped); the two lists swap at each handoff, so their room is kept.
struct TouchTargets {
    std::vector<TouchTarget> list;
};

// Filled by the game during its frame; the next input after it hands it to `g_touch_targets`, for the UI thread too.
TouchTargets g_touch_targets_coming;
TouchTargets g_touch_targets;
std::uint64_t g_touch_targets_ms = 0;
std::mutex g_touch_targets_mutex;
// The game's corner buttons' lowest edge (0..4095 down the picture; kNoCornerButtons: none), as the targets: filled
// during the game's frame, handed over by the next input, gone when the game stops saying.
constexpr std::uint32_t kNoCornerButtons = ~0u;
std::uint32_t g_corner_foot_coming = kNoCornerButtons;
std::uint32_t g_corner_foot = kNoCornerButtons;
std::uint64_t g_corner_foot_ms = 0;
std::atomic<unsigned> g_touch_pointer_state{0u};

bool project_window_point(const sdl::InputState& state, float x, float y, float& out_x, float& out_y) {
    const auto content = galaxy::g_presentation_content.read();
    if (!content || content->surface_width != state.window_width || content->surface_height != state.window_height) {
        return false;
    }
    const in::NativeMousePointerProjection projection = in::project_native_mouse_pointer({
        state.window_focused, true, true, static_cast<int>(x), static_cast<int>(y), state.window_width,
        state.window_height, content->viewport, x - std::trunc(x), y - std::trunc(y)});
    if (!projection.visible) {
        return false;
    }
    out_x = projection.x;
    out_y = projection.y;
    return true;
}

// The mouse's own motion while the window holds it, and a finger's travel on the picture (a phone; pointer units, y
// down) while it is down and no mouse points. A finger's travel counts from the last read that asked: after reads that
// did not (no look), it starts again where the finger is, so a look turned on never turns by the travel before it.
controls::LookSample look_sample(const sdl::InputState& state, std::uint64_t read) {
    static bool s_look_finger = false;
    static float s_look_finger_x = 0.0f;
    static float s_look_finger_y = 0.0f;
    static std::uint64_t s_last_read = 0;
    if (read != s_last_read + 1u) s_look_finger = false;
    s_last_read = read;
    controls::LookSample look{};
    look.mouse_x = state.mouse_dx;
    look.mouse_y = state.mouse_dy;
    float fx = 0.0f;
    float fy = 0.0f;
    const bool down = state.finger_down && !state.mouse_pointer &&
                      project_window_point(state, state.finger_x, state.finger_y, fx, fy);
    if (down && s_look_finger) {
        look.finger_x = fx - s_look_finger_x;
        look.finger_y = fy - s_look_finger_y;
    }
    s_look_finger = down;
    s_look_finger_x = fx;
    s_look_finger_y = fy;
    return look;
}

// Each player's gamepad (SDL id; 0: none) and its vibration strength, a percent (rumble.h; rumble_level_sdl.h): the one
// player 1 used last, the co-star's, input.seats' two more.
struct RumblePad {
    std::uint32_t pad = 0;
    std::uint8_t percent = 0;
};
std::array<RumblePad, controls::kSeatPlayers> g_rumble_pads{};
bool g_co_star_plays = false;  // the second is the co-star's, at the game's own level

// The target a finger at window pixels x, y lands on, the closest of them.
bool touch_target_under(const sdl::InputState& state, float x, float y, TouchTarget& out) {
    float point_x = 0.0f;
    float point_y = 0.0f;
    const auto content = galaxy::g_presentation_content.read();
    if (!content || !project_window_point(state, x, y, point_x, point_y)) {
        return false;
    }
    const float half_width = static_cast<float>(content->viewport.width) * 0.5f;
    const float half_height = static_cast<float>(content->viewport.height) * 0.5f;
    const unsigned width_dp = window_width_dp();
    const float pad = width_dp != 0u ? kTouchTargetPadDp * static_cast<float>(state.window_width) / static_cast<float>(width_dp)
                                     : half_height * 0.1f;
    float best = -1.0f;
    std::lock_guard<std::mutex> lock(g_touch_targets_mutex);
    for (std::size_t i = 0; i < g_touch_targets.list.size(); ++i) {
        const TouchTarget& target = g_touch_targets.list[i];
        const float distance = std::hypot((point_x - target.x) * half_width, (point_y - target.y) * half_height);
        const float reach = target.radius * half_height * 2.0f + pad;
        if (distance <= reach && (best < 0.0f || distance < best)) {
            best = distance;
            out = target;
        }
    }
    return best >= 0.0f;
}

}  // namespace

unsigned touch_pointer_state() noexcept {
    return g_touch_pointer_state.load(std::memory_order_relaxed);
}

void note_touch_target(std::uint32_t circle) noexcept {
    std::lock_guard<std::mutex> lock(g_touch_targets_mutex);
    TouchTarget target;
    target.x = static_cast<float>(circle & 0xfffu) / 4095.0f * 2.0f - 1.0f;
    target.y = static_cast<float>((circle >> 12u) & 0xfffu) / 4095.0f * 2.0f - 1.0f;
    target.radius = static_cast<float>(circle >> 24u) / 255.0f;
    g_touch_targets_coming.list.push_back(target);
}

bool touch_target_at(float x, float y) noexcept {
    TouchTarget target;
    return touch_target_under(sdl::input_state(), x, y, target);
}

// The pointer drawn at the picture's moment (G2.6, host_input.h): the mouse's place now, as the controls' sample maps it
// onto the picture; none off the picture or the window.
bool present_cursor(float& x, float& y) noexcept {
    const sdl::InputState state = sdl::input_state();
    if (!state.mouse_pointer || !state.mouse_inside) {
        return false;
    }
    const auto content = galaxy::g_presentation_content.read();
    if (!content || content->surface_width != state.window_width || content->surface_height != state.window_height ||
        content->viewport.width <= 1 || content->viewport.height <= 1) {
        return false;
    }
    const galaxy::input::NativeMousePointerProjection projected = galaxy::input::project_native_mouse_pointer({
        true, true, true, static_cast<int>(state.finger_x), static_cast<int>(state.finger_y), state.window_width,
        state.window_height, content->viewport, state.finger_x - std::trunc(state.finger_x),
        state.finger_y - std::trunc(state.finger_y)});
    if (!projected.visible) {
        return false;
    }
    x = projected.x;
    y = projected.y;
    return true;
}

// The pads' gyro turns since the controls last took them (InputState::motion), read without taking them.
bool present_gyro(float& x, float& y) noexcept {
    const sdl::InputState state = sdl::input_state();
    bool any = false;
    x = 0.0f;
    y = 0.0f;
    // The phone's own gyroscope pointing (it moves only while that setting is on).
    if (state.device_motion.imu_live) {
        x += state.device_motion.gyro_x;
        y += state.device_motion.gyro_y;
        any = state.device_motion.gyro_x != 0.0f || state.device_motion.gyro_y != 0.0f;
    }
    for (const sdl::PadMotion& motion : state.motion) {
        if (motion.imu_live) {
            x += motion.gyro_x;
            y += motion.gyro_y;
            any = true;
        }
    }
    return any;
}

// The finger mapped onto the picture as project_native_mouse_pointer maps it, but neither clamped nor dropped outside:
// a drag that leaves the picture's edge still moves what it holds. The slop where the system gives none: Android's
// default, 8 density-independent units.
bool menu_finger(MenuFinger& out) noexcept {
    const sdl::InputState state = sdl::input_state();
    if (state.mouse_pointer || state.finger_touches == 0u) {
        return false;
    }
    const auto content = galaxy::g_presentation_content.read();
    if (!content || content->surface_width != state.window_width || content->surface_height != state.window_height ||
        content->viewport.width <= 1 || content->viewport.height <= 1) {
        return false;
    }
    const float left = static_cast<float>(content->viewport.left);
    const float top = static_cast<float>(content->viewport.top);
    const float per_x = 2.0f / static_cast<float>(content->viewport.width - 1);
    const float per_y = 2.0f / static_cast<float>(content->viewport.height - 1);
    float slop = state.touch_slop_px;
    if (slop <= 0.0f) {
        const unsigned dp = window_width_dp();
        slop = dp != 0u ? 8.0f * static_cast<float>(state.window_width) / static_cast<float>(dp) : 8.0f;
    }
    out.touch = state.finger_touches;
    out.down = state.finger_down;
    out.moved = state.finger_travel_px > slop;
    out.x = (state.finger_x - left) * per_x - 1.0f;
    out.y = (state.finger_y - top) * per_y - 1.0f;
    out.land_x = (state.finger_land_x - left) * per_x - 1.0f;
    out.land_y = (state.finger_land_y - top) * per_y - 1.0f;
    out.vx = state.finger_vx * per_x;
    out.vy = state.finger_vy * per_y;
    return true;
}

void note_corner_buttons(std::uint32_t foot) noexcept {
    std::lock_guard<std::mutex> lock(g_touch_targets_mutex);
    const std::uint32_t value = foot > 4095u ? 4095u : foot;
    if (g_corner_foot_coming == kNoCornerButtons || value > g_corner_foot_coming) {
        g_corner_foot_coming = value;
    }
}

float corner_buttons_foot() noexcept {
    std::uint32_t foot = kNoCornerButtons;
    {
        std::lock_guard<std::mutex> lock(g_touch_targets_mutex);
        foot = g_corner_foot;
    }
    const auto content = galaxy::g_presentation_content.read();
    if (foot == kNoCornerButtons || !content || content->viewport.height <= 0) {
        return -1.0f;
    }
    return static_cast<float>(content->viewport.top) +
           static_cast<float>(foot) / 4095.0f * static_cast<float>(content->viewport.height);
}

in::PlayerInput native_game_input(std::uint64_t frame, std::int32_t star_pointer_mode, std::uint8_t tilt_section) {
    // A menu that takes the screen takes the keys and pads on the window thread. The game draws it under its own
    // pointer, so the finger and the mouse still reach the game, as the mouse does on Windows.
    const bool captured = galaxy::render::native_window_input_captured();
    const in::PlayContext context = captured ? in::PlayContext::Menu
        : star_pointer_mode >= 0 && static_cast<std::uint32_t>(star_pointer_mode) < in::kStarPointerModeCount
        ? in::play_context_from_star_pointer_mode(static_cast<std::uint32_t>(star_pointer_mode))
        : in::PlayContext::Play;
    sdl::set_menu_context(context == in::PlayContext::Menu && (captured || star_pointer_mode != kStarPointerModeTitle));
    sdl::set_title_screen(star_pointer_mode == kStarPointerModeTitle);
    sdl::set_direct_touch(captured);
    const in::FingerUse finger_on = in::finger_use(captured, star_pointer_mode);
    const in::tilt::Section section = in::tilt::section_of(tilt_section);
    sdl::InputState state = sdl::take_input_state();
    {
        std::lock_guard<std::mutex> lock(g_touch_targets_mutex);
        const std::uint64_t now_ms = galaxy::steady_ms();
        if (!g_touch_targets_coming.list.empty()) {
            g_touch_targets.list.swap(g_touch_targets_coming.list);
            g_touch_targets_coming.list.clear();
            g_touch_targets_ms = now_ms;
        } else if (now_ms - g_touch_targets_ms > kTouchTargetHoldMs) {
            g_touch_targets.list.clear();
        }
        if (g_corner_foot_coming != kNoCornerButtons) {
            g_corner_foot = g_corner_foot_coming;
            g_corner_foot_coming = kNoCornerButtons;
            g_corner_foot_ms = now_ms;
        } else if (now_ms - g_corner_foot_ms > kTouchTargetHoldMs) {
            g_corner_foot = kNoCornerButtons;
        }
    }
    static std::array<std::uint64_t, 32> s_touch_press_end{};
    for (std::uint32_t bit = 0; bit < s_touch_press_end.size(); ++bit) {
        if (captured) {
            s_touch_press_end[bit] = 0u;  // a press that opened the menu does not outlast it
        } else if ((state.touch_buttons & (1u << bit)) != 0u) {
            if (s_touch_press_end[bit] <= frame) {
                s_touch_press_end[bit] = frame + kTouchPressFrames;
            }
        } else if (frame < s_touch_press_end[bit]) {
            state.touch_buttons |= 1u << bit;
        }
    }
    // A finger landing on a target points at it, and once the game says the pointer is there it is A, for as long as the
    // finger stays. A finger only passing over a target grabs nothing.
    static std::uint64_t s_land_ms = 0;
    static std::uint64_t s_grab_armed_end = 0;
    static std::uint64_t s_grab_end = 0;
    static bool s_grabbing = false;
    static TouchTarget s_grab_target{};
    if (state.finger_land_ms != s_land_ms) {
        s_land_ms = state.finger_land_ms;
        s_grabbing = false;
        s_grab_armed_end = !captured && touch_target_under(state, state.finger_land_x, state.finger_land_y, s_grab_target)
            ? frame + kGrabArmFrames : 0u;
    }
    if (frame < s_grab_armed_end && star_pointer_mode == kStarPointerModeBlueStarReady) {
        s_grab_armed_end = 0u;
        s_grabbing = true;
        s_grab_end = frame + kTouchPressFrames;
    }
    if (s_grabbing) {
        if (state.finger_down && s_grab_end <= frame) {
            s_grab_end = frame + 1u;
        }
        s_grabbing = !captured && frame < s_grab_end;
        if (s_grabbing) {
            state.touch_buttons |= sdl::kTouchA;
        }
    }
    if (captured) {
        const auto mouse = state.keys.mouse;
        state.keys = {};
        state.keys.mouse = mouse;
        state.touch_buttons = 0u;
        state.touch_stick_x = 0.0f;
        state.touch_stick_y = 0.0f;
        for (std::size_t i = 0; i < sdl::kMaxPads; ++i) {
            state.pads[i] = {};
            state.motion[i] = {};
        }
    }
    // A press the menu took (the one that closed it too) stays the menu's until it is let go.
    for (in::PadSample& pad : state.pads) {
        in::hold_from_game(pad, state.pad_hold);
    }
    // The input mode's own devices. Auto takes them all.
    const galaxy::RuntimeInputMode input_mode = galaxy::get_runtime_input_mode_state().mode;
    const bool use_keyboard =
        input_mode == galaxy::RuntimeInputMode::Auto || input_mode == galaxy::RuntimeInputMode::KeyboardMouse;
    sdl::keep_input_mode_devices(state, input_mode);
    const in::ControlsConfig& config = live_controls();
    const std::uint64_t now = galaxy::steady_ms();
    const std::uint64_t now_us = galaxy::steady_us();

    // The finger (or the mouse) on the picture: where it is, while it is down and kTouchPointerHoldMs after, on the
    // screens that give it the pointer (pointer_control.h finger_use). The shared
    // controls take it as the mouse, so it and a controller's gyro, stick and recenter share one pointer.
    static float s_finger_x = 0.0f;
    static float s_finger_y = 0.0f;
    static std::uint64_t s_finger_ms = 0;  // when the finger last put the pointer somewhere or kept it there
    bool finger_moved = false;
    const auto finger_to = [&finger_moved](float to_x, float to_y, std::uint64_t at_ms) {
        s_finger_x = to_x;
        s_finger_y = to_y;
        s_finger_ms = at_ms;
        finger_moved = true;
    };
    float x = 0.0f;
    float y = 0.0f;
    if (state.finger_ms != 0 &&
        in::finger_places_pointer(finger_on, state.finger_down, now - state.finger_ms, kTouchPointerHoldMs) &&
        project_window_point(state, state.finger_x, state.finger_y, x, y)) {
        if (state.finger_down || state.finger_ms > s_finger_ms) {
            // A finger held still sends no events: its pointer is as fresh as this read.
            finger_to(x, y, state.finger_down ? now : state.finger_ms);
        }
    }
    // On the target itself, however far off it the fingertip landed: the game's own test decides, with a smaller circle.
    if (frame < s_grab_armed_end || s_grabbing) {
        finger_to(s_grab_target.x, s_grab_target.y, s_finger_ms);
    }
    // Nebula's menu takes the finger as its mouse: it points where the finger is and, once the pointer has been there
    // kTapHoverFrames, holds A while the finger stays (the menu presses, drags its sliders, lists and mods, and clicks
    // where it is let go). A touch too short for that is a tap, below.
    static std::uint64_t s_direct_land_ms = 0;
    static std::uint64_t s_direct_land_frame = 0;
    static std::uint64_t s_direct_held_land_ms = 0;  // the touch that held A
    bool direct_finger = false;
    bool direct_press = false;
    // Until A is down and the finger has moved past the touch slop it points where it landed: the press lands on what the
    // finger touched however fast it then moves (a mod pressed and dragged in one motion), and a press or a slider's grab
    // holds still under a fingertip's tremor on any screen.
    if (captured && state.finger_down && state.finger_land_ms != s_direct_land_ms) {
        s_direct_land_ms = state.finger_land_ms;
        s_direct_land_frame = frame;
    }
    const bool at_land = !state.finger_moved || frame <= s_direct_land_frame + kTapHoverFrames;
    if (captured && state.finger_down &&
        project_window_point(state, at_land ? state.finger_land_x : state.finger_x,
                             at_land ? state.finger_land_y : state.finger_y, x, y)) {
        finger_to(x, y, now);
        direct_finger = true;
        if (frame >= s_direct_land_frame + kTapHoverFrames) {
            direct_press = true;
            s_direct_held_land_ms = state.finger_land_ms;
        }
    }
    // The frame after the finger leaves still has its pointer where it left, however slowly the frames come: the menu
    // clicks on that release.
    static bool s_direct_finger_before = false;
    if (!direct_finger && s_direct_finger_before) {
        s_finger_ms = now;
    }
    s_direct_finger_before = direct_finger;
    // A tap in a menu points there and presses A.
    static std::uint64_t s_taps = state.taps;
    static bool s_tap_waiting = false;
    static std::uint64_t s_tap_due_frame = 0;
    static std::uint64_t s_tap_press_end_frame = 0;
    static bool s_pointer_shown = false;
    static std::uint64_t s_pointer_shown_frame = 0;  // since when the game has had the pointer
    if (state.taps != s_taps) {
        s_taps = state.taps;
        // In Nebula's menu and on the dome's map a touch that held A has pressed already.
        const bool pressed = s_direct_held_land_ms == state.finger_land_ms;
        if (!pressed && context == in::PlayContext::Menu && project_window_point(state, state.tap_x, state.tap_y, x, y)) {
            finger_to(x, y, now);
            if (!s_pointer_shown) {
                s_pointer_shown_frame = frame;
            }
            s_tap_waiting = true;
            s_tap_due_frame = s_pointer_shown_frame + kTapHoverFrames;
        }
    }
    if (s_tap_waiting && frame >= s_tap_due_frame) {
        s_tap_waiting = false;
        s_tap_press_end_frame = frame + kTapPressFrames;
    }
    const bool tap_pressing = frame < s_tap_press_end_frame;
    const bool drag_press = in::finger_holds_a(finger_on, state.finger_down, state.finger_moved);
    if (drag_press) {
        s_direct_held_land_ms = state.finger_land_ms;
    }
    // The pointer stays until the press has landed and been let go (Nebula's menu clicks on the release), however
    // slowly the frames come.
    if (s_tap_waiting || frame <= s_tap_press_end_frame) {
        s_finger_ms = now;
    }
    // On a Tap screen a touch becomes a pointer only after it resolves to a tap: a swipe never hovers buttons along its
    // path. File Select, mission select and the dome's map have the finger's pointer as play has it.
    // Nebula's menu has the finger's pointer while it is down and for kTouchPointerHoldMs after, so it sees the release
    // where the finger left.
    bool finger_shown = s_finger_ms != 0 && now - s_finger_ms <= kTouchPointerHoldMs &&
        (direct_finger || captured || context != in::PlayContext::Menu || finger_on != in::FingerUse::Tap ||
         (!state.finger_down && (s_tap_waiting || tap_pressing)));
    // A mouse points wherever it is over the picture, in a menu as in play, for as long as it is there: the pointer of
    // the Windows host, not a finger's.
    if (state.mouse_pointer) {
        finger_shown = state.mouse_inside && state.finger_ms != 0 &&
                       project_window_point(state, state.finger_x, state.finger_y, x, y);
        if (finger_shown) {
            finger_moved = finger_moved || x != s_finger_x || y != s_finger_y;
            s_finger_x = x;
            s_finger_y = y;
            s_finger_ms = now;
        }
    }
    static std::uint64_t s_reads = 0;
    const std::uint64_t read = ++s_reads;
    controls::PointerSample finger{};
    finger.polled = true;
    finger.window_focused = state.window_focused;
    finger.absolute_valid = true;
    finger.inside_client = finger_shown;
    finger.raw_motion = finger_moved;
    finger.projected = {s_finger_x, s_finger_y, finger_shown};

    // A test's controllers and mouse, in place of the machine's own (extension_devices.h).
    controls::ExtensionDevices given = controls::extension_devices(frame, config);
    if (given.given) {
        finger = given.pointer;
    }
    const bool mouse_pointer = given.given ? given.mouse : state.mouse_pointer;
    in::KeyboardMouseLevels keys = state.keys;
    if (given.given) {
        keys = {};
        keys.mouse = given.mouse_buttons;
    }

    // Gamepads as on Windows: each one's scheme, dead zones, gyro, touch surface and shake.
    std::array<controls::LivePad, sdl::kMaxPads> pads{};
    std::size_t pad_count = 0;
    for (std::size_t i = 0; i < sdl::kMaxPads; ++i) {
        const in::PadSample& sample = state.pads[i];
        if (!sample.connected || given.given) {
            continue;
        }
        const in::SchemeTuning& tuning = config.tune(sample.scheme);
        const sdl::PadMotion& motion = state.motion[i];
        controls::LivePad& live = pads[pad_count++];
        live.sample = sample;
        const in::StickVector left =
            in::shape_stick(sample.axes[0], sample.axes[1], {tuning.stick_deadzone, tuning.stick_outer, tuning.stick_curve});
        const in::StickVector right = in::apply_radial_deadzone(sample.axes[2], sample.axes[3], tuning.pointer_deadzone);
        live.sample.axes[0] = left.x;
        live.sample.axes[1] = left.y;
        live.sample.axes[2] = right.x;
        live.sample.axes[3] = right.y;
        live.device_slot = static_cast<std::uint32_t>(i);
        live.imu_live = motion.imu_live;
        live.gyro_x = motion.gyro_x;
        live.gyro_y = motion.gyro_y;
        live.touch_live = motion.touch_live;
        live.touch_dx = motion.touch_dx;
        live.touch_dy = motion.touch_dy;
        live.gravity_valid = motion.imu_live && motion.gravity_valid;
        live.gravity = motion.gravity;
        // The device's accelerometer alone (it has no gyroscope): tilt and shake, the stick keeps the pointer.
        live.gyro_missing = motion.imu_live && !motion.has_gyro;
        live.raw_motion = motion.raw;
        std::copy(motion.gyro_rad.begin(), motion.gyro_rad.end(), live.gyro_rad);
        std::copy(motion.accel_g.begin(), motion.accel_g.end(), live.accel_g);
        live.touch_surface = motion.has_touch;
        live.touch_held = motion.touch_held;
        std::copy(motion.touch_at.begin(), motion.touch_at.end(), live.touch_at);
        // The system drives a Switch controller's motors at their own pitch.
        live.lacks = LUMA_INPUT_CAN_HD_RUMBLE | (state.hardware[i].light ? 0u : LUMA_INPUT_CAN_LIGHT) |
                     (state.hardware[i].motors ? 0u : LUMA_INPUT_CAN_RUMBLE);
        const bool shaking = motion.shake_until_us != 0u && now_us < motion.shake_until_us;
        live.shake_remote = shaking && tuning.motion_shake == in::MotionShake::Remote;
        live.shake_nunchuk = shaking && tuning.motion_shake == in::MotionShake::Nunchuk;
    }

    // Player 2 (co-star mode): the controller attached last, the one with the highest id (SDL's and the Apple host's
    // ids grow with every controller attached).
    std::size_t newest = pad_count;
    if (given.given) {
        std::copy(given.live().begin(), given.live().end(), pads.begin());
        pad_count = given.pad_count;
        newest = given.newest;
    }
    for (std::size_t i = 0; i < pad_count && !given.given; ++i) {
        if (newest == pad_count || state.pad_ids[pads[i].device_slot] > state.pad_ids[pads[newest].device_slot]) newest = i;
    }
    // 1P gamepad + 2P mouse (co_star_mouse_sdl.h): in co-star mode with one controller, a mouse is player 2's, out of
    // player 1's pointer and bindings, as on Windows; never while a Nebula menu is open, and never a finger.
    const bool host_menu = galaxy::render::native_settings_overlay_visible() || galaxy::render::home_menu_visible();
    const controls::CoStarRoute co_star_route =
        controls::take_co_star(std::span<controls::LivePad>(pads.data(), pad_count), newest,
                               sdl::co_star_mouse_offer(mouse_pointer, host_menu,
                                                        given.given ? &controls::extension_mouse_attached : &mouse_attached));
    const sdl::CoStarMouse co_star_mouse = sdl::co_star_mouse(co_star_route.by, finger, keys.mouse);
    // input 1.6: players 3 and 4 (and 2 without co-star) take their controllers out of player 1's, when a mod asked.
    static controls::Seats s_seats;
    static controls::PadArrivals s_seat_arrivals;
    std::array<controls::LivePad, sdl::kMaxPads + 1u> every_pad{};
    std::size_t every_count = 0;
    controls::SeatPads seat_pads{};
    const std::size_t seats_wanted = galaxy::luma_input::seats_wanted();
    if (galaxy::luma_input::hardware_wanted()) {
        std::copy_n(pads.begin(), pad_count, every_pad.begin());
        every_count = pad_count;
        if (co_star_route.by == PlayerTwo::Controller) every_pad[every_count++] = co_star_route.pad;
    }
    if (seats_wanted >= 2u || s_seats.gave[1] || s_seats.gave[2] || s_seats.gave[3]) {
        const std::span<controls::LivePad> left(pads.data(), pad_count);
        (void)s_seat_arrivals.newest(left);
        if (!host_menu) {
            seat_pads = controls::take_seats(left, s_seat_arrivals.order(), seats_wanted,
                                             co_star_route.by != PlayerTwo::Nobody, s_seats);
        }
    }

    controls::LiveControlsFrame controls_frame{config, {}};
    controls_frame.pads = std::span<const controls::LivePad>(pads.data(), pad_count);
    controls_frame.keyboard_levels = keys;
    controls_frame.keyboard_levels.mouse = co_star_mouse.player_one_buttons;
    controls_frame.script = controls::extension_controls(frame);
    controls_frame.script_pointer_grace_ms = 250u;
    controls_frame.game_frame = frame;
    controls_frame.window_focused = state.window_focused || given.given;
    controls_frame.use_keyboard = use_keyboard;
    controls_frame.use_pads = pad_count != 0u;
    controls_frame.allow_background_device_input = true;
    controls_frame.allow_absolute_pointer = co_star_mouse.player_one_pointer;
    controls_frame.context = context;
    controls_frame.host_menu = host_menu;
    // The wheel's turn and the pointer's moves since the last read (input/impulses.h); player 2's mouse keeps its own, and
    // a test's devices are not the machine's.
    static std::array<in::PointerMove, in::PointerTrail::kCapacity> moves;
    const std::int32_t wheel = in::g_binding_wheel.exchange(0, std::memory_order_relaxed);
    const std::size_t move_count = in::g_pointer_trail.take(moves);
    if (co_star_route.by != PlayerTwo::Mouse && !given.given) {
        controls_frame.wheel = wheel;
        controls_frame.pointer_moves = std::span<const in::PointerMove>(moves.data(), move_count);
    }
    controls_frame.tilt_section = section;
    controls_frame.extra = touch_logic(state);
    // No controller in hand: the device's own sensors are the remote's.
    if (pad_count == 0u) {
#if defined(__ANDROID__)
        if (galaxy::get_runtime_settings().phone_gyro_pointer && state.device_motion.imu_live && state.device_motion.has_gyro) {
            controls_frame.device_pointing = true;
            controls_frame.device_gyro_x = state.device_motion.gyro_x;
            controls_frame.device_gyro_y = state.device_motion.gyro_y;
            controls_frame.device_finger_down = state.finger_down;
        }
        // Settings' Recenter waits out its own menu, then presses as the on-screen button does.
        static std::uint64_t s_asked_until_us = 0;
        if (!captured && in::g_recentre_asked.exchange(false, std::memory_order_relaxed)) {
            s_asked_until_us = now_us + 100'000u;
        }
        if (now_us < state.recentre_until_us || now_us < s_asked_until_us) {
            controls_frame.extra.pressed |= in::game_input_bit(in::GameInput::PointerRecenter);
        }
#endif
        // Tilt steering on Stick: no up of the device's, so the on-screen stick steers (apply_tilt).
        if (state.device_motion.gravity_valid && galaxy::get_runtime_settings().phone_tilt) {
            controls_frame.device_up = &state.device_motion.gravity;
        }
        controls_frame.device_shake =
            state.device_motion.shake_until_us != 0u && now_us < state.device_motion.shake_until_us;
    }
    static controls::LiveControlsEngine s_engine;
    SdlControlsHost host(finger, state, read, now, now_us);
    const controls::LiveControlsResult result = s_engine.sample(controls_frame, host);
    controls::play_co_star(co_star_route, config, co_star_mouse.player_two);
    {
        controls::PublishFrame publish{};
        publish.pads = std::span<const controls::LivePad>(every_pad.data(), every_count);
        publish.co_star = &co_star_route;
        publish.seats = &seat_pads;
        publish.config = &config;
        publish.keys = &keys;
        static std::array<in::ControllerInfo, in::kMaxControllers> s_infos;
        if (galaxy::luma_input::hardware_wanted() && !given.given) {
            const std::size_t infos = galaxy::host::connected_controllers(s_infos);
            for (std::size_t i = 0; i < infos; ++i) {
                const sdl::PadHardware& hardware = state.hardware[s_infos[i].slot];
                if (hardware.wireless) s_infos[i].link = in::ControllerLink::Wireless;
                if (hardware.name[0] != '\0') s_infos[i].model = hardware.name.data();
            }
            publish.infos = std::span<const in::ControllerInfo>(s_infos.data(), infos);
        }
        const std::optional<in::DeviceKey> last = galaxy::host::last_input_device();
        if (last && last->scheme != in::ControlScheme::Keyboard && !given.given) publish.main = last;
        publish.focused = state.window_focused;
        publish.menu = host_menu;
        publish.motors = true;
        publish.lights = true;
        controls::publish_players(publish, s_seats);
        // The lights mods chose (set_light), on the players' gamepads.
        std::array<std::optional<in::DeviceKey>, controls::kSeatPlayers> devices{};
        devices[0] = publish.main;
        if (co_star_route.by == PlayerTwo::Controller) {
            devices[1] = in::DeviceKey{co_star_route.pad.sample.scheme, co_star_route.pad.device_slot};
        }
        for (std::size_t player = 1; player < devices.size(); ++player) {
            if (seat_pads[player]) devices[player] = in::DeviceKey{seat_pads[player]->sample.scheme, seat_pads[player]->device_slot};
        }
        for (std::size_t player = 0; player < devices.size(); ++player) {
            const in::haptics::Light light = in::haptics::bus().read(static_cast<std::uint32_t>(player));
            const bool lit = light.set && devices[player] && devices[player]->slot < sdl::kMaxPads;
            sdl::pad_light(player, lit ? state.pad_ids[devices[player]->slot] : 0u, light.rgb);
        }
    }
    // Held only for a mouse that points here: a phone's finger is no mouse (Android's pointer capture is a mouse's).
    sdl::set_mouse_look(result.mouse_look && state.mouse_pointer && !given.given);
    in::PlayerInput snapshot = result.input;
    if (direct_press || drag_press || tap_pressing) {
        snapshot.buttons.a = true;
    }
    if (snapshot.pointer_on && !s_pointer_shown) {
        s_pointer_shown_frame = frame;
    }
    s_pointer_shown = snapshot.pointer_on;
    if (result.rumble.device.has_value() && result.rumble.device->slot < sdl::kMaxPads) {
        // A percent (rumble.h: 10..100, 0 with vibration off), not a byte: full strength runs the motor at full.
        g_rumble_pads[0] = {state.pad_ids[result.rumble.device->slot], result.rumble.strength};
    }
    // Player 2 (co-star mode): its own gamepad at its own strength (co_star.h).
    const galaxy::host::CoStarRumble co_star = galaxy::host::co_star_rumble();
    g_rumble_pads[1] = {co_star.on && co_star.device.slot < sdl::kMaxPads ? state.pad_ids[co_star.device.slot] : 0u, co_star.strength};
    // Players 2 (without co-star mode) to 4 of input.seats.
    g_co_star_plays = co_star.on;
    for (std::uint32_t player = co_star.on ? 2u : 1u; player < controls::kSeatPlayers; ++player) {
        in::DeviceKey device{};
        std::uint8_t percent = 0;
        const bool seated = galaxy::host::seat_motor(player, &device, &percent) && device.slot < sdl::kMaxPads;
        g_rumble_pads[player] = seated ? RumblePad{state.pad_ids[device.slot], percent} : RumblePad{};
    }
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
    // The finger points (input/device_motion.h finger_points), so a touch-only device never shows "move the pointer"
    // before the first finger on the picture or after a controller leaves. A mouse (or a trackpad) on an iPad points as a mouse does, the guidance with it.
    const bool no_pad = std::none_of(state.pads.begin(), state.pads.end(), [](const in::PadSample& pad) { return pad.connected; });
    const bool by_finger =
        in::finger_points(state.mouse_pointer, result.pointer_owner, !no_pad, galaxy::host::wii_remote_state().connected);
    const unsigned touch_state = !by_finger ? 1u : context == in::PlayContext::Menu ? 3u : 2u;
    if (g_touch_pointer_state.exchange(touch_state, std::memory_order_relaxed) != touch_state) {
        std::fprintf(stderr, "[input] touch pointer state %u\n", touch_state);
    }
#endif
    return snapshot;
}

void native_game_rumble(std::uint8_t strength, std::int32_t star_pointer_mode) noexcept {
    // A pause, the HOME menu or the settings hold both motors, as on Windows (host_input.cpp publish_rumble_for_mode).
    const bool held = star_pointer_mode == 0 || star_pointer_mode == 2 || star_pointer_mode == 7 ||
                      galaxy::render::native_settings_overlay_visible();
    // Every player's at the same moment: the game's two channels (the second native_game_co_star_rumble's), and what
    // mods ask for the players of input.seats.
    for (std::uint32_t player = 0; player < g_rumble_pads.size(); ++player) {
        const std::uint8_t level = player == 0u                      ? strength
                                   : player == 1u && g_co_star_plays ? galaxy::host::co_star_rumble().level
                                                                     : galaxy::luma_input::mod_rumble(player);
        const sdl::TwoMotors motors = sdl::two_motors(level, galaxy::luma_input::split_rumble(player), held);
        const RumblePad& to = g_rumble_pads[player];
        if (player == 0u && to.pad == 0u) {
            continue;
        }
        sdl::rumble(player, to.pad, sdl::motor_level(motors.low, to.percent), sdl::motor_level(motors.high, to.percent));
    }
}

GamePaths locate_game(const std::filesystem::path& input) {
    return {input.parent_path()};
}

// The Windows host's links between the window and the live controls; the SDL host reads its own state.
void install_host_pointer_provider(HostPointerProvider) noexcept {}
void install_host_pointer_transition_provider(HostPointerTransitionProvider) noexcept {}
void install_native_keyboard_capture_provider(NativeKeyboardCaptureProvider) noexcept {}
void install_native_settings_pad_hooks(NativeSettingsVisibleProvider, NativeSettingsKeySink) noexcept {}


}  // namespace galaxy::host
