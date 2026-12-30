// Remappable controls: binding model, ini round trip, evaluation, chord
// mapping, Switch report decoding, the motion integrator, pointer ownership,
// the stick pointer, the jump/back context rule, tilt sections, vibration and
// settings migration.

#include "galaxy/display_aspect.h"
#include "galaxy/input_bindings.h"
#include "galaxy/input/device_motion.h"
#include "galaxy/ui/controls_rows.h"
#include "galaxy/input/key_positions.h"
#include "galaxy/menu_pads.h"
#include "galaxy/native_input.h"
#include "galaxy/native_settings_pad.h"
#include "galaxy/pointer_control.h"
#include "galaxy/rumble.h"
#include "galaxy/switch_controller.h"
#include "galaxy/tilt.h"

#include "galaxy/virtual_keys.h"
#if defined(_WIN32)
#include <Xinput.h>
#else
// The pad's button bits are XInput's on every platform (input_bindings.h kSouthBit and the rest); Xinput.h's values.
constexpr unsigned XINPUT_GAMEPAD_LEFT_SHOULDER = 0x0100u;
constexpr unsigned XINPUT_GAMEPAD_A = 0x1000u;
constexpr int XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE = 7849;
#endif

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace galaxy::input;

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
        ++g_failures;
    }
}

bool approx(float a, float b, float tolerance = 1e-4f) {
    return std::fabs(a - b) <= tolerance;
}

void test_names_round_trip() {
    for (std::size_t s = 0; s < kControlSchemeCount; ++s) {
        const auto scheme = static_cast<ControlScheme>(s);
        expect(parse_control_scheme(control_scheme_id(scheme)) == scheme, "scheme id round trip");
        const BindingTable table = default_binding_table(scheme);
        for (std::size_t t = 0; t < kGameInputCount; ++t) {
            const auto target = static_cast<GameInput>(t);
            expect(parse_game_input(game_input_id(target)) == target, "target id round trip");
            const std::string text = format_target_bindings(scheme, table[target]);
            TargetBindings parsed{};
            expect(parse_target_bindings(scheme, text, parsed), "default bindings parse");
            expect(parsed == table[target], "default bindings round trip");
            for (const InputSource& source : table[target]) {
                if (source.empty()) continue;
                expect(binding_source_allowed(scheme, target, source), "defaults are allowed sources");
            }
        }
    }
    // Every virtual key formats to a name that parses back.
    for (unsigned vk = 1; vk < 256; ++vk) {
        const InputSource source{SourceKind::Key, static_cast<std::uint8_t>(vk)};
        const std::string name = format_input_source(ControlScheme::Keyboard, source);
        const auto parsed = parse_input_source(ControlScheme::Keyboard, name);
        expect(parsed.has_value() && *parsed == source, "virtual key name round trip");
    }
    // Pad names per scheme.
    for (ControlScheme scheme : {ControlScheme::Xbox, ControlScheme::SwitchPro, ControlScheme::SwitchPro2,
                                 ControlScheme::PlayStation, ControlScheme::Steam, ControlScheme::Generic}) {
        for (unsigned bit = 0; bit < pad::kButtonBitCount; ++bit) {
            const InputSource source{SourceKind::Button, static_cast<std::uint8_t>(bit)};
            const auto parsed = parse_input_source(scheme, format_input_source(scheme, source));
            expect(parsed.has_value() && *parsed == source, "pad button name round trip");
        }
        for (unsigned axis = 0; axis < kPadAxisCount; ++axis) {
            const InputSource pos{SourceKind::AxisPositive, static_cast<std::uint8_t>(axis)};
            expect(parse_input_source(scheme, format_input_source(scheme, pos)) == pos, "axis+ round trip");
            if (axis < 4u) {
                const InputSource neg{SourceKind::AxisNegative, static_cast<std::uint8_t>(axis)};
                expect(parse_input_source(scheme, format_input_source(scheme, neg)) == neg, "axis- round trip");
            }
        }
    }
    expect(format_input_source(ControlScheme::Xbox, {SourceKind::Button, pad::kSouthBit}) == "A",
           "Xbox south is A");
    expect(format_input_source(ControlScheme::SwitchPro, {SourceKind::Button, pad::kSouthBit}) == "B",
           "Nintendo south is B");
    expect(format_input_source(ControlScheme::SwitchPro, {SourceKind::AxisPositive, 5}) == "ZR",
           "Nintendo right trigger is ZR");
    TargetBindings bad{};
    bad[0] = {SourceKind::Key, 'X'};
    expect(!parse_target_bindings(ControlScheme::Keyboard, "Space, NoSuchKey", bad) &&
               bad[0] == InputSource{SourceKind::Key, 'X'},
           "an unknown name rejects the line and keeps the bindings");
    expect(!binding_source_allowed(ControlScheme::Keyboard, GameInput::StickUp,
                                   {SourceKind::Mouse, 0}),
           "mouse buttons cannot drive the stick");
    expect(!binding_source_allowed(ControlScheme::Xbox, GameInput::Home,
                                   {SourceKind::Button, pad::kHomeBit}),
           "XInput cannot read Guide");
    expect(binding_source_allowed(ControlScheme::SwitchPro2, GameInput::C,
                                  {SourceKind::Button, pad::kGripLeftBit}) &&
               !binding_source_allowed(ControlScheme::SwitchPro, GameInput::C,
                                       {SourceKind::Button, pad::kGripLeftBit}),
           "GL exists only on the Pro Controller 2");
}

void test_ini_round_trip() {
    ControlsConfig config = default_controls_config();
    config.table(ControlScheme::Xbox)[GameInput::A] = {};
    add_binding(config.table(ControlScheme::Xbox)[GameInput::A], {SourceKind::Button, pad::kNorthBit});
    add_binding(config.table(ControlScheme::Keyboard)[GameInput::NunchukShake], {SourceKind::Key, 'F'});
    config.tune(ControlScheme::SwitchPro).gyro_pointer = false;
    config.tune(ControlScheme::SwitchPro2).gyro_sensitivity = 1.7f;
    config.tune(ControlScheme::SwitchPro).shake_sensitivity = 5;
    config.tune(ControlScheme::SwitchPro2).motion_shake = MotionShake::Nunchuk;
    config.tune(ControlScheme::Xbox).pointer_speed = 3.7f;
    config.tune(ControlScheme::Keyboard).invert_pointer_y = true;
    config.tune(ControlScheme::Xbox).vibration = false;
    config.tune(ControlScheme::SwitchPro).rumble = 70;
    const std::string text = format_controls_settings(config);
    ControlsConfig parsed = default_controls_config();
    std::size_t lines = 0;
    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t end = text.find('\n', start);
        const std::string line = text.substr(start, end - start);
        start = end + 1u;
        const std::size_t eq = line.find('=');
        expect(eq != std::string::npos, "every line is key=value");
        expect(apply_controls_setting(parsed, line.substr(0, eq), line.substr(eq + 1u)), "line is owned");
        ++lines;
    }
    expect(lines >= kControlSchemeCount * kGameInputCount, "one line per binding");
    expect(parsed == config, "controls survive the ini round trip exactly");
    expect(text.find("bind.keyboard.a=Space, Enter, MouseLeft\n") != std::string::npos,
           "keyboard A line is stable text");
    expect(text.find("bind.xbox.b=LB\n") != std::string::npos, "xbox B line is stable text");
    expect(text.find("bind.xbox.jump_back=B\n") != std::string::npos, "xbox jump/back line is stable text");
    expect(text.find("bind.switch_pro.a=A\n") != std::string::npos, "switch A line is stable text");
    expect(text.find("tune.xbox.vibration=0\n") != std::string::npos &&
               text.find("tune.switch_pro.rumble=70\n") != std::string::npos &&
               text.find("tune.switch_pro2.vibration=1\n") != std::string::npos &&
               text.find("tune.switch_pro2.rumble=50\n") != std::string::npos &&
               text.find("tune.keyboard.rumble") == std::string::npos &&
               text.find("tune.keyboard.vibration") == std::string::npos,
           "vibration lines (controllers only, default on at 50%)");
    ControlsConfig snapped = default_controls_config();
    expect(apply_controls_setting(snapped, "tune.switch_pro2.rumble", "65") &&
               snapped.tune(ControlScheme::SwitchPro2).rumble == 60u,
           "vibration strength snaps to the nearest 10%, ties down");
    expect(apply_controls_setting(snapped, "tune.xbox.rumble", "loud") &&
               snapped.tune(ControlScheme::Xbox).rumble == 50u,
           "malformed vibration strength keeps the previous value");
    expect(apply_controls_setting(snapped, "tune.xbox.rumble", "0") &&
               !snapped.tune(ControlScheme::Xbox).vibration && snapped.tune(ControlScheme::Xbox).rumble == 50u,
           "a version-4 strength of 0 turns vibration off");
    expect(!apply_controls_setting(parsed, "audio_master_gain", "1"), "foreign keys are not owned");
    ControlsConfig malformed = default_controls_config();
    expect(apply_controls_setting(malformed, "tune.xbox.pointer_speed", "fast"), "malformed tune is owned");
    expect(malformed == default_controls_config(), "malformed value keeps the previous value");
    // Deadzone default reproduces the XInput constant exactly.
    const float dz = default_scheme_tuning(ControlScheme::Xbox).stick_deadzone;
    expect(std::lround(dz * 32767.0f) == XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE, "xbox left deadzone default");
}

void test_evaluation() {
    const ControlsConfig config = default_controls_config();
    KeyboardMouseLevels levels{};
    levels.set_key('W', true);
    levels.set_key('D', true);
    levels.set_key(VK_RETURN, true);
    levels.set_key('L', true);
    levels = project_key_positions(levels, KeyPositionMap{});
    LogicalInput kb = evaluate_keyboard_bindings(config.table(ControlScheme::Keyboard), levels);
    expect(kb.held(GameInput::A) && !kb.held(GameInput::B), "Enter presses A");
    expect(approx(kb.stick_x, 1.0f) && approx(kb.stick_y, 1.0f), "WD gives up-right stick");
    expect(approx(kb.pointer_x, 1.0f) && approx(kb.pointer_y, 0.0f), "L moves the pointer right");
    levels.set_key('A', true);
    levels = project_key_positions(levels, KeyPositionMap{});
    kb = evaluate_keyboard_bindings(config.table(ControlScheme::Keyboard), levels);
    expect(approx(kb.stick_x, 0.0f), "A and D cancel like the fixed map");
    // The HOME Menu closes with the keyboard's HOME binding (key_opens_home): its places turned into keys.
    {
        const BindingTable keys = key_position_labels(config.table(ControlScheme::Keyboard), KeyPositionMap{});
        bool any = false;
        for (unsigned vk = 1u; vk < 256u; ++vk) {
            if (bindings_take_key(keys[GameInput::Home], static_cast<std::uint8_t>(vk))) {
                any = true;
                expect(evaluate_keyboard_bindings(config.table(ControlScheme::Keyboard),
                                                  project_key_positions([vk] {
                                                      KeyboardMouseLevels one{};
                                                      one.set_key(static_cast<std::uint8_t>(vk), true);
                                                      return one;
                                                  }(), KeyPositionMap{}))
                           .held(GameInput::Home),
                       "a key that closes the HOME Menu is one that presses HOME");
            }
        }
        expect(any, "the default keyboard gives HOME a key");
        TargetBindings rebound{};
        rebound[0] = InputSource{SourceKind::Key, static_cast<std::uint8_t>('J')};
        expect(bindings_take_key(rebound, 'J') && !bindings_take_key(rebound, 'H') && !bindings_take_key(rebound, 0u),
               "a rebound HOME: its own key, no other");
        rebound[0] = InputSource{SourceKind::Key, std::uint8_t{0xA4}};
        expect(bindings_take_key(rebound, std::uint8_t{0x12}) && !bindings_take_key(rebound, std::uint8_t{0xA5}),
               "a bound left Alt: Alt without a side is it, the right Alt is not");
    }
    levels = {};
    levels.mouse = 1u << static_cast<unsigned>(MouseButton::Right);
    expect(mouse_bound_targets(config.table(ControlScheme::Keyboard), levels.mouse) ==
               game_input_bit(GameInput::B),
           "right mouse button drives B");

    PadSample sample{};
    sample.connected = true;
    sample.scheme = ControlScheme::Xbox;
    sample.buttons = XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_LEFT_SHOULDER;
    sample.axes[static_cast<std::size_t>(PadAxis::LeftX)] = -0.4f;
    sample.axes[static_cast<std::size_t>(PadAxis::RightY)] = 0.8f;
    sample.axes[static_cast<std::size_t>(PadAxis::RightTrigger)] = 96.0f / 255.0f;
    const float threshold = 96.0f / 255.0f;
    LogicalInput pad = evaluate_pad_bindings(config.table(ControlScheme::Xbox), sample, threshold);
    expect(pad.held(GameInput::A) && pad.held(GameInput::B), "XInput A and LB map to A and B");
    expect(pad.held(GameInput::Shake) && !pad.held(GameInput::Z), "right trigger at the threshold spins");
    expect(approx(pad.stick_x, -0.4f) && !pad.held(GameInput::StickLeft), "analog stick passes through");
    expect(approx(pad.pointer_y, 0.8f), "right stick drives the pointer");
    sample.axes[static_cast<std::size_t>(PadAxis::RightTrigger)] = 95.0f / 255.0f;
    pad = evaluate_pad_bindings(config.table(ControlScheme::Xbox), sample, threshold);
    expect(!pad.held(GameInput::Z), "below the threshold the trigger is released");

    // Axis direction bound to a digital target.
    BindingTable custom = config.table(ControlScheme::Xbox);
    custom[GameInput::One] = {};
    add_binding(custom[GameInput::One], {SourceKind::AxisNegative, static_cast<std::uint8_t>(PadAxis::LeftY)});
    sample = {};
    sample.connected = true;
    sample.axes[static_cast<std::size_t>(PadAxis::LeftY)] = -0.49f;
    expect(!evaluate_pad_bindings(custom, sample, threshold).held(GameInput::One), "half axis below 0.5");
    sample.axes[static_cast<std::size_t>(PadAxis::LeftY)] = -0.5f;
    expect(evaluate_pad_bindings(custom, sample, threshold).held(GameInput::One), "half axis at 0.5");
    sample.connected = false;
    expect(evaluate_pad_bindings(custom, sample, threshold).pressed == 0u, "disconnected pad is neutral");

    LogicalInput a{};
    a.pressed = game_input_bit(GameInput::A);
    a.stick_x = 0.3f;
    LogicalInput b{};
    b.pressed = game_input_bit(GameInput::B);
    b.stick_x = -0.6f;
    const LogicalInput merged = merge_logical_input(a, b);
    expect(merged.held(GameInput::A) && merged.held(GameInput::B) && approx(merged.stick_x, -0.6f),
           "merge ORs buttons and keeps the larger axis");

    const KeyList keys = referenced_keys(config.table(ControlScheme::Keyboard));
    const KeyList positions = referenced_key_positions(config.table(ControlScheme::Keyboard));
    expect(keys.count + positions.count == 32u && positions.count == 13u,
           "default keyboard map keeps its 32 inputs across logical keys and physical positions");
}

void test_chord_and_capture() {
    using namespace settings_pad;
    // Switch Minus+Plus is the overlay chord.
    const std::uint32_t switch_chord = pad::bit(pad::kBackBit) | pad::bit(pad::kStartBit);
    expect((settings_pad_buttons(ControlScheme::SwitchPro, switch_chord) & kChord) == kChord,
           "Minus+Plus maps to the overlay chord");
    // Nintendo A (east) acts as the overlay's A; Nintendo B closes.
    expect(settings_pad_buttons(ControlScheme::SwitchPro2, pad::bit(pad::kEastBit)) == kA,
           "Nintendo A is the overlay A");
    expect(settings_pad_buttons(ControlScheme::SwitchPro, pad::bit(pad::kSouthBit)) == kB,
           "Nintendo B is the overlay B");
    expect(settings_pad_buttons(ControlScheme::Xbox, XINPUT_GAMEPAD_A) == kA, "Xbox A unchanged");
    const std::uint32_t buttons = pad::bit(pad::kEastBit) | pad::bit(pad::kWestBit) | pad::bit(pad::kGripLeftBit);
    expect(unified_from_settings_pad(ControlScheme::SwitchPro2,
                                     settings_pad_buttons(ControlScheme::SwitchPro2, buttons), buttons) == buttons,
           "the swap is its own inverse and keeps extra bits");
    NativeSettingsPadState state{};
    auto step = native_settings_pad_step(state, settings_pad_buttons(ControlScheme::SwitchPro, switch_chord),
                                         0.0f, 0.0f, false, 0u);
    expect(step.key_count == 1u && step.keys[0] == kKeyToggle && step.game_neutral,
           "Switch chord toggles the overlay and hides itself from the game");

    PadSample base{};
    base.connected = true;
    base.buttons = pad::bit(pad::kSouthBit);
    PadSample now = base;
    expect(!detect_pad_capture(base, now).has_value(), "a held button is not captured");
    now.buttons |= pad::bit(pad::kGripRightBit);
    expect(detect_pad_capture(base, now) == InputSource{SourceKind::Button, pad::kGripRightBit},
           "a new press is captured");
    now = base;
    now.axes[static_cast<std::size_t>(PadAxis::RightX)] = -0.7f;
    expect(detect_pad_capture(base, now) ==
               InputSource{SourceKind::AxisNegative, static_cast<std::uint8_t>(PadAxis::RightX)},
           "a stick direction is captured");
    now = base;
    now.axes[static_cast<std::size_t>(PadAxis::LeftTrigger)] = 0.9f;
    expect(detect_pad_capture(base, now) ==
               InputSource{SourceKind::AxisPositive, static_cast<std::uint8_t>(PadAxis::LeftTrigger)},
           "a trigger is captured");
}

std::vector<std::uint8_t> full_report() {
    std::vector<std::uint8_t> r(49, 0);
    r[0] = switch_hid::kReportFullState;
    return r;
}

void put_u12_pair(std::uint8_t* d, int x, int y) {
    d[0] = static_cast<std::uint8_t>(x & 0xff);
    d[1] = static_cast<std::uint8_t>(((x >> 8) & 0x0f) | ((y & 0x0f) << 4));
    d[2] = static_cast<std::uint8_t>(y >> 4);
}

void put_s16(std::uint8_t* d, int v) {
    d[0] = static_cast<std::uint8_t>(v & 0xff);
    d[1] = static_cast<std::uint8_t>((v >> 8) & 0xff);
}

