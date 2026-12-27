// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A controller's light, motors and link (pad_hardware_sdl.h), on two controllers SDL makes up in this process: what they are
// told arrives at their own driver, each motor apart, and a light no mod asks for any more is the controller's own again.
#include "pad_hardware_sdl.h"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

namespace sdl = galaxy::sdl;

int g_failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
        ++g_failures;
    }
}

struct Told {
    int low = -1, high = -1;
    int red = -1, green = -1, blue = -1;
    int lights = 0;
};

SDL_JoystickID make(Told& told, bool light) {
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Nebula test pad";
    desc.userdata = &told;
    desc.Rumble = [](void* user, Uint16 low, Uint16 high) {
        auto& t = *static_cast<Told*>(user);
        t.low = low;
        t.high = high;
        return true;
    };
    if (light) {
        desc.SetLED = [](void* user, Uint8 red, Uint8 green, Uint8 blue) {
            auto& t = *static_cast<Told*>(user);
            t.red = red;
            t.green = green;
            t.blue = blue;
            ++t.lights;
            return true;
        };
    }
    return SDL_AttachVirtualJoystick(&desc);
}

}  // namespace

int main() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "FAILED: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    Told lit_told, plain_told;
    const SDL_JoystickID lit_id = make(lit_told, true);
    const SDL_JoystickID plain_id = make(plain_told, false);
    SDL_Gamepad* const lit = SDL_OpenGamepad(lit_id);
    SDL_Gamepad* const plain = SDL_OpenGamepad(plain_id);
    check(lit != nullptr && plain != nullptr, "both controllers open");
    if (lit == nullptr || plain == nullptr) {
        std::fprintf(stderr, "%s\n", SDL_GetError());
        return 1;
    }
    check(sdl::pad_hardware_of(lit).light && sdl::pad_hardware_of(lit).motors, "one with a light and motors says so");
    check(!sdl::pad_hardware_of(plain).light && sdl::pad_hardware_of(plain).motors, "one without a light says so");
    check(!sdl::pad_hardware_of(lit).wireless, "a controller in the machine is not wireless");
    check(std::string_view(sdl::pad_hardware_of(lit).name.data()) == "Nebula test pad", "its name is the system's");
    sdl::PadHardware named;
    named.call(nullptr);
    check(named.name[0] == '\0', "a controller without a name");
    named.call((std::string(62, 'a') + "\xC3\xA9").c_str());
    check(std::string_view(named.name.data()) == std::string(62, 'a'), "a long name is cut between two characters");
    named.call(std::string(63, 'a').c_str());
    check(std::string_view(named.name.data()) == std::string(63, 'a'), "a name that just fits is whole");

    // Two players on one controller: each motor at the strongest; the other controller is nobody's.
    const sdl::Motors motors{{{lit_id, 65535u, 0u}, {lit_id, 100u, 2000u}, {0u, 0u, 0u}, {0u, 0u, 0u}}};
    check(sdl::names_pad(motors, lit_id) && !sdl::names_pad(motors, plain_id), "the players' controller is named, the other is not");
    sdl::run_motors(lit, sdl::motors_of(motors, lit_id));
    check(lit_told.low == 65535 && lit_told.high == 2000, "each motor runs at its own strongest level");
    sdl::run_motors(lit, sdl::motors_of({}, lit_id));
    check(lit_told.low == 0 && lit_told.high == 0, "let go, both stop");

    const sdl::PadLights none{};
    sdl::PadLights red{};
    red[2] = {lit_id, {200u, 10u, 0u}};
    sdl::light_pad(lit, red, none);
    check(lit_told.red == 200 && lit_told.green == 10 && lit_told.blue == 0, "a mod's colour reaches the controller's light");
    const int before = lit_told.lights;
    sdl::light_pad(plain, red, none);
    check(plain_told.lights == 0, "and no other controller");
    SDL_SetGamepadPlayerIndex(lit, 1);
    sdl::light_pad(lit, none, red);
    check(lit_told.lights > before && lit_told.red == 0x40 && lit_told.green == 0 && lit_told.blue == 0,
          "no longer asked for: its player's own colour again");
    const int after = lit_told.lights;
    sdl::light_pad(lit, none, none);
    check(lit_told.lights == after, "a light no mod touched is left alone");

    SDL_CloseGamepad(lit);
    SDL_CloseGamepad(plain);
    SDL_Quit();
    if (g_failures == 0) std::puts("pad_hardware_sdl: all passed");
    return g_failures == 0 ? 0 : 1;
}
