// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Co-star mode's player 2 (co_star.h). The route: one decision from the controllers as they were sampled, whatever is
// attached, so two controllers and a mouse are never one controller and a mouse (the mouse took player 2's place then).
// IN2: a controller's pointer moves as player 1's (the same response curve at its controller's pointer speed), starts at
// the middle whenever player 2 begins, and player 2 stays the controller it was while that one is connected. IN3: the
// mouse beside one controller.
#include "galaxy/input/co_star.h"

#include "galaxy/input/controls_engine.h"
#include "galaxy/input/host_input.h"
#include "galaxy/input_bindings.h"
#include "galaxy/luma_input_service.h"
#include "galaxy/native_input.h"
#include "galaxy/pointer_control.h"
#include "galaxy/runtime_settings.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <thread>
#include <utility>
#include <vector>

#include <luma_input.h>

// The input service (luma_input.cpp) with no mod: one player with a controller of their own, nothing asked. What the host
// publishes all the same is counted: it must be nothing.
namespace {
int g_published = 0;
bool g_wanted = false;
galaxy::luma_input::Hardware g_hardware[4];
}
namespace galaxy::luma_input {
void game_read(std::uint32_t, NebulaInputSample*, std::uint32_t, bool) noexcept {}
bool hardware_wanted() noexcept {
    return g_wanted;
}
std::uint32_t seats_wanted() noexcept {
    return 1u;
}
void publish_hardware(std::uint32_t player, const Hardware& hardware) noexcept {
    g_hardware[player] = hardware;
    ++g_published;
}
void publish_keys(const std::array<std::uint64_t, 4>&, bool) noexcept {
    ++g_published;
}
void player_gone(std::uint32_t) noexcept {}
LightChoice light_choice(std::uint32_t) noexcept {
    return {};
}
bool text_open() noexcept {
    return false;
}
}  // namespace galaxy::luma_input

namespace {

int g_failures = 0;

void expect(bool condition, const char* what, double actual = 0.0) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s (%.6g)\n", what, actual);
        ++g_failures;
    }
}

namespace in = galaxy::input;
using galaxy::host::controls::LivePad;

LivePad pad(in::ControlScheme scheme, std::uint32_t slot, float right_x) {
    LivePad p;
    p.sample.connected = true;
    p.sample.scheme = scheme;
    p.sample.axes[static_cast<std::size_t>(in::PadAxis::RightX)] = right_x;
    p.device_slot = slot;
    return p;
}

namespace controls = galaxy::host::controls;
using galaxy::host::PlayerTwo;

bool g_mouse_there = false;
int g_mouse_asked = 0;
bool mouse_there() noexcept {
    ++g_mouse_asked;
    return g_mouse_there;
}

// One sample as a host takes it: the controllers read, player 2 decided, player 1 given what is left, player 2 played.
struct Sampled {
    PlayerTwo by = PlayerTwo::Nobody;    // what the game reads
    in::PlayerInput two;                 // player 2's input
    std::vector<LivePad> one;            // player 1's controllers
    galaxy::host::CoStarRumble rumble;   // player 2's motor
};
controls::PointerSample clicking_mouse() {
    controls::PointerSample mouse;
    mouse.polled = true;
    mouse.window_focused = true;
    mouse.left_button = true;
    mouse.projected = {0.3f, 0.2f, true};
    return mouse;
}
Sampled sample_of(std::vector<LivePad> pads, std::size_t newest, const in::ControlsConfig& config, bool mouse_allowed = true) {
    const controls::CoStarRoute route = controls::take_co_star(pads, newest, {mouse_allowed, &mouse_there});
    controls::play_co_star(route, config, clicking_mouse());
    Sampled out;
    out.by = galaxy::host::native_game_co_star(&out.two);
    out.one = std::move(pads);
    out.rumble = galaxy::host::co_star_rumble();
    return out;
}
std::size_t connected(const std::vector<LivePad>& pads) {
    return static_cast<std::size_t>(std::count_if(pads.begin(), pads.end(), [](const LivePad& p) { return p.sample.connected; }));
}