void test_switch_pro_decoding() {
    using namespace switch_hid;
    // Factory stick calibration (left: max, center, min; right: center, min, max).
    std::array<std::uint8_t, 9> left_cal{};
    put_u12_pair(&left_cal[0], 1500, 1400);   // above
    put_u12_pair(&left_cal[3], 2000, 2100);   // center
    put_u12_pair(&left_cal[6], 1300, 1200);   // below
    const StickCal left = parse_left_stick_cal(left_cal);
    expect(left.x.center == 2000 && left.y.center == 2100 && left.x.above == 1500 &&
               left.y.above == 1400 && left.x.below == 1300 && left.y.below == 1200,
           "left stick calibration field order");
    std::array<std::uint8_t, 9> right_cal{};
    put_u12_pair(&right_cal[0], 2048, 2040);
    put_u12_pair(&right_cal[3], 1100, 1110);
    put_u12_pair(&right_cal[6], 1200, 1210);
    const StickCal right = parse_right_stick_cal(right_cal);
    expect(right.x.center == 2048 && right.y.center == 2040 && right.x.below == 1100 &&
               right.x.above == 1200 && right.y.above == 1210,
           "right stick calibration field order");
    std::array<std::uint8_t, 9> blank{};
    blank.fill(0xff);
    const StickCal fallback = parse_left_stick_cal(blank);
    expect(fallback.x.center == 2048 && fallback.x.above > 1000, "unprogrammed calibration falls back");
    expect(approx(normalize_stick(2000, left.x), 0.0f) &&
               approx(normalize_stick(2000 + 1125, left.x), 1.0f) &&
               approx(normalize_stick(2000 - 975, left.x), -1.0f) &&
               approx(normalize_stick(4095, left.x), 1.0f),
           "stick normalisation reaches full scale at 75% of the calibrated extent");

    auto r = full_report();
    r[3] = 0x08 | 0x80;  // A, ZR
    r[4] = 0x02 | 0x10;  // Plus, Home
    r[5] = 0x02 | 0x40;  // Up, L
    put_u12_pair(&r[6], 2000 + 1125, 2100);
    put_u12_pair(&r[9], 2048, 2040 + 700);
    put_s16(&r[13], 0);      // accel x
    put_s16(&r[15], 0);      // accel y
    put_s16(&r[17], 4096);   // accel z = 1 g flat
    put_s16(&r[19], 0);
    put_s16(&r[21], 0);
    put_s16(&r[23], 143);    // gyro z ~ 10 dps
    const ImuCal imu_cal{};
    DecodedState decoded{};
    expect(decode_pro_report(r, imu_cal, decoded), "0x30 decodes");
    expect(decoded.buttons == (pad::bit(pad::kEastBit) | pad::bit(pad::kStartBit) |
                               pad::bit(pad::kHomeBit) | pad::bit(pad::kDpadUpBit) |
                               pad::bit(pad::kLeftShoulderBit)),
           "0x30 button bits");
    expect(decoded.right_trigger && !decoded.left_trigger, "ZR is a trigger");
    expect(decoded.imu_count == 1u, "zero IMU samples are skipped");
    expect(approx(decoded.imu[0].accel[1], 1.0f) && approx(decoded.imu[0].accel[0], 0.0f),
           "flat controller reads +1 g up");
    expect(approx(decoded.imu[0].gyro[1], 143.0f / 14.2842f * 3.14159265f / 180.0f, 1e-3f),
           "gyro z becomes yaw");
    // Presses since the last read beside the levels (P-075): a key, a place and a mouse button pressed and let go.
    {
        galaxy::input::KeyboardMouseLevels levels{};
        levels.set_key(0x41, true);
        galaxy::input::KeyboardMouseLevels presses{};
        presses.set_key(0x20, true);
        presses.set_position('W', true);
        presses.mouse = 1u;
        levels.add(presses);
        expect(levels.key(0x41) && levels.key(0x20) && levels.mouse == 1u && !levels.key(0x42),
               "the presses since the last read are down with the held keys");
    }
    const PadSample sample = pad_sample_from(decoded, ControlScheme::SwitchPro, left, right, 0.12f, 0.12f);
    expect(approx(sample.axes[0], 1.0f) && approx(sample.axes[1], 0.0f), "left stick full right");
    expect(sample.axes[3] > 0.5f && approx(sample.axes[5], 1.0f), "right stick up, ZR full");
    const LogicalInput logic = evaluate_pad_bindings(
        default_binding_table(ControlScheme::SwitchPro), sample, 96.0f / 255.0f);
    expect(logic.held(GameInput::A) && logic.held(GameInput::B) && logic.held(GameInput::Plus) &&
               logic.held(GameInput::Home) && logic.held(GameInput::DpadUp) && !logic.held(GameInput::Z) && logic.held(GameInput::Shake),
           "Switch defaults: A->A, L->B, ZR->spin, Plus, Home, D-pad");

    // Simple 0x3F report (Bluetooth default mode).
    std::vector<std::uint8_t> simple(12, 0);
    simple[0] = kReportSimpleState;
    simple[1] = 0x01;  // B
    simple[2] = 0x01;  // Minus
    simple[3] = 2;     // hat right
    for (int i = 0; i < 4; ++i) put_s16(&simple[4 + i * 2], 0x8000);
    expect(decode_pro_report(simple, imu_cal, decoded) && decoded.simple, "0x3F decodes");
    expect(decoded.buttons == (pad::bit(pad::kSouthBit) | pad::bit(pad::kBackBit) |
                               pad::bit(pad::kDpadRightBit)),
           "0x3F buttons and hat");

    // Subcommand framing and replies.
    std::array<std::uint8_t, 64> out{};
    const std::size_t n = build_spi_read(3, kSpiFactoryStickCal, 18, out);
    expect(n == 16u && out[0] == 0x01 && out[1] == 3 && out[2] == 0x00 && out[3] == 0x01 &&
               out[10] == kSubcommandSpiRead && out[11] == 0x3d && out[12] == 0x60 && out[15] == 18,
           "SPI read subcommand layout");
    std::vector<std::uint8_t> reply(64, 0);
    reply[0] = kReportSubcommandReply;
    reply[13] = 0x90;
    reply[14] = kSubcommandSpiRead;
    reply[15] = 0x3d;
    reply[16] = 0x60;
    reply[19] = 18;
    reply[20] = 0xab;
    const auto matched = match_subcommand_reply(reply, kSubcommandSpiRead, kSpiFactoryStickCal);
    expect(matched.matched && matched.data.size() == 18u && matched.data[0] == 0xab, "SPI reply matched");
    expect(!match_subcommand_reply(reply, kSubcommandSpiRead, kSpiFactoryImuCal).matched,
           "a reply for another address is ignored");
    expect(build_usb_command(kUsbHandshake, out) == 2u && out[0] == 0x80 && out[1] == 0x02,
           "USB handshake command");

    // IMU factory calibration: accel sensitivity 16384 over origin 0 = 1/4096 g.
    std::array<std::uint8_t, 24> imu{};
    for (int axis = 0; axis < 3; ++axis) {
        put_s16(&imu[6 + axis * 2], 16384);
        put_s16(&imu[12 + axis * 2], 10);
        put_s16(&imu[18 + axis * 2], 13371 + 10);
    }
    const ImuCal parsed_cal = parse_imu_cal(imu);
    expect(approx(parsed_cal.accel_scale[0], 1.0f / 4096.0f, 1e-8f) && parsed_cal.gyro_offset[1] == 10,
           "IMU calibration parse");
}

// What the controller worker does with each Joy-Con report, timed (a pair: both halves' reports decoded, the right
// half's sensor turned, the halves combined, each half's three motion samples fed, the pairs checked): the worker's
// own share of a press's way to the game, printed for the record.
void time_joycon_reports() {
    using namespace switch_hid;
    const ImuCal imu_cal{};
    auto l = full_report();
    auto r = full_report();
    l[5] = 0x40;
    r[3] = 0x40;
    put_s16(&l[17], 4096);
    put_s16(&r[17], 4096);
    SwitchMotion left_motion{};
    SwitchMotion right_motion{};
    MotionSettings settings{};
    settings.shake = true;
    settings.gyro_pointer = true;
    std::vector<JoyConHalf> halves(2);
    halves[0].side = JoyConSide::Left;
    halves[1].side = JoyConSide::Right;
    constexpr int kReports = 200000;
    std::uint32_t sink = 0;
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kReports; ++i) {
        l[1] = static_cast<std::uint8_t>(i);
        r[1] = static_cast<std::uint8_t>(i);
        DecodedState left{};
        DecodedState right{};
        sink += decode_pro_report(l, imu_cal, left) ? 1u : 0u;
        sink += decode_pro_report(r, imu_cal, right) ? 1u : 0u;
        turn_right_joycon_imu(right);
        const DecodedState pair = combine_joycons(left, right);
        sink += pair.buttons;
        const std::uint64_t t = static_cast<std::uint64_t>(i) * 15000u;
        for (std::size_t k = 0; k < left.imu_count; ++k) sink += left_motion.feed(left.imu[k], 0.005f, t, settings).shake_started;
        for (std::size_t k = 0; k < right.imu_count; ++k) sink += right_motion.feed(right.imu[k], 0.005f, t, settings).shake_started;
        sink += pair_joycons(halves, false).changed ? 1u : 0u;
    }
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
    const double each = ns / kReports / 2.0;
    std::printf("[timing] a Joy-Con report in the worker (decode, turn, combine, 3 motion samples, pairs): %.0f ns\n", each);
    expect(sink != 0u && each < 50000.0, "a Joy-Con report takes the worker well under a millisecond");
}

void test_joycons() {
    using namespace switch_hid;
    expect(joycon_side_of_type(1) == JoyConSide::Left && joycon_side_of_type(2) == JoyConSide::Right &&
               joycon_side_of_type(3) == JoyConSide::None,
           "device info types: 1 left, 2 right, 3 a Pro Controller");
    expect(joycon_side_of_product(kJoyConLeftProductId) == JoyConSide::Left &&
               joycon_side_of_product(kJoyConRightProductId) == JoyConSide::Right &&
               joycon_side_of_product(kChargingGripProductId) == JoyConSide::None &&
               joycon_side_of_product(kProControllerProductId) == JoyConSide::None,
           "Joy-Con products; a charging grip's side comes from the controller");

    const ImuCal imu_cal{};
    auto l = full_report();
    l[3] = 0x08;                 // a right-side bit a left half never sends: masked out
    l[4] = 0x01 | 0x08 | 0x20;   // Minus, left stick, Capture
    l[5] = 0x02 | 0x40 | 0x80;   // Up, L, ZL
    put_u12_pair(&l[6], 3000, 1000);
    put_s16(&l[17], 4096);
    DecodedState left{};
    expect(decode_pro_report(l, imu_cal, left), "a left half's 0x30 decodes");
    auto r = full_report();
    r[3] = 0x04 | 0x40 | 0x80;   // B, R, ZR
    r[4] = 0x02 | 0x04 | 0x10;   // Plus, right stick, Home
    r[5] = 0x01;                 // a left-side bit a right half never sends: masked out
    put_u12_pair(&r[9], 1500, 2500);
    put_s16(&r[13], 100);        // accel x
    put_s16(&r[15], 200);        // accel y
    put_s16(&r[17], 4096);       // accel z
    put_s16(&r[19], 143);        // gyro x
    put_s16(&r[21], 286);        // gyro y
    DecodedState right{};
    expect(decode_pro_report(r, imu_cal, right), "a right half's 0x30 decodes");
    const ImuSample before = right.imu[0];
    turn_right_joycon_imu(right);
    expect(right.imu[0].accel[0] == -before.accel[0] && right.imu[0].accel[1] == -before.accel[1] &&
               right.imu[0].accel[2] == before.accel[2] && right.imu[0].gyro[0] == -before.gyro[0] &&
               right.imu[0].gyro[1] == -before.gyro[1] && right.imu[0].gyro[2] == before.gyro[2],
           "a right half's sensor reads its first two axes negated");

    const DecodedState pair = combine_joycons(left, right);
    expect(pair.buttons == (pad::bit(pad::kBackBit) | pad::bit(pad::kLeftStickBit) | pad::bit(pad::kCaptureBit) |
                            pad::bit(pad::kDpadUpBit) | pad::bit(pad::kLeftShoulderBit) | pad::bit(pad::kSouthBit) |
                            pad::bit(pad::kRightShoulderBit) | pad::bit(pad::kStartBit) |
                            pad::bit(pad::kRightStickBit) | pad::bit(pad::kHomeBit)),
           "a pair takes each half's own buttons");
    expect(pair.left_trigger && pair.right_trigger, "ZL from the left half, ZR from the right");
    expect(pair.stick_raw[0] == 3000 && pair.stick_raw[1] == 1000 && pair.stick_raw[2] == 1500 &&
               pair.stick_raw[3] == 2500,
           "each stick from its half");
    expect(pair.imu_count == right.imu_count && pair.imu[0].gyro[0] == right.imu[0].gyro[0],
           "the pair's motion is the right half's");
    const PadSample sample = pad_sample_from(pair, ControlScheme::SwitchPro, StickCal{}, StickCal{}, 0.12f, 0.12f);
    const LogicalInput logic = evaluate_pad_bindings(default_binding_table(ControlScheme::SwitchPro), sample,
                                                     96.0f / 255.0f);
    expect(logic.held(GameInput::Plus) && logic.held(GameInput::Home) && logic.held(GameInput::DpadUp),
           "a pair drives the Switch bindings");

    // Pairing.
    std::array<JoyConHalf, 2> two{{{JoyConSide::Left, -1, false}, {JoyConSide::Right, -1, false}}};
    JoyConPairing pairing = pair_joycons(two, false);
    expect(pairing.changed && !pairing.made && two[0].partner == 1 && two[1].partner == 0,
           "the only left and right pair by themselves");
    expect(!pair_joycons(two, false).changed, "a pair stays as it is");
    two[0].shoulder = two[1].shoulder = true;
    pairing = pair_joycons(two, true);
    expect(!pairing.changed && pairing.made, "on the screen, a pair holding both is made again (the screen confirms it)");
    std::array<JoyConHalf, 3> extra{{{JoyConSide::Left, -1, false}, {JoyConSide::Left, -1, false},
                                     {JoyConSide::Right, -1, false}}};
    expect(!pair_joycons(extra, false).changed && extra[2].partner == -1, "two lefts for one right wait for the screen");
    extra[1].shoulder = true;
    pairing = pair_joycons(extra, true);
    expect(!pairing.changed && !pairing.made, "the screen waits for both shoulders");
    extra[2].shoulder = true;
    pairing = pair_joycons(extra, true);
    expect(pairing.changed && pairing.made && extra[1].partner == 2 && extra[2].partner == 1 && extra[0].partner == -1,
           "on the screen, L and R held together pair those two");
    // Another pair's L held while two new halves are held: the new ones pair, the other pair stays.
    std::array<JoyConHalf, 4> others{{{JoyConSide::Left, 1, true}, {JoyConSide::Right, 0, false},
                                      {JoyConSide::Left, -1, true}, {JoyConSide::Right, -1, true}}};
    pairing = pair_joycons(others, true);
    expect(pairing.made && others[2].partner == 3 && others[3].partner == 2 && others[0].partner == 1 &&
               others[1].partner == 0,
           "a held shoulder of another pair never splits it");
    std::array<JoyConHalf, 4> swap{{{JoyConSide::Left, 1, false}, {JoyConSide::Right, 0, true},
                                    {JoyConSide::Left, 3, true}, {JoyConSide::Right, 2, false}}};
    pairing = pair_joycons(swap, true);
    expect(pairing.changed && pairing.made && swap[2].partner == 1 && swap[1].partner == 2 && swap[0].partner == -1 &&
               swap[3].partner == -1,
           "pairing two halves of two pairs on the screen leaves the partners they had");
    std::array<JoyConHalf, 2> stale{{{JoyConSide::Left, 1, false}, {JoyConSide::Right, -1, false}}};
    expect(pair_joycons(stale, true).changed && stale[0].partner == -1, "a partner that does not pair back is let go");
    std::array<JoyConHalf, 2> same{{{JoyConSide::Left, 1, true}, {JoyConSide::Left, 0, true}}};
    expect(pair_joycons(same, false).changed && same[0].partner == -1 && same[1].partner == -1,
           "two halves of one side never pair");
}

void test_switch2_decoding() {
    using namespace switch_hid;
    std::vector<std::uint8_t> r(64, 0);
    r[0] = kSwitch2InputReport;
    r[5] = 0x08 | 0x40;  // A, R
    r[6] = 0x01 | 0x02 | 0x40;  // Minus, Plus, C
    r[7] = 0x80;         // ZL
    r[8] = 0x02;         // GL
    put_u12_pair(&r[11], 2048, 2048);
    put_u12_pair(&r[14], 2048, 2048);
    Switch2ImuState imu{};
    DecodedState decoded{};
    expect(decode_switch2_report(r, imu, decoded), "Pro 2 report decodes");
    expect(decoded.buttons == (pad::bit(pad::kEastBit) | pad::bit(pad::kRightShoulderBit) |
                               pad::bit(pad::kBackBit) | pad::bit(pad::kStartBit) |
                               pad::bit(pad::kChatBit) | pad::bit(pad::kGripLeftBit)),
           "Pro 2 button bits");
    expect(decoded.left_trigger && decoded.imu_count == 0u, "ZL; IMU waits for the rate check");
    expect((settings_pad_buttons(ControlScheme::SwitchPro2, decoded.buttons) & settings_pad::kChord) ==
               settings_pad::kChord,
           "Pro 2 Minus+Plus is the overlay chord");
    // Feed microsecond timestamps at 4 ms per report.
    std::uint32_t t = 1000;
    for (int i = 0; i < 120 && !imu.ready; ++i) {
        t += 4000;
        r[0x2b] = static_cast<std::uint8_t>(t);
        r[0x2c] = static_cast<std::uint8_t>(t >> 8);
        r[0x2d] = static_cast<std::uint8_t>(t >> 16);
        r[0x2e] = static_cast<std::uint8_t>(t >> 24);
        (void)decode_switch2_report(r, imu, decoded);
    }
    expect(imu.ready && approx(imu.gyro_full_scale, 34.8f), "microsecond timestamps keep 34.8 rad/s");
    put_s16(&r[0x35], 4096);   // accel -> +Y
    put_s16(&r[0x3b], 3277);   // gyro -> yaw
    expect(decode_switch2_report(r, imu, decoded) && decoded.imu_count == 1u, "Pro 2 IMU sample");
    expect(approx(decoded.imu[0].accel[1], 4096.0f * 8.0f / 32767.0f, 1e-4f), "Pro 2 accel scale");
    expect(approx(decoded.imu[0].gyro[1], 3277.0f * 34.8f / 32767.0f, 1e-3f), "Pro 2 gyro scale");
    std::array<std::uint8_t, 9> cal{};
    put_u12_pair(&cal[0], 2000, 2010);
    put_u12_pair(&cal[3], 1500, 1510);
    put_u12_pair(&cal[6], 1400, 1410);
    const StickCal stick = parse_switch2_stick_cal(cal);
    expect(approx(normalize_stick(2000 + 1500, stick.x), 1.0f, 2e-3f) &&
               approx(normalize_stick(2010 - 1410, stick.y), -1.0f, 2e-3f),
           "Pro 2 calibration reaches full scale at its stored extents");
    const auto sequence = switch2_init_sequence();
    bool sizes_ok = !sequence.empty();
    for (const Switch2Command& cmd : sequence) {
        sizes_ok = sizes_ok && cmd.size == static_cast<std::size_t>(cmd.bytes[5]) + 8u && cmd.bytes[1] == 0x91;
    }
    expect(sizes_ok, "Pro 2 commands are header + declared length");
    const Switch2Command flash = switch2_flash_read(0x13080);
    expect(flash.size == 16u && flash.bytes[12] == 0x80 && flash.bytes[13] == 0x30 && flash.bytes[14] == 0x01,
           "Pro 2 flash read address");
}

// Rotates `v` about unit axis `k` by `angle` radians (Rodrigues).
std::array<float, 3> rotate(const std::array<float, 3>& v, const std::array<float, 3>& k, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    const float d = k[0] * v[0] + k[1] * v[1] + k[2] * v[2];
    const std::array<float, 3> x{k[1] * v[2] - k[2] * v[1], k[2] * v[0] - k[0] * v[2], k[0] * v[1] - k[1] * v[0]};
    return {v[0] * c + x[0] * s + k[0] * d * (1 - c), v[1] * c + x[1] * s + k[1] * d * (1 - c),
            v[2] * c + x[2] * s + k[2] * d * (1 - c)};
}

