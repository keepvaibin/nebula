#pragma once

// Remappable controls: one model for every scheme (keyboard+mouse, Xbox via
// XInput, Switch Pro Controller, Switch 2 Pro Controller, PlayStation
// controllers, Steam Controller, generic HID game controllers). A scheme is a
// controller family: DualShock 4, DualSense and DualSense Edge share
// `playstation`; every generic HID controller shares `generic`. Each game input (target)
// holds up to kBindingSlots physical inputs (sources). Persisted in
// runtime_settings.ini as one `bind.<scheme>.<target>=<source>, ...` line per
// target and `tune.<scheme>.<name>=<value>` lines for stick/motion tuning.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace galaxy::input {

enum class ControlScheme : std::uint8_t {
    Keyboard = 0,
    Xbox = 1,
    SwitchPro = 2,
    SwitchPro2 = 3,
    PlayStation = 4,
    Steam = 5,
    Generic = 6,
};
inline constexpr std::size_t kControlSchemeCount = 7;

enum class GameInput : std::uint8_t {
    A,
    B,
    One,
    Two,
    Plus,
    Minus,
    Home,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    StickUp,
    StickDown,
    StickLeft,
    StickRight,
    C,
    Z,
    Shake,
    NunchukShake,
    PointerUp,
    PointerDown,
    PointerLeft,
    PointerRight,
    PointerRecenter,
    // The game's A while the player controls Mario, its B in menus (pointer_control.h).
    JumpBack,
};
inline constexpr std::size_t kGameInputCount = 25;

[[nodiscard]] constexpr std::uint32_t game_input_bit(GameInput target) noexcept {
    return 1u << static_cast<unsigned>(target);
}

// Stick and pointer directions take an analog magnitude; every other target
// is a level.
[[nodiscard]] constexpr bool game_input_is_analog(GameInput target) noexcept {
    return (target >= GameInput::StickUp && target <= GameInput::StickRight) ||
           (target >= GameInput::PointerUp && target <= GameInput::PointerRight);
}

enum class SourceKind : std::uint8_t {
    None = 0,
    Key = 1,           // code: Win32 virtual-key
    Mouse = 2,         // code: MouseButton
    Button = 3,        // code: unified pad button bit index (pad::k*Bit)
    AxisPositive = 4,  // code: PadAxis
    AxisNegative = 5,  // code: PadAxis (sticks only)
    KeyPosition = 6,   // code: letter at this physical position on a US keyboard (A..Z)
};

// The wheel's two directions are buttons a notch holds for a moment (input/impulses.h).
enum class MouseButton : std::uint8_t { Left, Right, Middle, X1, X2, WheelUp, WheelDown };
inline constexpr std::size_t kMouseButtonCount = 7;

struct InputSource {
    SourceKind kind = SourceKind::None;
    std::uint8_t code = 0;
    [[nodiscard]] constexpr bool empty() const noexcept {
        return kind == SourceKind::None;
    }
    friend constexpr bool operator==(InputSource, InputSource) noexcept = default;
};

inline constexpr std::size_t kBindingSlots = 4;
using TargetBindings = std::array<InputSource, kBindingSlots>;

struct BindingTable {
    std::array<TargetBindings, kGameInputCount> targets{};
    [[nodiscard]] TargetBindings& operator[](GameInput t) noexcept {
        return targets[static_cast<std::size_t>(t)];
    }
    [[nodiscard]] const TargetBindings& operator[](GameInput t) const noexcept {
        return targets[static_cast<std::size_t>(t)];
    }
    friend bool operator==(const BindingTable&, const BindingTable&) = default;
};

