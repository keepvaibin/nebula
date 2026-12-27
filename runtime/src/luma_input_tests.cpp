// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The input service's 1.6 calls (luma_input.cpp) through their own tables, with a kernel of this test's and hardware it
// publishes as a host does: no controller of this computer is read or written.
#include "galaxy/input/co_star.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/input_bindings.h"

#include <luma_input.h>
#include <nebula_game_api.h>

#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace service = galaxy::luma_input;
namespace controls = galaxy::host::controls;
namespace in = galaxy::input;

int g_failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) ++g_failures;
    std::printf("%s: %s\n", ok ? "PASS" : "FAILED", what.c_str());
}

const LumaServiceKernel& kernel() {
    static const LumaServiceKernel k = [] {
        LumaServiceKernel out{};
        out.size = sizeof(out);
        out.mod_id = [](const LumaMod* mod) { return reinterpret_cast<const char*>(mod); };
        out.mod_order = [](const LumaMod*) -> std::int32_t { return 0; };
        out.granted = [](const LumaMod*, const char*) -> std::int32_t { return 1; };
        out.mod_live = [](const LumaMod*) -> std::int32_t { return 1; };
        out.game_thread = []() -> std::int32_t { return 1; };
        out.report = [](const LumaMod*, const char* where, std::uint32_t code, const char* const*, std::uint32_t) {
            std::printf("  (report %u at %s)\n", code, where);
        };
        out.post = [](LumaEventNode*) -> std::int32_t { return LUMA_OK; };
        out.unknown_mod = [](const char*) {};
        out.copy_in = [](const LumaMod*, void* dest, const void* source, std::uint64_t size) -> std::int32_t {
            std::memcpy(dest, source, static_cast<std::size_t>(size));
            return LUMA_OK;
        };
        out.copy_out = out.copy_in;
        out.copy_text = [](const LumaMod*, const char* text, char* into, std::uint64_t cap,
                           std::uint64_t* length) -> std::int32_t {
            const std::size_t whole = std::strlen(text);
            const std::size_t kept = whole < cap ? whole : static_cast<std::size_t>(cap) - 1u;
            std::memcpy(into, text, kept);
            into[kept] = 0;
            if (length != nullptr) *length = kept;
            return whole < cap ? LUMA_OK : LUMA_E_TOO_LARGE;
        };
        out.mod_code = [](const LumaMod*, const void*) -> std::int32_t { return 1; };
        return out;
    }();
    return k;
}

const LumaMod* mod(const char* id) { return reinterpret_cast<const LumaMod*>(id); }
const char* const kFirst = "first";
const char* const kSecond = "second";

const LumaInputService* input = nullptr;
const LumaInputInjectService* inject = nullptr;
const LumaServiceProvider* owner = nullptr;

NebulaInputSample at_rest() {
    NebulaInputSample sample{};
    sample.lean[2] = sample.sub_lean[2] = 1.0f;
    return sample;
}

void read(std::uint32_t player, NebulaInputSample& sample, bool motor = true) {
    service::game_read(player, &sample, LUMA_INPUT_DEVICE_PAD, motor);
}

LumaInputGame game(std::uint32_t player) {
    LumaInputGame out{};
    out.size = sizeof(out);
    (void)input->game(mod(kFirst), player, &out);
    return out;
}

void seats() {
    check(service::seats_wanted() == 1u, "seats: one without a mod");
    check(input->seats(mod(kFirst), 0u) == LUMA_E_ARGUMENT && input->seats(mod(kFirst), 5u) == LUMA_E_ARGUMENT,
          "seats: 0 and 5 are refused");
    check(input->seats(mod(kFirst), 4u) == LUMA_OK && service::seats_wanted() == 4u, "seats: four");
    check(input->seats(mod(kSecond), 2u) == LUMA_OK && service::seats_wanted() == 2u, "seats: the newest mod's holds");
    owner->mod_gone(owner->user, mod(kSecond));
    check(service::seats_wanted() == 4u, "seats: its end gives the earlier mod's back");
    check(input->seats(mod(kFirst), 1u) == LUMA_OK && service::seats_wanted() == 1u, "seats: one again");
}