void test_motion() {
    using namespace switch_hid;
    constexpr float kPi = 3.14159265f;
    constexpr float kDeg = kPi / 180.0f;
    MotionSettings settings{};  // the picture's shape unlatched: the game's 16:9

    // At rest (held flat: gravity reaction along +Y) nothing shakes and the
    // pointer does not move, even with a constant 1.5 deg/s gyro bias, once a
    // rest window has measured it.
    {
        SwitchMotion motion{};
        ImuSample rest{};
        rest.accel = {0.0f, 1.0f, 0.0f};
        rest.gyro = {1.5f * kDeg, -1.0f * kDeg, 0.7f * kDeg};
        float x = 0.0f, y = 0.0f;
        int starts = 0;
        std::uint64_t t = 0;
        for (int i = 0; i < 200 * 60; ++i, t += 5000) {  // 60 s
            const auto out = motion.feed(rest, 0.005f, t, settings);
            if (i >= 200) {  // after the first second
                x += out.pointer_x;
                y += out.pointer_y;
            }
            starts += out.shake_started ? 1 : 0;
        }
        expect(starts == 0, "resting controller never shakes");
        expect(motion.rest_windows() > 100u, "rest windows refine the bias");
        expect(std::fabs(x) < 0.01f && std::fabs(y) < 0.01f, "no drift over 60 s at rest with a biased gyro");
    }

    // Yaw: 40 degrees about the world vertical is one picture width (2
    // units), left turn moves left; held flat and held upright alike.
    for (const bool upright : {false, true}) {
        SwitchMotion motion{};
        // Flat: up is +Y. Upright (face toward the player): up is -Z.
        const std::array<float, 3> up = upright ? std::array<float, 3>{0.0f, 0.0f, -1.0f}
                                                : std::array<float, 3>{0.0f, 1.0f, 0.0f};
        ImuSample s{};
        s.accel = up;
        std::uint64_t t = 0;
        for (int i = 0; i < 40; ++i, t += 5000) (void)motion.feed(s, 0.005f, t, settings);
        // Turn left at 80 deg/s for 0.5 s: 40 degrees about `up`.
        float x = 0.0f, y = 0.0f;
        std::array<float, 3> accel = up;
        for (int i = 0; i < 100; ++i, t += 5000) {
            s.gyro = {up[0] * 80.0f * kDeg, up[1] * 80.0f * kDeg, up[2] * 80.0f * kDeg};
            s.accel = accel;  // turning about gravity leaves the accelerometer unchanged
            const auto out = motion.feed(s, 0.005f, t, settings);
            x += out.pointer_x;
            y += out.pointer_y;
        }
        expect(approx(x, -2.0f, 0.03f) && std::fabs(y) < 0.03f,
               upright ? "upright: 40 deg of yaw is one picture width to the left"
                       : "flat: 40 deg of yaw is one picture width to the left");
    }

    // Pitch up about the right axis moves the pointer up; vertical gain keeps
    // pixels per degree (aspect 16:9: 22.5 degrees cover the height).
    {
        SwitchMotion motion{};
        ImuSample s{};
        s.accel = {0.0f, 1.0f, 0.0f};
        std::uint64_t t = 0;
        for (int i = 0; i < 40; ++i, t += 5000) (void)motion.feed(s, 0.005f, t, settings);
        float x = 0.0f, y = 0.0f;
        std::array<float, 3> g{0.0f, 1.0f, 0.0f};
        const float rate = 45.0f * kDeg;
        for (int i = 0; i < 100; ++i, t += 5000) {
            s.gyro = {rate, 0.0f, 0.0f};
            g = rotate(g, {1.0f, 0.0f, 0.0f}, -rate * 0.005f);  // world vector turns against the body
            s.accel = g;
            const auto out = motion.feed(s, 0.005f, t, settings);
            x += out.pointer_x;
            y += out.pointer_y;
        }
        expect(approx(y, 2.0f, 0.05f) && std::fabs(x) < 0.03f, "22.5 deg of pitch up is one picture height up");
    }

    // One source for every host's gyro pointer (P-279): the picture's shape as latched. From the middle, 20 degrees of
    // yaw reach the side edge on every shape and 20 / aspect degrees of pitch the top, at 4:3, 21:9, 32:9 and a phone
    // held upright.
    for (const std::array<int, 2> shape : {std::array<int, 2>{1440, 1080}, std::array<int, 2>{2520, 1080},
                                           std::array<int, 2>{3840, 1080}, std::array<int, 2>{1080, 2340}}) {
        galaxy::latch_display_aspect(shape[0], shape[1]);
        const float aspect = static_cast<float>(shape[0]) / static_cast<float>(shape[1]);
        for (const bool vertical : {false, true}) {
            SwitchMotion motion{};
            ImuSample s{};
            s.accel = {0.0f, 1.0f, 0.0f};
            std::uint64_t t = 0;
            for (int i = 0; i < 40; ++i, t += 5000) (void)motion.feed(s, 0.005f, t, settings);
            float x = 0.0f, y = 0.0f;
            std::array<float, 3> g{0.0f, 1.0f, 0.0f};
            const float rate = (vertical ? 20.0f / aspect : 20.0f) * kDeg / 0.5f;
            for (int i = 0; i < 100; ++i, t += 5000) {
                s.gyro = vertical ? std::array<float, 3>{rate, 0.0f, 0.0f} : std::array<float, 3>{0.0f, -rate, 0.0f};
                if (vertical) g = rotate(g, {1.0f, 0.0f, 0.0f}, -rate * 0.005f);
                s.accel = g;
                const auto out = motion.feed(s, 0.005f, t, settings);
                x += out.pointer_x;
                y += out.pointer_y;
            }
            expect(vertical ? approx(y, 1.0f, 0.03f) && std::fabs(x) < 0.03f
                            : approx(x, 1.0f, 0.03f) && std::fabs(y) < 0.03f,
                   vertical ? "the gyro pointer reaches the top edge at the latched picture's turn"
                            : "the gyro pointer reaches the side edge at the same turn on every picture");
        }
    }
    galaxy::g_display_aspect_word.store(0u);

    // Gyro off: no pointer output, gravity and bias still tracked.
    {
        SwitchMotion motion{};
        MotionSettings off = settings;
        off.gyro_pointer = false;
        ImuSample s{};
        s.accel = {0.0f, 1.0f, 0.0f};
        s.gyro = {0.0f, 1.0f, 0.0f};
        const auto out = motion.feed(s, 0.005f, 0, off);
        expect(out.pointer_x == 0.0f && out.pointer_y == 0.0f, "gyro pointer off emits nothing");
    }

    // Shake: a sideways 1.2 g jolt (|a| only 1.56 g, 0.56 over rest) counts at
    // the default sensitivity, a 0.4 g handling bump does not, and the
    // cooldown suppresses repeats.
    {
        SwitchMotion motion{};
        ImuSample s{};
        s.accel = {0.0f, 1.0f, 0.0f};
        std::uint64_t t = 0;
        for (int i = 0; i < 100; ++i, t += 5000) (void)motion.feed(s, 0.005f, t, settings);
        int bumps = 0;
        for (int i = 0; i < 4; ++i, t += 5000) {
            s.accel = {(i % 2 == 0) ? 0.4f : -0.4f, 1.0f, 0.0f};
            bumps += motion.feed(s, 0.005f, t, settings).shake_started ? 1 : 0;
        }
        expect(bumps == 0, "a 0.4 g handling bump is not a shake");
        bool started = false;
        std::uint64_t start_time = 0;
        int retriggers = 0;
        for (int i = 0; i < 40; ++i, t += 5000) {
            s.accel = {(i % 4 < 2) ? 1.2f : -1.2f, 1.0f, 0.0f};
            if (motion.feed(s, 0.005f, t, settings).shake_started) {
                if (!started) {
                    started = true;
                    start_time = t;
                } else if (t < start_time + SwitchMotion::kShakeCooldownUs) {
                    ++retriggers;
                }
            }
        }
        expect(started, "a sideways 1.2 g shake starts a shake (|a|-1g alone would read 0.56 g)");
        expect(motion.shake_pressed(start_time + 1000) &&
                   !motion.shake_pressed(start_time + SwitchMotion::kShakeHoldUs),
               "a shake is held for the hold time");
        expect(retriggers == 0, "cooldown suppresses repeats");
    }
    // A fast wrist flick (900 deg/s) with little linear acceleration counts;
    // a 300 deg/s aiming turn does not.
    {
        SwitchMotion flick{};
        SwitchMotion aim{};
        ImuSample s{};
        s.accel = {0.0f, 1.0f, 0.0f};
        std::uint64_t t = 0;
        for (int i = 0; i < 100; ++i, t += 5000) {
            (void)flick.feed(s, 0.005f, t, settings);
            (void)aim.feed(s, 0.005f, t, settings);
        }
        bool flicked = false, aimed = false;
        std::array<float, 3> g1{0.0f, 1.0f, 0.0f}, g2 = g1;
        for (int i = 0; i < 10; ++i, t += 5000) {
            ImuSample a = s, b = s;
            a.gyro = {900.0f * kDeg, 0.0f, 0.0f};
            b.gyro = {300.0f * kDeg, 0.0f, 0.0f};
            g1 = rotate(g1, {1.0f, 0.0f, 0.0f}, -900.0f * kDeg * 0.005f);
            g2 = rotate(g2, {1.0f, 0.0f, 0.0f}, -300.0f * kDeg * 0.005f);
            a.accel = g1;
            b.accel = g2;
            flicked |= flick.feed(a, 0.005f, t, settings).shake_started;
            aimed |= aim.feed(b, 0.005f, t, settings).shake_started;
        }
        expect(flicked, "a 900 deg/s flick is a shake");
        expect(!aimed, "a 300 deg/s turn (fast aiming, tilting) is not a shake");
    }
    expect(SwitchMotion::shake_accel_threshold_g(1) > SwitchMotion::shake_accel_threshold_g(3) &&
               SwitchMotion::shake_accel_threshold_g(3) > SwitchMotion::shake_accel_threshold_g(5) &&
               SwitchMotion::shake_gyro_threshold(1) > SwitchMotion::shake_gyro_threshold(5),
           "higher sensitivity needs less motion");
}