// Unified gamepad state. Bits 0..15 are the XInput wButtons layout, so an
// XINPUT_GAMEPAD word is a valid button mask; the two reserved XInput bits
// carry Home/Capture and bits 16..24 the extra buttons of the Pro Controller 2,
// the DualSense family and the Steam Controller. Face buttons are positional:
// South is Xbox A, Nintendo B and PlayStation Cross.
namespace pad {
inline constexpr unsigned kDpadUpBit = 0;
inline constexpr unsigned kDpadDownBit = 1;
inline constexpr unsigned kDpadLeftBit = 2;
inline constexpr unsigned kDpadRightBit = 3;
inline constexpr unsigned kStartBit = 4;   // Xbox Menu, Nintendo Plus
inline constexpr unsigned kBackBit = 5;    // Xbox View, Nintendo Minus
inline constexpr unsigned kLeftStickBit = 6;
inline constexpr unsigned kRightStickBit = 7;
inline constexpr unsigned kLeftShoulderBit = 8;   // LB / L
inline constexpr unsigned kRightShoulderBit = 9;  // RB / R
inline constexpr unsigned kHomeBit = 10;     // Guide, Home, PS button, Steam button
inline constexpr unsigned kCaptureBit = 11;  // Capture, touchpad click, quick access button
inline constexpr unsigned kSouthBit = 12;
inline constexpr unsigned kEastBit = 13;
inline constexpr unsigned kWestBit = 14;
inline constexpr unsigned kNorthBit = 15;
inline constexpr unsigned kGripLeftBit = 16;   // Pro Controller 2 GL, Edge left paddle, Steam L4
inline constexpr unsigned kGripRightBit = 17;  // Pro Controller 2 GR, Edge right paddle, Steam R4
inline constexpr unsigned kChatBit = 18;       // Pro Controller 2 C, DualSense mute
inline constexpr unsigned kGripLeft2Bit = 19;   // Steam L5
inline constexpr unsigned kGripRight2Bit = 20;  // Steam R5
inline constexpr unsigned kLeftPadBit = 21;     // Steam left trackpad click
inline constexpr unsigned kRightPadBit = 22;    // Steam right trackpad click
inline constexpr unsigned kFnLeftBit = 23;      // DualSense Edge left Fn
inline constexpr unsigned kFnRightBit = 24;     // DualSense Edge right Fn
inline constexpr unsigned kButtonBitCount = 25;
[[nodiscard]] constexpr std::uint32_t bit(unsigned index) noexcept {
    return 1u << index;
}
}  // namespace pad

enum class PadAxis : std::uint8_t {
    LeftX,
    LeftY,   // up positive
    RightX,
    RightY,  // up positive
    LeftTrigger,   // 0..1
    RightTrigger,  // 0..1
};
inline constexpr std::size_t kPadAxisCount = 6;

struct PadSample {
    bool connected = false;
    ControlScheme scheme = ControlScheme::Xbox;
    std::uint32_t buttons = 0;
    // Sticks -1..1 after the scheme's deadzone; triggers 0..1.
    std::array<float, kPadAxisCount> axes{};
};

// Keyboard levels for all 256 virtual keys plus mouse buttons.
struct KeyboardMouseLevels {
    std::array<std::uint64_t, 4> keys{};
    std::uint32_t letter_positions = 0;
    std::uint8_t mouse = 0;  // bit per MouseButton
    void set_key(std::uint8_t vk, bool down) noexcept {
        const std::uint64_t mask = std::uint64_t{1} << (vk & 63u);
        if (down) keys[vk >> 6u] |= mask; else keys[vk >> 6u] &= ~mask;
    }
    [[nodiscard]] bool key(std::uint8_t vk) const noexcept {
        return ((keys[vk >> 6u] >> (vk & 63u)) & 1u) != 0u;
    }
    // Adds another's keys, places and buttons as down (a reader's levels with the presses since its last take, P-075).
    void add(const KeyboardMouseLevels& other) noexcept {
        for (std::size_t i = 0; i < keys.size(); ++i) keys[i] |= other.keys[i];
        letter_positions |= other.letter_positions;
        mouse = static_cast<std::uint8_t>(mouse | other.mouse);
    }
    void set_position(std::uint8_t letter, bool down) noexcept {
        if (letter < 'A' || letter > 'Z') return;
        const auto mask = std::uint32_t{1} << (letter - 'A');
        if (down) letter_positions |= mask; else letter_positions &= ~mask;
    }
    [[nodiscard]] bool position(std::uint8_t letter) const noexcept {
        return letter >= 'A' && letter <= 'Z' && ((letter_positions >> (letter - 'A')) & 1u) != 0u;
    }
    [[nodiscard]] bool mouse_button(MouseButton b) const noexcept {
        return ((mouse >> static_cast<unsigned>(b)) & 1u) != 0u;
    }
};