// Player 2's pointer x after one sample over `pads`.
float pointer_after(std::vector<LivePad> pads, std::size_t newest, const in::ControlsConfig& config) {
    const Sampled sample = sample_of(std::move(pads), newest, config);
    return sample.by == PlayerTwo::Nobody ? -9.0f : sample.two.pointer_x;
}
void nobody_here(const in::ControlsConfig& config) {
    (void)sample_of({}, 0u, config);
}

// The controller the game's target `target` is on, held or let go.
LivePad holding(in::ControlScheme scheme, std::uint32_t slot, std::uint32_t buttons) {
    LivePad p = pad(scheme, slot, 0.0f);
    p.sample.buttons = buttons;
    return p;
}

// The buttons of `scheme` that hold `target` and nothing else the game reads.
std::uint32_t buttons_for(const in::ControlsConfig& config, in::ControlScheme scheme, in::GameInput target) {
    for (std::uint32_t bit = 0u; bit < 32u; ++bit) {
        const LivePad p = holding(scheme, 0u, 1u << bit);
        if (in::evaluate_pad_bindings(config.table(scheme), p.sample, 0.5f).pressed == in::game_input_bit(target)) return 1u << bit;
    }
    return 0u;
}

void route_tests(const in::ControlsConfig& config) {
    const in::ControlScheme xbox = in::ControlScheme::Xbox;
    const in::ControlScheme sony = in::ControlScheme::PlayStation;
    const std::uint32_t xbox_a = buttons_for(config, xbox, in::GameInput::A);
    const std::uint32_t sony_a = buttons_for(config, sony, in::GameInput::A);
    expect(xbox_a != 0u && sony_a != 0u, "each scheme has a button that is A alone");
    char what[160];
    // 0 to 3 controllers, a mouse there or not, the mouse allowed or not (a menu open, a hidden window), each order the
    // controllers may have come in: player 2 is the newest of two or more, the mouse beside exactly one, else nobody.
    for (std::size_t count = 0; count <= 3u; ++count) {
        for (const bool mouse : {false, true}) {
            for (const bool allowed : {false, true}) {
                for (std::size_t newest = 0; newest < std::max<std::size_t>(count, 1u); ++newest) {
                    nobody_here(config);
                    g_mouse_there = mouse;
                    g_mouse_asked = 0;
                    std::vector<LivePad> pads;
                    for (std::size_t i = 0; i < count; ++i) pads.push_back(pad(xbox, static_cast<std::uint32_t>(i), 0.0f));
                    const Sampled got = sample_of(pads, newest, config, allowed);
                    const PlayerTwo want = count >= 2u ? PlayerTwo::Controller
                                           : count == 1u && mouse && allowed ? PlayerTwo::Mouse : PlayerTwo::Nobody;
                    std::snprintf(what, sizeof(what), "%zu controllers, mouse %d, allowed %d, newest %zu", count, mouse, allowed, newest);
                    expect(got.by == want, what, static_cast<double>(got.by));
                    expect(connected(got.one) == count - (want == PlayerTwo::Controller ? 1u : 0u), what, 100.0);
                    expect(got.rumble.on == (want == PlayerTwo::Controller), what, 200.0);
                    expect(want != PlayerTwo::Controller || (got.rumble.device == in::DeviceKey{xbox, static_cast<std::uint32_t>(newest)} &&
                                                             !got.one[newest].sample.connected), what, 300.0);
                    // The mouse's click is player 2's A only when the mouse plays it.
                    expect(got.two.buttons.a == (want == PlayerTwo::Mouse), what, 400.0);
                    expect(g_mouse_asked == (count == 1u && allowed ? 1 : 0), what, 500.0);
                }
            }
        }
    }
    g_mouse_there = true;

    // Two controllers and a mouse: each player hears its own controller and nothing of the other's, held or let go.
    for (const in::ControlScheme second : {xbox, sony}) {
        nobody_here(config);
        const std::uint32_t two_a = second == xbox ? xbox_a : sony_a;
        for (const bool one_holds : {false, true}) {
            for (const bool two_holds : {false, true}) {
                const Sampled got = sample_of({holding(xbox, 0u, one_holds ? xbox_a : 0u), holding(second, 1u, two_holds ? two_a : 0u)},
                                              1u, config);
                std::snprintf(what, sizeof(what), "player 1 holds A %d, player 2 holds A %d", one_holds, two_holds);
                expect(got.by == PlayerTwo::Controller && got.two.pointer_on, what, 1.0);
                expect(got.two.buttons.a == two_holds, what, 2.0);
                expect(got.one[0].sample.buttons == (one_holds ? xbox_a : 0u) && !got.one[1].sample.connected &&
                           got.one[1].sample.buttons == 0u, what, 3.0);
            }
        }
    }

    // Comings and goings with a mouse attached. The mouse plays while one controller is there and gives way to a second;
    // player 2's motor follows at once.
    nobody_here(config);
    Sampled got = sample_of({pad(xbox, 0u, 0.0f)}, 0u, config);
    expect(got.by == PlayerTwo::Mouse && got.two.buttons.a && !got.rumble.on, "one controller: the mouse plays player 2");
    got = sample_of({pad(xbox, 0u, 0.0f), pad(xbox, 1u, 0.0f)}, 1u, config);
    expect(got.by == PlayerTwo::Controller && !got.two.buttons.a && got.rumble.on && got.rumble.device.slot == 1u,
           "a second controller takes the place from the mouse, its motor with it");
    got = sample_of({pad(xbox, 0u, 0.0f), pad(xbox, 1u, 0.0f), pad(sony, 0u, 0.0f)}, 2u, config);
    expect(got.rumble.device == in::DeviceKey{xbox, 1u} && connected(got.one) == 2u, "a third controller is player 1's too");
    got = sample_of({pad(xbox, 0u, 0.0f)}, 0u, config);
    expect(got.by == PlayerTwo::Mouse && !got.rumble.on, "player 2's controller gone: the mouse again, no motor");

    // Player 1's controller leaves (a battery): the other plays on as player 1, and the two are who they were when it is
    // back, though it is the one attached last then.
    nobody_here(config);
    g_mouse_there = false;
    got = sample_of({pad(xbox, 0u, 0.0f), pad(sony, 0u, 0.0f)}, 1u, config);
    expect(got.rumble.device == in::DeviceKey{sony, 0u}, "player 2 is the second controller");
    got = sample_of({holding(sony, 0u, sony_a)}, 0u, config);
    expect(got.by == PlayerTwo::Nobody && connected(got.one) == 1u && got.one[0].sample.buttons == sony_a,
           "player 1's controller gone: the other one plays player 1");
    got = sample_of({pad(xbox, 0u, 0.0f), pad(sony, 0u, 0.0f)}, 0u, config);
    expect(got.by == PlayerTwo::Controller && got.rumble.device == in::DeviceKey{sony, 0u} && got.one[0].sample.connected,
           "player 1's controller back: each has its own place again");
    // Another controller in the freed slot of player 2 between two samples is player 2: the place is the slot's.
    got = sample_of({pad(xbox, 0u, 0.0f), holding(sony, 0u, sony_a)}, 1u, config);
    expect(got.by == PlayerTwo::Controller && got.two.buttons.a, "a slot used again at once is still player 2's");

    // A sample whose controllers are not read (another window in front, a binding row's press): nobody plays, player 1's
    // list is untouched, and player 2 is who it was after it, the mouse attached all the while.
    nobody_here(config);
    g_mouse_there = true;
    (void)sample_of({pad(xbox, 0u, 0.0f), pad(xbox, 1u, 0.0f)}, 1u, config);
    controls::play_co_star({}, config);
    in::PlayerInput untouched;
    untouched.buttons.a = true;
    expect(galaxy::host::native_game_co_star(&untouched) == PlayerTwo::Nobody && untouched.buttons.a && !galaxy::host::co_star_rumble().on,
           "not read: nobody plays player 2");
    got = sample_of({pad(xbox, 0u, 0.0f), pad(xbox, 1u, 0.0f)}, 0u, config);
    expect(got.rumble.device.slot == 1u, "read again: player 2 is who it was");
    // A real Wii Remote plays player 1: its samples read no controls, and nothing player 2 held stays held.
    (void)sample_of({pad(xbox, 0u, 0.0f), holding(xbox, 1u, xbox_a)}, 1u, config);
    galaxy::host::rest_native_game_co_star();
    expect(galaxy::host::native_game_co_star(&untouched) == PlayerTwo::Nobody && !galaxy::host::co_star_rumble().on,
           "a Wii Remote as player 1: nobody plays player 2");

    // A button on a stick's direction holds until the stick is well back, as player 1's: near the level it is one press.
    in::ControlsConfig by_stick = config;
    by_stick.table(xbox)[in::GameInput::B] = {in::InputSource{in::SourceKind::AxisPositive, static_cast<std::uint8_t>(in::PadAxis::LeftY)}};
    nobody_here(by_stick);
    for (const auto [level, held] : {std::pair{0.45f, false}, std::pair{0.6f, true}, std::pair{0.45f, true}, std::pair{0.2f, false},
                                     std::pair{0.45f, false}}) {
        LivePad second = pad(xbox, 1u, 0.0f);
        second.sample.axes[1] = level;
        got = sample_of({pad(xbox, 0u, 0.0f), second}, 1u, by_stick);
        expect(got.by == PlayerTwo::Controller && got.two.buttons.b == held, "a button on a stick holds until the stick is well back", level);
    }

    // Off: every controller is player 1's, a mouse too, and nothing of the last player 2 is kept.
    galaxy::RuntimeSettings settings = galaxy::get_runtime_settings();
    settings.co_star = false;
    galaxy::set_runtime_settings(settings);
    g_mouse_asked = 0;
    got = sample_of({pad(xbox, 0u, 0.0f), pad(xbox, 1u, 0.0f)}, 1u, config);
    expect(got.by == PlayerTwo::Nobody && connected(got.one) == 2u && !got.rumble.on, "off: both controllers are player 1's");
    got = sample_of({pad(xbox, 0u, 0.0f)}, 0u, config);
    expect(got.by == PlayerTwo::Nobody && g_mouse_asked == 0, "off: the mouse is player 1's");
    settings.co_star = true;
    galaxy::set_runtime_settings(settings);
    got = sample_of({pad(xbox, 0u, 0.0f), pad(xbox, 1u, 0.0f)}, 0u, config);
    expect(got.rumble.device.slot == 0u, "on again: player 2 is the controller attached last");
    nobody_here(config);
    g_mouse_there = false;
}

}  // namespace