controls::LivePad pad(std::uint32_t slot, std::uint32_t buttons = 0u) {
    controls::LivePad live{};
    live.sample.connected = true;
    live.sample.scheme = in::ControlScheme::Xbox;
    live.sample.buttons = buttons;
    live.device_slot = slot;
    return live;
}

void taking() {
    const in::DeviceKey order[4] = {{in::ControlScheme::Xbox, 2}, {in::ControlScheme::Xbox, 0},
                                    {in::ControlScheme::Xbox, 1}, {in::ControlScheme::Xbox, 3}};
    controls::Seats seats_state;
    std::vector<controls::LivePad> pads = {pad(0), pad(1), pad(2), pad(3)};
    controls::SeatPads taken = controls::take_seats(pads, order, 1u, false, seats_state);
    check(!taken[1] && !taken[2] && !taken[3] && pads[0].sample.connected && pads[3].sample.connected,
          "take: one player takes nothing");
    taken = controls::take_seats(pads, order, 4u, false, seats_state);
    check(taken[1] && taken[1]->device_slot == 0u && taken[2] && taken[2]->device_slot == 1u && taken[3] &&
              taken[3]->device_slot == 3u,
          "take: players 2 to 4 in the order attached");
    check(pads[2].sample.connected && !pads[0].sample.connected && !pads[1].sample.connected && !pads[3].sample.connected,
          "take: player 1 keeps only the first attached");
    pads = {pad(0), pad(2), pad(3)};  // player 3's controller left
    taken = controls::take_seats(pads, order, 4u, false, seats_state);
    check(taken[1] && taken[1]->device_slot == 0u && !taken[2] && taken[3] && taken[3]->device_slot == 3u,
          "take: the others keep theirs when one leaves");
    pads = {pad(2), pad(0), pad(1)};
    controls::Seats second;
    taken = controls::take_seats(pads, order, 3u, true, second);
    check(!taken[1] && taken[2] && taken[2]->device_slot == 0u, "take: co-star's player 2 is left to it");
    pads = {pad(2)};
    controls::Seats alone;
    taken = controls::take_seats(pads, order, 4u, false, alone);
    check(!taken[1] && pads[0].sample.connected, "take: the only controller stays player 1's");
}

void seat_reads() {
    const in::ControlsConfig config = in::default_controls_config();
    controls::Seats held;
    controls::SeatPads taken{};
    controls::LivePad third = pad(7u);
    third.sample.axes[0] = 1.0f;  // the move stick right
    taken[2] = third;
    controls::PublishFrame frame{};
    frame.seats = &taken;
    frame.config = &config;
    frame.motors = true;
    controls::publish_players(frame, held);
    const LumaInputGame got = game(2u);
check(got.device == LUMA_INPUT_DEVICE_PAD && got.stick_x > 0.9f, "seat: the third player's stick reaches game(2)");
    taken[2].reset();
    controls::publish_players(frame, held);
    LumaInputGame after{};
    after.size = sizeof(after);
    check(input->game(mod(kFirst), 2u, &after) == LUMA_E_ABSENT, "seat: gone with its controller");
    check(input->game(mod(kFirst), 4u, &after) == LUMA_E_ARGUMENT, "seat: player 4 is no player");
}

void injected_motion() {
    LumaInputInject handle = 0;
    check(inject->begin(mod(kFirst), 3u, &handle) == LUMA_OK, "inject: player 3");
    LumaInputGame state{};
    state.size = sizeof(state);
    state.motion = LUMA_INPUT_MOTION_TILT | LUMA_INPUT_MOTION_ROLL;
    state.tilt[0] = 0.5f;
    state.tilt[2] = 3.0f;  // past 1: held at 1
    state.roll[1] = 1.0f;
    check(inject->set(mod(kFirst), handle, &state) == LUMA_OK, "inject: tilt and roll set");
    NebulaInputSample sample = at_rest();
    read(3u, sample);
    check(sample.lean[0] == 0.5f && sample.lean[2] == 1.0f && (sample.pointer_measures & NEBULA_POINTER_ROLL) != 0u &&
              sample.roll[1] == 1.0f,
          "inject: the game reads the tilt and the roll");
    check(game(3u).tilt[0] == 0.5f && (game(3u).motion & LUMA_INPUT_MOTION_ROLL) != 0u, "inject: game() reports them");
    // A mod built for 1.1 gives 28 bytes: whatever lies past them is not read.
    state.size = 28u;
    check(inject->set(mod(kFirst), handle, &state) == LUMA_OK, "inject: a 1.1 state is taken");
    sample = at_rest();
    read(3u, sample);
    check(sample.lean[0] == 0.0f && sample.pointer_measures == 0u, "inject: a 1.1 state moves nothing");
    check(inject->end(mod(kFirst), handle) == LUMA_OK, "inject: ended");
}