enum class MotionShake : std::uint8_t { Off, Remote, Nunchuk };
inline constexpr std::uint8_t kShakeSensitivitySteps = 5;

struct SchemeTuning {
    float stick_deadzone = 0.0f;    // fraction of full deflection
    float pointer_deadzone = 0.0f;  // fraction of full deflection
    // The move stick's feel (galaxy/input/stick_shape.h): the push that counts as full (an outer dead zone) and the
    // response curve's exponent on the band between; and the travel from which a trigger presses (0..1).
    float stick_outer = 1.0f;
    float stick_curve = 1.0f;
    float trigger_threshold = 96.0f / 255.0f;
    float pointer_speed = 1.6f;     // pointer units per second at full input
    bool invert_pointer_y = false;
    MotionShake motion_shake = MotionShake::Off;
    std::uint8_t shake_sensitivity = 3;  // 1 (strong shake) .. 5 (light)
    // MOUSE SHAKE, the keyboard and mouse's own: shaking the mouse or pen spins. 0 off, 1 low .. 3 high
    // (input/impulses.h ShakeDetector).
    std::uint8_t mouse_shake = 0;
    bool gyro_pointer = false;
    float gyro_sensitivity = 1.0f;  // 1: a picture width per 40 degrees of turn
    // A family with no motion of its own, while the device's sensors stand in for them (input/device_motion.h): its
    // pointer by the gyroscope, and what its shake does.
    bool stand_in_pointer = true;
    MotionShake stand_in_shake = MotionShake::Remote;
    // The touch surface (scheme_has_touch) moves the pointer as a finger moves on it: the surface's width
    // `touch_sensitivity` picture widths.
    bool touch_pointer = false;
    float touch_sensitivity = 1.0f;
    // A controller pointer that stays within pointer_hide_radius (pointer
    // units) of where it settled for pointer_hide_seconds disappears; a gyro
    // pointer comes back with recenter, a stick pointer also when moved;
    // 0 seconds never hides (pointer_control.h PointerRestHide).
    float pointer_hide_seconds = 0.0f;
    float pointer_hide_radius = 0.12f;
    // Controllers: vibration on/off and strength in percent, 10..100 in steps
    // of 10 (rumble.h).
    bool vibration = true;
    std::uint8_t rumble = 50;
    friend bool operator==(const SchemeTuning&, const SchemeTuning&) = default;
};

struct ControlsConfig {
    std::array<BindingTable, kControlSchemeCount> tables{};
    std::array<SchemeTuning, kControlSchemeCount> tuning{};
    [[nodiscard]] BindingTable& table(ControlScheme s) noexcept {
        return tables[static_cast<std::size_t>(s)];
    }
    [[nodiscard]] const BindingTable& table(ControlScheme s) const noexcept {
        return tables[static_cast<std::size_t>(s)];
    }
    [[nodiscard]] SchemeTuning& tune(ControlScheme s) noexcept {
        return tuning[static_cast<std::size_t>(s)];
    }
    [[nodiscard]] const SchemeTuning& tune(ControlScheme s) const noexcept {
        return tuning[static_cast<std::size_t>(s)];
    }
    friend bool operator==(const ControlsConfig&, const ControlsConfig&) = default;
};