int main() {
    galaxy::RuntimeSettings settings = galaxy::get_runtime_settings();
    settings.co_star = true;
    galaxy::set_runtime_settings(settings);
    const in::ControlsConfig config = in::default_controls_config();
    const in::ControlScheme scheme = in::ControlScheme::Xbox;
    route_tests(config);

    // Half the stick for about half a second, in steps: the pointer moves as player 1's curve says at the controller's
    // speed (0.3 s + 0.7 s^3: 0.2375 of the speed at half), not the old straight 1.5 units a second (0.75 at half).
    std::vector<LivePad> pads = {pad(scheme, 0u, 0.0f), pad(scheme, 1u, 0.5f)};
    (void)pointer_after(pads, 1u, config);  // player 2 begins (the clock's first step)
    float x = 0.0f;
    // Counted as the pointer's own clock counts: from sample to sample, a stall (a busy build machine's) as 0.1 s at most.
    double seconds = 0.0;
    auto last = std::chrono::steady_clock::now();
    for (int i = 0; i < 10; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto now = std::chrono::steady_clock::now();
        seconds += std::min(std::chrono::duration<double>(now - last).count(), 0.1);
        last = now;
        x = pointer_after(pads, 1u, config);
    }
    const in::LogicalInput logic = in::evaluate_pad_bindings(config.table(scheme), pads[1].sample,
                                                             static_cast<float>(galaxy::host::controls::kXInputTriggerThreshold) / 255.0f);
    const in::StickVector velocity = in::stick_pointer_velocity({logic.pointer_x, logic.pointer_y},
                                                                config.tune(scheme).pointer_speed);
    // The pointer as the game reads it is the picture's -1..1 mapped by set_pointer; read it against the same mapping.
    in::PlayerInput expected_input;
    in::set_pointer(expected_input, static_cast<float>(velocity.x * seconds), 0.0f, true);
    in::PlayerInput old_input;
    in::set_pointer(old_input, static_cast<float>(logic.pointer_x * 1.5 * seconds), 0.0f, true);
    expect(std::fabs(x - expected_input.pointer_x) <= std::fabs(expected_input.pointer_x) * 0.2 + 1e-3,
           "IN2: player 2's pointer moves on player 1's curve at the controller's speed", x);
    expect(std::fabs(x - old_input.pointer_x) > std::fabs(old_input.pointer_x - expected_input.pointer_x) * 0.5,
           "IN2: (not the old straight 1.5 a second)", x);

    // A controller attached later never takes player 2's place while player 2 stays connected.
    std::vector<LivePad> three = {pad(scheme, 0u, 0.0f), pad(scheme, 1u, 0.0f), pad(in::ControlScheme::PlayStation, 7u, 0.0f)};
    const float kept = pointer_after(three, 2u, config);
    expect(std::fabs(kept - x) < 1e-6f, "IN2: player 2 stays the controller it was (its pointer kept)", kept);

    // Co-star off, then on: player 2 begins again, its pointer at the middle.
    settings.co_star = false;
    galaxy::set_runtime_settings(settings);
    expect(pointer_after(three, 2u, config) == -9.0f, "co-star off: no player 2");
    settings.co_star = true;
    galaxy::set_runtime_settings(settings);
    in::PlayerInput middle;
    in::set_pointer(middle, 0.0f, 0.0f, true);
    const float again = pointer_after(three, 2u, config);
    expect(std::fabs(again - middle.pointer_x) < 1e-3f, "IN2: a new player 2's pointer starts at the middle", again);

    // Player 2 gone: the controller attached last is player 2 now, again from the middle.
    std::vector<LivePad> after = {pad(scheme, 0u, 0.0f), pad(in::ControlScheme::PlayStation, 7u, 0.0f)};
    const float other = pointer_after(after, 1u, config);
    expect(std::fabs(other - middle.pointer_x) < 1e-3f, "IN2: the next player 2 begins at the middle", other);

    // Player 2's vibration: the game's second channel goes to player 2's own controller at that controller's strength,
    // and to nobody while nobody plays player 2.
    in::ControlsConfig quiet = config;
    quiet.tune(in::ControlScheme::PlayStation).rumble = 40u;
    galaxy::host::native_game_co_star_rumble(200u);
    (void)pointer_after(after, 1u, quiet);
    const galaxy::host::CoStarRumble rumble = galaxy::host::co_star_rumble();
    expect(rumble.on && rumble.device == in::DeviceKey{in::ControlScheme::PlayStation, 7u},
           "player 2's vibration goes to player 2's controller");
    expect(rumble.level == 200u, "player 2's vibration is the game's second channel", rumble.level);
    expect(rumble.strength == 40u, "player 2's vibration at player 2's controller's strength", rumble.strength);
    quiet.tune(in::ControlScheme::PlayStation).vibration = false;
    (void)pointer_after(after, 1u, quiet);
    expect(galaxy::host::co_star_rumble().strength == 0u, "player 2's controller with vibration off: strength 0");
    settings.co_star = false;
    galaxy::set_runtime_settings(settings);
    (void)pointer_after(after, 1u, quiet);
    const galaxy::host::CoStarRumble nobody = galaxy::host::co_star_rumble();
    expect(!nobody.on && nobody.level == 0u, "no player 2: no second vibration", nobody.level);

    // The controller that came last, whatever the list's order (an XInput user is listed before every HID slot), and a
    // window away for a while keeps player 2's controller and place.
    {
        settings.co_star = true;
        galaxy::set_runtime_settings(settings);
        nobody_here(config);
        galaxy::host::controls::PadArrivals arrivals;
        const auto sony = [](std::uint32_t slot) { return pad(in::ControlScheme::PlayStation, slot, 1.0f); };
        std::vector<LivePad> list = {sony(0u)};
        expect(arrivals.newest(list) == 0u, "one controller is the newest");
        list = {pad(scheme, 0u, 1.0f), sony(0u)};
        expect(arrivals.newest(list) == 0u, "an Xbox controller that joins is the newest, though it is listed first");
        (void)pointer_after(list, arrivals.newest(list), config);
        expect(galaxy::host::co_star_rumble().device == in::DeviceKey{scheme, 0u}, "so it is player 2");
        list = {pad(scheme, 0u, 1.0f), sony(0u), sony(1u)};
        expect(arrivals.newest(list) == 2u, "a third is the newest");
        list = {pad(scheme, 0u, 1.0f), sony(1u)};
        expect(arrivals.newest(list) == 1u, "one that leaves changes nothing for the others");
        list = {pad(scheme, 0u, 1.0f), sony(0u), sony(1u)};
        expect(arrivals.newest(list) == 1u, "a freed slot taken again is the newest");
        (void)pointer_after(list, arrivals.newest(list), config);
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        const float before = pointer_after(list, 1u, config);
        expect(before > 0.0f, "player 2 moves its pointer", before);
        controls::play_co_star({}, config);
        in::PlayerInput none;
        expect(galaxy::host::native_game_co_star(&none) == PlayerTwo::Nobody && !galaxy::host::co_star_rumble().on, "the window away: player 2 gives nothing");
        for (LivePad& each : list) each.sample.axes = {};
        const float back = pointer_after(list, 1u, config);
        expect(back == before && galaxy::host::co_star_rumble().device == in::DeviceKey{scheme, 0u},
               "the window back: the same controller, its pointer where it was", back);
        settings.co_star = false;
        galaxy::set_runtime_settings(settings);
        nobody_here(config);
        std::vector<LivePad> nobody_here(2u);
        expect(arrivals.newest(nobody_here) == 2u, "no controller: none is the newest");
    }

    // IN3: one controller and a mouse: the mouse is player 2 (its pointer where the cursor is, left button A, right B).
    settings.co_star = true;
    galaxy::set_runtime_settings(settings);
    const controls::CoStarRoute by_the_mouse{PlayerTwo::Mouse, {}};
    galaxy::host::controls::PointerSample mouse;
    mouse.polled = true;
    mouse.window_focused = true;
    mouse.left_button = true;
    mouse.projected = {0.25f, -0.5f, true};
    nobody_here(config);
    controls::play_co_star(by_the_mouse, config, mouse);
    in::PlayerInput by_mouse;
    in::PlayerInput expected;
    in::set_pointer(expected, 0.25f, -0.5f, true);
    expect(galaxy::host::native_game_co_star(&by_mouse) == PlayerTwo::Mouse && by_mouse.pointer_on, "IN3: the mouse's player 2 points");
    expect(std::fabs(by_mouse.pointer_x - expected.pointer_x) < 1e-6f && std::fabs(by_mouse.pointer_y - expected.pointer_y) < 1e-6f,
           "IN3: player 2's pointer is where the cursor is", by_mouse.pointer_x);
    expect(by_mouse.buttons.a && !by_mouse.buttons.b, "IN3: the left button is A");
    expect(!galaxy::host::co_star_rumble().on, "IN3: a mouse has no vibration");
    mouse.projected.visible = false;
    mouse.left_button = false;
    mouse.right_button = true;
    controls::play_co_star(by_the_mouse, config, mouse);
    expect(galaxy::host::native_game_co_star(&by_mouse) == PlayerTwo::Mouse && !by_mouse.pointer_on && by_mouse.buttons.b,
           "IN3: off the picture no pointer; the right button is B");
    mouse.window_focused = false;
    controls::play_co_star(by_the_mouse, config, mouse);
    expect(galaxy::host::native_game_co_star(&by_mouse) == PlayerTwo::Mouse && !by_mouse.buttons.b, "IN3: a window not in front hears no button");

    // No mod asks for controllers or keys: a host's publishing each game frame gives the service nothing.
    {
        const std::vector<LivePad> here = {pad(scheme, 0u, 0.5f)};
        const in::KeyboardMouseLevels keys{};
        controls::PublishFrame frame{};
        frame.pads = here;
        frame.config = &config;
        frame.keys = &keys;
        frame.focused = frame.motors = frame.lights = true;
        controls::Seats seats;
        controls::publish_players(frame, seats);
        expect(g_published == 0, "nothing is published while no mod asked", g_published);
    }
    // A mod asked: each player's controller as it is, less what this one lacks; the second seat (no co-star) has its motor
    // and its light like the third and fourth.
    {
        std::vector<LivePad> here = {pad(scheme, 0u, 0.0f), pad(in::ControlScheme::PlayStation, 1u, 0.0f)};
        here[1].raw_motion = true;
        here[1].gyro_rad[1] = 2.0f;
        here[1].accel_g[1] = 1.0f;
        here[1].touch_surface = here[1].touch_held = true;
        here[1].touch_at[0] = 0.25f;
        here[1].lacks = LUMA_INPUT_CAN_LIGHT;
        in::ControllerInfo info{};
        info.scheme = in::ControlScheme::PlayStation;
        info.slot = 1u;
        info.model = "Pad";
        info.link = in::ControllerLink::Wireless;
        info.battery.percent = 40u;
        controls::SeatPads seat_pads{};
        seat_pads[1] = here[1];
        const in::KeyboardMouseLevels keys{};
        controls::PublishFrame frame{};
        frame.pads = here;
        frame.seats = &seat_pads;
        frame.config = &config;
        frame.keys = &keys;
        frame.infos = std::span<const in::ControllerInfo>(&info, 1u);
        frame.main = in::DeviceKey{scheme, 0u};
        frame.focused = frame.motors = frame.lights = true;
        controls::Seats seats;
        g_wanted = true;
        controls::publish_players(frame, seats);
        g_wanted = false;
        const galaxy::luma_input::Hardware& second = g_hardware[1];
        expect(g_hardware[0].present && !g_hardware[0].accel_valid, "player 1's controller is there, with no sensors read");
        expect(second.present && second.wireless && second.battery == 40 && std::strcmp(second.model, "Pad") == 0, "player 2's name, link and battery",
               second.battery);
        expect(second.gyro_valid && second.gyro[1] == 2.0f && second.accel[1] == 1.0f, "player 2's motion as the controller gave it", second.gyro[1]);
        expect(second.touch_down && second.touch_x == 0.25f, "the finger on player 2's touch surface", second.touch_x);
        expect((second.capabilities & LUMA_INPUT_CAN_LIGHT) == 0u && (second.capabilities & LUMA_INPUT_CAN_TOUCH) != 0u,
               "a controller without its kind's light says so", second.capabilities);
        in::DeviceKey device{};
        std::uint8_t strength = 0;
        expect(galaxy::host::seat_motor(1u, &device, &strength) && device.slot == 1u, "the second seat's motor is its controller's", device.slot);
        bool in_use = false;
        expect(galaxy::host::seat_of(device, &in_use) == 1u && in_use, "the second seat's light is player 2's");
        expect(!galaxy::host::seat_motor(2u, &device, &strength), "nobody sits in the third seat");
    }

    if (g_failures != 0) {
        std::fprintf(stderr, "co-star: %d failed\n", g_failures);
        return 1;
    }
    std::printf("co-star: all passed\n");
    return 0;
}