void hardware() {
    NebulaInputSample sample = at_rest();
    read(0u, sample);
    LumaInputMotion motion{};
    motion.size = sizeof(motion);
    check(input->motion(mod(kFirst), 0u, &motion) == LUMA_E_ABSENT, "motion: nothing measures");
    check(service::hardware_wanted(), "a mod asked: the host publishes from now");
    LumaInputController info{};
    info.size = sizeof(info);
    check(input->controller_info(mod(kFirst), 0u, &info) == LUMA_E_ABSENT && info.battery == -1, "info: no controller");
    LumaInputTouch touch{};
    touch.size = sizeof(touch);
    check(input->touch(mod(kFirst), 0u, &touch) == LUMA_E_ABSENT, "touch: no surface");

    // A DualSense as the host would see it.
    in::ControlsConfig config{};
    controls::LivePad sense = pad(1u);
    sense.sample.scheme = in::ControlScheme::PlayStation;
    sense.raw_motion = true;
    sense.gyro_rad[1] = 2.0f;
    sense.accel_g[1] = 1.0f;
    sense.touch_surface = true;
    sense.touch_held = true;
    sense.touch_at[0] = 0.25f;
    sense.touch_at[1] = 0.75f;
    in::ControllerInfo listed{};
    listed.scheme = in::ControlScheme::PlayStation;
    listed.slot = 1u;
    listed.model = "DualSense";
    listed.link = in::ControllerLink::Bluetooth;
    listed.battery = {55u, true};
    controls::Seats held;
    controls::PublishFrame frame{};
    frame.pads = std::span<const controls::LivePad>(&sense, 1u);
    frame.infos = std::span<const in::ControllerInfo>(&listed, 1u);
    frame.config = &config;
    frame.main = in::DeviceKey{in::ControlScheme::PlayStation, 1u};
    frame.lights = true;
    frame.focused = true;
    controls::publish_players(frame, held);
    check(input->motion(mod(kFirst), 0u, &motion) == LUMA_OK && (motion.has & LUMA_INPUT_MOTION_GYRO) != 0u &&
              motion.gyro[1] == 2.0f && motion.accel[1] == 1.0f,
          "motion: the gyro and the accelerometer");
    check(input->touch(mod(kFirst), 0u, &touch) == LUMA_OK && touch.down == 1u && touch.x == 0.25f && touch.y == 0.75f,
          "touch: where the finger is");
    check(input->controller_info(mod(kFirst), 0u, &info) == LUMA_OK && std::string_view(info.model) == "DualSense" &&
              info.icons == LUMA_INPUT_ICONS_PLAYSTATION && info.battery == 55 && info.charging == 1u &&
              info.wireless == 1u &&
              info.capabilities == (LUMA_INPUT_CAN_RUMBLE | LUMA_INPUT_CAN_LIGHT | LUMA_INPUT_CAN_GYRO | LUMA_INPUT_CAN_TOUCH),
          "info: model, icons, battery and what it has");
    check(input->set_light(mod(kFirst), 0u, 255u, 16u, 0u) == LUMA_OK, "light: set");
    check(input->set_light(mod(kFirst), 0u, 256u, 0u, 0u) == LUMA_E_ARGUMENT, "light: 256 is refused");
    check(input->set_light(mod(kSecond), 0u, 0u, 0u, 200u) == LUMA_OK && service::light_choice(0u).blue == 200u,
          "light: the newest holds");
    owner->mod_gone(owner->user, mod(kSecond));
    check(service::light_choice(0u).set && service::light_choice(0u).red == 255u, "light: its end gives the first back");
    check(input->light_off(mod(kFirst), 0u) == LUMA_OK && !service::light_choice(0u).set, "light: off");
}