[[nodiscard]] constexpr bool scheme_is_gamepad(ControlScheme s) noexcept {
    return s != ControlScheme::Keyboard;
}
[[nodiscard]] constexpr bool scheme_has_motion(ControlScheme s) noexcept {
    return s == ControlScheme::SwitchPro || s == ControlScheme::SwitchPro2 ||
           s == ControlScheme::PlayStation || s == ControlScheme::Steam;
}
// A touch surface: the PlayStation controllers' touchpad, the Steam controllers' right trackpad.
[[nodiscard]] constexpr bool scheme_has_touch(ControlScheme s) noexcept {
    return s == ControlScheme::PlayStation || s == ControlScheme::Steam;
}
// Switch, PlayStation, Steam and generic controllers are read from their HID
// reports (controller_hid.h); Xbox controllers through XInput.
[[nodiscard]] constexpr bool scheme_uses_hid(ControlScheme s) noexcept {
    return s != ControlScheme::Keyboard && s != ControlScheme::Xbox;
}
// The unified button bits a scheme's controllers have; the others never bind.
// Xbox has no readable Guide/Share (XInput), the Pro Controller has no grips.
[[nodiscard]] constexpr std::uint32_t scheme_button_mask(ControlScheme s) noexcept {
    constexpr std::uint32_t kBase = (1u << pad::kHomeBit) - 1u;
    constexpr std::uint32_t kHomeCapture = pad::bit(pad::kHomeBit) | pad::bit(pad::kCaptureBit);
    constexpr std::uint32_t kFace = 0xf000u;
    constexpr std::uint32_t kGrips = pad::bit(pad::kGripLeftBit) | pad::bit(pad::kGripRightBit);
    switch (s) {
    case ControlScheme::Keyboard: return 0u;
    case ControlScheme::Xbox: return kBase | kFace;
    case ControlScheme::SwitchPro: return kBase | kHomeCapture | kFace;
    case ControlScheme::SwitchPro2: return kBase | kHomeCapture | kFace | kGrips | pad::bit(pad::kChatBit);
    case ControlScheme::PlayStation:
        return kBase | kHomeCapture | kFace | kGrips | pad::bit(pad::kChatBit) | pad::bit(pad::kFnLeftBit) |
               pad::bit(pad::kFnRightBit);
    case ControlScheme::Steam:
        return kBase | kHomeCapture | kFace | kGrips | pad::bit(pad::kGripLeft2Bit) |
               pad::bit(pad::kGripRight2Bit) | pad::bit(pad::kLeftPadBit) | pad::bit(pad::kRightPadBit);
    case ControlScheme::Generic: return (1u << pad::kFnLeftBit) - 1u;  // a HID pad has no Fn buttons
    }
    return 0u;
}

