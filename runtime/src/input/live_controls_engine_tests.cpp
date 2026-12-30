// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/input/device_motion.h"
#include "galaxy/input/live_controls_engine.h"
#include "galaxy/input/pen.h"

#if defined(_WINDOWS_) || defined(_INC_WINDOWS)
#error Live controls tests must not include Windows.h
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace galaxy::input;
using namespace galaxy::host::controls;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
bool near(float a, float b) { return std::fabs(a - b) < 0.00001f; }
struct Host final : LiveControlsHost {
    std::uint64_t clock = 1'000'000;
    PointerSample state{};
    NativeMousePointerProjection fallback{};
    bool injected_move = false, injected_button = false;
    int looks = 0;  // look() calls
    std::uint64_t now_ms() override { return clock / 1000; }
    std::uint64_t now_us() override { return clock; }
    bool injected(bool button) override { return button ? injected_button : injected_move; }
    PointerSample pointer(bool buttons_allowed, bool) override {
        auto sample = state;
        if (!buttons_allowed) { sample.left_button = sample.right_button = sample.deliver_buttons = false; }
        return sample;
    }
    NativeMousePointerProjection cursor() override { return fallback; }
    LookSample look() override { ++looks; return {}; }
    void advance(std::uint64_t us = 16'667) { clock += us; }
};

void families_and_keyboard() {
    auto config = default_controls_config();
    for (const auto scheme : {ControlScheme::Xbox, ControlScheme::SwitchPro, ControlScheme::SwitchPro2,
                              ControlScheme::PlayStation, ControlScheme::Steam, ControlScheme::Generic}) {
        LiveControlsEngine engine; Host host;
        LivePad pad; pad.sample.connected = true; pad.sample.scheme = scheme; pad.device_slot = 2;
        const bool nintendo = scheme == ControlScheme::SwitchPro || scheme == ControlScheme::SwitchPro2;
        pad.sample.buttons = pad::bit(nintendo ? pad::kEastBit : pad::kSouthBit);
        pad.sample.axes[0] = 0.6f;
        LiveControlsFrame frame{config}; frame.pads = std::span(&pad, 1);
        frame.use_pads = true; frame.window_focused = true;
        auto result = engine.sample(frame, host);
        check(result.input.buttons.a && result.input.stick_x == nunchuk_stick(0.6f, 0).x, "family buttons and stick");
        check(result.rumble.device == DeviceKey{scheme, 2} && result.rumble.focused, "rumble follows active family/slot");
        frame.use_keyboard = true; frame.keyboard_levels.set_position('D', true);
        frame.keyboard_levels.set_key(0x20, true);
        host.advance(); result = engine.sample(frame, host);
        check(result.input.buttons.a && result.input.stick_x == 1.0f && !result.rumble.device,
              "keyboard merges controls and takes motor ownership");
        frame.script.has_stick = true; frame.script.stick_x = -0.5f;
        frame.script.buttons.z = true; frame.script.shake = true;
        host.advance(); result = engine.sample(frame, host);
        check(result.input.buttons.z && result.input.shake && result.input.stick_x == nunchuk_stick(-0.5f, 0).x,
              "script override after live mapping");
    }
}

void mouse_samples() {
    auto config = default_controls_config();
    LiveControlsEngine engine; Host host;
    LiveControlsFrame frame{config}; frame.use_keyboard = true; frame.allow_absolute_pointer = true;
    host.state.polled = true; host.state.absolute_valid = true; host.state.inside_client = true;
    host.state.left_button = true; host.state.deliver_buttons = true; host.state.absolute_sequence = 1;
    host.state.projected.visible = true; host.state.projected.x = 0.3f; host.state.projected.y = -0.4f;
    auto result = engine.sample(frame, host);
    check(result.input.buttons.a && result.input.pointer_on && result.input.pointer_x == 0.3f,
          "acquired client mouse can click without focus");
    host.state.left_button = host.state.deliver_buttons = false;
    host.state.absolute_valid = false; host.state.projected.visible = false;
    host.advance(100'000); result = engine.sample(frame, host);
    check(result.input.pointer_on && result.input.pointer_y == -0.4f, "bounded invalid sample hold");
    host.advance(500'000); result = engine.sample(frame, host);
    check(!result.input.pointer_on && !result.input.buttons.a, "invalid sample hold expires and button releases");
    host.state.absolute_valid = true; host.state.projected.visible = true;
    host.state.has_transition_coordinates = true; host.state.transition_sequence = 1;
    host.advance(); result = engine.sample(frame, host);
    check(result.input.pointer_on, "queued button coordinates renew mouse acquisition");
    host.state.inside_client = false; host.state.projected.visible = false;
    host.advance(); result = engine.sample(frame, host);
    check(!result.input.pointer_on, "known outside never holds invalid-sample visibility");

    LiveControlsEngine priority;
    host.state.inside_client = true; host.state.projected.visible = true;
    host.state.has_transition_coordinates = false; ++host.state.absolute_sequence;
    frame.script.has_pointer = true; frame.script.pointer_x = -0.8f;
    result = priority.sample(frame, host);
    check(result.input.pointer_x == 0.3f, "fresh physical mouse wins over nonforced script");
    frame.script_pointer_force = true;
    host.advance(); result = priority.sample(frame, host);
    check(result.input.pointer_x == -0.8f, "forced script takes pointer");

    LiveControlsEngine raw_priority;
    frame.script_pointer_force = false;
    host.state.raw_motion = false;
    (void)raw_priority.sample(frame, host);
    host.advance(500'000); result = raw_priority.sample(frame, host);
    check(result.input.pointer_x == -0.8f, "stationary absolute sample expires script grace");
    host.state.raw_motion = true;
    host.advance(); result = raw_priority.sample(frame, host);
    check(result.input.pointer_x == 0.3f && result.input.pointer_y == -0.4f,
          "opposing raw movement renews activity without integrating pointer coordinates");
    host.state.raw_motion = false;
    host.advance(500'000); result = raw_priority.sample(frame, host);
    check(result.input.pointer_x == -0.8f, "consumed raw activity cannot latch permanently");
}

void motion_context_and_instances() {
    auto config = default_controls_config();
    const auto scheme = ControlScheme::SwitchPro;
    config.tune(scheme).gyro_pointer = true;
    config.tune(scheme).pointer_hide_seconds = 0;
    config.table(scheme)[GameInput::PointerRecenter] = {InputSource{SourceKind::Button, pad::kRightShoulderBit}};
    LivePad pad; pad.sample.connected = true; pad.sample.scheme = scheme; pad.device_slot = 0;
    pad.imu_live = true; pad.gyro_x = 0.1f;
    LiveControlsFrame frame{config}; frame.use_pads = true; frame.window_focused = true;
    frame.pads = std::span(&pad, 1);
    LiveControlsEngine first, second; Host host;
    (void)first.sample(frame, host); host.advance();
    auto result = first.sample(frame, host);
    check(result.input.pointer_on && result.input.pointer_x > 0.05f, "native gyro moves pointer");
    const auto separate = second.sample(frame, host);
    check(near(separate.input.pointer_x, 0), "engine instances have independent pointer history");
    pad.sample.buttons = pad::bit(pad::kRightShoulderBit);
    host.advance(); result = first.sample(frame, host);
    check(result.input.pointer_on && near(result.input.pointer_x, 0), "recenter holds against gyro movement");
    // A tilt section takes the hold as its neutral and then reads the tilt from it; the gyro pointer stays on.
    pad.gravity_valid = true;
    for (const auto section : {tilt::Section::StarBall, tilt::Section::Ray}) {
        frame.tilt_section = section;
        pad.gravity = {0.0f, 1.0f, 0.0f};
        host.advance(); result = first.sample(frame, host);
        check(result.input.pointer_on && result.input.lean == Lean{0.0f, 0.0f, 1.0f},
              "the hold is the tilt section's neutral and the gyro pointer stays on");
        pad.gravity = tilt::up_from_angles(15.0f, 0.0f);
        host.advance(); result = first.sample(frame, host);
        check(result.input.pointer_on && result.input.lean[0] > 0.25f && result.input.lean[2] > 0.95f &&
                  !result.input.has_roll && !result.input.has_distance,
              "native tilt leans right; no controller measures the pointer's roll or distance");
    }

    config.table(scheme)[GameInput::A] = {};
    config.table(scheme)[GameInput::B] = {};
    config.table(scheme)[GameInput::JumpBack] = {InputSource{SourceKind::Button, pad::kEastBit}};
    pad.sample.buttons = pad::bit(pad::kEastBit); frame.tilt_section = tilt::Section::None;
    LiveControlsEngine context;
    frame.context = PlayContext::Play; result = context.sample(frame, host);
    check(result.input.buttons.a && !result.input.buttons.b, "jump/back press in play jumps");
    frame.context = PlayContext::Menu; host.advance(); result = context.sample(frame, host);
    check(result.input.buttons.a && !result.input.buttons.b, "held jump does not become menu back");
    pad.sample.buttons = 0; host.advance(); (void)context.sample(frame, host);
    pad.sample.buttons = pad::bit(pad::kEastBit); host.advance(); result = context.sample(frame, host);
    check(!result.input.buttons.a && result.input.buttons.b, "fresh menu press goes back");
}

// The SDL hosts' inputs: on-screen controls, the device's own sensors, the finger as the mouse, the default R recenter.
void host_controls_and_device_motion() {
    auto config = default_controls_config();
    LiveControlsEngine engine; Host host;
    LiveControlsFrame frame{config}; frame.window_focused = true;
    frame.extra.pressed = game_input_bit(GameInput::A); frame.extra.stick_x = 0.5f;
    auto result = engine.sample(frame, host);
    check(result.input.buttons.a && result.input.stick_x == nunchuk_stick(0.5f, 0).x, "on-screen controls merge");
    frame.extra = {};
    frame.device_shake = true;
    const tilt::Vec3 up{0.0f, 1.0f, 0.0f};
    frame.device_up = &up; frame.tilt_section = tilt::Section::StarBall;
    host.advance(); result = engine.sample(frame, host);
    const tilt::Vec3 turned = tilt::up_from_angles(0.0f, 15.0f);
    frame.device_up = &turned;
    host.advance(); result = engine.sample(frame, host);
    check(result.input.shake && result.input.lean[1] > 0.25f, "device sensors shake and steer without a controller");

    // Tilt steering on Stick (phone_tilt=0): the host gives no up of the device's, and the on-screen stick steers. With an
    // up the tilt has the lean, whatever the stick says.
    for (const auto section : {tilt::Section::StarBall, tilt::Section::Ray}) {
        LiveControlsEngine by_stick; Host touch;
        LiveControlsFrame held{config}; held.window_focused = true; held.tilt_section = section;
        held.extra.stick_x = 1.0f;
        for (int i = 0; i < 30; ++i) { touch.advance(); result = by_stick.sample(held, touch); }
        const auto stick_lean = result.input.lean;
        check(stick_lean[0] > 0.25f && !result.gestures_by_motion, "with no up of the device's the on-screen stick steers");
        LiveControlsEngine by_tilt; Host device;
        held.device_up = &up;
        for (int i = 0; i < 30; ++i) { device.advance(); result = by_tilt.sample(held, device); }
        check(result.input.lean[0] < 0.05f && result.gestures_by_motion, "with one the device's tilt has the lean, not the stick");
    }

    // A mouse pointer and a stick's stay on in a tilt section.
    for (const auto section : {tilt::Section::StarBall, tilt::Section::Ray}) {
        LiveControlsEngine pointing; Host mouse;
        LiveControlsFrame at{config}; at.window_focused = true; at.use_keyboard = true; at.allow_absolute_pointer = true;
        at.tilt_section = section;
        mouse.state.polled = true; mouse.state.absolute_valid = true; mouse.state.inside_client = true;
        mouse.state.raw_motion = true; mouse.state.projected = {0.4f, 0.2f, true};
        result = pointing.sample(at, mouse);
        check(result.input.pointer_on && result.input.pointer_x == 0.4f, "a mouse pointer stays on in a tilt section");

        LiveControlsEngine aiming; Host clock;
        LivePad stick; stick.sample.connected = true; stick.sample.scheme = ControlScheme::Xbox; stick.device_slot = 0;
        stick.sample.axes[2] = 0.8f;
        LiveControlsFrame held{config}; held.window_focused = true; held.use_pads = true; held.pads = std::span(&stick, 1);
        held.tilt_section = section;
        (void)aiming.sample(held, clock);
        for (int i = 0; i < 5; ++i) { clock.advance(); result = aiming.sample(held, clock); }
        check(result.pointer_owner == PointerSource::Stick && result.input.pointer_on && result.input.pointer_x > 0.0f,
              "a stick pointer stays on in a tilt section");
    }

    const auto scheme = ControlScheme::SwitchPro;
    config.tune(scheme).gyro_pointer = true;
    config.tune(scheme).pointer_hide_seconds = 0;
    LiveControlsEngine shared; Host finger;
    LivePad pad; pad.sample.connected = true; pad.sample.scheme = scheme; pad.device_slot = 0; pad.imu_live = true;
    LiveControlsFrame pads{config}; pads.use_pads = true; pads.window_focused = true; pads.allow_absolute_pointer = true;
    pads.pads = std::span(&pad, 1);
    finger.state.polled = true; finger.state.absolute_valid = true; finger.state.inside_client = true;
    finger.state.raw_motion = true; finger.state.projected = {0.4f, 0.2f, true};
    result = shared.sample(pads, finger);
    check(result.pointer_owner == PointerSource::Mouse && result.input.pointer_x == 0.4f, "finger owns the pointer");
    finger.state.raw_motion = false; finger.state.inside_client = false; finger.state.projected.visible = false;
    pad.gyro_x = 0.1f;
    for (int i = 0; i < 20; ++i) { finger.advance(); result = shared.sample(pads, finger); }
    check(result.pointer_owner == PointerSource::Gyro && result.input.pointer_x > 0.4f,
          "gyro takes the pointer from where the finger left it");
    pad.sample.buttons = pad::bit(pad::kRightShoulderBit);
    finger.advance(); result = shared.sample(pads, finger);
    check(result.input.pointer_on && near(result.input.pointer_x, 0) && near(result.input.pointer_y, 0),
          "R recenters by default");

    // A controller held while the mouse aims: its hand tremor (about 10 degrees a second) never takes the pointer.
    LiveControlsEngine aim; Host mouse;
    pad.sample.buttons = 0;
    pad.gyro_x = 0.5f * 0.016667f;
    mouse.state = finger.state;
    mouse.state.raw_motion = true; mouse.state.inside_client = true; mouse.state.projected = {-0.3f, 0.1f, true};
    result = aim.sample(pads, mouse);
    mouse.state.raw_motion = false;
    for (int i = 0; i < 60; ++i) { mouse.advance(); result = aim.sample(pads, mouse); }
    check(result.pointer_owner == PointerSource::Mouse && result.input.pointer_x == -0.3f,
          "a resting mouse keeps the pointer from a hand-held gyro");

    // Turned half a picture past the top and back, the pointer comes back where it was: the hand and the pointer stay
    // together.
    LiveControlsEngine turn; Host clock;
    pad.gyro_x = 0.0f;
    pad.gyro_y = 0.0f;
    (void)turn.sample(pads, clock);
    pad.gyro_y = 0.1f;
    for (int i = 0; i < 15; ++i) { clock.advance(); result = turn.sample(pads, clock); }
    check(!result.input.pointer_on, "pointed past the top the pointer hides");
    pad.gyro_y = -0.1f;
    for (int i = 0; i < 15; ++i) { clock.advance(); result = turn.sample(pads, clock); }
    check(result.input.pointer_on && std::fabs(result.input.pointer_y) < 0.001f,
          "turned back, the pointer is where the controller points");
}
}
// A resting mouse pointer hides in play after kMouseHideSeconds, and never over the host's menus: the game under them may
// report no mode (-1, read as play), and the player points at the menu with it.
void resting_mouse_over_host_menu() {
    auto config = default_controls_config();
    for (const bool menu : {false, true}) {
        LiveControlsEngine engine; Host host;
        LiveControlsFrame frame{config}; frame.use_keyboard = true; frame.allow_absolute_pointer = true;
        frame.window_focused = true; frame.host_menu = menu;
        host.state.polled = true; host.state.absolute_valid = true; host.state.inside_client = true;
        host.state.raw_motion = true; host.state.projected = {0.2f, 0.1f, true};
        auto result = engine.sample(frame, host);
        check(result.input.pointer_on && result.pointer_owner == PointerSource::Mouse, "the moved mouse has the pointer");
        host.state.raw_motion = false;
        for (int i = 0; i < 6 * 60; ++i) { host.advance(); result = engine.sample(frame, host); }
        check(result.input.pointer_on == menu,
              menu ? "a resting mouse pointer stays over the host's menu" : "a resting mouse pointer hides in play");
    }
}
// No mod's look, no host look work (M-069): the host's look motion is never asked (on Windows it took the raw mouse's
// lock; on SDL hosts it projected the finger), however many reads.
void no_look_no_host_work() {
    auto config = default_controls_config();
    LiveControlsEngine engine; Host host;
    LiveControlsFrame frame{config}; frame.window_focused = true; frame.use_keyboard = true;
    frame.allow_absolute_pointer = true;
    for (int i = 0; i < 10; ++i) { host.advance(); (void)engine.sample(frame, host); }
    check(host.looks == 0, "with no look, the host's look motion is never asked");
}
// A2.3: a resting or barely held pad's gyro (0.3 rad/s of tremor or a bump of the desk) never takes the button icons; a
// hand's turn (1.5 rad/s) does, at any sensitivity and either axis. The console-era test (0.003 pointer units a read)
// took them at 0.06 rad/s.
void resting_gyro_keeps_icons() {
    const float read = 1.0f / 60.0f;
    const float aspect = 16.0f / 9.0f;
    for (const float sensitivity : {0.5f, 1.0f, 3.0f}) {
        // Pointer units per radian across: a picture width (2) per 40 degrees, times the sensitivity.
        const float per_radian = 2.0f / (40.0f * 3.14159265f / 180.0f) * sensitivity;
        const float tremor = 0.3f * read * per_radian;
        const float hand = 1.5f * read * per_radian;
        check(!gyro_takes_icons(tremor, 0.0f, sensitivity, aspect, read), "a pad trembling at 0.3 rad/s keeps the icons where they are");
        check(!gyro_takes_icons(0.0f, tremor * aspect, sensitivity, aspect, read), "and so up and down");
        check(gyro_takes_icons(hand, 0.0f, sensitivity, aspect, read), "a hand turning a pad at 1.5 rad/s takes the icons");
        check(gyro_takes_icons(0.0f, hand * aspect, sensitivity, aspect, read), "and so up and down");
        // The same motion summed over a read twice as long is half the rate.
        check(!gyro_takes_icons(hand * 1.2f, 0.0f, sensitivity, aspect, 2.0f * read), "the rate is over the read's own time");
    }
    check(!gyro_takes_icons(std::nanf(""), 0.0f, 1.0f, aspect, read), "a motion that is not a number takes nothing");
}

// A3.4: the game's pictures of the remote's gestures show for a controller that makes them by its own motion, and for
// no other: a DualSense or Pro Controller with motion on (shake to spin; its tilt steers in a tilt section), not an Xbox
// pad or a pad with its motion shake off, which spin by a button and steer by the stick.
void gesture_pictures_by_device() {
    auto config = default_controls_config();
    LivePad motion; motion.sample.connected = true; motion.sample.scheme = ControlScheme::SwitchPro;
    motion.imu_live = true; motion.gravity_valid = true;
    config.tune(ControlScheme::SwitchPro).motion_shake = MotionShake::Remote;
    check(pad_gestures_by_motion(motion, config.tune(ControlScheme::SwitchPro), false), "a motion controller shakes to spin: the spin picture shows");
    check(pad_gestures_by_motion(motion, config.tune(ControlScheme::SwitchPro), true), "its tilt steers: the tilt picture shows");
    config.tune(ControlScheme::SwitchPro).motion_shake = MotionShake::Off;
    check(!pad_gestures_by_motion(motion, config.tune(ControlScheme::SwitchPro), false), "motion shake off spins by a button: no shake picture");
    LivePad xbox; xbox.sample.connected = true; xbox.sample.scheme = ControlScheme::Xbox;
    check(!pad_gestures_by_motion(xbox, config.tune(ControlScheme::Xbox), false) && !pad_gestures_by_motion(xbox, config.tune(ControlScheme::Xbox), true),
          "an Xbox pad spins by a button and steers by its stick: no remote pictures");
    LivePad gone = motion; gone.sample.connected = false;
    check(!pad_gestures_by_motion(gone, config.tune(ControlScheme::SwitchPro), true), "a controller gone shows none");
    // Through the engine: the controller in use is the one the verdict is for.
    config.tune(ControlScheme::SwitchPro).motion_shake = MotionShake::Remote;
    LiveControlsFrame frame{config}; frame.pads = std::span(&motion, 1); frame.use_pads = true; frame.window_focused = true;
    LiveControlsEngine engine; Host host;
    motion.sample.buttons = 1u;
    check(engine.sample(frame, host).gestures_by_motion, "the engine tells the game a motion controller is in use");
    LiveControlsFrame xframe{config}; xframe.pads = std::span(&xbox, 1); xframe.use_pads = true; xframe.window_focused = true;
    xbox.sample.buttons = 1u; LiveControlsEngine xengine; host.clock += 16'667;
    check(!xengine.sample(xframe, host).gestures_by_motion, "and an Xbox pad's none");
    // A3.3 through the engine: an Xbox pad in hand, a motion controller resting beside it trembling at 0.3 rad/s: the
    // Xbox pad keeps the controls (no remote pictures); a hand turning the other at 1.5 rad/s takes them.
    LivePad pair[2] = {xbox, motion};
    pair[1].sample.buttons = 0u; pair[1].device_slot = 1u;
    const float per_radian = 2.0f / (40.0f * 3.14159265f / 180.0f);
    LiveControlsFrame pframe{config}; pframe.pads = std::span(pair, 2); pframe.use_pads = true; pframe.window_focused = true;
    LiveControlsEngine pengine;
    host.clock += 16'667;
    check(!pengine.sample(pframe, host).gestures_by_motion, "the Xbox pad in hand has the controls");
    pair[0].sample.buttons = 0u;
    for (int i = 0; i < 30; ++i) {
        pair[1].gyro_x = 0.3f * per_radian / 60.0f;
        host.clock += 16'667;
        check(!pengine.sample(pframe, host).gestures_by_motion, "a resting motion controller's tremor takes nothing");
    }
    pair[1].gyro_x = 1.5f * per_radian / 60.0f;
    host.clock += 16'667;
    check(pengine.sample(pframe, host).gestures_by_motion, "a hand's turn of the motion controller takes the controls");
}

// Only a pointer the gyro hid in play waits for recenter (GH/87: on Linux no mouse owns the pointer at the start, so it
// hid during the first seconds at rest and the gyro then never showed it).
void gyro_shows_a_pointer_it_did_not_hide() {
    auto config = default_controls_config();
    const auto scheme = ControlScheme::PlayStation;
    LivePad pad; pad.sample.connected = true; pad.sample.scheme = scheme; pad.imu_live = true; pad.gravity_valid = true;
    LiveControlsFrame frame{config}; frame.use_pads = true; frame.window_focused = true; frame.pads = std::span(&pad, 1);
    const auto hold = [&](LiveControlsEngine& engine, Host& host, float turn, int frames) {
        pad.gyro_x = turn;
        LiveControlsResult result;
        for (int i = 0; i < frames; ++i) { host.advance(); result = engine.sample(frame, host); }
        return result;
    };
    const int rest = static_cast<int>(kDefaultPointerHideSeconds * 60.0f) + 60;
    for (const auto context : {PlayContext::Menu, PlayContext::Play}) {
        LiveControlsEngine engine; Host host;
        frame.context = context;
        auto result = hold(engine, host, 0.0f, rest);
        check(!result.input.pointer_on, "a pointer at rest from the start hides");
        result = hold(engine, host, 0.02f, 30);
        check(result.pointer_owner == PointerSource::Gyro && result.input.pointer_on && result.input.pointer_x > 0.2f,
              "the gyro's first turn shows a pointer it did not hide");
    }
    LiveControlsEngine menu; Host host;
    frame.context = PlayContext::Menu;
    (void)hold(menu, host, 0.02f, 30);
    check(!hold(menu, host, 0.0f, rest).input.pointer_on, "the gyro's pointer hides at rest in a menu");
    check(hold(menu, host, -0.02f, 30).input.pointer_on, "in a menu a turn shows it again: there it is needed");
    check(!hold(menu, host, 0.0f, rest).input.pointer_on, "and it hides at rest again");
    frame.context = PlayContext::Play;
    check(hold(menu, host, 0.02f, 30).input.pointer_on, "hidden in the menu, it shows with the first turn in play");
    check(!hold(menu, host, 0.0f, rest).input.pointer_on, "the gyro's pointer hides at rest in play");
    check(!hold(menu, host, -0.02f, 30).input.pointer_on, "hidden by the gyro in play it waits for recenter");
    frame.context = PlayContext::Menu;
    check(hold(menu, host, 0.02f, 30).input.pointer_on, "a menu opened then has its pointer");
}

// The device's sensors on a controller with none of its own (input/device_motion.h): its gyro turns aim the pointer as
// a controller's own do; with the setting off, or a device with no gyroscope, the stick keeps the pointer.
void device_motion_aims() {
    const auto defaults = default_controls_config();
    const auto aim = [&](bool lent, bool gyro_missing) {
        const auto config = device_motion_controls(lent ? static_cast<int>(ControlScheme::Xbox) : -1, defaults);
        LiveControlsEngine engine; Host host;
        LivePad pad; pad.sample.connected = true; pad.sample.scheme = ControlScheme::Xbox; pad.device_slot = 0;
        pad.imu_live = true; pad.gyro_missing = gyro_missing;
        LiveControlsFrame frame{config}; frame.window_focused = true; frame.use_pads = true; frame.pads = std::span(&pad, 1);
        frame.context = PlayContext::Play;
        LiveControlsResult result;
        for (int i = 0; i < 30; ++i) { pad.gyro_x = 0.02f; host.advance(); result = engine.sample(frame, host); }
        return result.pointer_owner == PointerSource::Gyro;
    };
    check(aim(true, false), "the device's gyroscope aims for a controller without one");
    check(!aim(false, false), "with the setting off it does not");
    check(!aim(true, true), "a device with no gyroscope leaves the pointer to the stick");
}

// A phone played by touch with its gyro pointer on: no controller, the turn moves the pointer and shows it; a finger
// held on the picture keeps it; lifted, the turn has it at once; Recentre brings it to the middle for the gyro.
void phone_gyro_aims() {
    const auto config = default_controls_config();
    LiveControlsEngine engine; Host host;
    LiveControlsFrame frame{config};
    frame.window_focused = true; frame.context = PlayContext::Play;
    frame.device_pointing = true; frame.device_gyro_x = 0.02f;
    LiveControlsResult result;
    for (int i = 0; i < 30; ++i) { host.advance(); result = engine.sample(frame, host); }
    check(result.pointer_owner == PointerSource::Gyro && result.input.pointer_on && result.input.pointer_x > 0.3f,
          "the phone's gyroscope aims with no controller");
    frame.device_gyro_x = 0.0f;
    frame.extra.pressed = galaxy::input::game_input_bit(GameInput::PointerRecenter);
    host.advance(); result = engine.sample(frame, host);
    check(result.input.pointer_on && near(result.input.pointer_x, 0) && result.pointer_owner == PointerSource::Gyro,
          "Recentre: the middle, and the gyroscope's still");
    frame.extra.pressed = 0u;
    frame.device_pointing = false; frame.device_gyro_x = 0.02f;
    LiveControlsEngine off;
    for (int i = 0; i < 30; ++i) { host.advance(); result = off.sample(frame, host); }
    check(result.pointer_owner != PointerSource::Gyro && !result.input.pointer_on, "with its setting off nothing moves");
}

// The pointer on a stick, motion shake off, 8000 samples a second: the stick thrown from edge to edge moves the pointer
// and never shakes; the bound button does (issue 145).
void stick_pointer_never_shakes() {
    auto config = default_controls_config();
    for (const auto scheme : {ControlScheme::Xbox, ControlScheme::SwitchPro, ControlScheme::SwitchPro2,
                              ControlScheme::PlayStation, ControlScheme::Steam, ControlScheme::Generic}) {
        config.tune(scheme).gyro_pointer = false;
        config.tune(scheme).motion_shake = MotionShake::Off;
        config.table(scheme)[GameInput::Shake] = {InputSource{SourceKind::Button, pad::kWestBit}};
        LiveControlsEngine engine; Host host;
        LivePad pad; pad.sample.connected = true; pad.sample.scheme = scheme; pad.device_slot = 0;
        LiveControlsFrame frame{config}; frame.pads = std::span(&pad, 1); frame.use_pads = true; frame.window_focused = true;
        float left = 0.0f, right = 0.0f;
        bool shaken = false;
        for (int i = 0; i < 8000; ++i) {  // a second: a throw every 20 ms, 2 ms from edge to edge
            const float moved = std::min(1.0f, static_cast<float>(i % 160) / 16.0f);
            const float to = (i / 160) % 2 == 0 ? 1.0f : -1.0f;
            pad.sample.axes[2] = -to + 2.0f * to * moved;
            pad.sample.axes[3] = 0.5f * pad.sample.axes[2];
            host.advance(125);
            const auto result = engine.sample(frame, host);
            shaken = shaken || result.input.shake;
            left = std::min(left, result.input.pointer_x);
            right = std::max(right, result.input.pointer_x);
        }
        check(!shaken, "a thrown stick never shakes with motion shake off");
        check(right > left, "and it moves the pointer");
        pad.sample.buttons = pad::bit(pad::kWestBit); host.advance();
        check(engine.sample(frame, host).input.shake, "the bound button shakes");
    }
}

// GitHub 140: a still mouse's pointer stays put on every sample while a controller's stick rests a little past its
// dead zone, as through the seconds of a flight between planets; a deliberate push still takes the pointer.
void resting_stick_leaves_a_still_mouse() {
    auto config = default_controls_config();
    for (const auto scheme : {ControlScheme::Xbox, ControlScheme::PlayStation, ControlScheme::Generic}) {
        config.tune(scheme).gyro_pointer = false;
        LiveControlsEngine engine; Host host;
        LivePad pad; pad.sample.connected = true; pad.sample.scheme = scheme; pad.device_slot = 0;
        LiveControlsFrame frame{config}; frame.pads = std::span(&pad, 1); frame.use_pads = true;
        frame.use_keyboard = true; frame.allow_absolute_pointer = true; frame.window_focused = true;
        host.state.polled = true; host.state.absolute_valid = true; host.state.inside_client = true;
        host.state.projected = {0.4f, 0.2f, true}; host.state.raw_motion = true;
        auto result = engine.sample(frame, host);
        check(result.pointer_owner == PointerSource::Mouse && result.input.pointer_x == 0.4f, "the moved mouse has the pointer");
        host.state.raw_motion = false;
        // Samples reach the engine past their dead zone already (host_input.cpp): this is just past it.
        const float rest = 0.10f;
        for (int i = 0; i < 360; ++i) {
            pad.sample.axes[2] = i % 90 < 45 ? rest : rest + 0.02f;
            host.advance();
            result = engine.sample(frame, host);
            // After five still seconds in play the mouse's pointer hides; while it shows it is where the mouse is.
            check(result.pointer_owner == PointerSource::Mouse && (!result.input.pointer_on || result.input.pointer_x == 0.4f),
                  "a resting stick leaves a still mouse's pointer");
        }
        pad.sample.axes[2] = 0.9f;
        for (int i = 0; i < 6; ++i) { host.advance(); result = engine.sample(frame, host); }
        check(result.pointer_owner == PointerSource::Stick && result.input.pointer_x > 0.4f, "a pushed stick takes it");
        pad.sample.axes[2] = rest;
        const float at = result.input.pointer_x;
        for (int i = 0; i < 6; ++i) { host.advance(); result = engine.sample(frame, host); }
        check(result.pointer_owner == PointerSource::Stick && result.input.pointer_x > at,
              "and places it as finely as before while it has it");
    }
}

// A wheel notch bound to a button is one press of it, held for about three of the game's steps however unevenly the reads
// come; the menu's and an unbound wheel press nothing.
void wheel_notches_press_their_bindings() {
    auto config = default_controls_config();
    auto& table = config.table(ControlScheme::Keyboard);
    table[GameInput::A][1] = {SourceKind::Mouse, static_cast<std::uint8_t>(MouseButton::WheelUp)};
    table[GameInput::Shake][1] = {SourceKind::Mouse, static_cast<std::uint8_t>(MouseButton::WheelDown)};
    LiveControlsEngine engine; Host host;
    LiveControlsFrame frame{config}; frame.use_keyboard = true; frame.window_focused = true;
    const auto read = [&](std::uint64_t after_us, std::int32_t wheel) {
        host.advance(after_us);
        frame.wheel = wheel;
        return engine.sample(frame, host).input;
    };
    check(!read(16'667, 0).buttons.a, "no notch, no press");
    check(read(16'667, 120).buttons.a, "a notch up presses at the read that takes it");
    check(read(16'667, 0).buttons.a && read(16'667, 0).buttons.a, "and holds for three steps");
    check(!read(16'667, 0).buttons.a, "then lets go");
    check(read(400'000, 120).buttons.a, "a read late by 400 ms still sees the notch");
    check(!read(90'000, 0).buttons.a, "and the next late one sees the release");
    check(read(16'667, 120).buttons.a && read(40'000, 120).buttons.a && read(40'000, 0).buttons.a, "each notch lengthens the hold");
    check(!read(30'000, 0).buttons.a, "from the last notch");
    check(!read(16'667, 40).buttons.a && !read(16'667, 40).buttons.a && read(16'667, 40).buttons.a,
          "a high-resolution wheel's parts add up to a notch");
    check(!read(100'000, -40).buttons.a && !read(16'667, 40).buttons.a && !read(16'667, 40).buttons.a,
          "a turn back drops the part left over");
    check(!read(600'000, 80).buttons.a && !read(600'000, 80).buttons.a, "and so does a rest");
    auto down = read(600'000, -120);
    check(down.shake && !down.buttons.a, "a notch down is its own binding");
    frame.host_menu = true;
    check(!read(600'000, 120).buttons.a, "in a host menu the wheel presses nothing");
    frame.host_menu = false;
    check(!read(16'667, 0).buttons.a, "nor after it closes");
    frame.window_focused = false;
    check(!read(600'000, 120).buttons.a, "nor without the window in front");
}

// The pointer's place over time, in parts of the window's height.
using Path = std::function<std::pair<float, float>(double)>;
// How many spins `path` over `seconds` gives, its places reported `rate` times a second and read every 16.7 ms.
int spins(const Path& path, double seconds, double rate, std::uint8_t level) {
    ShakeDetector detector;
    int count = 0;
    const int moves = static_cast<int>(seconds * rate);
    for (int i = 0; i <= moves; ++i) {
        const double t = i / rate;
        const auto [x, y] = path(t);
        count += detector.add({5'000'000u + static_cast<std::uint64_t>(t * 1e6), x, y}, level) ? 1 : 0;
    }
    return count;
}

void shakes_and_what_is_none() {
    constexpr double kPi = std::numbers::pi;
    // Held at rest, `wiggle` (from its own time 0) for `seconds`, at rest again.
    const auto after_rest = [](Path wiggle, double seconds) {
        return Path([wiggle, seconds](double t) { return wiggle(std::clamp(t - 0.2, 0.0, seconds)); });
    };
    const auto sine = [&](double hz, float amplitude, double seconds, float tilt = 0.0f) {
        return after_rest([=](double t) {
            const float at = amplitude * static_cast<float>(std::sin(2.0 * kPi * hz * t));
            return std::pair{0.8f + at * std::cos(tilt), 0.5f + at * std::sin(tilt)};
        }, seconds);
    };
    const auto line = [&](float distance, double seconds) {  // one way, eased as a hand moves
        return after_rest([=](double t) {
            const double u = t / seconds;
            return std::pair{0.1f + distance * static_cast<float>(u * u * (3.0 - 2.0 * u)), 0.4f};
        }, seconds);
    };
    for (const double rate : {125.0, 200.0, 500.0, 1000.0, 8000.0}) {
        const std::string at = " at " + std::to_string(static_cast<int>(rate)) + " Hz";
        const auto holds = [&](bool value, const char* what) { check(value, (what + at).c_str()); };
        for (const std::uint8_t level : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}}) {
            holds(spins(sine(4.0, 0.12f, 0.5), 1.0, rate, level) == 1, "a wide wiggle is one spin");
            holds(spins(sine(6.0, 0.10f, 0.4, 1.2f), 0.9, rate, level) == 1, "up and down too");
        }
        holds(spins(sine(8.0, 0.045f, 0.4), 0.9, rate, 2) == 1, "a short fast wiggle at medium");
        holds(spins(sine(5.0, 0.034f, 0.5), 1.0, rate, 3) == 1, "a gentle one at high");
        holds(spins(sine(5.0, 0.034f, 0.5), 1.0, rate, 1) == 0, "which low ignores");
        holds(spins(sine(5.0, 0.12f, 2.0), 2.6, rate, 2) == 1, "a wiggle held on for two seconds is one spin");
        holds(spins([&](double t) { return sine(5.0, 0.12f, 0.4)(t < 1.0 ? t : t - 1.0); }, 2.0, rate, 2) == 2,
              "a wiggle, a rest and a wiggle are two");
        for (const std::uint8_t level : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}}) {
            holds(spins(line(1.5f, 0.15), 0.6, rate, level) == 0, "a fast sweep one way is none");
            holds(spins(line(0.3f, 0.08), 0.5, rate, level) == 0, "a flick is none");
            holds(spins([&](double t) { return line(1.2f, 0.2)(t < 0.6 ? t : t - 0.6); }, 1.2, rate, level) <= 0,
                  "sweeps one way, put back between them, are none");
            holds(spins(after_rest([&](double t) {
                      return std::pair{0.8f + 0.2f * static_cast<float>(std::cos(2.0 * kPi * 3.0 * t)),
                                       0.5f + 0.2f * static_cast<float>(std::sin(2.0 * kPi * 3.0 * t))};
                  }, 2.0), 2.4, rate, level) == 0, "circles are none");
            holds(spins(sine(1.0, 0.25f, 3.0), 3.4, rate, level) == 0, "slow swings are none");
            holds(spins(sine(12.0, 0.006f, 1.0), 1.4, rate, level) == 0, "a hand's tremor is none");
            holds(spins(after_rest([](double t) {  // a flick that overshoots and settles back a little
                      const float u = static_cast<float>(std::min(t / 0.1, 1.0));
                      const float back = static_cast<float>(std::clamp((t - 0.1) / 0.08, 0.0, 1.0));
                      return std::pair{0.2f + 0.52f * u - 0.02f * back, 0.5f};
                  }, 0.3), 0.8, rate, level) == 0, "an overshoot is none");
            holds(spins(after_rest([](double t) {  // right, then down
                      return std::pair{0.2f + 2.0f * static_cast<float>(std::min(t, 0.15)),
                                       0.2f + 2.0f * static_cast<float>(std::clamp(t - 0.15, 0.0, 0.15))};
                  }, 0.3), 0.8, rate, level) == 0, "a corner is none");
        }
        holds(spins(sine(4.0, 0.12f, 0.5), 1.0, rate, 0) == 0, "off is off");
    }
}

// The engine spins the player for a shake with MOUSE SHAKE on, in play; off, in a menu or with no pointer to aim it does not.
void mouse_shake_spins_in_play() {
    const auto run = [](std::uint8_t level, const std::function<void(LiveControlsFrame&)>& change) {
        auto config = default_controls_config();
        config.tune(ControlScheme::Keyboard).mouse_shake = level;
        LiveControlsEngine engine; Host host;
        LiveControlsFrame frame{config}; frame.use_keyboard = true; frame.window_focused = true;
        frame.allow_absolute_pointer = true;
        change(frame);
        bool shaken = false;
        std::vector<PointerMove> moves;
        for (int step = 0; step < 60; ++step) {
            moves.clear();
            for (int i = 0; i < 4; ++i) {
                const double t = (step * 4 + i) / 240.0;
                const double swing = t < 0.5 ? std::sin(2.0 * std::numbers::pi * 5.0 * t) : 0.0;
                moves.push_back({static_cast<std::uint64_t>(t * 1e6), 0.8f + 0.1f * static_cast<float>(swing), 0.5f});
            }
            host.advance();
            frame.pointer_moves = moves;
            shaken = engine.sample(frame, host).input.shake || shaken;
        }
        return shaken;
    };
    check(run(2, [](LiveControlsFrame&) {}), "a shake spins");
    check(!run(0, [](LiveControlsFrame&) {}), "not with MOUSE SHAKE off");
    check(!run(2, [](LiveControlsFrame& f) { f.host_menu = true; }), "nor in a host menu");
    check(!run(2, [](LiveControlsFrame& f) { f.context = PlayContext::Menu; }), "nor in the game's menus");
    check(!run(2, [](LiveControlsFrame& f) { f.window_focused = false; }), "nor without the window in front");
    check(!run(2, [](LiveControlsFrame& f) { f.allow_absolute_pointer = false; }), "nor where the pointer is not the mouse's");
}

void pen_as_the_pointer() {
    PenTracker pen;
    const auto changes = [](PenChanges c) { return std::vector<PenButtonChange>(c.begin(), c.end()); };
    const PenButtonChange a_down{MouseButton::Left, true}, a_up{MouseButton::Left, false};
    const PenButtonChange b_down{MouseButton::Right, true}, b_up{MouseButton::Right, false};
    check(changes(pen.report(false, false)).empty() && pen.in_range(), "hovering presses nothing");
    check(changes(pen.report(true, false)) == std::vector{a_down}, "the tip is the left button");
    check(changes(pen.report(true, false)).empty(), "held, not pressed again");
    check(changes(pen.report(true, true)) == std::vector{b_down}, "the barrel button is the right one");
    check(changes(pen.report(false, true)) == std::vector{a_up}, "lifting the tip keeps the barrel");
    check(changes(pen.report(true, true)) == std::vector{a_down}, "and presses again");
    check(changes(pen.leave()) == std::vector{b_up, a_up} && !pen.in_range(), "leaving the range lets everything go");
    check(changes(pen.leave()).empty(), "once");
    // A 1920-pixel display on a 30480-himetric tablet: sub-pixel places, and Windows' pixel where the two disagree.
    check(std::fabs(windows_pen_axis(15248, 0, 30480, 0, 1920, 960) - 960.504f) < 0.001f, "a fraction of a pixel");
    check(windows_pen_axis(15240, 0, 30480, -1920, 0, -960) == -960.0f, "a display left of the first");
    check(windows_pen_axis(15248, 0, 0, 0, 0, 960) == 960.0f, "no rectangles: the whole pixel");
    check(windows_pen_axis(15240, 0, 30480, 0, 1920, 200) == 200.0f, "a mapping that disagrees: the whole pixel");
}

int main() {
    try {
        resting_stick_leaves_a_still_mouse();
        stick_pointer_never_shakes();
        gyro_shows_a_pointer_it_did_not_hide();
        resting_gyro_keeps_icons();
        gesture_pictures_by_device();
        families_and_keyboard(); mouse_samples(); motion_context_and_instances(); host_controls_and_device_motion();
        device_motion_aims(); phone_gyro_aims();
        no_look_no_host_work(); resting_mouse_over_host_menu();
        wheel_notches_press_their_bindings(); shakes_and_what_is_none(); mouse_shake_spins_in_play(); pen_as_the_pointer();
        std::cout << "live controls families, mouse, motion, context, host controls and independent state passed\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