void rumble() {
    NebulaInputSample sample = at_rest();
    read(0u, sample, false);
    LumaInputRumble shake{sizeof(LumaInputRumble), 1.0f, 0.5f, 100.0f, 400.0f, 0.05f};
    check(input->rumble_ex(mod(kFirst), 0u, &shake) == LUMA_E_ABSENT, "rumble_ex: no motor");
    read(0u, sample, true);
    shake.low = 2.0f;
    check(input->rumble_ex(mod(kFirst), 0u, &shake) == LUMA_E_ARGUMENT, "rumble_ex: past 1 is refused");
    shake.low = std::numeric_limits<float>::quiet_NaN();
    check(input->rumble_ex(mod(kFirst), 0u, &shake) == LUMA_E_ARGUMENT, "rumble_ex: not a number is refused");
    shake.low = 1.0f;
    shake.low_hz = 5.0f;
    check(input->rumble_ex(mod(kFirst), 0u, &shake) == LUMA_E_ARGUMENT, "rumble_ex: 5 Hz is refused");
    shake.low_hz = 100.0f;
    check(input->rumble_ex(mod(kFirst), 0u, &shake) == LUMA_OK, "rumble_ex: taken");
    const service::SplitRumble split = service::split_rumble(0u);
    check(split.low == 255u && split.high == 128u && split.low_hz == 100.0f, "rumble_ex: each motor its own");
    for (int i = 0; i < 8; ++i) service::frame_begun();
    check(service::split_rumble(0u).low == 0u, "rumble_ex: it stops by itself");
}

LumaInputKey key(const char* name, std::int32_t* status = nullptr) {
    LumaInputKey out{};
    out.size = sizeof(out);
    const std::int32_t got = input->key_state(mod(kFirst), name, &out);
    if (status != nullptr) *status = got;
    return out;
}

void keys() {
    std::int32_t status = 0;
    (void)key("NoSuchKey", &status);
    check(status == LUMA_E_NOT_FOUND, "key: an unknown name");
    std::array<std::uint64_t, 4> held{};
    const auto press = [&held](unsigned vk) { held[vk >> 6u] |= std::uint64_t{1} << (vk & 63u); };
    service::frame_begun();
    service::publish_keys(held, true);
    press(0x74u);  // F5
    press(0xA0u);  // the left Shift
    service::frame_begun();
    service::publish_keys(held, true);
    LumaInputKey f5 = key("F5", &status);
    check(status == LUMA_OK && f5.down == 1u && f5.just_pressed == 1u && f5.released == 0u &&
              f5.modifiers == LUMA_INPUT_MOD_SHIFT,
          "key: down, just pressed, with Shift");
    service::frame_begun();
    service::publish_keys(held, true);
    f5 = key("F5");
    check(f5.down == 1u && f5.just_pressed == 0u, "key: held is no new press");
    held = {};
    service::frame_begun();
    service::publish_keys(held, true);
    f5 = key("F5");
    check(f5.down == 0u && f5.released == 1u, "key: released");
    press(0x74u);
    service::frame_begun();
    service::publish_keys(held, false);  // Settings, HOME, text or another window in front
    f5 = key("F5");
    check(f5.down == 0u && f5.just_pressed == 0u && f5.released == 0u && f5.modifiers == 0u,
          "key: nothing is heard behind a menu");
}

}  // namespace

int main() {
    for (const LumaServiceProvider* provider : service::providers(nullptr)) {
        provider->registered(provider->user, &kernel());
        const std::string_view name = provider->name;
        if (name == LUMA_INPUT_NAME) {
            input = reinterpret_cast<const LumaInputService*>(provider->table);
            owner = provider;
        }
        if (name == LUMA_INPUT_INJECT_NAME) inject = reinterpret_cast<const LumaInputInjectService*>(provider->table);
    }
    if (input == nullptr || inject == nullptr) {
        std::printf("FAILED: no input service\n");
        return 1;
    }
    owner->mod_begin(owner->user, mod(kFirst));
    owner->mod_begin(owner->user, mod(kSecond));
    seats();
    taking();
    seat_reads();
    injected_motion();
    hardware();
    rumble();
    keys();
    std::printf(g_failures == 0 ? "luma input: all passed\n" : "luma input: %d failed\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