// A controller that reports 8000 times a second, its sticks thrown from edge to edge as fast as a thumb can, the pointer
// on a stick (issue 145). Each throw ends on the stick's stop: a knock of 3 g for a millisecond that rings out through the
// shell, and the thumbs' push rocks it at half a g. None of it is a shake; a hand's shake on the same controller is.
void test_stick_throws_are_no_shake() {
    using namespace switch_hid;
    constexpr float kPi = 3.14159265f;
    constexpr std::uint64_t kStepUs = 125;
    constexpr float kStep = 125e-6f;
    struct Run {
        int throws = 0;  // shakes started while the sticks were thrown
        int hand = 0;    // and by a hand's shake after it, the sticks at rest
        int held = 0;    // and by a hand's shake with a stick held at its edge
    };
    const auto run = [&](MotionSettings settings, std::uint64_t step_us) {
        SwitchMotion motion{};
        Run out{};
        ImuSample s{};
        const float dt = static_cast<float>(step_us) * 1e-6f;
        std::uint64_t t = 1'000'000;
        const auto feed = [&](float side, float stick) {
            s.accel = {side, 1.0f, 0.0f};
            settings.sticks = {0.0f, 0.0f, stick, 0.0f};
            const bool started = motion.feed(s, dt, t, settings).shake_started;
            t += step_us;
            return started;
        };
        for (std::uint64_t at = 0; at < 500'000; at += step_us) (void)feed(0.0f, 0.0f);
        // Twenty throws a quarter second apart, 12 ms from edge to edge.
        float from = 0.0f;
        for (int k = 0; k < 20; ++k) {
            const float to = k % 2 == 0 ? 1.0f : -1.0f;
            for (std::uint64_t at = 0; at < 250'000; at += step_us) {
                const float ms = static_cast<float>(at) * 1e-3f;
                const float moved = std::min(1.0f, ms / 12.0f);
                float side = ms < 12.0f ? 0.5f * to : 0.0f;
                if (ms >= 12.0f) side = -3.0f * to * std::exp(-(ms - 12.0f) / 2.0f) * std::cos(2.0f * kPi * (ms - 12.0f) / 9.0f);
                out.throws += feed(side, from + (to - from) * moved) ? 1 : 0;
            }
            from = to;
        }
        const auto by_hand = [&](float stick) {
            int starts = 0;
            for (std::uint64_t at = 0; at < 500'000; at += step_us) (void)feed(0.0f, stick);
            for (std::uint64_t at = 0; at < 300'000; at += step_us) {
                starts += feed(2.0f * std::sin(2.0f * kPi * 6.0f * static_cast<float>(at) * 1e-6f), stick) ? 1 : 0;
            }
            return starts;
        };
        out.hand = by_hand(0.0f);
        out.held = by_hand(1.0f);
        return out;
    };
    MotionSettings settings{};
    settings.gyro_pointer = false;
    for (const std::uint64_t step_us : {kStepUs, std::uint64_t{1000}, std::uint64_t{4000}, std::uint64_t{5000}}) {
        for (std::uint8_t sensitivity = 1; sensitivity <= kShakeSensitivitySteps; ++sensitivity) {
            settings.shake_sensitivity = sensitivity;
            const Run got = run(settings, step_us);
            if (got.throws != 0) std::printf("  %llu us, sensitivity %u: %d\n", static_cast<unsigned long long>(step_us), sensitivity, got.throws);
            expect(got.throws == 0, "sticks thrown with the pointer on a stick: never a shake");
            expect(got.hand > 0 && got.held > 0, "a hand's shake still is, with the sticks at rest or one held");
        }
    }
    // MOTION SHAKE off: nothing at all, the hand's shake neither.
    settings.shake = false;
    settings.shake_sensitivity = kShakeSensitivitySteps;
    const Run off = run(settings, kStepUs);
    expect(off.throws == 0 && off.hand == 0 && off.held == 0, "motion shake off: no motion is a shake");

    // One sample's knock (a tap on the shell) at 8000 a second is no shake with the gyro pointer either; at 200 a second
    // nothing changed (test_motion).
    settings.shake = true;
    settings.gyro_pointer = true;
    settings.shake_sensitivity = 3;
    SwitchMotion motion{};
    ImuSample s{};
    s.accel = {0.0f, 1.0f, 0.0f};
    std::uint64_t t = 0;
    for (int i = 0; i < 4000; ++i, t += kStepUs) (void)motion.feed(s, kStep, t, settings);
    int started = 0;
    for (int i = 0; i < 4000; ++i, t += kStepUs) {
        s.accel = {i % 800 < 4 ? 2.5f : 0.0f, 1.0f, 0.0f};
        started += motion.feed(s, kStep, t, settings).shake_started ? 1 : 0;
    }
    expect(started == 0, "a knock of half a millisecond is no shake");
}

void test_pointer_ownership() {
    PointerOwner owner{};
    std::uint64_t t = 1'000'000;
    PointerActivity none{};
    PointerActivity mouse{};
    mouse.mouse = true;
    PointerActivity stick{};
    stick.stick = true;
    PointerActivity both{};
    both.mouse = true;
    both.stick = true;
    expect(owner.update(none, t) == PointerSource::None, "nothing moved: no owner");
    expect(owner.update(mouse, t) == PointerSource::Mouse, "the mouse moves first and owns");
    t += 10'000;
    expect(owner.update(stick, t) == PointerSource::Mouse, "a stick nudge right after the mouse does not steal");
    t += 100'000;
    expect(owner.update(mouse, t) == PointerSource::Mouse, "a moving mouse keeps the pointer");
    t += kPointerHandoffUs - 1u;
    expect(owner.update(stick, t) == PointerSource::Mouse, "handoff waits the full hysteresis");
    t += 1u;
    expect(owner.update(stick, t) == PointerSource::Stick, "the stick takes over once the mouse rested");
    t += 10'000;
    expect(owner.update(both, t) == PointerSource::Stick,
           "a mouse moved by a controller mapper while the stick moves does not steal");
    t += 10'000;
    expect(owner.update(none, t) == PointerSource::Stick, "a resting stick keeps the pointer");
    t += kPointerHandoffUs;
    expect(owner.update(both, t) == PointerSource::Stick, "both start together: the controller wins");
    t += kPointerHandoffUs;
    PointerActivity gyro{};
    gyro.gyro = true;
    expect(owner.update(gyro, t) == PointerSource::Gyro, "the gyro takes over after the handoff");
    t += 10'000;
    PointerActivity held{};
    held.gyro = true;
    held.mouse = true;
    expect(owner.update(held, t) == PointerSource::Mouse, "a moving mouse takes the pointer from a hand-held gyro at once");
    t += 10'000;
    expect(owner.update(gyro, t) == PointerSource::Mouse, "the gyro waits for the mouse's handoff");
    expect(std::string(pointer_source_name(PointerSource::Gyro)) == "gyro", "source names");
}

void test_stick_pointer() {
    // Radial dead zone: inside is zero in every direction, outside rescales.
    const float dz = 8689.0f / 32767.0f;
    expect(apply_radial_deadzone(0.2f, 0.15f, dz).x == 0.0f, "inside the radial dead zone is zero");
    const StickVector diag = apply_radial_deadzone(0.25f, 0.25f, dz);  // |v| = 0.354 > 0.265
    expect(diag.x > 0.0f && approx(diag.x, diag.y), "a diagonal outside the radius keeps its direction");
    const StickVector full = apply_radial_deadzone(1.0f, 0.0f, dz);
    expect(approx(full.x, 1.0f) && full.y == 0.0f, "full deflection stays full");
    const StickVector edge = apply_radial_deadzone(dz + 0.001f, 0.0f, dz);
    expect(edge.x > 0.0f && edge.x < 0.01f, "output starts at zero past the dead zone");

    // Response: slow near the centre, the configured speed at full deflection.
    const StickVector v_full = stick_pointer_velocity({1.0f, 0.0f}, 2.4f);
    const StickVector v_half = stick_pointer_velocity({0.5f, 0.0f}, 2.4f);
    const StickVector v_small = stick_pointer_velocity({0.1f, 0.0f}, 2.4f);
    expect(approx(v_full.x, 2.4f), "full deflection moves at the pointer speed");
    expect(v_half.x < 0.3f * 2.4f && v_half.x > 0.15f * 2.4f, "half deflection is under a third of the speed");
    expect(v_small.x < 0.04f * 2.4f, "a small deflection places the pointer finely");
    expect(stick_pointer_velocity({0.0f, 0.0f}, 2.4f).x == 0.0f, "a resting stick does not move the pointer");

    // Integration with the real report interval: the same stick held for
    // 0.5 s moves the same distance at 66 Hz and 125 Hz reports, and the
    // pointer stops at the picture edge.
    for (const float hz : {66.7f, 125.0f}) {
        float x = 0.0f;
        const float dt = 1.0f / hz;
        for (float t = 0.0f; t < 0.5f - 1e-4f; t += dt) {
            x = std::clamp(x + v_full.x * dt, -kStickPointerLimit, kStickPointerLimit);
        }
        expect(approx(x, 1.0f, 0.04f), "0.5 s at full deflection crosses half the picture at any report rate");
    }
}

// Seconds until PointerRestHide hides a pointer that follows `at(t)` (pointer
// units), sampled every `report_s`; -1 if it never hides within `seconds`.
template <typename Path>
double hide_time(Path&& at, double seconds, double report_s = 0.015) {
    PointerRestHide hide{};
    const float r = kDefaultPointerHideRadius;
    const float s = kDefaultPointerHideSeconds;
    for (double t = 0.0; t <= seconds; t += report_s) {
        const auto p = at(t);
        if (hide.update(p[0], p[1], static_cast<std::uint64_t>(t * 1e6) + 1'000'000u, true, false, false, s, r)) {
            return t;
        }
    }
    return -1.0;
}

void test_rest_hide() {
    using P = std::array<float, 2>;
    // A still pointer hides after the default time.
    const double S = kDefaultPointerHideSeconds;
    const double still = hide_time([](double) { return P{0.3f, -0.2f}; }, S + 2.0);
    expect(still >= S - 0.01 && still <= S + 0.03, "a still pointer hides after the default time");
    // Tremor (+-0.025 units at 9 Hz) plus small jerks (0.08 units for 60 ms,
    // alternating sides, every 0.5 s) never restart the timer.
    const double shaky = hide_time([](double t) {
        const double tremor = 0.025 * std::sin(2.0 * 3.14159265 * 9.0 * t);
        const double phase = std::fmod(t + 0.2, 0.5);
        const double jerk = phase < 0.06 ? (std::fmod(t + 0.2, 1.0) < 0.5 ? 0.08 : -0.08) : 0.0;
        return P{static_cast<float>(0.3 + tremor + jerk), static_cast<float>(-0.2 + 0.5 * tremor)};
    }, S + 2.0);
    expect(shaky >= S - 0.01 && shaky <= S + 0.05, "tremor and small jerks inside the radius hide on time");
    // A single-report spike far outside the radius is filtered out.
    const double spike = hide_time([](double t) {
        return P{t > 1.0 && t < 1.015 ? 0.8f : 0.3f, -0.2f};
    }, S + 2.0);
    expect(spike >= S - 0.01 && spike <= S + 0.03, "a one-report spike does not restart the timer");
    // A slow deliberate pan (0.15 units/s, 3 degrees per second at sensitivity
    // 1) never hides while it lasts; it hides the default time after it stops.
    const double pan = hide_time([](double t) {
        return P{static_cast<float>(-0.9 + 0.15 * std::min(t, 10.0)), 0.0f};
    }, 9.9);
    expect(pan < 0.0, "a slow pan never hides");
    const double after_pan = hide_time([](double t) {
        return P{static_cast<float>(-0.9 + 0.15 * std::min(t, 10.0)), 0.0f};
    }, 12.0 + S);
    // The timer runs from the last re-anchor, at most radius/speed (0.8 s)
    // before the pan stopped.
    expect(after_pan > 9.1 + S && after_pan < 10.1 + S, "the pointer hides the default time after the pan stops");

    // Stick pointer (not latched): tremor keeps it hidden, leaving the radius
    // shows it, recenter shows it.
    PointerRestHide hide{};
    std::uint64_t t = 1'000'000;
    for (int i = 0; i < 410; ++i, t += 10'000) (void)hide.update(0.2f, 0.1f, t, true, false, false, 4.0f, 0.12f);
    expect(hide.hidden, "hidden after 4.1 s");
    bool shown = false;
    for (int i = 0; i < 50; ++i, t += 10'000) {
        shown |= !hide.update(0.2f + ((i & 1) ? 0.04f : -0.04f), 0.1f, t, true, false, false, 4.0f, 0.12f);
    }
    expect(!shown, "tremor inside the radius keeps a hidden pointer hidden");
    for (int i = 0; i < 30; ++i, t += 10'000) (void)hide.update(0.5f, 0.1f, t, true, false, false, 4.0f, 0.12f);
    expect(!hide.hidden, "a stick pointer moved out of the radius shows again");
    for (int i = 0; i < 410; ++i, t += 10'000) (void)hide.update(0.5f, 0.1f, t, true, false, false, 4.0f, 0.12f);
    expect(hide.hidden, "the moved pointer hides again 4 s after it settles");
    expect(!hide.update(0.0f, 0.0f, t, true, true, false, 4.0f, 0.12f), "recenter shows it");

    // Gyro pointer (latched): once hidden, only recenter brings it back.
    PointerRestHide gyro{};
    t = 1'000'000;
    for (int i = 0; i < 410; ++i, t += 10'000) (void)gyro.update(0.2f, 0.1f, t, true, false, true, 4.0f, 0.12f);
    expect(gyro.hidden, "gyro pointer hidden after 4.1 s");
    bool gyro_shown = false;
    for (int i = 0; i < 200; ++i, t += 10'000) {
        gyro_shown |= !gyro.update(0.2f + 0.01f * static_cast<float>(i), -0.3f, t, true, false, true, 4.0f, 0.12f);
    }
    expect(!gyro_shown, "a hidden gyro pointer stays hidden while the controller turns");
    expect(!gyro.update(0.0f, 0.0f, t, true, true, true, 4.0f, 0.12f), "recenter shows the gyro pointer");
    t += 10'000;
    expect(!gyro.update(0.05f, 0.0f, t, true, false, true, 4.0f, 0.12f) && !gyro.hidden,
           "after recenter the gyro pointer moves and the timer starts again");

    PointerRestHide mouse{};
    bool ever = false;
    for (int i = 0; i < 1000; ++i) ever |= mouse.update(0.0f, 0.0f, i * 10'000ull, false, false, false, 4.0f, 0.12f);
    expect(!ever, "a mouse-owned pointer never rest-hides");
    PointerRestHide never{};
    ever = false;
    for (int i = 0; i < 1000; ++i) ever |= never.update(0.0f, 0.0f, i * 10'000ull, true, false, true, 0.0f, 0.12f);
    expect(!ever, "0 seconds never hides");
}

void test_mouse_rest_hide() {
    MouseRestHide hide{};
    std::uint64_t t = 1'000'000;
    bool hidden = false;
    const int shown_reports = static_cast<int>(kMouseHideSeconds * 100.0f) - 10;
    for (int i = 0; i < shown_reports; ++i, t += 10'000) hidden |= hide.update(true, i == 0, t);
    expect(!hidden, "a still mouse pointer shows until 0.1 s before the hide time");
    for (int i = 0; i < 20; ++i, t += 10'000) hidden |= hide.update(true, false, t);
    expect(hidden, "a still mouse pointer hides by 0.1 s after the hide time");
    expect(!hide.update(true, true, t), "a mouse move shows it");
    t += 10'000;
    expect(!hide.update(true, false, t), "the timer starts again after the move");
    MouseRestHide click{};
    t = 1'000'000;
    for (int i = 0; i < 600; ++i, t += 10'000) (void)click.update(true, false, t);
    expect(!click.update(true, true, t), "a held mouse button shows it");
    MouseRestHide other{};
    hidden = false;
    t = 1'000'000;
    for (int i = 0; i < 1000; ++i, t += 10'000) hidden |= other.update(false, false, t);
    expect(!hidden, "a pointer the mouse does not own never mouse-hides");
    expect(!other.update(true, false, t), "the mouse taking the pointer starts the timer");
}

// The gyro pointer of a hand-held Pro Controller: SwitchMotion integrates a
// synthetic hand (tremor, small jerks, a slow pan) and the rest-hide rule
// runs on the integrated pointer at the report rate.
double gyro_hide_time(double seconds, double pan_dps, double pan_until_s) {
    using namespace switch_hid;
    constexpr double kDeg = 3.14159265358979 / 180.0;
    SwitchMotion motion{};
    MotionSettings settings{};
    PointerRestHide hide{};
    float x = 0.0f, y = 0.0f;
    std::uint64_t t_us = 1'000'000;
    double hidden_at = -1.0;
    for (int report = 0; report * 0.015 < seconds; ++report) {
        for (int k = 0; k < 3; ++k, t_us += 5000) {
            const double t = (t_us - 1'000'000) * 1e-6;
            // Yaw and pitch rates (deg/s): 9 Hz tremor of +-0.5 degrees, a
            // 1.5 degree jerk every 0.5 s (60 ms, alternating), the pan.
            const double tremor = 0.5 * 2.0 * 3.14159265 * 9.0 * std::cos(2.0 * 3.14159265 * 9.0 * t);
            const double phase = std::fmod(t, 0.5);
            const double jerk = phase < 0.06 ? (std::fmod(t, 1.0) < 0.5 ? 25.0 : -25.0) : 0.0;
            const double pan = t < pan_until_s ? pan_dps : 0.0;
            ImuSample s{};
            s.accel = {0.0f, 1.0f, 0.0f};  // held flat: gravity reaction along +Y (up)
            s.gyro = {static_cast<float>((0.6 * tremor) * kDeg), static_cast<float>((tremor + jerk + pan) * kDeg), 0.0f};
            const auto out = motion.feed(s, 0.005f, t_us, settings);
            x += out.pointer_x;
            y -= out.pointer_y;
        }
        if (hide.update(x, y, t_us, true, false, true, kDefaultPointerHideSeconds, kDefaultPointerHideRadius) &&
            hidden_at < 0.0) {
            hidden_at = (t_us - 1'000'000) * 1e-6;
        }
        if (!hide.hidden) hidden_at = -1.0;
    }
    return hidden_at;
}

void test_rest_hide_gyro() {
    const double S = kDefaultPointerHideSeconds;
    const double held = gyro_hide_time(S + 2.0, 0.0, 0.0);
    expect(held >= S - 0.05 && held <= S + 0.3, "hand-held gyro (tremor + small jerks) hides at about the default time");
    expect(gyro_hide_time(8.0, 3.0, 8.0) < 0.0, "a slow 3 deg/s pan never hides while it lasts");
}

std::uint8_t rb_default_strength() { return galaxy::input::rumble::kDefaultStrength; }

void test_rumble_encoding() {
    namespace rb = galaxy::input::rumble;
    using B4 = std::array<std::uint8_t, 4>;
    // Neutral: 320 Hz high band, 160 Hz low band, zero amplitude.
    expect(rb::encode_switch_hd_rumble(320.0f, 0.0f, 160.0f, 0.0f) == rb::kSwitchNeutralRumble,
           "zero amplitude encodes the neutral frame 00 01 40 40");
    // dekuNukem rumble_data_table.md rows: amplitude 1.003 -> HA C8, LA 0072;
    // 0.501 -> 88, 0062; 0.206 -> 3A, 804E (half step in byte 2 bit 7).
    expect(rb::encode_switch_hd_rumble(320.0f, 1.0f, 160.0f, 1.0f) == B4{0x00, 0xC9, 0x40, 0x72},
           "full amplitude: HA C8 + high bit, LA 72");
    expect(rb::encode_switch_hd_rumble(320.0f, 0.501f, 160.0f, 0.501f) == B4{0x00, 0x89, 0x40, 0x62},
           "amplitude 0.501: HA 88, LA 62");
    expect(rb::encode_switch_hd_rumble(320.0f, 0.206f, 160.0f, 0.206f) == B4{0x00, 0x3B, 0xC0, 0x4E},
           "amplitude 0.206: HA 3A, LA 80 4E");
    // Frequencies: 160 Hz high band is 0x0080, 320 Hz low band is 0x60.
    expect(rb::encode_switch_hd_rumble(160.0f, 0.0f, 320.0f, 0.0f) == B4{0x80, 0x00, 0x60, 0x40},
           "160 Hz high band, 320 Hz low band");
    const auto off = rb::switch_pro_motor_rumble(0, 100);
    expect(std::equal(off.begin(), off.begin() + 4, rb::kSwitchNeutralRumble.begin()) &&
               std::equal(off.begin() + 4, off.end(), rb::kSwitchNeutralRumble.begin()),
           "motor stopped: neutral on both actuators");
    const auto on = rb::switch_pro_motor_rumble(rb::kLevelSteps, 100);
    const auto expected = rb::encode_switch_hd_rumble(rb::kSwitchMotorHighHz,
                                                      rb::kSwitchLowAmplitudeMax * rb::kSwitchHighShare,
                                                      rb::kSwitchMotorLowHz, rb::kSwitchLowAmplitudeMax);
    expect(std::equal(expected.begin(), expected.end(), on.begin()) &&
               std::equal(expected.begin(), expected.end(), on.begin() + 4) && on[1] != 0x01u,
           "full level at 100%: 160 Hz at 0.70 with 320 Hz at 0.35 of it, both actuators");
    const auto weakest = rb::switch_pro_motor_rumble(rb::kLevelSteps, rb::kMinStrength);
    expect(weakest[3] != 0x40u && weakest[3] < on[3], "10% is weaker and not silent (low band)");
    const auto half_level = rb::switch_pro_motor_rumble(rb::kLevelSteps / 2u, 100);
    expect(half_level[3] < on[3], "a lower motor level is weaker");
    const auto none = rb::switch_pro_motor_rumble(rb::kLevelSteps, 0);
    expect(std::equal(none.begin(), none.begin() + 4, rb::kSwitchNeutralRumble.begin()), "vibration off is silent");
    std::array<std::uint8_t, 64> report{};
    report.fill(0xAA);
    expect(rb::build_switch_pro_rumble_report(0x13, on, report) == 10u && report[0] == 0x10u && report[1] == 0x03u &&
               std::equal(on.begin(), on.end(), report.begin() + 2) && report[10] == 0u && report[63] == 0u,
           "report 0x10: id, packet nibble, 8 rumble bytes, zero padding");
    // Pro Controller 2 (SDL_hidapi_switch2.c layout).
    std::array<std::uint8_t, 64> pro2{};
    expect(rb::build_switch2_rumble_report(0x12, 0, 100, pro2) == 64u && pro2[0] == 0x02u && pro2[1] == 0x52u &&
               pro2[2] == 0x87u && pro2[3] == 0x01u && pro2[4] == 0x20u && pro2[5] == 0x11u && pro2[6] == 0x00u &&
               std::equal(pro2.begin() + 1, pro2.begin() + 7, pro2.begin() + 0x11) && pro2[7] == 0u,
           "Pro Controller 2 report: 0x02, 0x5n, frequencies with zero amplitude, copy at 0x11");
    (void)rb::build_switch2_rumble_report(0, rb::kLevelSteps, 100, pro2);
    const auto motor2 = rb::encode_switch2_hd_rumble(rb::kSwitch2HighFrequency, 7105, rb::kSwitch2LowFrequency, 20300);
    expect(std::equal(motor2.begin(), motor2.end(), pro2.begin() + 2),
           "Pro Controller 2 amplitudes 0.70 and 0.245 of 29000 at full level");
    // Xbox (A2.2): the light motor carries the Wii Remote's buzz; the heavy one joins it by strength, half its speed at the
    // most, none at the least strength.
    const auto x_off = rb::xinput_motor_speeds(0, 100);
    const auto x_full = rb::xinput_motor_speeds(rb::kLevelSteps, 100);
    const auto x_half = rb::xinput_motor_speeds(rb::kLevelSteps / 2u, 100);
    const auto x_min = rb::xinput_motor_speeds(rb::kLevelSteps, rb::kMinStrength);
    const auto x_mid = rb::xinput_motor_speeds(rb::kLevelSteps, 50);
    expect(x_off.left == 0u && x_off.right == 0u, "xbox off");
    expect(x_full.left == 32768u && x_full.right == 65535u, "xbox full: light motor full, heavy motor at half");
    expect(x_half.left == static_cast<std::uint16_t>(std::lround(65535.0f * ((127.0f / 255.0f) * 0.5f))) &&
               x_half.right == static_cast<std::uint16_t>(std::lround(65535.0f * (127.0f / 255.0f))),
           "xbox half level: both motors at half their full-level speeds");
    expect(x_min.left == 0u && x_min.right == 9830u, "xbox 10%: light motor at 15%, heavy motor off");
    expect(x_mid.left > x_min.left && x_mid.left < x_full.left && x_mid.right > x_min.right && x_mid.right < x_full.right,
           "xbox: the heavy motor rises with the strength as the light one does");
    expect(rb::xinput_motor_speeds(rb::kLevelSteps, 0).left == 0u, "xbox: strength 0 is silent on both motors");
    expect(rb::snap_strength(30.0f) == 30u && rb::snap_strength(63.0f) == 60u && rb::snap_strength(65.0f) == 60u &&
               rb::snap_strength(66.0f) == 70u && rb::snap_strength(110.0f) == 100u &&
               rb::snap_strength(-5.0f) == 10u && rb::snap_strength(std::nanf("")) == rb::kDefaultStrength,
           "strength snaps to 10..100 in steps of 10");
    expect(rb::quantize_level(0.0f) == 0u && rb::quantize_level(0.001f) == 1u &&
               rb::quantize_level(1.0f) == rb::kLevelSteps && rb::quantize_level(0.5f) == 128u,
           "levels quantize to 0..255, any motion to at least 1");
    bool every_strength = true;
    for (unsigned strength = 0; strength <= 255u; ++strength) {
        every_strength = every_strength && rb::quantize_level(static_cast<float>(strength) / 255.0f) == strength;
    }
    expect(every_strength, "each of the game's 256 strengths reaches the motor as itself (P-236)");
}

void test_rumble_gate() {
    namespace rb = galaxy::input::rumble;
    rb::GateInputs in{};
    in.game_motor_on = true;
    in.now_us = 10'000'000;
    in.published_us = in.now_us - 20'000;
    in.focused = true;
    in.strength = 100;
    expect(rb::motor_should_run(in), "motor bit on, fresh, focused: runs");
    auto stalled = in;
    stalled.published_us = in.now_us - rb::kStallUs - 1;
    expect(!rb::motor_should_run(stalled), "no publication for over 100 ms: off");
    auto unfocused = in;
    unfocused.focused = false;
    expect(!rb::motor_should_run(unfocused), "window without focus: off");
    auto paused = in;
    paused.paused = true;
    expect(!rb::motor_should_run(paused), "pause or HOME menu: off");
    auto silent = in;
    silent.strength = 0;
    expect(!rb::motor_should_run(silent), "strength 0: off");
    auto motor_off = in;
    motor_off.game_motor_on = false;
    expect(!rb::motor_should_run(motor_off), "game motor off: off");
    {
        // The hosts that send a level (SDL, Apple): the game stops publishing when it is suspended or stalls.
        rb::MotorLevels motors;
        expect(motors.publish(0, 7u, 1.0f, 1.0f, 1'000'000u), "a level that is new wakes the window's thread");
        expect(!motors.publish(0, 7u, 1.0f, 1.0f, 1'016'000u), "the same level again does not");
        expect(motors.publish(1, 9u, 0.5f, 0.5f, 1'016'000u), "player 2's has its own");
        expect(motors.publish(3, 9u, 1.0f, 0.0f, 1'016'000u), "player 4's has two motors apart");
        expect(motors.now(0, true, 1'020'000u) == rb::MotorLevels::Level{7u, 65535u, 65535u}, "in front and fresh: the motor runs");
        expect(motors.now(1, true, 1'020'000u) == rb::MotorLevels::Level{9u, 32767u, 32767u}, "player 2's runs at its level");
        expect(motors.now(3, true, 1'020'000u) == rb::MotorLevels::Level{9u, 65535u, 0u}, "player 4's heavy motor runs alone");
        expect(motors.now(0, false, 1'020'000u) == rb::MotorLevels::Level{7u, 0u, 0u}, "out of sight or without the focus: off");
        expect(motors.now(0, true, 1'016'000u + rb::kStallUs) == rb::MotorLevels::Level{7u, 65535u, 65535u}, "on while the game renews it");
        expect(motors.now(0, true, 1'016'001u + rb::kStallUs) == rb::MotorLevels::Level{7u, 0u, 0u}, "no frame for over 100 ms: off");
        (void)motors.publish(0, 7u, 0.0f, 0.0f, 2'000'000u);
        expect(motors.now(0, true, 2'000'000u) == rb::MotorLevels::Level{7u, 0u, 0u}, "the game's off is off");
    }
    auto clock_back = in;
    clock_back.published_us = in.now_us + 1;
    expect(!rb::motor_should_run(clock_back), "a publication from the future is not trusted");
}

// SurfRay::updateRotate's turn input from the lean: turning when upright > -0.7 or |right| > 0.15; amount `right` pushed
// away from zero by clamp(-upright, 0, 1), clamped to 1.5. (The Star Ball's steering is the game's own, in
// native/tests/star_ball_tilt_tests.cpp.)
float ray_turn(const Lean& a) {
    if (!(a[2] > -0.7f || std::fabs(a[0]) > 0.15f)) return 0.0f;
    float f = a[0];
    const float extra = std::clamp(-a[2], 0.0f, 1.0f);
    if (f > 0.0f) f += extra; else if (f < 0.0f) f -= extra;
    return std::clamp(f, -1.5f, 1.5f);
}

void test_tilt() {
    using namespace tilt;
    constexpr float kDeg = 3.14159265f / 180.0f;
    const auto leans = [](const Lean& a, float right, float forward, float upright) {
        return std::fabs(a[0] - right) <= 1e-4f && std::fabs(a[1] - forward) <= 1e-4f && std::fabs(a[2] - upright) <= 1e-4f;
    };
    const float s15 = std::sin(15.0f * kDeg), c15 = std::cos(15.0f * kDeg);
    // A flat controller's tilt as the lean: right, forward, upright.
    expect(leans(lean_from_up({0.0f, 1.0f, 0.0f}), 0.0f, 0.0f, 1.0f), "the neutral hold leans nowhere");
    expect(leans(lean_from_up(up_from_angles(15.0f, 0.0f)), s15, 0.0f, c15), "right side down leans right");
    expect(leans(lean_from_up(up_from_angles(0.0f, 15.0f)), 0.0f, s15, c15), "far edge down leans forward");
    expect(leans(lean_from_up(up_from_angles(-15.0f, 0.0f)), -s15, 0.0f, c15), "left side down leans left");
    expect(leans(lean_from_up(up_from_angles(0.0f, -15.0f)), 0.0f, -s15, c15), "far edge up leans back");
    // A neutral captured in the player's own hold (30 degrees toward the face) is zero; 15 degrees more forward leans 15.
    const Vec3 hold = up_from_angles(0.0f, -30.0f);
    expect(leans(lean_from_up(relative_up(hold, hold)), 0.0f, 0.0f, 1.0f), "the captured hold is neutral");
    expect(leans(lean_from_up(relative_up(up_from_angles(0.0f, -15.0f), hold)), 0.0f, s15, c15),
           "tilt is measured from the captured hold");
    // Stick: full deflection is the section's full tilt.
    const float s25 = std::sin(kStarBallStickDegrees * kDeg), c25 = std::cos(kStarBallStickDegrees * kDeg);
    expect(leans(lean_from_up(up_from_stick(Section::StarBall, 1.0f, 0.0f)), s25, 0.0f, c25), "star ball: stick right");
    expect(leans(lean_from_up(up_from_stick(Section::StarBall, 0.0f, -1.0f)), 0.0f, -s25, c25), "star ball: stick back");
    // Ray: a level neutral does not turn; a twist right turns positive, left negative, proportionally.
    expect(ray_turn(lean_from_up({0.0f, 1.0f, 0.0f})) == 0.0f, "ray: the neutral hold does not turn");
    const float twist = ray_turn(lean_from_up(up_from_angles(20.0f, 0.0f)));
    expect(std::fabs(twist - std::sin(20.0f * kDeg)) <= 0.01f, "ray: a 20-degree twist right turns +sin 20");
    expect(ray_turn(lean_from_up(up_from_angles(-20.0f, 0.0f))) < -0.3f, "ray: a twist left turns negative");
    expect(std::fabs(ray_turn(lean_from_up(up_from_stick(Section::Ray, 1.0f, 0.0f))) - std::sin(kRayStickDegrees * kDeg)) <=
               0.01f,
           "ray: full stick is a 50-degree twist");
    expect(section_of(0u) == Section::None && section_of(1u) == Section::StarBall && section_of(2u) == Section::Ray &&
               section_of(7u) == Section::None,
           "the game's section numbers");
    // State: inactive outside sections; the neutral is captured at the start and again on recenter; a motion controller
    // steers by tilt only, a controller without motion by the stick.
    Tilt t{};
    const auto rest = t.update(Section::None, nullptr, 0.0f, 0.0f, false);
    expect(!rest.active && leans(rest.lean, 0.0f, 0.0f, 1.0f), "no section: no tilt");
    const Vec3 start = up_from_angles(5.0f, -20.0f);
    auto out = t.update(Section::StarBall, &start, 0.0f, 0.0f, false);
    expect(out.active && !out.from_stick && leans(out.lean, 0.0f, 0.0f, 1.0f), "section start captures the hold as neutral");
    const Vec3 tilted = up_from_angles(5.0f, -5.0f);
    expect(t.update(Section::StarBall, &tilted, 0.0f, 0.0f, false).lean[1] > 0.2f,
           "tilting forward from the hold leans forward");
    expect(leans(t.update(Section::StarBall, &tilted, 0.0f, 0.0f, true).lean, 0.0f, 0.0f, 1.0f),
           "recenter takes the current hold as neutral");
    out = t.update(Section::StarBall, &tilted, -1.0f, 0.0f, false);
    expect(!out.from_stick && leans(out.lean, 0.0f, 0.0f, 1.0f), "a Pro Controller's stick does not tilt");
    out = t.update(Section::StarBall, nullptr, -1.0f, 0.0f, false);
    expect(out.from_stick && leans(out.lean, -s25, 0.0f, c25), "without motion (Xbox, keyboard) the stick steers");
    out = t.update(Section::StarBall, nullptr, 0.1f, 0.05f, false);
    expect(leans(out.lean, 0.0f, 0.0f, 1.0f), "a stick at rest is level");
    expect(!t.update(Section::None, &tilted, 0.0f, 0.0f, false).active && !t.neutral_valid, "leaving resets the neutral");
}

// What a phone's finger is on each of the game's screens (GitHub 141), every star pointer mode by number.
void test_finger_on_each_screen() {
    using Use = FingerUse;
    constexpr Use kByMode[kStarPointerModeCount] = {
        Use::Tap,    // 0 HOME menu
        Use::Tap,    // 1 error window
        Use::Tap,    // 2 pause menu
        Use::Tap,    // 3 logo
        Use::Tap,    // 4 title
        Use::Hover,  // 5 file select
        Use::Hover,  // 6 mission select
        Use::Tap,    // 7 pause menu, galaxy map
        Use::Tap,    // 8 yes/no
        Use::Tap,    // 9 picture book
        Use::Play, Use::Play, Use::Play, Use::Play, Use::Play,  // 10-14 demos
        Use::Play,   // 15 ray surfing
        Use::Drag,   // 16 the dome's map
        Use::Drag,   // 17 the dome's map, finger
        Use::Play,   // 18 launch star
        Use::Play,   // 19 command stream
        Use::Play, Use::Play,  // 20-21 pull star
        Use::Play,   // 22 star bit target
        Use::Play,   // 23 bubble
        Use::Play,   // 24 base
        Use::Play,   // 25 game, the Star Ball among it
    };
    bool table = true;
    for (std::uint32_t mode = 0; mode < kStarPointerModeCount; ++mode) {
        const auto signed_mode = static_cast<std::int32_t>(mode);
        table = table && finger_use(false, signed_mode) == kByMode[mode] && finger_use(true, signed_mode) == Use::NebulaMenu;
    }
    expect(table, "a finger's use on every screen");
    expect(finger_use(false, -1) == Use::Play && finger_use(false, 1000) == Use::Play, "no mode: the finger plays");
    expect(finger_places_pointer(Use::Play, true, 0, 1500) && finger_places_pointer(Use::Hover, true, 0, 1500) &&
               finger_places_pointer(Use::Drag, true, 0, 1500),
           "the finger is the pointer in play, on File Select and on the dome's map");
    expect(!finger_places_pointer(Use::Tap, true, 0, 1500) && !finger_places_pointer(Use::NebulaMenu, true, 0, 1500),
           "a swipe hovers nothing on other menus");
    expect(finger_places_pointer(Use::Play, true, 60000, 1500), "a finger held still keeps its pointer");
    expect(finger_places_pointer(Use::Play, false, 1500, 1500) && !finger_places_pointer(Use::Play, false, 1501, 1500),
           "a lifted finger's pointer stays for the hold");
    expect(finger_holds_a(Use::Drag, true, true), "a finger dragged on the dome's map grabs it");
    expect(!finger_holds_a(Use::Drag, true, false) && !finger_holds_a(Use::Drag, false, true),
           "a finger that rests or has lifted grabs nothing");
    expect(!finger_holds_a(Use::Play, true, true) && !finger_holds_a(Use::Hover, true, true),
           "a drag elsewhere presses nothing");
}

void test_recenter_hold() {
    RecenterHold hold{};
    auto out = hold.update(true);
    expect(out.pressed && out.pinned && !out.released, "press: recenter and pin");
    out = hold.update(true);
    expect(!out.pressed && out.pinned && !out.released, "held: stays pinned at the centre");
    out = hold.update(false);
    expect(!out.pressed && !out.pinned && out.released, "release: motion resumes from the centre");
    out = hold.update(false);
    expect(!out.pressed && !out.pinned && !out.released, "idle");
    // A tap (one report down) still recenters.
    out = hold.update(true);
    expect(out.pressed && out.pinned, "tap recenters");
    out = hold.update(false);
    expect(out.released, "tap releases on the next report");
}

void test_jump_back() {
    JumpBackLatch latch{};
    auto out = latch.update(true, PlayContext::Play);
    expect(out.a && !out.b, "B jumps while Mario is under control");
    out = latch.update(true, PlayContext::Menu);
    expect(out.a && !out.b, "a held jump stays a jump when a menu opens");
    out = latch.update(false, PlayContext::Menu);
    expect(!out.a && !out.b, "release");
    out = latch.update(true, PlayContext::Menu);
    expect(!out.a && out.b, "B backs out of menus");
    out = latch.update(true, PlayContext::Play);
    expect(!out.a && out.b, "a held back press stays back when play resumes");
    for (const std::uint32_t play : {10u, 11u, 12u, 13u, 14u, 15u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 99u}) {
        expect(play_context_from_star_pointer_mode(play) == PlayContext::Play,
               "game, demos, targets, launch stars, base and unknown modes keep B as jump");
    }
    for (const std::uint32_t menu : {0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 16u, 17u}) {
        expect(play_context_from_star_pointer_mode(menu) == PlayContext::Menu,
               "HOME, error, pause, logo, title, file select, scenario select, yes/no, picture book "
               "and sphere selector are menus");
    }
}

void test_covered_mode_hold() {
    CoveredModeHold hold{};
    expect(hold.game(25) == 25 && hold.covered(false) == 25, "uncovered: the game's mode at once");
    // The dome's launch: the demo's mode under the closed white fade, the sphere selector's left as the demo ends,
    // then none as the scene changes; the touch controls never see the selector.
    expect(hold.game(12) == 12, "the demo's mode, uncovered");
    expect(hold.covered(true) == 12, "covered: still the demo's");
    expect(hold.game(17) == 12 && hold.holding(), "a menu mode arriving under the wipe is held");
    expect(hold.game(-1) == 12, "so is none");
    expect(hold.covered(true) == 12, "every covered frame keeps the hold");
    expect(hold.covered(false) == -1 && !hold.holding(), "the first uncovered frame releases it");
    // A partial fade is not covered (the game reports 0 until it is fully closed).
    expect(hold.game(4) == 4, "the title, uncovered");
    expect(hold.game(5) == 5, "a change on an uncovered frame passes");
    // Screens seen over the wipe pass, opening and closing.
    hold.covered(true);
    expect(hold.game(2) == 2, "a pause the player opens is never held");
    expect(hold.game(25) == 25, "nor its closing");
    expect(hold.game(0) == 0 && hold.game(25) == 25, "the HOME menu, open and closed");
    expect(hold.game(1) == 1, "the error window");
    expect(hold.game(7) == 7, "the galaxy map's pause");
    expect(hold.game(6) == 6, "leaving a screen seen over the wipe is not held");
    expect(hold.game(16) == 6 && hold.holding(), "then the hold applies again");
    expect(hold.covered(false) == 16, "released");
}

void test_defaults_and_migration() {
    const ControlsConfig config = default_controls_config();
    const BindingTable& sw = config.table(ControlScheme::SwitchPro);
    const BindingTable& xb = config.table(ControlScheme::Xbox);
    const auto only = [](const TargetBindings& b, InputSource s) { return b[0] == s && b[1].empty(); };
    const InputSource zr{SourceKind::AxisPositive, static_cast<std::uint8_t>(PadAxis::RightTrigger)};
    const InputSource zl{SourceKind::AxisPositive, static_cast<std::uint8_t>(PadAxis::LeftTrigger)};
    expect(only(sw[GameInput::A], {SourceKind::Button, pad::kEastBit}), "Switch: A is Wii A");
    expect(only(sw[GameInput::JumpBack], {SourceKind::Button, pad::kSouthBit}), "Switch: B is jump/back");
    expect(only(sw[GameInput::B], {SourceKind::Button, pad::kLeftShoulderBit}), "Switch: only L shoots Star Bits (Wii B)");
    expect(only(sw[GameInput::Z], zl), "Switch: ZL crouches (Wii Z)");
    expect(only(sw[GameInput::C], {SourceKind::Button, pad::kLeftStickBit}), "Switch: left-stick click resets the camera");
    expect(only(sw[GameInput::PointerRecenter], {SourceKind::Button, pad::kRightShoulderBit}), "Switch: R recenters");
    expect(sw[GameInput::Shake][0] == InputSource{SourceKind::Button, pad::kWestBit} &&
               sw[GameInput::Shake][1] == InputSource{SourceKind::Button, pad::kNorthBit} &&
               sw[GameInput::Shake][2] == zr && sw[GameInput::Shake][3].empty(),
           "Switch: Y, X and ZR spin (with motion), not R");
    expect(sw[GameInput::DpadLeft][1] == InputSource{SourceKind::AxisNegative, static_cast<std::uint8_t>(PadAxis::RightX)},
           "Switch: right stick left is D-pad left (camera)");
    expect(config.tune(ControlScheme::SwitchPro).gyro_pointer && config.tune(ControlScheme::SwitchPro2).gyro_pointer,
           "gyro pointer on by default for both Switch schemes");
    expect(only(xb[GameInput::JumpBack], {SourceKind::Button, pad::kEastBit}), "Xbox: B is jump/back");
    expect(only(xb[GameInput::B], {SourceKind::Button, pad::kLeftShoulderBit}), "Xbox: only LB shoots Star Bits");
    expect(only(xb[GameInput::Z], zl), "Xbox: LT crouches");
    expect(only(xb[GameInput::C], {SourceKind::Button, pad::kLeftStickBit}), "Xbox: LS click resets the camera");
    expect(xb[GameInput::Shake][2] == InputSource{SourceKind::Button, pad::kRightShoulderBit} &&
               xb[GameInput::Shake][3] == zr,
           "Xbox: RB and RT spin");
    // A trigger bound to a level target presses at the trigger threshold.
    {
        PadSample pad_sample{};
        pad_sample.connected = true;
        pad_sample.scheme = ControlScheme::Xbox;
        pad_sample.axes[static_cast<std::size_t>(PadAxis::RightTrigger)] = 0.6f;
        const LogicalInput rt = evaluate_pad_bindings(xb, pad_sample, 0.12f);
        expect(rt.held(GameInput::Shake) && !rt.held(GameInput::Z) && !rt.held(GameInput::B),
               "Xbox: RT spins, does not crouch or shoot");
        pad_sample.axes[static_cast<std::size_t>(PadAxis::RightTrigger)] = 0.0f;
        pad_sample.axes[static_cast<std::size_t>(PadAxis::LeftTrigger)] = 0.6f;
        const LogicalInput lt = evaluate_pad_bindings(xb, pad_sample, 0.12f);
        expect(lt.held(GameInput::Z) && !lt.held(GameInput::Shake), "Xbox: LT crouches");
    }
    expect(config.tune(ControlScheme::SwitchPro).pointer_hide_seconds == kDefaultPointerHideSeconds &&
               config.tune(ControlScheme::SwitchPro).pointer_hide_radius == kDefaultPointerHideRadius &&
               config.tune(ControlScheme::Xbox).pointer_hide_seconds == kDefaultPointerHideSeconds,
           "still pointer hides after the default time within 0.12 units by default");
    expect(only(xb[GameInput::PointerRecenter], {SourceKind::Button, pad::kRightStickBit}), "Xbox: RS recenters");
    expect(!config.tune(ControlScheme::Xbox).gyro_pointer, "Xbox has no gyro");

    // Right stick role: pointer with the gyro off, camera (D-pad) with it on.
    PadSample s{};
    s.connected = true;
    s.scheme = ControlScheme::SwitchPro;
    s.axes[static_cast<std::size_t>(PadAxis::RightX)] = -0.8f;
    const LogicalInput gyro_off = evaluate_pad_bindings(sw, s, 0.4f, 0u, false);
    const LogicalInput gyro_on = evaluate_pad_bindings(sw, s, 0.4f, 0u, true);
    expect(approx(gyro_off.pointer_x, -0.8f) && !gyro_off.held(GameInput::DpadLeft),
           "gyro off: the right stick is the pointer");
    expect(gyro_on.pointer_x == 0.0f && gyro_on.held(GameInput::DpadLeft),
           "gyro on: the right stick turns the camera");
    // Stick-fed digital targets release with hysteresis.
    s.axes[static_cast<std::size_t>(PadAxis::RightX)] = -0.4f;
    expect(evaluate_pad_bindings(sw, s, 0.4f, gyro_on.pressed, true).held(GameInput::DpadLeft),
           "a held stick direction stays pressed down to the release level");
    expect(!evaluate_pad_bindings(sw, s, 0.4f, 0u, true).held(GameInput::DpadLeft),
           "0.4 does not press from rest");
    s.axes[static_cast<std::size_t>(PadAxis::RightX)] = -0.3f;
    expect(!evaluate_pad_bindings(sw, s, 0.4f, gyro_on.pressed, true).held(GameInput::DpadLeft),
           "below the release level the direction releases");

    // Migration: a file holding the earlier defaults moves to the new ones. A binding the player
    // changed stays.
    ControlsConfig old{};
    for (std::size_t i = 0; i < kControlSchemeCount; ++i) {
        old.tables[i] = legacy_binding_table(static_cast<ControlScheme>(i));
        old.tuning[i] = legacy_scheme_tuning(static_cast<ControlScheme>(i));
    }
    old.tables[static_cast<std::size_t>(ControlScheme::Xbox)][GameInput::B] = {};
    add_binding(old.tables[static_cast<std::size_t>(ControlScheme::Xbox)][GameInput::B],
                {SourceKind::Button, pad::kWestBit});
    ControlsConfig migrated = old;
    // Old files have no jump_back line: the loader starts from the defaults.
    for (std::size_t i = 0; i < kControlSchemeCount; ++i) {
        migrated.tables[i][GameInput::JumpBack] =
            default_binding_table(static_cast<ControlScheme>(i))[GameInput::JumpBack];
    }
    const unsigned changed = migrate_legacy_controls(migrated, 1u);
    expect(changed > 0u, "migration changes the old defaults");
    expect(migrated.table(ControlScheme::SwitchPro) == default_binding_table(ControlScheme::SwitchPro),
           "an untouched Switch table becomes the new defaults");
    expect(migrated.tune(ControlScheme::SwitchPro).gyro_pointer, "gyro pointer turns on");
    expect(migrated.table(ControlScheme::Xbox)[GameInput::B][0] == InputSource{SourceKind::Button, pad::kWestBit},
           "a binding the player changed stays");
    expect(migrated.table(ControlScheme::Xbox)[GameInput::Z] == default_binding_table(ControlScheme::Xbox)[GameInput::Z],
           "other Xbox defaults move");
    ControlsConfig again = migrated;
    expect(migrate_legacy_controls(again, kControlsVersion) == 0u && again == migrated,
           "migration is idempotent on new defaults");
    // A version-3 file: ZL+ZR crouch and the 4 s / 0.03 still pointer move to the version-4 defaults.
    // Values the player changed stay.
    {
        ControlsConfig v3{};
        for (std::size_t i = 0; i < kControlSchemeCount; ++i) {
            const auto scheme = static_cast<ControlScheme>(i);
            v3.tables[i] = version3_binding_table(scheme);
            v3.tuning[i] = default_scheme_tuning(scheme);
            if (scheme_is_gamepad(scheme)) {
                v3.tuning[i].pointer_hide_seconds = kVersion3PointerHideSeconds;
                v3.tuning[i].pointer_hide_radius = kVersion3PointerHideRadius;
            }
        }
        v3.tune(ControlScheme::Xbox).pointer_hide_seconds = 7.0f;
        v3.table(ControlScheme::SwitchPro)[GameInput::Z] = {};
        add_binding(v3.table(ControlScheme::SwitchPro)[GameInput::Z], {SourceKind::Button, pad::kRightShoulderBit});
        expect(migrate_legacy_controls(v3, 3u) > 0u, "version-3 defaults migrate");
        expect(v3.table(ControlScheme::Xbox) == default_binding_table(ControlScheme::Xbox) &&
                   v3.table(ControlScheme::SwitchPro2) == default_binding_table(ControlScheme::SwitchPro2),
               "untouched version-3 tables become the version-4 defaults");
        expect(v3.table(ControlScheme::SwitchPro)[GameInput::Shake] ==
                   default_binding_table(ControlScheme::SwitchPro)[GameInput::Shake],
               "version-3 Switch spin gains ZR");
        expect(v3.table(ControlScheme::SwitchPro)[GameInput::Z][0] == InputSource{SourceKind::Button, pad::kRightShoulderBit},
               "a changed version-3 crouch binding stays");
        expect(v3.tune(ControlScheme::SwitchPro).pointer_hide_seconds == kDefaultPointerHideSeconds &&
                   v3.tune(ControlScheme::SwitchPro).pointer_hide_radius == kDefaultPointerHideRadius,
               "version-3 still-pointer timing moves to 4 s / 0.12");
        expect(v3.tune(ControlScheme::Xbox).pointer_hide_seconds == 7.0f &&
                   v3.tune(ControlScheme::Xbox).pointer_hide_radius == kDefaultPointerHideRadius,
               "a changed hide time stays");
    }
    // A version-4 file: a 2 s still pointer and 100% vibration move to 4 s and 50%. Values the player
    // changed stay.
    {
        ControlsConfig v4 = default_controls_config();
        for (std::size_t i = 0; i < kControlSchemeCount; ++i) {
            if (!scheme_is_gamepad(static_cast<ControlScheme>(i))) continue;
            v4.tuning[i].pointer_hide_seconds = kVersion4PointerHideSeconds;
            v4.tuning[i].rumble = kVersion4Rumble;
        }
        v4.tune(ControlScheme::Xbox).rumble = 30;
        v4.tune(ControlScheme::SwitchPro2).pointer_hide_seconds = 9.0f;
        expect(migrate_legacy_controls(v4, 4u) > 0u, "version-4 defaults migrate");
        expect(v4.tune(ControlScheme::SwitchPro).pointer_hide_seconds == kDefaultPointerHideSeconds &&
                   v4.tune(ControlScheme::SwitchPro).rumble == rb_default_strength(),
               "version-4 still pointer and vibration move to 4 s and 50%");
        expect(v4.tune(ControlScheme::Xbox).rumble == 30u && v4.tune(ControlScheme::SwitchPro2).pointer_hide_seconds == 9.0f,
               "changed version-4 values stay");
        expect(v4 == [&] {
            ControlsConfig again = v4;
            (void)migrate_legacy_controls(again, kControlsVersion);
            return again;
        }(), "a current file does not migrate");
    }
    // A version-2 file: its defaults move. The gyro switch the player turned off stays off.
    ControlsConfig v2{};
    for (std::size_t i = 0; i < kControlSchemeCount; ++i) {
        v2.tables[i] = version2_binding_table(static_cast<ControlScheme>(i));
        v2.tuning[i] = default_scheme_tuning(static_cast<ControlScheme>(i));
    }
    v2.tune(ControlScheme::SwitchPro).gyro_pointer = false;
    v2.table(ControlScheme::SwitchPro)[GameInput::Shake] = {};
    add_binding(v2.table(ControlScheme::SwitchPro)[GameInput::Shake], {SourceKind::Button, pad::kNorthBit});
    expect(migrate_legacy_controls(v2, 2u) > 0u, "version-2 defaults migrate");
    expect(v2.table(ControlScheme::Xbox) == default_binding_table(ControlScheme::Xbox),
           "an untouched version-2 Xbox table becomes the current defaults");
    expect(v2.table(ControlScheme::SwitchPro)[GameInput::B] == default_binding_table(ControlScheme::SwitchPro)[GameInput::B],
           "version-2 ZR Star Bits move to L");
    expect(!v2.tune(ControlScheme::SwitchPro).gyro_pointer, "a version-2 gyro choice stays");
    expect(v2.table(ControlScheme::SwitchPro)[GameInput::Shake][0] == InputSource{SourceKind::Button, pad::kNorthBit} &&
               v2.table(ControlScheme::SwitchPro)[GameInput::Shake][1].empty(),
           "a changed version-2 binding stays");
}

std::string bindings_text(ControlScheme scheme, GameInput target) {
    return format_target_bindings(scheme, default_binding_table(scheme)[target]);
}

// PlayStation (DualShock 4, DualSense, DualSense Edge) and Steam Controller schemes.
void test_playstation_and_steam_schemes() {
    expect(kControlSchemeCount == 7, "seven schemes (with generic)");
    expect(std::string(control_scheme_id(ControlScheme::PlayStation)) == "playstation" &&
               std::string(control_scheme_id(ControlScheme::Steam)) == "steam",
           "scheme ids");
    expect(parse_control_scheme("playstation") == ControlScheme::PlayStation &&
               parse_control_scheme("steam") == ControlScheme::Steam,
           "scheme ids parse");
    expect(scheme_is_gamepad(ControlScheme::PlayStation) && scheme_is_gamepad(ControlScheme::Steam) &&
               scheme_has_motion(ControlScheme::PlayStation) && scheme_has_motion(ControlScheme::Steam) &&
               !scheme_has_motion(ControlScheme::Xbox),
           "family traits");

    expect(bindings_text(ControlScheme::PlayStation, GameInput::A) == "Cross" &&
               bindings_text(ControlScheme::PlayStation, GameInput::JumpBack) == "Circle" &&
               bindings_text(ControlScheme::PlayStation, GameInput::B) == "L1" &&
               bindings_text(ControlScheme::PlayStation, GameInput::Z) == "L2" &&
               bindings_text(ControlScheme::PlayStation, GameInput::C) == "L3" &&
               bindings_text(ControlScheme::PlayStation, GameInput::Shake) == "Square, Triangle, R2" &&
               bindings_text(ControlScheme::PlayStation, GameInput::PointerRecenter) == "R1" &&
               bindings_text(ControlScheme::PlayStation, GameInput::Plus) == "Options" &&
               bindings_text(ControlScheme::PlayStation, GameInput::Minus) == "Share" &&
               bindings_text(ControlScheme::PlayStation, GameInput::Home) == "PS" &&
               bindings_text(ControlScheme::PlayStation, GameInput::DpadUp) == "DpadUp, RY+",
           "PlayStation defaults");
    expect(bindings_text(ControlScheme::Steam, GameInput::A) == "A" &&
               bindings_text(ControlScheme::Steam, GameInput::JumpBack) == "B" &&
               bindings_text(ControlScheme::Steam, GameInput::B) == "LB" &&
               bindings_text(ControlScheme::Steam, GameInput::Z) == "LT" &&
               bindings_text(ControlScheme::Steam, GameInput::Shake) == "X, Y, RT" &&
               bindings_text(ControlScheme::Steam, GameInput::PointerRecenter) == "RB" &&
               bindings_text(ControlScheme::Steam, GameInput::Home) == "Steam",
           "Steam defaults");
    for (ControlScheme scheme : {ControlScheme::PlayStation, ControlScheme::Steam}) {
        expect(legacy_binding_table(scheme) == default_binding_table(scheme) &&
                   version2_binding_table(scheme) == default_binding_table(scheme) &&
                   version3_binding_table(scheme) == default_binding_table(scheme),
               "new schemes have no older defaults to migrate");
        const SchemeTuning tuning = default_scheme_tuning(scheme);
        expect(tuning.gyro_pointer && tuning.motion_shake == MotionShake::Remote && tuning.vibration &&
                   tuning.pointer_hide_seconds == kDefaultPointerHideSeconds,
               "new schemes start with the gyro pointer, shake and vibration on");
        expect(sanitize_controls_config(default_controls_config()).tune(scheme).gyro_pointer,
               "sanitising keeps the gyro of a motion scheme");
    }

    expect(parse_input_source(ControlScheme::PlayStation, "create") == InputSource{SourceKind::Button, pad::kBackBit},
           "Create is the Share button");
    expect(parse_input_source(ControlScheme::PlayStation, "R2") == InputSource{SourceKind::AxisPositive, 5} &&
               !parse_input_source(ControlScheme::PlayStation, "ZR").has_value(),
           "PlayStation trigger names");
    expect(parse_input_source(ControlScheme::Steam, "L5") == InputSource{SourceKind::Button, pad::kGripLeft2Bit} &&
               parse_input_source(ControlScheme::Steam, "RPad") == InputSource{SourceKind::Button, pad::kRightPadBit},
           "Steam button names");

    // Which buttons exist on which controller.
    const auto allowed = [](ControlScheme scheme, unsigned bit_index) {
        return binding_source_allowed(scheme, GameInput::A,
                                      {SourceKind::Button, static_cast<std::uint8_t>(bit_index)});
    };
    expect(allowed(ControlScheme::PlayStation, pad::kCaptureBit) && allowed(ControlScheme::PlayStation, pad::kChatBit) &&
               allowed(ControlScheme::PlayStation, pad::kGripLeftBit) &&
               allowed(ControlScheme::PlayStation, pad::kFnLeftBit) && allowed(ControlScheme::PlayStation, pad::kFnRightBit) &&
               !allowed(ControlScheme::PlayStation, pad::kLeftPadBit) &&
               !allowed(ControlScheme::PlayStation, pad::kGripLeft2Bit),
           "PlayStation buttons");
    expect(allowed(ControlScheme::Steam, pad::kLeftPadBit) && allowed(ControlScheme::Steam, pad::kGripRight2Bit) &&
               allowed(ControlScheme::Steam, pad::kGripLeftBit) && !allowed(ControlScheme::Steam, pad::kChatBit) &&
               !allowed(ControlScheme::Steam, pad::kFnLeftBit) && !allowed(ControlScheme::Generic, pad::kFnRightBit) &&
               allowed(ControlScheme::Generic, pad::kRightPadBit),
           "Steam buttons");
    expect(!allowed(ControlScheme::Xbox, pad::kLeftPadBit) && !allowed(ControlScheme::SwitchPro2, pad::kLeftPadBit) &&
               allowed(ControlScheme::SwitchPro2, pad::kChatBit) && !allowed(ControlScheme::SwitchPro, pad::kGripLeftBit) &&
               !allowed(ControlScheme::Xbox, pad::kHomeBit) && allowed(ControlScheme::SwitchPro, pad::kHomeBit) &&
               !allowed(ControlScheme::Keyboard, pad::kSouthBit) && !allowed(ControlScheme::Steam, pad::kButtonBitCount),
           "the other schemes keep their button sets");
    for (std::size_t s = 0; s < kControlSchemeCount; ++s) {
        const auto scheme = static_cast<ControlScheme>(s);
        for (unsigned index = 0; index < pad::kButtonBitCount; ++index) {
            const InputSource source{SourceKind::Button, static_cast<std::uint8_t>(index)};
            if (!binding_source_allowed(scheme, GameInput::A, source)) continue;
            expect(parse_input_source(scheme, format_input_source(scheme, source)) == source,
                   "every allowed button has a distinct name");
        }
    }

    // Round trip, and a file from before the two schemes existed.
    const auto apply_all = [](ControlsConfig& target, const std::string& text) {
        std::size_t start = 0;
        while (start < text.size()) {
            const std::size_t end = text.find('\n', start);
            const std::string line = text.substr(start, end - start);
            start = end + 1u;
            const std::size_t eq = line.find('=');
            (void)apply_controls_setting(target, line.substr(0, eq), line.substr(eq + 1u));
        }
    };
    ControlsConfig config = default_controls_config();
    config.table(ControlScheme::PlayStation)[GameInput::A] = {};
    add_binding(config.table(ControlScheme::PlayStation)[GameInput::A], {SourceKind::Button, pad::kCaptureBit});
    config.table(ControlScheme::Steam)[GameInput::Z] = {};
    add_binding(config.table(ControlScheme::Steam)[GameInput::Z], {SourceKind::Button, pad::kLeftPadBit});
    config.tune(ControlScheme::PlayStation).rumble = 80;
    config.tune(ControlScheme::Steam).gyro_sensitivity = 2.0f;
    const std::string text = format_controls_settings(config);
    expect(text.find("bind.playstation.a=Touchpad\n") != std::string::npos &&
               text.find("bind.steam.z=LPad\n") != std::string::npos &&
               text.find("tune.playstation.rumble=80\n") != std::string::npos &&
               text.find("tune.steam.gyro_sensitivity=2\n") != std::string::npos,
           "PlayStation and Steam lines are stable text");
    ControlsConfig parsed = default_controls_config();
    apply_all(parsed, text);
    expect(parsed == config, "the new schemes survive the ini round trip");

    ControlsConfig old_file = default_controls_config();
    apply_all(old_file, "bind.xbox.a=B\nbind.switch_pro.b=Y\ntune.switch_pro2.rumble=30\n");
    expect(old_file.table(ControlScheme::Xbox)[GameInput::A][0] == InputSource{SourceKind::Button, pad::kEastBit} &&
               old_file.tune(ControlScheme::SwitchPro2).rumble == 30u,
           "lines of the older schemes apply");
    expect(old_file.table(ControlScheme::PlayStation) == default_binding_table(ControlScheme::PlayStation) &&
               old_file.table(ControlScheme::Steam) == default_binding_table(ControlScheme::Steam) &&
               old_file.tune(ControlScheme::PlayStation) == default_scheme_tuning(ControlScheme::PlayStation),
           "a file without the new schemes leaves them at their defaults");
    const ControlsConfig before_migration = old_file;
    (void)migrate_legacy_controls(old_file, 1u);
    expect(old_file.table(ControlScheme::PlayStation) == before_migration.table(ControlScheme::PlayStation) &&
               old_file.table(ControlScheme::Steam) == before_migration.table(ControlScheme::Steam),
           "migration leaves the new schemes alone");
    ControlsConfig unknown = default_controls_config();
    apply_all(unknown, "bind.nes.a=A\ntune.nes.rumble=20\n");
    expect(unknown == default_controls_config(), "unknown scheme ids are skipped");

    // The overlay chord and capture work on the new bits.
    expect(settings_pad_buttons(ControlScheme::PlayStation, pad::bit(pad::kSouthBit)) == XINPUT_GAMEPAD_A &&
               settings_pad_buttons(ControlScheme::Steam, pad::bit(pad::kSouthBit)) == XINPUT_GAMEPAD_A,
           "Cross and A confirm: no face swap off Nintendo controllers");
    PadSample before{};
    before.connected = true;
    PadSample now = before;
    now.buttons = pad::bit(pad::kRightPadBit);
    const auto captured = detect_pad_capture(before, now);
    expect(captured && *captured == InputSource{SourceKind::Button, pad::kRightPadBit},
           "the trackpad click can be captured");

    PadSample sample{};
    sample.connected = true;
    sample.scheme = ControlScheme::PlayStation;
    sample.buttons = pad::bit(pad::kSouthBit) | pad::bit(pad::kLeftShoulderBit);
    const LogicalInput logic =
        evaluate_pad_bindings(default_binding_table(ControlScheme::PlayStation), sample, 0.4f);
    expect(logic.held(GameInput::A) && logic.held(GameInput::B) && !logic.held(GameInput::JumpBack),
           "Cross is Wii A and L1 is Wii B");
}

// Every host's controllers on the CONTROLS page, played a sample at a time: the row that waits, the menu's keys.
struct MenuPlay {
    MenuPads pads;
    BindingWait wait;
    NativeSettingsPadState menu;
    std::uint64_t ms = 1000u;
    std::optional<InputSource> bound;
    std::vector<std::uint8_t> keys;
    bool taken_at_once = false;  // the menu runs on a thread of its own and takes the press before the menu's step

    void sample(std::span<const MenuPad> now) {
        ms += 16u;
        (void)wait.sample(pads, now);
        if (taken_at_once) {
            if (const auto source = wait.take()) {
                bound = source;
            }
        }
        const MenuPadWord word = pads.word(wait.waiting(), now);
        if (word.connected) {
            const NativeSettingsPadStep step =
                native_settings_pad_step(menu, word.buttons, word.stick_x, word.stick_y, true, ms, word.right_y);
            keys.insert(keys.end(), step.keys.begin(), step.keys.begin() + static_cast<std::ptrdiff_t>(step.key_count));
        }
        // The menu takes the press when it runs its queue, after the sample that brought it.
        if (const auto source = wait.take()) {
            bound = source;
        }
    }
};

void test_menu_pads() {
    const auto pad_of = [](std::uint32_t slot, unsigned bit = pad::kButtonBitCount, ControlScheme scheme = ControlScheme::Xbox) {
        MenuPad p{};
        p.slot = slot;
        p.sample.connected = true;
        p.sample.scheme = scheme;
        p.sample.buttons = bit < pad::kButtonBitCount ? pad::bit(bit) : 0u;
        return p;
    };
    // The press of A that asks, then each button the menu has a use for: bound once, and no key of it reaches the menu.
    for (const unsigned button : {unsigned{pad::kWestBit}, unsigned{pad::kSouthBit}, unsigned{pad::kEastBit}, unsigned{pad::kNorthBit},
                                  unsigned{pad::kDpadUpBit}, unsigned{pad::kLeftShoulderBit}}) {
        MenuPlay play;
        const std::array idle{pad_of(0)}, asks{pad_of(0, pad::kSouthBit)}, pressed{pad_of(0, button)};
        play.sample(idle);
        play.sample(asks);
        expect(play.keys.size() == 1u && play.keys[0] == settings_pad::kKeyAccept, "A asks for a press");
        play.keys.clear();
        play.wait.arm({ControlScheme::Xbox, 0u});
        play.sample(asks);
        play.sample(asks);
        expect(!play.bound.has_value(), "the A that asked, still held, is not the press");
        play.sample(idle);
        play.sample(pressed);
        play.sample(pressed);
        play.sample(pressed);
        expect(play.bound == InputSource{SourceKind::Button, static_cast<std::uint8_t>(button)}, "the press is bound");
        play.sample(idle);
        expect(play.keys.empty(), "the press that was bound moves nothing in the menu, held or let go");
        play.sample(pressed);
        expect(!play.keys.empty(), "its next press is the menu's again");
    }
    // #117: the same where the menu took the press, and ended the wait, before the step that keeps it from the menu.
    for (const unsigned button : {unsigned{pad::kWestBit}, unsigned{pad::kSouthBit}, unsigned{pad::kEastBit}, unsigned{pad::kDpadDownBit}}) {
        MenuPlay play;
        play.taken_at_once = true;
        const std::array idle{pad_of(0)}, pressed{pad_of(0, button)};
        play.sample(idle);
        play.wait.arm({ControlScheme::Xbox, 0u});
        play.sample(idle);
        play.sample(pressed);
        expect(play.bound == InputSource{SourceKind::Button, static_cast<std::uint8_t>(button)}, "the press taken at once is bound");
        play.sample(pressed);
        play.sample(idle);
        expect(play.keys.empty(), "X taken at once is bound and does not clear the row");
        play.sample(pressed);
        expect(!play.keys.empty(), "and its next press is the menu's");
    }
    {
        // Two controllers: what one holds is no press of the other, and only the row's own controller is asked.
        MenuPlay play;
        const std::array first_held{pad_of(0, pad::kSouthBit), pad_of(1)};
        const std::array both{pad_of(0, pad::kSouthBit), pad_of(1, pad::kWestBit)};
        play.sample(first_held);
        play.wait.arm({ControlScheme::Xbox, 1u});
        play.sample(first_held);
        play.sample(first_held);
        expect(!play.bound.has_value(), "the first controller's held button is not the second's press");
        const std::array first_presses{pad_of(0, pad::kNorthBit), pad_of(1)};
        play.sample(first_presses);
        expect(!play.bound.has_value(), "another controller's press is not the row's");
        play.sample(both);
        expect(play.bound == InputSource{SourceKind::Button, pad::kWestBit}, "the row's controller gives its press");
    }
    {
        // The second controller moves the menu while the first lies idle, and a trigger or stick can be bound.
        MenuPlay play;
        const std::array idle{pad_of(0), pad_of(1)}, down{pad_of(0), pad_of(1, pad::kDpadDownBit)};
        play.sample(idle);
        play.sample(down);
        expect(play.keys.size() == 1u && play.keys[0] == settings_pad::kKeyDown, "any controller moves the menu");
        play.sample(idle);
        play.keys.clear();
        play.wait.arm({ControlScheme::Xbox, kKeyboardSlot});
        play.sample(idle);
        std::array stick = idle;
        stick[0].sample.axes[1] = -1.0f;
        play.sample(stick);
        expect(play.bound == InputSource{SourceKind::AxisNegative, static_cast<std::uint8_t>(PadAxis::LeftY)}, "a stick's direction is bound");
        play.sample(stick);
        play.sample(stick);
        play.sample(idle);
        expect(play.keys.empty(), "the stick that was bound moves nothing in the menu, held or let go");
        play.sample(stick);
        expect(play.keys.size() == 1u && play.keys[0] == settings_pad::kKeyDown, "its next push is the menu's again");
    }
    {
        // What the menu took is not the game's: a press that went to a row, and one the menu's step still hides.
        MenuPadWord word{};
        word.connected = true;
        word.held_back = settings_pad::kX;
        word.buttons = settings_pad::kB;
        PadSample sample = pad_of(0, pad::kWestBit).sample;
        sample.buttons |= pad::bit(pad::kEastBit);
        PadSample game = sample;
        hold_from_game(game, menu_pad_hold(word, 0u, false));
        expect(game.buttons == 0u, "the bound press and the closing press stay from the game");
        game = sample;
        hold_from_game(game, menu_pad_hold(word, settings_pad::kB, false));
        expect(game.buttons == pad::bit(pad::kEastBit), "a press the step gives the game reaches it");
    }
}

// The game's button icons: each Wii button's first controller input in the style asked; B in menus the button that
// goes back there; the Wii's own icons where nothing on the controller is bound.
void test_button_icons() {
    const BindingTable xbox = default_binding_table(ControlScheme::Xbox);
    const auto icon = [](const ButtonIconSpec& spec, ButtonIcon which) {
        return std::pair<ButtonGlyph, unsigned>(spec.glyphs[static_cast<std::size_t>(which)],
                                                spec.places[static_cast<std::size_t>(which)]);
    };
    using Glyph = std::pair<ButtonGlyph, unsigned>;
    const ButtonIconSpec play = button_icon_spec(ButtonIconStyle::Xbox, xbox, false);
    expect(play.style == ButtonIconStyle::Xbox, "the style asked");
    expect(icon(play, ButtonIcon::A) == Glyph{ButtonGlyph::Face, 0u}, "Xbox: A is the south button");
    expect(icon(play, ButtonIcon::B) == Glyph{ButtonGlyph::Shoulder, 0u}, "Xbox in play: B is LB (Star Bits)");
    expect(icon(play, ButtonIcon::Z) == Glyph{ButtonGlyph::Trigger, 0u}, "Xbox: Z is LT");
    expect(icon(play, ButtonIcon::C) == Glyph{ButtonGlyph::Stick, 0u}, "Xbox: C is the left stick's click");
    expect(icon(play, ButtonIcon::Plus) == Glyph{ButtonGlyph::Start, 0u}, "Xbox: Plus is Menu");
    expect(icon(play, ButtonIcon::Minus) == Glyph{ButtonGlyph::Back, 0u}, "Xbox: Minus is View");
    expect(icon(play, ButtonIcon::Pad) == Glyph{ButtonGlyph::Keep, 0u}, "the Control Pad keeps the Wii's own");
    expect(icon(play, ButtonIcon::One) == Glyph{ButtonGlyph::Keep, 0u}, "Xbox: 1 has no button: the Wii's own icon");
    const ButtonIconSpec menu = button_icon_spec(ButtonIconStyle::Xbox, xbox, true);
    expect(icon(menu, ButtonIcon::B) == Glyph{ButtonGlyph::Face, 1u}, "Xbox in menus: B is the east button (back)");
    const ButtonIconSpec nintendo =
        button_icon_spec(ButtonIconStyle::Nintendo, default_binding_table(ControlScheme::SwitchPro), true);
    expect(icon(nintendo, ButtonIcon::A) == Glyph{ButtonGlyph::Face, 1u}, "Switch: A is the east button");
    expect(icon(nintendo, ButtonIcon::B) == Glyph{ButtonGlyph::Face, 0u}, "Switch in menus: B is the south button");
    const ButtonIconSpec wii = button_icon_spec(ButtonIconStyle::Game, xbox, false);
    bool kept = true;
    for (const ButtonGlyph glyph : wii.glyphs) kept = kept && glyph == ButtonGlyph::Keep;
    expect(kept && wii.spin_glyph == ButtonGlyph::Keep, "the Wii style keeps every icon");
    expect(play.spin_glyph == ButtonGlyph::Face && play.spin_place == 2u, "Xbox: the spin is the west button (X)");
    BindingTable no_spin = xbox;
    no_spin[GameInput::Shake] = {};
    expect(button_icon_spec(ButtonIconStyle::Xbox, no_spin, false).spin_glyph == ButtonGlyph::Keep,
           "nothing bound to the spin: the Wii's own picture");
    BindingTable remapped = xbox;
    remapped[GameInput::A] = {};
    remapped[GameInput::A][0] = InputSource{SourceKind::Button, static_cast<std::uint8_t>(pad::kNorthBit)};
    expect(icon(button_icon_spec(ButtonIconStyle::Xbox, remapped, false), ButtonIcon::A) == Glyph{ButtonGlyph::Face, 3u},
           "a rebound A shows the button it is bound to");

    expect(button_icon_style(ControlScheme::Generic) == ButtonIconStyle::Xbox &&
               button_icon_style(ControlScheme::Steam) == ButtonIconStyle::Xbox &&
               button_icon_style(ControlScheme::SwitchPro2) == ButtonIconStyle::Nintendo &&
               button_icon_style(ControlScheme::PlayStation) == ButtonIconStyle::PlayStation &&
               button_icon_style(ControlScheme::Keyboard) == ButtonIconStyle::Game,
           "each family's style: a generic controller's is Xbox's");
    // The Auto style before and after each kind of input (DUO1/F-015: the SDL and Mac hosts drew the Wii's pictures
    // until the first key press where Windows drew the keyboard's).
    using L = LastInput;
    const std::optional<ControlScheme> none;
    expect(auto_icon_style(L::None, none, true, false, false) == ButtonIconStyle::Keyboard,
           "nothing yet with a keyboard at hand: the keyboard's");
    expect(auto_icon_style(L::None, none, false, false, false) == ButtonIconStyle::Game,
           "nothing yet with no keyboard (a phone): the game's");
    expect(auto_icon_style(L::Keyboard, none, false, false, false) == ButtonIconStyle::Keyboard &&
               auto_icon_style(L::Keyboard, ControlScheme::Xbox, true, false, false) == ButtonIconStyle::Keyboard,
           "after a key: the keyboard's, a remembered controller or not");
    expect(auto_icon_style(L::Pad, ControlScheme::Xbox, true, false, false) == ButtonIconStyle::Xbox &&
               auto_icon_style(L::Pad, ControlScheme::PlayStation, true, false, false) == ButtonIconStyle::PlayStation &&
               auto_icon_style(L::Pad, ControlScheme::SwitchPro, true, false, false) == ButtonIconStyle::Nintendo,
           "after a controller's input: its family's, a keyboard at hand or not");
    expect(auto_icon_style(L::None, none, true, false, true) == ButtonIconStyle::Game &&
               auto_icon_style(L::Keyboard, none, true, false, true) == ButtonIconStyle::Game &&
               auto_icon_style(L::Keyboard, ControlScheme::Xbox, true, false, true) == ButtonIconStyle::Xbox,
           "the controller mode: never the keyboard's; the remembered controller's, else the game's");
    expect(auto_icon_style(L::Pad, ControlScheme::Xbox, true, true, false) == ButtonIconStyle::Keyboard &&
               auto_icon_style(L::Touch, none, false, true, false) == ButtonIconStyle::Keyboard,
           "the keyboard and mouse mode: always the keyboard's");
    expect(auto_icon_style(L::Touch, none, false, false, false) == ButtonIconStyle::Game &&
               auto_icon_style(L::Touch, none, true, false, false) == ButtonIconStyle::Game,
           "after a touch: the game's, a keyboard attached or not");
    const ButtonIconSpec generic =
        button_icon_spec(button_icon_style(ControlScheme::Generic), default_binding_table(ControlScheme::Generic), false);
    expect(icon(generic, ButtonIcon::A) == Glyph{ButtonGlyph::Face, 0u}, "generic: A's south button shows by its place");

    const auto bound_to = [&xbox, &icon](SourceKind kind, std::uint8_t code) {
        BindingTable table = xbox;
        table[GameInput::A] = {};
        table[GameInput::A][0] = InputSource{kind, code};
        return icon(button_icon_spec(ButtonIconStyle::Xbox, table, false), ButtonIcon::A);
    };
    const auto button_bound_to = [&bound_to](unsigned bit) {
        return bound_to(SourceKind::Button, static_cast<std::uint8_t>(bit));
    };
    expect(button_bound_to(pad::kCaptureBit) == Glyph{ButtonGlyph::Capture, 0u}, "Capture, the touchpad's click: its own icon");
    expect(button_bound_to(pad::kChatBit) == Glyph{ButtonGlyph::Chat, 0u}, "Chat and mute: its own icon");
    expect(button_bound_to(pad::kGripLeftBit) == Glyph{ButtonGlyph::Grip, 0u} &&
               button_bound_to(pad::kGripRightBit) == Glyph{ButtonGlyph::Grip, 1u} &&
               button_bound_to(pad::kGripLeft2Bit) == Glyph{ButtonGlyph::Grip, 2u} &&
               button_bound_to(pad::kGripRight2Bit) == Glyph{ButtonGlyph::Grip, 3u},
           "the grips: their own icons");
    expect(button_bound_to(pad::kLeftPadBit) == Glyph{ButtonGlyph::Trackpad, 0u} &&
               button_bound_to(pad::kRightPadBit) == Glyph{ButtonGlyph::Trackpad, 1u},
           "the trackpads' clicks: their own icons");
    const auto axis_bound_to = [&bound_to](SourceKind kind, PadAxis axis) {
        return bound_to(kind, static_cast<std::uint8_t>(axis));
    };
    expect(axis_bound_to(SourceKind::AxisPositive, PadAxis::LeftY) == Glyph{ButtonGlyph::StickAxis, 0u} &&
               axis_bound_to(SourceKind::AxisNegative, PadAxis::LeftY) == Glyph{ButtonGlyph::StickAxis, 1u} &&
               axis_bound_to(SourceKind::AxisNegative, PadAxis::LeftX) == Glyph{ButtonGlyph::StickAxis, 2u} &&
               axis_bound_to(SourceKind::AxisPositive, PadAxis::LeftX) == Glyph{ButtonGlyph::StickAxis, 3u},
           "the left stick's directions: up, down, left, right");
    expect(axis_bound_to(SourceKind::AxisPositive, PadAxis::RightY) == Glyph{ButtonGlyph::StickAxis, 4u} &&
               axis_bound_to(SourceKind::AxisNegative, PadAxis::RightY) == Glyph{ButtonGlyph::StickAxis, 5u} &&
               axis_bound_to(SourceKind::AxisNegative, PadAxis::RightX) == Glyph{ButtonGlyph::StickAxis, 6u} &&
               axis_bound_to(SourceKind::AxisPositive, PadAxis::RightX) == Glyph{ButtonGlyph::StickAxis, 7u},
           "the right stick's directions");
    expect(axis_bound_to(SourceKind::AxisPositive, PadAxis::RightTrigger) == Glyph{ButtonGlyph::Trigger, 1u} &&
               axis_bound_to(SourceKind::AxisNegative, PadAxis::RightTrigger) == Glyph{ButtonGlyph::Keep, 0u},
           "a trigger pulls one way");

    const BindingTable pro2 = default_binding_table(ControlScheme::SwitchPro2);
    const BindingTable playstation = default_binding_table(ControlScheme::PlayStation);
    expect(button_icon_spec(ButtonIconStyle::PlayStation, playstation, false, ButtonIconModel::Sixaxis).model ==
                   ButtonIconModel::Sixaxis &&
               button_icon_spec(ButtonIconStyle::Nintendo, pro2, false, ButtonIconModel::GameCube).model ==
                   ButtonIconModel::GameCube,
           "a model's icons in its family's style");
    expect(button_icon_spec(ButtonIconStyle::Xbox, playstation, false, ButtonIconModel::Sixaxis).model ==
                   ButtonIconModel::Standard &&
               button_icon_spec(ButtonIconStyle::PlayStation, pro2, false, ButtonIconModel::GameCube).model ==
                   ButtonIconModel::Standard &&
               button_icon_spec(ButtonIconStyle::Nintendo, pro2, false).model == ButtonIconModel::Standard,
           "not in another's, nor without one");
    const BindingTable steam_pad = default_binding_table(ControlScheme::Steam);
    const ButtonIconSpec steam_icons = button_icon_spec(ButtonIconStyle::Xbox, steam_pad, false, ButtonIconModel::Steam);
    expect(steam_icons.model == ButtonIconModel::Steam &&
               button_icon_spec(ButtonIconStyle::Nintendo, steam_pad, false, ButtonIconModel::Steam).model ==
                   ButtonIconModel::Standard &&
               button_icon_spec(ButtonIconStyle::PlayStation, playstation, false, ButtonIconModel::DualSenseEdge).model ==
                   ButtonIconModel::DualSenseEdge &&
               button_icon_spec(ButtonIconStyle::Xbox, playstation, false, ButtonIconModel::DualSenseEdge).model ==
                   ButtonIconModel::Standard,
           "the Steam and Edge models in their own styles only");
    expect(icon(steam_icons, ButtonIcon::Home) == Glyph{ButtonGlyph::Home, 0u} &&
               icon(button_icon_spec(ButtonIconStyle::Xbox, steam_pad, false), ButtonIcon::Home) == Glyph{ButtonGlyph::Keep, 0u},
           "HOME is the Steam button on the Steam model alone");
    // HOME rebound shows its button; a game button on a D-pad direction shows that direction.
    BindingTable home_pad = xbox;
    home_pad[GameInput::Home] = {};
    home_pad[GameInput::Home][0] = InputSource{SourceKind::Button, static_cast<std::uint8_t>(pad::kBackBit)};
    expect(icon(button_icon_spec(ButtonIconStyle::Xbox, home_pad, false), ButtonIcon::Home) == Glyph{ButtonGlyph::Back, 0u} &&
               icon(play, ButtonIcon::Home) == Glyph{ButtonGlyph::Keep, 0u},
           "HOME on View shows View; on the home button the game's HOME");
    expect(button_bound_to(pad::kDpadUpBit) == Glyph{ButtonGlyph::Dpad, 0u} &&
               button_bound_to(pad::kDpadDownBit) == Glyph{ButtonGlyph::Dpad, 1u} &&
               button_bound_to(pad::kDpadLeftBit) == Glyph{ButtonGlyph::Dpad, 2u} &&
               button_bound_to(pad::kDpadRightBit) == Glyph{ButtonGlyph::Dpad, 3u},
           "the D-pad's directions: up, down, left, right");
    // The Edge's Fn buttons: cells on the Edge model alone; anywhere else the game's own icon stays.
    BindingTable fn_pad = playstation;
    fn_pad[GameInput::A] = {};
    fn_pad[GameInput::A][0] = InputSource{SourceKind::Button, static_cast<std::uint8_t>(pad::kFnLeftBit)};
    fn_pad[GameInput::B] = {};
    fn_pad[GameInput::B][0] = InputSource{SourceKind::Button, static_cast<std::uint8_t>(pad::kFnRightBit)};
    const ButtonIconSpec fn_edge = button_icon_spec(ButtonIconStyle::PlayStation, fn_pad, false, ButtonIconModel::DualSenseEdge);
    const ButtonIconSpec fn_plain = button_icon_spec(ButtonIconStyle::PlayStation, fn_pad, false);
    expect(icon(fn_edge, ButtonIcon::A) == Glyph{ButtonGlyph::Grip, 4u} && icon(fn_edge, ButtonIcon::B) == Glyph{ButtonGlyph::Grip, 5u} &&
               icon(fn_plain, ButtonIcon::A) == Glyph{ButtonGlyph::Keep, 0u} &&
               icon(fn_plain, ButtonIcon::B) == Glyph{ButtonGlyph::Keep, 0u},
           "the Edge's Fn buttons show on the Edge model only");
}

// The keyboard's icons: every key and mouse button has one; each Wii button shows its input as it is reached for there.
void test_keyboard_icons() {
    const auto key = [](std::uint8_t vk) { return key_icon(InputSource{SourceKind::Key, vk}); };
    bool all = true;
    for (unsigned vk = 1u; vk < 256u; ++vk) {
        const std::optional<std::uint8_t> icon = key(static_cast<std::uint8_t>(vk));
        all = all && icon.has_value() && *icon < kKeyIconCount;
    }
    expect(all, "every virtual key has an icon");
    expect(key('A') == 0u && key('Z') == 25u && key('0') == 26u && key('9') == 35u, "letters and digits");
    expect(key(VK_F1) == 36u && key(VK_F24) == 59u && key(VK_NUMPAD0) == 60u && key(VK_DECIMAL) == 74u,
           "F1 to F24 and the number pad");
    expect(key(VK_SPACE) == 75u && key(VK_RWIN) == 106u, "the named keys from Space to the right Windows key");
    expect(key(VK_OEM_1) == kKeyIconLayoutFirst && key(VK_OEM_102) == kKeyIconLayoutFirst + 12u &&
               key_icon_layout_key(0) == VK_OEM_1 && key_icon_layout_key(12) == VK_OEM_102,
           "the layout keys, in order");
    expect(key(VK_BROWSER_BACK) == kKeyIconOther && key(0xFF) == kKeyIconOther, "a key without its own: the unnamed key");
    expect(key_icon(InputSource{SourceKind::Mouse, 0u}) == kKeyIconMouseLeft &&
               key_icon(InputSource{SourceKind::Mouse, 4u}) == kKeyIconMouseLeft + 4u &&
               key_icon(InputSource{SourceKind::Mouse, 5u}) == kKeyIconOther &&
               key_icon(InputSource{SourceKind::Mouse, 6u}) == kKeyIconOther &&
               !key_icon(InputSource{SourceKind::Mouse, 7u}).has_value() &&
               !key_icon(InputSource{SourceKind::Button, 0u}).has_value(),
           "mouse buttons, the wheel as the unnamed key; nothing else");

    const BindingTable keyboard = default_binding_table(ControlScheme::Keyboard);
    using Glyph = std::pair<ButtonGlyph, unsigned>;
    const auto icon = [](const ButtonIconSpec& spec, ButtonIcon which) {
        return Glyph(spec.glyphs[static_cast<std::size_t>(which)], spec.places[static_cast<std::size_t>(which)]);
    };
    const ButtonIconSpec play = button_icon_spec(ButtonIconStyle::Keyboard, keyboard, false);
    expect(play.style == ButtonIconStyle::Keyboard, "the keyboard's style");
    expect(icon(play, ButtonIcon::A) == Glyph{ButtonGlyph::Key, 75u}, "in play A is Space");
    expect(icon(play, ButtonIcon::B) == Glyph{ButtonGlyph::Key, kKeyIconMouseLeft + 1u},
           "B is the right click (Star Bits fly where the pointer aims)");
    expect(icon(play, ButtonIcon::C) == Glyph{ButtonGlyph::Key, 2u} && icon(play, ButtonIcon::Z) == Glyph{ButtonGlyph::Key, 25u},
           "C and Z are their keys");
    expect(icon(play, ButtonIcon::One) == Glyph{ButtonGlyph::Key, 27u} && icon(play, ButtonIcon::Two) == Glyph{ButtonGlyph::Key, 28u},
           "1 and 2");
    expect(icon(play, ButtonIcon::Plus) == Glyph{ButtonGlyph::Key, kKeyIconLayoutFirst + 1u} &&
               icon(play, ButtonIcon::Minus) == Glyph{ButtonGlyph::Key, kKeyIconLayoutFirst + 3u},
           "Plus and Minus are the = and - keys");
    expect(icon(play, ButtonIcon::Home) == Glyph{ButtonGlyph::Key, 7u}, "HOME is H");
    expect(play.glyphs[static_cast<std::size_t>(ButtonIcon::Pad)] == ButtonGlyph::Dpad && play.pad_keys[0] == 89u &&
               play.pad_keys[1] == 90u && play.pad_keys[2] == 91u && play.pad_keys[3] == 92u,
           "the Control Pad is the arrows");
    expect(play.spin_glyph == ButtonGlyph::Key && play.spin_place == 16u, "the spin is Q");
    BindingTable named_spin = keyboard;
    named_spin[GameInput::Shake] = {};
    named_spin[GameInput::Shake][0] = InputSource{SourceKind::Key, VK_VOLUME_UP};
    named_spin[GameInput::Shake][1] = InputSource{SourceKind::Key, 'E'};
    const ButtonIconSpec spin_e = button_icon_spec(ButtonIconStyle::Keyboard, named_spin, false);
    expect(spin_e.spin_glyph == ButtonGlyph::Key && spin_e.spin_place == 4u, "a spin key without its own icon gives way to the next");
    named_spin[GameInput::Shake][1] = {};
    expect(button_icon_spec(ButtonIconStyle::Keyboard, named_spin, false).spin_glyph == ButtonGlyph::Keep,
           "a spin on named keys alone: the Wii's own picture");
    const ButtonIconSpec menu = button_icon_spec(ButtonIconStyle::Keyboard, keyboard, true);
    expect(icon(menu, ButtonIcon::A) == Glyph{ButtonGlyph::Key, kKeyIconMouseLeft}, "in menus A is the left click");
    expect(icon(menu, ButtonIcon::B) == Glyph{ButtonGlyph::Key, kKeyIconMouseLeft + 1u}, "and B the right click");

    BindingTable keys_only = keyboard;
    keys_only[GameInput::A] = {};
    keys_only[GameInput::A][0] = InputSource{SourceKind::Key, VK_RETURN};
    keys_only[GameInput::C] = {};
    keys_only[GameInput::DpadLeft] = {};
    const ButtonIconSpec rebound = button_icon_spec(ButtonIconStyle::Keyboard, keys_only, true);
    expect(icon(rebound, ButtonIcon::A) == Glyph{ButtonGlyph::Key, 76u}, "A without a mouse button shows its key in menus too");
    expect(icon(rebound, ButtonIcon::C) == Glyph{ButtonGlyph::Keep, 0u}, "an unbound button keeps the Wii's icon");
    expect(rebound.pad_keys[2] == kKeyIconNone && rebound.pad_keys[0] == 89u, "an unbound direction shows no key");
    expect(std::string(key_icon_name(VK_VOLUME_UP).data()) == "VOL +" &&
               std::string(key_icon_name(VK_CONVERT).data()) == "CONV" &&
               std::string(key_icon_name(0x88).data()) == "VK88",
           "a key without its own icon carries the name keyboards print, else its code");
    keys_only[GameInput::Z] = {};
    keys_only[GameInput::Z][0] = InputSource{SourceKind::Key, VK_MEDIA_PLAY_PAUSE};
    keys_only[GameInput::C][0] = InputSource{SourceKind::Key, VK_VOLUME_MUTE};
    const ButtonIconSpec named = button_icon_spec(ButtonIconStyle::Keyboard, keys_only, false);
    expect(icon(named, ButtonIcon::Z) == Glyph{ButtonGlyph::Key, kKeyIconOther} &&
               std::string(named.other[static_cast<std::size_t>(ButtonIcon::Z)].data()) == "PLAY" &&
               std::string(named.other[static_cast<std::size_t>(ButtonIcon::C)].data()) == "MUTE" &&
               named.other[static_cast<std::size_t>(ButtonIcon::A)][0] == 0,
           "each such icon names its own key");
    keys_only[GameInput::JumpBack][0] = InputSource{SourceKind::Key, VK_BACK};
    expect(icon(button_icon_spec(ButtonIconStyle::Keyboard, keys_only, true), ButtonIcon::B) == Glyph{ButtonGlyph::Key, 78u},
           "in menus B is the back key's first (JumpBack)");
}

// The wheel as a binding and MOUSE SHAKE in the settings file: written, read back, and a file without them as before.
void test_wheel_and_mouse_shake() {
    ControlsConfig config = default_controls_config();
    const std::string before = format_controls_settings(config);
    expect(before.find("mouse_shake") == std::string::npos && before.find("MouseWheel") == std::string::npos,
           "the defaults write neither");
    config.table(ControlScheme::Keyboard)[GameInput::A][0] = {SourceKind::Mouse, static_cast<std::uint8_t>(MouseButton::WheelUp)};
    config.table(ControlScheme::Keyboard)[GameInput::B][0] = {SourceKind::Mouse, static_cast<std::uint8_t>(MouseButton::WheelDown)};
    config.tune(ControlScheme::Keyboard).mouse_shake = 3u;
    const std::string written = format_controls_settings(config);
    expect(written.find("MouseWheelUp") != std::string::npos && written.find("MouseWheelDown") != std::string::npos &&
               written.find("tune.keyboard.mouse_shake=high") != std::string::npos,
           "both wheel directions and the shake are written by name");
    ControlsConfig read = default_controls_config();
    std::istringstream lines(written);
    for (std::string line; std::getline(lines, line);) {
        const std::size_t equals = line.find('=');
        if (equals != std::string::npos) (void)apply_controls_setting(read, line.substr(0, equals), line.substr(equals + 1u));
    }
    expect(format_controls_settings(read) == written && read.tune(ControlScheme::Keyboard).mouse_shake == 3u, "and read back");
    ControlsConfig pad = default_controls_config();
    (void)apply_controls_setting(pad, "tune.xbox.mouse_shake", "high");
    expect(format_controls_settings(pad) == before, "a controller has no mouse shake");
    BindingTable table = read.table(ControlScheme::Keyboard);
    table[GameInput::A] = {};
    table[GameInput::A][0] = {SourceKind::Mouse, static_cast<std::uint8_t>(MouseButton::WheelUp)};
    const ButtonIconSpec spec = button_icon_spec(ButtonIconStyle::Keyboard, table, false, ButtonIconModel::Standard);
    const auto a = static_cast<std::size_t>(ButtonIcon::A);
    expect(spec.places[a] == kKeyIconOther && std::string(spec.other[a].data()) == "WHL UP",
           "a button on the wheel alone shows the wheel's name");
}

void test_shared_bindings() {
    for (std::size_t i = 0; i < kControlSchemeCount; ++i) {
        const auto scheme = static_cast<ControlScheme>(i);
        const std::uint32_t shared = shared_binding_targets(default_binding_table(scheme));
        if (shared != 0u) {
            std::cerr << control_scheme_id(scheme) << " defaults share an input: targets 0x" << std::hex << shared
                      << std::dec << '\n';
        }
        expect(shared == 0u, "no default binding list shares an input with another");
    }
    BindingTable table = default_binding_table(ControlScheme::Keyboard);
    const InputSource space{SourceKind::Key, 0x20};
    table[GameInput::A] = {space};
    table[GameInput::Two] = {InputSource{SourceKind::Key, 'X'}, space};
    const std::uint32_t both = game_input_bit(GameInput::A) | game_input_bit(GameInput::Two);
    expect((shared_binding_targets(table) & both) == both, "a key bound to two targets marks both");
    BindingTable pad = default_binding_table(ControlScheme::Xbox);
    const InputSource right_up{SourceKind::AxisPositive, static_cast<std::uint8_t>(PadAxis::RightY)};
    pad[GameInput::PointerUp] = {right_up};
    pad[GameInput::DpadUp] = {right_up};
    expect((shared_binding_targets(pad) & game_input_bit(GameInput::PointerUp)) == 0u,
           "a stick direction shared by the pointer and another target drives one at a time");
    pad[GameInput::PointerDown] = {right_up};
    expect((shared_binding_targets(pad) & game_input_bit(GameInput::PointerDown)) != 0u,
           "two pointer directions on one stick direction act together");
}

void test_touch_tuning() {
    const ControlsConfig defaults = default_controls_config();
    expect(defaults.tune(ControlScheme::PlayStation).touch_pointer && defaults.tune(ControlScheme::Steam).touch_pointer,
           "the touchpad points by default where there is one");
    expect(!defaults.tune(ControlScheme::Xbox).touch_pointer && !defaults.tune(ControlScheme::SwitchPro).touch_pointer,
           "no touch pointer without a touchpad");
    ControlsConfig config = defaults;
    expect(apply_controls_setting(config, "tune.playstation.touch_pointer", "0") &&
               !config.tune(ControlScheme::PlayStation).touch_pointer,
           "touch_pointer reads");
    expect(apply_controls_setting(config, "tune.steam.touch_sensitivity", "2.5") &&
               config.tune(ControlScheme::Steam).touch_sensitivity == 2.5f,
           "touch_sensitivity reads");
    expect(apply_controls_setting(config, "tune.xbox.touch_pointer", "1") && !config.tune(ControlScheme::Xbox).touch_pointer,
           "a controller without a touchpad never takes the touch pointer");
    const std::string text = format_controls_settings(config);
    expect(text.find("tune.playstation.touch_pointer=0\n") != std::string::npos &&
               text.find("tune.steam.touch_sensitivity=2.5\n") != std::string::npos &&
               text.find("tune.xbox.touch_pointer") == std::string::npos,
           "touch settings are written for touchpad controllers only");
    ControlsConfig read = defaults;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        const std::size_t eq = line.find('=');
        if (eq != std::string::npos) (void)apply_controls_setting(read, line.substr(0, eq), line.substr(eq + 1u));
    }
    expect(read.tune(ControlScheme::PlayStation) == config.tune(ControlScheme::PlayStation) &&
               read.tune(ControlScheme::Steam) == config.tune(ControlScheme::Steam),
           "touch settings round-trip");

    PointerOwner owner{};
    PointerActivity gyro{};
    gyro.gyro = true;
    expect(owner.update(gyro, 1000u) == PointerSource::Gyro, "the gyro points");
    PointerActivity both{};
    both.gyro = true;
    both.touch = true;
    expect(owner.update(both, 2000u) == PointerSource::Touch, "a finger on the touchpad takes the pointer at once");
    expect(owner.update(gyro, 3000u) == PointerSource::Touch, "the gyro waits for the touchpad's handoff");
    expect(std::string(pointer_source_name(PointerSource::Touch)) == "touch", "the touch source's name");
}

// "Use device motion with controller" (Android): whose motion the device's sensors are, what a controller's tuning then
// is, the axes, the rows, and the file.
void test_device_motion() {
    using galaxy::RuntimeInputMode;
    using galaxy::ui::ControlsRow;
    using Mode = RuntimeInputMode;
    constexpr MotionPad none{}, plain{true}, gyro{true, true, false, false, ControlScheme::SwitchPro}, second{true, false, true},
        second_gyro{true, true, true, false, ControlScheme::SwitchPro}, unused_gyro{true, true, false, false, ControlScheme::Generic};
    struct Case {
        const char* what;
        bool enabled;
        std::array<MotionPad, 4> pads;
        Mode mode;
        bool wii_remote, accelerometer;
        int borrower;
    };
    const Case cases[] = {
        {"the setting off", false, {plain}, Mode::Auto, false, true, -1},
        {"a controller with no gyroscope", true, {plain}, Mode::Auto, false, true, 0},
        {"controller only", true, {none, plain}, Mode::Controller, false, true, 1},
        {"no controller: the touch controls' remote, as before", true, {}, Mode::Auto, false, true, -1},
        {"its own gyroscope wins", true, {gyro}, Mode::Auto, false, true, -1},
        {"a gyroscope the game does not use: borrows", true, {unused_gyro}, Mode::Auto, false, true, 0},
        {"an unused gyroscope beside a plain pad", true, {plain, unused_gyro}, Mode::Auto, false, true, 0},
        {"either player-1 controller's gyroscope wins", true, {plain, gyro}, Mode::Auto, false, true, -1},
        {"two without one: the first", true, {plain, plain}, Mode::Auto, false, true, 0},
        {"co-star: player 2 never", true, {second, plain}, Mode::Auto, false, true, 1},
        {"co-star: player 2's gyroscope is its own affair", true, {plain, second_gyro}, Mode::Auto, false, true, 0},
        {"a real Wii Remote in hand", true, {plain}, Mode::Auto, true, true, -1},
        {"Phone", true, {plain}, Mode::Phone, false, true, -1},
        {"keyboard and mouse", true, {plain}, Mode::KeyboardMouse, false, true, -1},
        {"Wii Remote mode", true, {plain}, Mode::RealWiimote, false, true, -1},
        {"Wii Remote motion mode", true, {plain}, Mode::WiimoteMotion, false, true, -1},
        {"a device with no accelerometer", true, {plain}, Mode::Auto, false, false, -1},
    };
    for (const Case& c : cases) {
        expect(device_motion_pad(c.enabled ? galaxy::DeviceMotionUse::On : galaxy::DeviceMotionUse::Off, c.pads, c.mode, c.wii_remote, c.accelerometer) == c.borrower,
               (std::string("device motion's pad: ") + c.what).c_str());
    }

    // Every pair of controllers in every state: never two sources for one player, never sensors nobody uses.
    unsigned broken = 0u;
    for (unsigned bits = 0u; bits < (1u << 12); ++bits) {
        for (const Mode mode : {Mode::Auto, Mode::KeyboardMouse, Mode::Controller, Mode::RealWiimote, Mode::Phone, Mode::WiimoteMotion}) {
            for (const auto use : {galaxy::DeviceMotionUse::Auto, galaxy::DeviceMotionUse::On, galaxy::DeviceMotionUse::Off}) {
                const std::array<MotionPad, 2> pair{
                    MotionPad{(bits & 1u) != 0u, (bits & 2u) != 0u, (bits & 4u) != 0u, (bits & 256u) != 0u,
                              (bits & 1024u) != 0u ? ControlScheme::PlayStation : ControlScheme::Generic},
                    MotionPad{(bits & 8u) != 0u, (bits & 16u) != 0u, (bits & 32u) != 0u, (bits & 512u) != 0u,
                              (bits & 2048u) != 0u ? ControlScheme::SwitchPro : ControlScheme::Xbox}};
                const bool wii_remote = (bits & 64u) != 0u, accelerometer = (bits & 128u) != 0u;
                const auto players_one = [](const MotionPad& pad) { return pad.connected && !pad.second_player; };
                const auto eligible = [&](const MotionPad& pad) {
                    return players_one(pad) && (use == galaxy::DeviceMotionUse::On || pad.built_in);
                };
                const bool may = use != galaxy::DeviceMotionUse::Off && (mode == Mode::Auto || mode == Mode::Controller) &&
                                 !wii_remote && accelerometer && !(players_one(pair[0]) && pair[0].own_gyro && (bits & 1024u) != 0u) &&
                                 !(players_one(pair[1]) && pair[1].own_gyro && (bits & 2048u) != 0u);
                const int wanted = !may ? -1 : eligible(pair[0]) ? 0 : eligible(pair[1]) ? 1 : -1;
                broken += device_motion_pad(use, pair, mode, wii_remote, accelerometer) == wanted ? 0u : 1u;
            }
        }
    }
    expect(broken == 0u, ("whose motion, every pair of controllers: " + std::to_string(broken) + " wrong").c_str());

    const ControlsConfig defaults = default_controls_config();
    expect(device_motion_controls(-1, defaults) == defaults, "nothing lent: every controller plays as before");
    for (std::size_t lent = 0; lent < kControlSchemeCount; ++lent) {
        const ControlsConfig config = device_motion_controls(static_cast<int>(lent), defaults);
        for (std::size_t s = 0; s < kControlSchemeCount; ++s) {
            const auto scheme = static_cast<ControlScheme>(s);
            if (s == lent && scheme_is_gamepad(scheme) && !scheme_has_motion(scheme)) {
                expect(config.tune(scheme).gyro_pointer && config.tune(scheme).motion_shake == MotionShake::Remote,
                       "a borrower with no motion aims and shakes by the device's");
            } else {
                expect(config.tune(scheme) == defaults.tune(scheme), "no other family is touched");
            }
        }
    }
    // Aim and shake are each their own.
    for (const bool aim : {false, true}) {
        for (const MotionShake shake : {MotionShake::Off, MotionShake::Remote, MotionShake::Nunchuk}) {
            SchemeTuning tuning = defaults.tune(ControlScheme::Xbox);
            tuning.stand_in_pointer = aim;
            tuning.stand_in_shake = shake;
            const SchemeTuning got = device_motion_tuning(ControlScheme::Xbox, tuning);
            expect(got.gyro_pointer == aim && got.motion_shake == shake, "the borrower's aim and shake by its own choices");
        }
    }

    const float screen[3] = {1.0f, 2.0f, 3.0f};
    float pad_axes[3]{};
    screen_to_pad_axes(screen, pad_axes);
    expect(pad_axes[0] == 1.0f && pad_axes[1] == 3.0f && pad_axes[2] == -2.0f, "the screen's axes as a controller's");

    // The device tilts by 20 degrees, half a picture, from every way it is held: lying flat, half raised, upright, past
    // upright. Tilted to the right, its right edge away from the player, it aims right; its top edge raised toward the
    // player, it aims up. Turning it on the spot, like a steering wheel, is no aim.
    {
        using namespace switch_hid;
        constexpr float kDegree = 3.14159265f / 180.0f;
        const auto tilt = [&](float held, std::array<float, 3> axis) {
            SwitchMotion motion{};
            const MotionSettings settings = device_motion_settings(true, 1.0f, true, 3);
            const std::array<float, 3> up{0.0f, std::sin(held * kDegree), std::cos(held * kDegree)};
            std::array<float, 2> moved{};
            constexpr int kSamples = 100;
            for (int i = 0; i <= kSamples; ++i) {
                const float angle = 20.0f * kDegree * static_cast<float>(i) / kSamples;
                const std::array<float, 3> now = rotate(up, axis, -angle);
                const float rate = i == 0 ? 0.0f : 20.0f * kDegree / (kSamples * 0.005f);
                ImuSample sample{};
                float turn[3]{}, pull[3]{};
                screen_to_pad_axes({axis[0] * rate, axis[1] * rate, axis[2] * rate}, turn);
                screen_to_pad_axes({now[0], now[1], now[2]}, pull);
                for (std::size_t a = 0; a < 3; ++a) {
                    sample.gyro[a] = turn[a];
                    sample.accel[a] = pull[a];
                }
                const auto out = motion.feed(sample, 0.005f, static_cast<std::uint64_t>(i) * 5000u, settings);
                moved[0] += out.pointer_x;
                moved[1] += out.pointer_y;
            }
            return moved;
        };
        const auto about = [](float a, float b) { return std::fabs(a - b) < 0.02f; };
        for (const float held : {0.0f, 20.0f, 45.0f, 70.0f, 90.0f, 110.0f}) {
            const auto right = tilt(held, {0.0f, -1.0f, 0.0f}), left = tilt(held, {0.0f, 1.0f, 0.0f});
            const auto top = tilt(held, {1.0f, 0.0f, 0.0f}), bottom = tilt(held, {-1.0f, 0.0f, 0.0f});
            const auto spin = tilt(held, {0.0f, 0.0f, 1.0f});
            const std::string how = " (held at " + std::to_string(static_cast<int>(held)) + " degrees)";
            expect(about(right[0], -1.0f) && about(right[1], 0.0f), ("the right edge toward the player aims left" + how).c_str());
            expect(about(left[0], 1.0f) && about(left[1], 0.0f), ("the left edge toward the player aims right" + how).c_str());
            expect(about(top[1], 16.0f / 9.0f) && about(top[0], 0.0f), ("the top edge toward the player aims up" + how).c_str());
            expect(about(bottom[1], -16.0f / 9.0f) && about(bottom[0], 0.0f), ("the bottom edge toward the player aims down" + how).c_str());
            expect(about(spin[0], 0.0f) && about(spin[1], 0.0f), ("turning it on the spot does not aim" + how).c_str());
        }
    }

    // The page's rows.
    const auto rows = [&](ControlScheme scheme, bool device, bool on, bool sensors) {
        galaxy::ui::ControlsSensors have{sensors, sensors, false, sensors, device, on};
        return galaxy::ui::controls_tail_rows(scheme, defaults.tune(scheme), have);
    };
    const auto at = [](const std::vector<ControlsRow>& list, ControlsRow row) {
        return static_cast<int>(std::find(list.begin(), list.end(), row) - list.begin());
    };
    const auto has = [&](const std::vector<ControlsRow>& list, ControlsRow row) { return at(list, row) < static_cast<int>(list.size()); };
    expect(!has(rows(ControlScheme::Xbox, false, true, false), ControlsRow::DeviceMotion) &&
               rows(ControlScheme::Xbox, false, true, false) == rows(ControlScheme::Xbox, false, false, false) &&
               !has(rows(ControlScheme::PlayStation, false, true, true), ControlsRow::DeviceMotion),
           "no row and no change but on a device that can lend its sensors (Android)");
    expect(!has(rows(ControlScheme::Keyboard, true, true, false), ControlsRow::DeviceMotion), "the keyboard has no such row");
    const auto off = rows(ControlScheme::Xbox, true, false, false);
    expect(has(off, ControlsRow::DeviceMotion) && !has(off, ControlsRow::Pointer) && !has(off, ControlsRow::GyroSensitivity) &&
               !has(off, ControlsRow::MotionShake) && !has(off, ControlsRow::ShakeSensitivity),
           "off: the row alone");
    const auto on = rows(ControlScheme::Xbox, true, true, false);
    for (const ControlsRow row : {ControlsRow::Pointer, ControlsRow::DeviceMotion, ControlsRow::GyroSensitivity,
                                  ControlsRow::InvertPointerY, ControlsRow::MotionShake, ControlsRow::ShakeSensitivity}) {
        expect(has(on, row), "on: every motion row");
    }
    // Each row sets its own stand-in choice: aim off with shake on, and the other way round.
    {
        const galaxy::ui::ControlsSensors have =
            galaxy::ui::with_device_motion(ControlScheme::Xbox, {false, false, false, false, true, true});
        SchemeTuning tuning = defaults.tune(ControlScheme::Xbox);
        expect(galaxy::ui::change_tuning(ControlsRow::Pointer, tuning, have, -1) && !tuning.gyro_pointer, "the pad's own stays");
        expect(!tuning.stand_in_pointer && tuning.stand_in_shake == MotionShake::Remote, "aim off, shake on");
        const auto aimless = galaxy::ui::controls_tail_rows(ControlScheme::Xbox, tuning, have);
        expect(!has(aimless, ControlsRow::GyroSensitivity) && has(aimless, ControlsRow::ShakeSensitivity), "its rows");
        (void)galaxy::ui::change_tuning(ControlsRow::Pointer, tuning, have, 1);
        (void)galaxy::ui::change_tuning(ControlsRow::MotionShake, tuning, have, -1);
        expect(tuning.stand_in_pointer && tuning.stand_in_shake == MotionShake::Off, "aim on, shake off");
    }
    // A device with no gyroscope lends tilt and shake alone.
    {
        const auto shakes = galaxy::ui::controls_tail_rows(ControlScheme::Xbox, defaults.tune(ControlScheme::Xbox),
                                                         {false, false, false, false, true, true, false});
        expect(!has(shakes, ControlsRow::Pointer) && !has(shakes, ControlsRow::GyroSensitivity) && has(shakes, ControlsRow::MotionShake),
               "no gyroscope: shake rows, no aim rows");
    }
    const auto own = rows(ControlScheme::PlayStation, true, true, true);
    expect(own == rows(ControlScheme::PlayStation, true, false, true), "a pad with its own gyroscope keeps its rows");

    // It is this controller's own gyroscope that decides, not its family's: a Switch pad with none (Android before
    // kernel 6.1) has the device's, and its rows are the ones it would have with its own.
    const auto switch_rows = [&](bool own, bool on_now, bool gyroscope) {
        galaxy::ui::ControlsSensors have{true, gyroscope, false, own, true, on_now};
        return galaxy::ui::controls_tail_rows(ControlScheme::SwitchPro, defaults.tune(ControlScheme::SwitchPro), have);
    };
    SchemeTuning stick = defaults.tune(ControlScheme::SwitchPro);
    stick.gyro_pointer = false;
    galaxy::ui::ControlsSensors borrowing{true, true, false, false, true, true};
    const auto stick_rows = galaxy::ui::controls_tail_rows(ControlScheme::SwitchPro, stick, borrowing);
    expect(has(switch_rows(false, true, true), ControlsRow::GyroSensitivity) && has(stick_rows, ControlsRow::Pointer) &&
               !has(stick_rows, ControlsRow::GyroSensitivity) && has(stick_rows, ControlsRow::MotionShake),
           "a Switch pad with no sensor borrows: its own rows, by its own choices");
    expect(!has(switch_rows(false, false, false), ControlsRow::GyroSensitivity), "with the setting off it has no gyroscope");
    borrowing.own_gyro = true;
    expect(!galaxy::ui::with_device_motion(ControlScheme::SwitchPro, borrowing).stands_in &&
               galaxy::ui::controls_tail_rows(ControlScheme::SwitchPro, stick, borrowing) == stick_rows,
           "with its own gyroscope nothing is lent");

    // The phone's motion rows, by what it has and what is on.
    {
        galaxy::RuntimeSettings phone;
        expect(!phone.phone_gyro_pointer && phone.phone_tilt && phone.phone_shake && phone.phone_shake_sensitivity == 3u,
               "by default the phone's pointer does not move by itself, and tilting steers and shaking spins as before");
        const auto rows_of = [&phone](bool gyroscope, bool accelerometer) {
            return galaxy::ui::phone_motion_rows(phone, gyroscope, accelerometer);
        };
        expect(rows_of(true, true) == std::vector<ControlsRow>{ControlsRow::PhonePointer, ControlsRow::PhoneTilt,
                                                              ControlsRow::PhoneShake, ControlsRow::PhoneShakeSensitivity},
               "pointer off: its switch, the tilt's row and the shake's");
        expect(rows_of(false, true).size() == 3u && rows_of(false, false).empty(), "rows only for sensors the device has");
        expect(galaxy::ui::change_phone_motion(ControlsRow::PhonePointer, phone, 1) && phone.phone_gyro_pointer &&
                   has(rows_of(true, true), ControlsRow::PhoneGyroSensitivity) && has(rows_of(true, true), ControlsRow::PhoneInvertY),
               "pointer on: its sensitivity and invert");
        expect(rows_of(true, true) == std::vector<ControlsRow>{ControlsRow::PhonePointer, ControlsRow::PhoneGyroSensitivity,
                                                              ControlsRow::PhoneInvertX, ControlsRow::PhoneInvertY,
                                                              ControlsRow::PhoneRecentre, ControlsRow::PhoneTilt,
                                                              ControlsRow::PhoneShake, ControlsRow::PhoneShakeSensitivity},
               "pointer on: left/right, up/down and Recenter (GitHub 149)");
        expect(!phone.phone_invert_pointer_x && galaxy::ui::change_phone_motion(ControlsRow::PhoneInvertX, phone, 1) &&
                   phone.phone_invert_pointer_x && !phone.phone_invert_pointer_y,
               "left/right is off at first and inverts by itself");
        expect(!galaxy::ui::change_phone_motion(ControlsRow::PhoneRecentre, phone, 1), "Recenter changes no setting");
        expect(galaxy::ui::change_phone_motion(ControlsRow::PhoneTilt, phone, 1) && !phone.phone_tilt && phone.phone_shake,
               "tilt steering goes to the stick and leaves the shake");
        expect(galaxy::ui::change_phone_motion(ControlsRow::PhoneTilt, phone, -1) && phone.phone_tilt, "and back to motion");
        (void)galaxy::ui::change_phone_motion(ControlsRow::PhoneShake, phone, 1);
        expect(!phone.phone_shake && phone.phone_gyro_pointer && !has(rows_of(true, true), ControlsRow::PhoneShakeSensitivity),
               "shake off leaves the aim");
        for (int i = 0; i < 80; ++i) (void)galaxy::ui::change_phone_motion(ControlsRow::PhoneGyroSensitivity, phone, 1);
        expect(std::fabs(phone.phone_gyro_sensitivity - 5.0f) < 1e-3f, "sensitivity stops at 5");
        for (int i = 0; i < 80; ++i) (void)galaxy::ui::change_phone_motion(ControlsRow::PhoneGyroSensitivity, phone, -1);
        expect(std::fabs(phone.phone_gyro_sensitivity - 0.2f) < 1e-3f, "and at 0.2");
    }

    // On a device with sensors to lend the motion rows come first; elsewhere the page is as it was.
    {
        auto lifted = rows(ControlScheme::Xbox, true, true, false);
        const auto before = lifted;
        const auto top = galaxy::ui::lift_motion_rows(lifted);
        expect(top.size() + lifted.size() == before.size() && has(top, ControlsRow::DeviceMotion) && has(top, ControlsRow::Pointer) &&
                   has(top, ControlsRow::InvertPointerY) && has(top, ControlsRow::MotionShake) && !has(lifted, ControlsRow::Pointer) &&
                   lifted.back() == ControlsRow::Reset && !has(top, ControlsRow::PointerSpeed),
               "the motion rows go to the top");
        auto desktop = rows(ControlScheme::PlayStation, false, true, true);
        const auto same = desktop;
        expect(galaxy::ui::lift_motion_rows(desktop).empty() && desktop == same, "no device sensors: the page as before");
    }

    // Whether the device's sensors serve a controller is that controller's answer, never its family's: in every family one
    // without a gyroscope borrows, one with its own is left as it was.
    for (std::size_t s = 0; s < galaxy::input::kControlSchemeCount; ++s) {
        const auto scheme = static_cast<ControlScheme>(s);
        if (!galaxy::input::scheme_is_gamepad(scheme)) continue;
        for (const bool reports : {false, true}) {
            galaxy::ui::ControlsSensors have;
            have.own_gyro = reports;
            have.device = have.device_on = true;
            const auto got = galaxy::ui::with_device_motion(scheme, have);
            const bool used = reports && galaxy::input::scheme_has_motion(scheme);
            expect(got.gyro == !used && got.sensors == !used,
                   ("borrowing goes by the gyroscope the game uses, family " + std::to_string(s)).c_str());
            const std::array<MotionPad, 1> one{MotionPad{true, reports, false, true, scheme}};
            expect((device_motion_pad(galaxy::DeviceMotionUse::Auto, one, galaxy::RuntimeInputMode::Auto, false, true) == 0) == !used,
                   ("and so does the borrower, family " + std::to_string(s)).c_str());
        }
    }

    // Who points on a touch device, for every owner: the phone's gyroscope is not the finger.
    for (const auto owner : {galaxy::input::PointerSource::None, galaxy::input::PointerSource::Mouse, galaxy::input::PointerSource::Keys,
                             galaxy::input::PointerSource::Stick, galaxy::input::PointerSource::Gyro, galaxy::input::PointerSource::Touch}) {
        using galaxy::input::PointerSource;
        using galaxy::input::finger_points;
        const bool alone = owner != PointerSource::Keys && owner != PointerSource::Gyro;
        expect(finger_points(false, owner, false, false) == alone && finger_points(false, owner, true, false) == (owner == PointerSource::Mouse) &&
                   finger_points(false, owner, false, true) == (owner == PointerSource::Mouse) && !finger_points(true, owner, false, false),
               ("who points, owner " + std::to_string(static_cast<int>(owner))).c_str());
    }

    // The file: nothing new until changed, and the device's two sensitivities of a family without sensors are kept.
    expect(format_controls_settings(defaults).find("tune.xbox.gyro_sensitivity") == std::string::npos &&
               format_controls_settings(defaults).find("tune.xbox.shake_sensitivity") == std::string::npos,
           "the defaults' file is as before");
    ControlsConfig changed = defaults;
    changed.tune(ControlScheme::Xbox).gyro_sensitivity = 2.0f;
    changed.tune(ControlScheme::Xbox).shake_sensitivity = 5;
    changed.tune(ControlScheme::Xbox).stand_in_pointer = false;
    changed.tune(ControlScheme::Generic).stand_in_shake = MotionShake::Off;
    ControlsConfig read = default_controls_config();
    std::istringstream text(format_controls_settings(changed));
    for (std::string line; std::getline(text, line);) {
        const std::size_t eq = line.find('=');
        (void)apply_controls_setting(read, line.substr(0, eq), line.substr(eq + 1u));
    }
    expect(read == changed, "they survive the file");
}

}  // namespace

int main(int argc, char** argv) {
    // The launcher's ControlsSettings mirrors these defaults; this prints them
    // for a cross-check.
    if (argc > 1 && std::strcmp(argv[1], "--print-defaults") == 0) {
        std::cout << format_controls_settings(default_controls_config());
        return 0;
    }
    const bool base_only = argc > 1 && std::strcmp(argv[1], "--base") == 0;
    test_names_round_trip();
    test_ini_round_trip();
    test_evaluation();
    if (!base_only) test_chord_and_capture();
    test_switch_pro_decoding();
    test_joycons();
    time_joycon_reports();
    test_switch2_decoding();
    test_motion();
    test_stick_throws_are_no_shake();
    test_pointer_ownership();
    test_stick_pointer();
    test_jump_back();
    test_covered_mode_hold();
    test_rest_hide();
    test_mouse_rest_hide();
    test_rest_hide_gyro();
    test_finger_on_each_screen();
    test_recenter_hold();
    test_rumble_encoding();
    test_rumble_gate();
    test_tilt();
    test_defaults_and_migration();
    test_playstation_and_steam_schemes();
    test_menu_pads();
    test_button_icons();
    test_keyboard_icons();
    test_wheel_and_mouse_shake();
    test_shared_bindings();
    test_touch_tuning();
    test_device_motion();
    if (g_failures != 0) {
        std::cerr << g_failures << " controls test(s) failed\n";
        return 1;
    }
    std::cout << (base_only ? "Controls base tests passed\n" : "Controls tests passed\n");
    return 0;
}