// A key (virtual-key code) one of `bindings` names as a key; KeyPosition sources are to be turned into keys first
// (key_positions.h key_position_labels).
// Shift, Control and Alt match with and without a side (Windows' window keys come without one).
[[nodiscard]] constexpr bool bindings_take_key(const TargetBindings& bindings, std::uint8_t vk) noexcept {
    // VK_SHIFT, VK_CONTROL, VK_MENU for their left and right keys (0xA0 .. 0xA5); any other key itself.
    const auto unsided = [](std::uint8_t key) {
        return key >= 0xA0u && key <= 0xA5u ? static_cast<std::uint8_t>(0x10u + (key - 0xA0u) / 2u) : key;
    };
    for (const InputSource& source : bindings) {
        if (source.kind == SourceKind::Key && vk != 0u &&
            (source.code == vk || source.code == unsided(vk) || unsided(source.code) == vk)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] BindingTable default_binding_table(ControlScheme scheme);
// The defaults of controls versions 1, 2 and 3, kept for migration.
[[nodiscard]] BindingTable legacy_binding_table(ControlScheme scheme);
[[nodiscard]] BindingTable version2_binding_table(ControlScheme scheme);
[[nodiscard]] BindingTable version3_binding_table(ControlScheme scheme);
[[nodiscard]] SchemeTuning legacy_scheme_tuning(ControlScheme scheme);
// runtime_settings.ini `controls_version`; files without it are version 1.
inline constexpr unsigned kControlsVersion = 7;
// Version 3 still-pointer defaults (pads), replaced in version 4.
inline constexpr float kVersion3PointerHideSeconds = 4.0f;
inline constexpr float kVersion3PointerHideRadius = 0.03f;
// Version 4 still-pointer time and vibration strength, replaced in version 5.
inline constexpr float kVersion4PointerHideSeconds = 2.0f;
// The controller pointer's rest-hide time until version 7.
inline constexpr float kVersion6PointerHideSeconds = 4.0f;
inline constexpr std::uint8_t kVersion4Rumble = 100;
// For a file of `version`: every binding list that still equals an older
// version's default takes the current default, the gyro switch of a version-1
// file, the still-pointer timing of a version-3 or 4 file and the vibration
// strength of a version-4 file their new defaults; values the player changed
// stay. Returns the number of entries changed.
unsigned migrate_legacy_controls(ControlsConfig& config, unsigned version) noexcept;
[[nodiscard]] SchemeTuning default_scheme_tuning(ControlScheme scheme);
[[nodiscard]] ControlsConfig default_controls_config();

// Stable ini identifiers and overlay labels.
[[nodiscard]] const char* control_scheme_id(ControlScheme scheme) noexcept;
[[nodiscard]] const char* control_scheme_label(ControlScheme scheme) noexcept;
[[nodiscard]] const char* game_input_id(GameInput target) noexcept;
[[nodiscard]] const char* game_input_label(GameInput target) noexcept;
[[nodiscard]] std::optional<ControlScheme> parse_control_scheme(std::string_view id) noexcept;
[[nodiscard]] std::optional<GameInput> parse_game_input(std::string_view id) noexcept;

// Textual source names are per scheme: "A" on a Switch scheme is the east
// face button, on Xbox the south one. Keyboard names are key names
// ("Space", "LShift", "W", "Num1") and "MouseLeft".."Mouse5",
// "MouseWheelUp", "MouseWheelDown".
[[nodiscard]] std::string format_input_source(ControlScheme scheme, InputSource source);
[[nodiscard]] std::optional<InputSource> parse_input_source(
    ControlScheme scheme, std::string_view text);
// "None" for an empty list.
[[nodiscard]] std::string format_target_bindings(
    ControlScheme scheme, const TargetBindings& bindings);
// Comma-separated; unknown names fail the whole line (bindings unchanged).
[[nodiscard]] bool parse_target_bindings(
    ControlScheme scheme, std::string_view text, TargetBindings& bindings);

// Whether `source` may be bound to `target` in `scheme` (device class, analog
// targets refuse mouse buttons, Xbox has no readable Guide/Share, only the
// Pro Controller 2 has GL/GR/C).
[[nodiscard]] bool binding_source_allowed(
    ControlScheme scheme, GameInput target, InputSource source) noexcept;
// Appends `source` unless already present; a full list drops its last slot.
void add_binding(TargetBindings& bindings, InputSource source) noexcept;
// One source's level, 0 to 1: a key, letter position or mouse button on the keyboard; a button or axis of a pad
// (the mods' actions read their bindings with these, mod_actions.cpp).
[[nodiscard]] float keyboard_source_value(InputSource source, const KeyboardMouseLevels& levels) noexcept;
[[nodiscard]] float pad_source_value(InputSource source, const PadSample& sample) noexcept;

// `key` is the full ini key (e.g. "bind.xbox.a", "tune.switch_pro.motion").
// Returns false for keys this model does not own. Malformed values keep the
// previous value.
bool apply_controls_setting(ControlsConfig& config, std::string_view key, std::string_view value);
// All `bind.*` and `tune.*` lines, '\n'-terminated, C locale.
[[nodiscard]] std::string format_controls_settings(const ControlsConfig& config);
[[nodiscard]] ControlsConfig sanitize_controls_config(ControlsConfig config) noexcept;

// The Windows virtual key a key's name stands for ("A", "F5", "Space", "LShift"), as a key option takes it.
[[nodiscard]] std::optional<std::uint8_t> key_from_name(std::string_view name) noexcept;

// What a scheme's physical inputs ask of the Wii Remote + Nunchuk this report.
struct LogicalInput {
    std::uint32_t pressed = 0;  // game_input_bit per active target
    float stick_x = 0.0f;
    float stick_y = 0.0f;       // up positive
    float pointer_x = 0.0f;
    float pointer_y = 0.0f;     // up positive
    [[nodiscard]] bool held(GameInput target) const noexcept {
        return (pressed & game_input_bit(target)) != 0u;
    }
};

inline constexpr float kStickDirectionPress = 0.5f;
// Digital targets fed by a stick release below this once pressed, so a stick
// resting near kStickDirectionPress cannot chatter (a held D-pad is one press).
inline constexpr float kStickDirectionRelease = 0.35f;

[[nodiscard]] LogicalInput evaluate_keyboard_bindings(
    const BindingTable& table, const KeyboardMouseLevels& levels) noexcept;
// `trigger_threshold` (0..1) is the trigger press level for digital targets.
[[nodiscard]] LogicalInput evaluate_pad_bindings(
    const BindingTable& table, const PadSample& sample, float trigger_threshold) noexcept;
// `previous_pressed` (the last report's `pressed`) gives stick-fed digital
// targets their release hysteresis. A stick axis bound both to a pointer
// direction and to another target is the pointer when `sensor_pointing` is
// false and the other target when it is true (right stick = camera while the
// gyro or the touchpad points).
[[nodiscard]] LogicalInput evaluate_pad_bindings(
    const BindingTable& table, const PadSample& sample, float trigger_threshold,
    std::uint32_t previous_pressed, bool sensor_pointing) noexcept;
// The targets with an input another target is bound to as well (both act together): a bit per target. A stick
// direction bound to a pointer direction and to another target is no such input: the stick drives one of them at a
// time (evaluate_pad_bindings' `sensor_pointing`).
[[nodiscard]] std::uint32_t shared_binding_targets(const BindingTable& table) noexcept;
// Buttons OR; each analog axis keeps the larger magnitude.
[[nodiscard]] LogicalInput merge_logical_input(const LogicalInput& a, const LogicalInput& b) noexcept;
// Game targets driven only by mouse buttons in `levels` (for the gated
// mouse-button path).
[[nodiscard]] std::uint32_t mouse_bound_targets(
    const BindingTable& table, std::uint8_t mouse_buttons) noexcept;

// Distinct virtual keys a keyboard table reads, in ascending order.
struct KeyList {
    std::array<std::uint8_t, kGameInputCount * kBindingSlots> keys{};
    std::size_t count = 0;
};
[[nodiscard]] KeyList referenced_keys(const BindingTable& table) noexcept;
[[nodiscard]] KeyList referenced_key_positions(const BindingTable& table) noexcept;

// The overlay chord/navigation word (native_settings_pad.h, XInput layout) for
// a unified button mask. Nintendo controllers swap the face buttons so their
// labelled A changes and B closes.
[[nodiscard]] constexpr std::uint16_t settings_pad_buttons(
    ControlScheme scheme, std::uint32_t buttons) noexcept {
    std::uint32_t word = buttons & 0xffffu;
    if (scheme == ControlScheme::SwitchPro || scheme == ControlScheme::SwitchPro2) {
        const std::uint32_t south = (word >> pad::kSouthBit) & 1u;
        const std::uint32_t east = (word >> pad::kEastBit) & 1u;
        const std::uint32_t west = (word >> pad::kWestBit) & 1u;
        const std::uint32_t north = (word >> pad::kNorthBit) & 1u;
        word &= ~(pad::bit(pad::kSouthBit) | pad::bit(pad::kEastBit) |
                  pad::bit(pad::kWestBit) | pad::bit(pad::kNorthBit));
        word |= (east << pad::kSouthBit) | (south << pad::kEastBit) |
                (north << pad::kWestBit) | (west << pad::kNorthBit);
    }
    return static_cast<std::uint16_t>(word);
}
// Inverse of settings_pad_buttons (the swap is its own inverse).
[[nodiscard]] constexpr std::uint32_t unified_from_settings_pad(
    ControlScheme scheme, std::uint16_t word, std::uint32_t extra_bits) noexcept {
    return static_cast<std::uint32_t>(settings_pad_buttons(scheme, word)) |
           (extra_bits & ~0xffffu);
}

// Binding capture: the first input that became active between `baseline`
// and `now` (button press, stick past 0.6 in a direction, trigger past 0.5).
[[nodiscard]] std::optional<InputSource> detect_pad_capture(
    const PadSample& baseline, const PadSample& now) noexcept;

// Process-wide controls (runtime_settings.cpp loads and saves them with the
// rest of runtime_settings.ini). The generation changes on every set so a
// consumer can cache a copy and refresh it with one atomic load per report.
[[nodiscard]] ControlsConfig get_controls_config();
void set_controls_config(const ControlsConfig& config);
[[nodiscard]] std::uint64_t controls_config_generation() noexcept;

// The game's button icons (its picture font's A, B, C, Z, 1, 2, Plus, Minus, HOME and Control Pad): the style they are
// drawn in and, for each, the controller's button its game button is bound to.
enum class ButtonIconStyle : std::uint8_t { Game, Xbox, Nintendo, PlayStation, Keyboard };
// The style of a controller family's icons: a generic controller (Stadia, Luna and any other) has Xbox's by place.
[[nodiscard]] constexpr ButtonIconStyle button_icon_style(ControlScheme scheme) noexcept {
    switch (scheme) {
    case ControlScheme::Xbox:
    case ControlScheme::Steam:
    case ControlScheme::Generic: return ButtonIconStyle::Xbox;
    case ControlScheme::SwitchPro:
    case ControlScheme::SwitchPro2: return ButtonIconStyle::Nintendo;
    case ControlScheme::PlayStation: return ButtonIconStyle::PlayStation;
    case ControlScheme::Keyboard: break;
    }
    return ButtonIconStyle::Game;
}
// What gave player 1 input last, as the Auto icon style takes it: nothing yet (or the controller that did has gone), a
// key or mouse button, the touch controls, a controller.
enum class LastInput : std::uint8_t { None, Keyboard, Touch, Pad };
// The Auto icon style, every host's rule: the keyboard's after a key or mouse button, and with nothing yet where a
// keyboard is at hand (a desktop; a phone or tablet with one attached); always in the keyboard and mouse input mode,
// never in the controller one. Else the family of the controller in use (or remembered while attached), else the
// game's own pictures (the touch controls; the controller mode before a controller is used). A real Wii Remote's own
// pictures are the host's to choose before this.
[[nodiscard]] constexpr ButtonIconStyle auto_icon_style(LastInput last, std::optional<ControlScheme> pad, bool keyboard_at_hand,
                                                        bool keyboard_mode, bool controller_mode) noexcept {
    const bool keyboard_last = last == LastInput::Keyboard || (last == LastInput::None && keyboard_at_hand);
    if (keyboard_mode || (!controller_mode && keyboard_last)) {
        return ButtonIconStyle::Keyboard;
    }
    return pad.has_value() ? button_icon_style(*pad) : ButtonIconStyle::Game;
}
// A model whose buttons are not its family's (ControllerInfo::icons): the DualShock 3's Select and Start, the GameCube
// pad's face buttons, analog L and R, ZL and Z shoulders and Start, the Steam controllers' Steam button, quick access,
// back buttons and trackpads (Xbox style), the DualSense Edge's back paddles and Fn buttons (PlayStation style).
enum class ButtonIconModel : std::uint8_t { Standard, Sixaxis, GameCube, Steam, DualSenseEdge };
enum class ButtonIcon : std::uint8_t { A, B, C, Z, One, Two, Plus, Minus, Home, Pad };
inline constexpr std::size_t kButtonIconCount = 10;
// What an icon shows: the game's own (Keep); a face button by place (0 south, 1 east, 2 west, 3 north); a shoulder, a
// trigger or a stick's click (0 left, 1 right); Start (Xbox Menu, Plus, Options), Back (View, Minus, Share or Create),
// Home; a D-pad direction (0 up, 1 down, 2 left, 3 right; on a keyboard the four keys, ButtonIconSpec::pad_keys); a key or mouse button by its key icon;
// Capture (Share, the touchpad's click, Steam's quick access); Chat (Pro Controller 2 C, DualSense mute); a grip (0 left,
// 1 right, 2 and 3 the Steam Controller's second pair, 4 and 5 the DualSense Edge's left and right Fn buttons); a trackpad's click (0 left, 1 right); a stick's direction (0 up,
// 1 down, 2 left, 3 right; 4 on the right stick's).
enum class ButtonGlyph : std::uint8_t {
    Keep, Face, Shoulder, Trigger, Stick, Start, Back, Home, Dpad, Key, Capture, Chat, Grip, Trackpad, StickAxis };
// The keyboard's icons: one for each key and mouse button (the game API's NEBULA_KEY_*, which these mirror), the keys
// from kKeyIconLayoutFirst printing what the keyboard's layout puts on them, kKeyIconOther any key without its own.
inline constexpr std::uint8_t kKeyIconLayoutFirst = 107;
inline constexpr std::size_t kKeyIconLayoutCount = 13;
inline constexpr std::uint8_t kKeyIconMouseLeft = kKeyIconLayoutFirst + kKeyIconLayoutCount;
inline constexpr std::uint8_t kKeyIconOther = kKeyIconMouseLeft + 5;
inline constexpr std::uint8_t kKeyIconCount = kKeyIconOther + 1;
inline constexpr std::uint8_t kKeyIconNone = 0xFF;  // a D-pad direction with no key
// The key icon of a key or mouse button; nullopt for any other input.
[[nodiscard]] std::optional<std::uint8_t> key_icon(InputSource source) noexcept;
// The name keyboards print on a key without its own icon (volume, media, browser, mail and input-method keys), in
// capitals, at most 6 letters; any other key's virtual-key code ("VK5F").
[[nodiscard]] std::array<char, 8> key_icon_name(std::uint8_t vk) noexcept;
// The virtual key of layout key icon `index` (0 .. kKeyIconLayoutCount - 1).
[[nodiscard]] std::uint8_t key_icon_layout_key(std::size_t index) noexcept;
struct ButtonIconSpec {
    ButtonIconStyle style = ButtonIconStyle::Game;
    ButtonIconModel model = ButtonIconModel::Standard;
    std::array<ButtonGlyph, kButtonIconCount> glyphs{};
    std::array<std::uint8_t, kButtonIconCount> places{};
    // Keyboard: the D-pad's up, down, left and right keys (kKeyIconNone: none), and what the layout keys print (UCS-2
    // capitals; 0: the US label).
    std::array<std::uint8_t, 4> pad_keys{kKeyIconNone, kKeyIconNone, kKeyIconNone, kKeyIconNone};
    std::array<std::uint16_t, kKeyIconLayoutCount> layout{};
    // Keyboard: an icon on kKeyIconOther: its key's name as keyboards print it (capitals, at most 6), else empty.
    std::array<std::array<char, 8>, kButtonIconCount> other{};
    // The spin's input (GameInput::Shake), for the game's text that teaches a shake of the Wii Remote ("Shake [remote] to
    // skate") where no remote is in use (F-001): Keep where nothing on this controller spins, or a key without its own icon.
    ButtonGlyph spin_glyph = ButtonGlyph::Keep;
    std::uint8_t spin_place = 0u;
    friend bool operator==(const ButtonIconSpec&, const ButtonIconSpec&) = default;
};
// The icons in `style` for a controller's `table`: each game button's first controller input (the keyboard's: its first
// key or mouse button). In menus B is the button that goes back there (JumpBack's), in play the game's B. HOME shows
// its input, but on the controller's own home button the game's HOME (the Steam model's Steam button its own); the
// Control Pad keeps the game's on a controller; the keyboard shows HOME's key and the Control Pad's four. `model` counts
// only in its family's style. The spin shows the Shake input's first (the keyboard's: its first key with an icon of its own).
[[nodiscard]] ButtonIconSpec button_icon_spec(ButtonIconStyle style, const BindingTable& table, bool menu,
                                              ButtonIconModel model = ButtonIconModel::Standard) noexcept;

}  // namespace galaxy::input
