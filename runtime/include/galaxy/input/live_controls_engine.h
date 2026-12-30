// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "galaxy/input/controls_engine.h"
#include "galaxy/input/impulses.h"
#include "galaxy/controller_roster.h"
#include "galaxy/host_pointer_events.h"
#include "galaxy/input_bindings.h"
#include "galaxy/pointer_control.h"
#include <optional>
#include <span>

namespace galaxy::host {
struct MenuFinger;
}

namespace galaxy::host::controls {
// One controller this sample: unified pad sample plus its motion output.
struct LivePad {
    galaxy::input::PadSample sample{};
    bool shake_remote = false;
    bool shake_nunchuk = false;
    bool imu_live = false;
    bool gyro_missing = false;
    float gyro_x = 0.0f;
    float gyro_y = 0.0f;
    // The touch surface's finger travel this sample (its width and height 1 each) and whether the controller has one.
    bool touch_live = false;
    float touch_dx = 0.0f;
    float touch_dy = 0.0f;
    // Controller up (gravity reaction, SDL frame) when the IMU knows it.
    bool gravity_valid = false;
    galaxy::input::tilt::Vec3 gravity{0.0f, 1.0f, 0.0f};
    // XInput user index or Switch worker slot (with the scheme: identity).
    std::uint32_t device_slot = galaxy::input::kKeyboardSlot;
    // input 1.6 (mods): the sensors as the controller gives them, and the finger on its touch surface.
    bool raw_motion = false;       // gyro_rad and accel_g hold the last report's
    float gyro_rad[3] = {};        // rad/s: about right, up, toward the player
    float accel_g[3] = {};         // g, the same axes
    bool touch_surface = false;
    bool touch_held = false;
    float touch_at[2] = {};        // 0..1 from the left and the top
    std::uint32_t lacks = 0u;      // LUMA_INPUT_CAN_* its kind has and this one, or this host, has not
};


bool pad_has_input(const galaxy::input::PadSample& sample);
// A2.3: the turn rate (radians a second) at which a pad's gyro makes it the player's controller (its button icons on
// screen): a hand picking it up. A pad resting on a desk or held still drifts and trembles at 0.05 to 0.5 rad/s, which the
// pointer's gate shrinks but does not zero; at the console-era test (any pointer motion over 0.003 picture half-widths a
// read: 0.06 rad/s at 60 reads a second) such a pad took the icons from the controller in the player's hands.
inline constexpr float kIconGyroRadPerSecond = 1.0f;
// Whether a pad's gyro pointer motion this read (`gyro_x`, `gyro_y`: pointer units, 2 a picture width across and the
// picture's height times its `aspect` up, summed over the `seconds` since the last read at the scheme's
// `gyro_sensitivity`, switch_controller.cpp's gain) turned faster than kIconGyroRadPerSecond.
[[nodiscard]] bool gyro_takes_icons(float gyro_x, float gyro_y, float gyro_sensitivity, float aspect, float seconds) noexcept;
struct PointerSample {
    bool polled = false;
    bool window_focused = false;
    bool absolute_valid = false;
    bool inside_client = false;
    bool left_button = false;
    bool right_button = false;
    bool deliver_buttons = false;
    bool has_transition_coordinates = false;
    std::uint64_t absolute_sequence = 0;
    std::uint64_t transition_sequence = 0;
    galaxy::input::NativeMousePointerProjection projected{};
    bool raw_motion = false;
};
// The window's look motion since the last sample (first-person look): the mouse's own counts while the window holds it,
// and a phone's finger's travel on the picture (pointer units, y down).
struct LookSample {
    float mouse_x = 0.0f;
    float mouse_y = 0.0f;
    float finger_x = 0.0f;
    float finger_y = 0.0f;
};
class LiveControlsHost {
public:
    virtual ~LiveControlsHost() = default;
    // G2.6: what the render thread reads at a picture's moment for the pointer drawn there (host_input.h present_cursor,
    // present_gyro, menu_finger); none by default (the step's place is drawn).
    using PresentCursor = bool (*)(float& x, float& y) noexcept;
    using PresentFinger = bool (*)(MenuFinger& out) noexcept;
    virtual PresentCursor present_cursor() { return nullptr; }
    virtual PresentCursor present_gyro() { return nullptr; }
    virtual PresentFinger present_finger() { return nullptr; }
    // A mod's look's motion since the last call, asked at each sample while a look is on and never otherwise (M-069). A
    // host counts motion only while its window holds the mouse for the look, so none from before a look arrives late.
    // None by default.
    virtual LookSample look() { return {}; }
    virtual std::uint64_t now_ms() = 0;
    virtual std::uint64_t now_us() = 0;
    virtual bool injected(bool button) = 0;
    virtual PointerSample pointer(bool buttons_allowed, bool check_hover) = 0;
    virtual galaxy::input::NativeMousePointerProjection cursor() = 0;
};
struct LiveControlsFrame {
    const galaxy::input::ControlsConfig& config;
    std::span<const LivePad> pads;
    galaxy::input::KeyboardMouseLevels keyboard_levels{};
    NativeInputScriptOverlay script{};
    std::uint64_t game_frame = 0;
    std::uint64_t script_pointer_grace_ms = 250;
    bool window_focused = false;
    bool use_keyboard = false;
    bool use_pads = false;
    bool allow_background_device_input = false;
    bool allow_absolute_pointer = false;
    bool drop_injected = false;
    bool script_pointer_force = false;
    // A menu of the host is open (Settings, the HOME menu): the mods' actions read up (services-input).
    bool host_menu = false;
    galaxy::input::PlayContext context = galaxy::input::PlayContext::Play;
    galaxy::input::tilt::Section tilt_section = galaxy::input::tilt::Section::None;
    // The host's own controls with no binding table (a phone's on-screen buttons and stick), merged with the bindings'.
    galaxy::input::LogicalInput extra{};
    // The device's own motion sensors (a phone) when no controller is in hand: its up steers the tilt sections and its
    // shake spins.
    const galaxy::input::tilt::Vec3* device_up = nullptr;
    bool device_shake = false;
    // And its gyroscope pointing while the phone is played by touch (runtime_settings phone_gyro_pointer): the turn
    // since the last sample (pointer units, up positive), and whether a finger is on the picture.
    bool device_pointing = false;
    float device_gyro_x = 0.0f;
    float device_gyro_y = 0.0f;
    bool device_finger_down = false;
    // The mouse wheel's turn since the last sample that a binding may take (120ths of a notch, away positive), and the
    // mouse's and pen's moves since then, for MOUSE SHAKE (input/impulses.h). None for player 2's mouse.
    std::int32_t wheel = 0;
    std::span<const galaxy::input::PointerMove> pointer_moves{};
};
struct RumbleSelection {
    std::optional<galaxy::input::DeviceKey> device;
    std::uint8_t strength = 0;
    bool focused = false;
};
struct LiveControlsResult {
    galaxy::input::PlayerInput input{};
    RumbleSelection rumble{};
    galaxy::input::PointerSource pointer_owner = galaxy::input::PointerSource::None;
    // A mod's first-person look holds the controls with the keyboard and mouse in use: the window holds the mouse (its
    // cursor kept inside and hidden, its counts read) until this is false again.
    bool mouse_look = false;
    // A3.4: the controller in use makes the Wii Remote's gesture this part of the game teaches by its own motion
    // (pad_gestures_by_motion; a phone's own sensors with no controller in hand): the game's pictures of the gesture show.
    bool gestures_by_motion = false;
};
// A3.4: whether `pad` makes the gesture a guidance teaches by its own motion: in a tilt section (`tilting`) a tilt (its
// motion sensors tell gravity, so its tilt steers, live_controls_engine.cpp), otherwise a shake to spin (its motion
// sensors report and its scheme's shake is on). A pad with none spins by a button and steers by its stick: the pictures
// of a remote being shaken or tilted would teach it the wrong input.
[[nodiscard]] bool pad_gestures_by_motion(const LivePad& pad, const galaxy::input::SchemeTuning& tuning, bool tilting) noexcept;
class LiveControlsEngine {
public:
    LiveControlsResult sample(const LiveControlsFrame& frame, LiveControlsHost& host);
private:
    // A pad's key is its scheme in the high 32 bits and its slot in the low 32.
    static constexpr std::uint64_t kDrivingNone = ~std::uint64_t{0};
    static constexpr std::uint64_t kDrivingKeyboard = ~std::uint64_t{0} - 1u;
    struct PadHistory {
        galaxy::input::DeviceKey device;
        std::uint32_t pressed = 0;
        bool seen = false;
    };
    std::vector<PadHistory> s_pad_history;
    std::uint64_t s_driving_pad = kDrivingNone;
    galaxy::input::JumpBackLatch s_jump_back{};
    float s_pointer_x = 0.0f;
    float s_pointer_y = 0.0f;
    float s_mouse_x = 0.0f;
    float s_mouse_y = 0.0f;
    std::uint64_t s_last_mouse_inside_tick = 0;
    std::uint64_t s_last_live_mouse_tick = 0;
    std::uint64_t s_last_host_pointer_absolute_sequence = 0;
    std::uint64_t s_last_host_pointer_transition_sequence = 0;
    bool s_mouse_pointer_seen_inside = false;
    galaxy::input::PointerOwner s_pointer_owner{};
    std::uint64_t s_pointer_clock_us = 0u;
    galaxy::input::RecenterHold s_recenter{};
    galaxy::input::PointerRestHide s_rest_hide{};
    bool s_hidden_by_gyro_in_play = false;  // what hid it, while it is hidden
    galaxy::input::MouseRestHide s_mouse_rest_hide{};
    galaxy::input::tilt::Tilt s_tilt{};
    bool s_previous_shake = false;
    galaxy::input::WheelNotches s_wheel{};
    galaxy::input::ImpulseHold s_wheel_up{}, s_wheel_down{}, s_shake_hold{};
    galaxy::input::ShakeDetector s_shake_detector{};
    bool s_device_input_suspended = false;
    std::uint64_t s_motion_clock_us = 0u;  // the last sample's time: a gyro's motion over it is a rate (gyro_takes_icons)
};
}  // namespace galaxy::host::controls
