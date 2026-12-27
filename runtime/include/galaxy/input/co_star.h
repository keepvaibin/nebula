// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Co-star mode (runtime_settings co_star): with two or more controllers connected, the one attached last is player 2.
// It aims a second pointer that collects Star Bits, and player 1 no longer hears it. With one controller and a mouse, the
// mouse is player 2. Every host runs it the same way, once per input sample: take_co_star, before player 1's input is
// made from the same pads, says who plays player 2; play_co_star makes player 2's input from it. The game reads player 2
// through galaxy::host::native_game_co_star (host_input.h).
#pragma once

#include "galaxy/input/host_input.h"
#include "galaxy/input/live_controls_engine.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace galaxy::host::controls {

// The host's mouse as player 2's, for a sample with one controller.
struct CoStarMouseOffer {
    bool allowed = false;                  // the window hears the mouse and no menu of the host is open (it is the menu's then)
    bool (*attached)() noexcept = nullptr;  // a mouse is there (mouse_attached), asked only when one could play
};

// Who plays player 2 this sample. Made as it is, nobody plays and what player 2 was is kept: a sample whose controllers are
// not read (another window in front) or are a binding row's.
struct CoStarRoute {
    PlayerTwo by = PlayerTwo::Nobody;
    LivePad pad{};  // player 2's controller as it was sampled (by == Controller); player 1's list no longer has it
};

// Decides player 2 once, from `pads` as they were sampled (entries not connected are skipped), and takes player 2's
// controller out of the list: its entry is cleared, so player 1's input no longer hears it. `newest`: the index in `pads`
// of the controller attached last. With co-star mode on:
// - two or more controllers: player 2 is the controller that was player 2 while it stays connected, else the one attached
//   last. A mouse is player 1's then.
// - one controller: it plays player 1, whoever held it before, so the game goes on when the other leaves; `mouse` plays
//   player 2 (IN3). A controller that was player 2 is player 2 again when a second one is back.
[[nodiscard]] CoStarRoute take_co_star(std::span<LivePad> pads, std::size_t newest, const CoStarMouseOffer& mouse);

// Player 2's input for this sample, in one piece (the game never reads half of one route and half of another).
// IN2: a controller's pointer moves as player 1's does with the stick (the same response curve at its controller's
// pointer speed, the same y inversion and trigger level), and starts at the middle whenever player 2 begins (co-star
// turned on, another controller). Player 2 aims with the stick alone: a controller's gyro or touch surface does not point.
// The mouse's pointer is where the cursor is on the picture (none while it is off the picture or the window is not in
// front), its left button A (Star Bits are caught at the pointer), its right button B. It has no motor: no vibration.
// `mouse_sample` is read only when the mouse plays.
void play_co_star(const CoStarRoute& route, const galaxy::input::ControlsConfig& config, const PointerSample& mouse_sample = {});

// The order the controllers came in, for a host whose list does not say it. Asked once for each sample that reads them.
class PadArrivals {
public:
    // The index in `pads` of the connected controller that came last (of several new at once, the last in the list);
    // pads.size() with none.
    [[nodiscard]] std::size_t newest(std::span<const LivePad> pads);
    // The connected controllers, the longest attached first, as of the last `newest`.
    [[nodiscard]] std::span<const galaxy::input::DeviceKey> order() const noexcept { return order_; }

private:
    std::vector<galaxy::input::DeviceKey> order_;
};

// input.seats (mods): the controllers of players 2, 3 and 4, by player number (0 unused).
inline constexpr std::size_t kSeatPlayers = 4u;
struct Seats {
    std::array<std::optional<galaxy::input::DeviceKey>, kSeatPlayers> device{};
    std::array<std::uint32_t, kSeatPlayers> pressed{};  // each seat's targets held last, for the release level
    std::array<bool, kSeatPlayers> shaken{};
    std::array<bool, kSeatPlayers> gave{};  // this seat was read the last frame: it is told when it goes
};
using SeatPads = std::array<std::optional<LivePad>, kSeatPlayers>;
// With `wanted` players (1 to 4) takes players 2 to `wanted` their controllers out of `pads`, in the order they were
// attached, and keeps each while it stays. The longest attached one left is player 1's and is never taken.
// `second_taken`: co-star mode already gave player 2 a controller.
[[nodiscard]] SeatPads take_seats(std::span<LivePad> pads, std::span<const galaxy::input::DeviceKey> order,
                                  std::size_t wanted, bool second_taken, Seats& seats);
// A seat's controller as its player's input: its buttons, move stick and spin, by the scheme's bindings.
[[nodiscard]] galaxy::input::PlayerInput seat_input(const LivePad& pad, const galaxy::input::ControlsConfig& config,
                                                    std::uint32_t& pressed);

// What the mods' input service is given each game frame: seats' reads, and each player's controller, the keys and the
// lights once a mod asked (luma_input_service.h). Every host calls it.
struct PublishFrame {
    std::span<const LivePad> pads;  // every controller, as sampled, before any was taken
    const CoStarRoute* co_star = nullptr;
    const SeatPads* seats = nullptr;
    const galaxy::input::ControlsConfig* config = nullptr;
    const galaxy::input::KeyboardMouseLevels* keys = nullptr;
    std::span<const galaxy::input::ControllerInfo> infos;  // connected_controllers, or none
    std::optional<galaxy::input::DeviceKey> main;          // player 1's controller, none: keyboard or screen
    bool focused = false;                                  // Nebula is in front
    bool menu = false;                                     // Settings or the HOME menu is open
    bool motors = false;                                   // the host drives seats' motors
    bool lights = false;                                   // the host drives light bars
};
void publish_players(const PublishFrame& frame, Seats& seats);

}  // namespace galaxy::host::controls

namespace galaxy::host {

// Player 2's vibration: the game's second channel (MR::setInputRumble channel 1) or a mod's, renewed with every input
// sample as player 1's is (native_game_rumble). Each host's controller output takes it with co_star_rumble.
void native_game_co_star_rumble(std::uint8_t level) noexcept;

// Player 2's controller as of the last play_co_star, for its vibration: `on` while somebody plays it; its vibration
// strength in percent (its controller's tuning: 0 with vibration off, rumble.h); the game's level for it (0..255).
struct CoStarRumble {
    bool on = false;
    galaxy::input::DeviceKey device{};
    std::uint8_t strength = 0;
    std::uint8_t level = 0;
};
[[nodiscard]] CoStarRumble co_star_rumble() noexcept;
// The player (1 to 3; else 0) whose seat this controller is, and whether seats are in use at all. Thread-safe.
[[nodiscard]] std::uint32_t seat_of(galaxy::input::DeviceKey device, bool* in_use) noexcept;
// The controller of seat `player` (1 to 3; 1 never in co-star mode) and its player's vibration setting; false: the seat is empty.
[[nodiscard]] bool seat_motor(std::uint32_t player, galaxy::input::DeviceKey* device, std::uint8_t* strength) noexcept;

}  // namespace galaxy::host
