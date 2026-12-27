// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The haptics event bus: what each player's controller shows, published by whoever has something to say and read by
// each controller's output at that controller's own resolution. Vibration travels with the game's two channels
// (native_game_rumble for player 1, native_game_co_star_rumble for player 2) to each player's own controller
// (rumble_route.h); the light (a DualSense's or DualShock 4's light bar) comes from here: a colour set for a player, else
// in co-star mode the player's own colour so each knows which pointer is theirs, else the quiet neutral.
#include <array>
#include <cstdint>
#include <mutex>

namespace galaxy::input::haptics {

inline constexpr std::uint32_t kPlayers = 4u;  // player 1, the co-star and input.seats' two more (input/co_star.h)
using Rgb = std::array<std::uint8_t, 3>;
inline constexpr Rgb kNeutralLight{0x20, 0x20, 0x20};  // one player: a dim grey that never distracts
// Blue, red, green, pink.
inline constexpr Rgb kPlayerLights[kPlayers] = {{0x00, 0x40, 0xff}, {0xff, 0x10, 0x10}, {0x10, 0xd0, 0x10}, {0xe0, 0x20, 0xa0}};

struct Light {
    bool set = false;  // false: the player's colour or the neutral (light_of)
    Rgb rgb{};
    friend bool operator==(const Light&, const Light&) = default;
};

// The bus. Thread-safe; a light published again unchanged changes no generation.
class Bus {
public:
    void light(std::uint32_t player, const Light& light) noexcept {
        if (player >= kPlayers) return;
        const Light use = light.set ? light : Light{};
        const std::lock_guard<std::mutex> lock(mutex_);
        if (lights_[player] == use) return;
        lights_[player] = use;
        ++generation_;
    }
    // Every player's own light again.
    void clear() noexcept {
        for (std::uint32_t player = 0; player < kPlayers; ++player) light(player, {});
    }
    [[nodiscard]] Light read(std::uint32_t player) const noexcept {
        if (player >= kPlayers) return {};
        const std::lock_guard<std::mutex> lock(mutex_);
        return lights_[player];
    }
    [[nodiscard]] std::uint32_t generation() const noexcept {
        const std::lock_guard<std::mutex> lock(mutex_);
        return generation_;
    }

private:
    mutable std::mutex mutex_;
    std::array<Light, kPlayers> lights_{};
    std::uint32_t generation_ = 0;
};

// The process's bus (the host's; never the game module's, which keeps no local statics).
[[nodiscard]] inline Bus& bus() noexcept {
    static Bus instance;
    return instance;
}

// The colour a player's controller shows: the light set for it; else with two players (co-star) its player's colour;
// else the neutral. A player past kPlayers shows the neutral.
[[nodiscard]] constexpr Rgb light_of(std::uint32_t player, const Light& light, bool two_players) noexcept {
    if (player >= kPlayers) return kNeutralLight;
    if (light.set) return light.rgb;
    return two_players ? kPlayerLights[player] : kNeutralLight;
}

}  // namespace galaxy::input::haptics
