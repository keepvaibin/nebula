// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The travel a run in the running game asked for and the scene made for it (benchmark.h take_direct_arrival): that scene
// starts in play, its opening tour and Mario's flight left out. The game thread asks and takes; any thread may call it off.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

namespace galaxy::bench {

class DirectArrival {
public:
    // The scenario of a travel whose scene is made with one the game chooses: the Observatory's is the story's.
    static constexpr std::int32_t kGamesScenario = 0;

    // Game thread, as the travel is asked for. Its number, from 1: the next ask's is another.
    std::uint32_t ask(std::string_view stage, std::int32_t scenario) {
        waiting_.store(0u, std::memory_order_relaxed);
        stage_.assign(stage);
        scenario_ = scenario;
        if (++asked_ == 0u) asked_ = 1u;
        waiting_.store(asked_, std::memory_order_release);
        return asked_;
    }
    // Any thread: no scene made from now starts for the travel asked.
    void call_off() noexcept { waiting_.store(0u, std::memory_order_release); }
    // Game thread, as a scene is made. The travel's number when the scene is the one it asked for and `allowed`; else 0.
    // Whatever scene it is, the travel is spent: a later one of the same stage (a lost life, another visit) is not its.
    std::uint32_t take(std::string_view stage, std::int32_t scenario, bool allowed) noexcept {
        const std::uint32_t travel = waiting_.exchange(0u, std::memory_order_acq_rel);
        return travel != 0u && allowed && stage == stage_ && (scenario_ == kGamesScenario || scenario == scenario_) ? travel : 0u;
    }

private:
    std::atomic<std::uint32_t> waiting_{0u};  // the travel no scene has been made for yet; 0 none
    std::uint32_t asked_ = 0u;                // game thread, with the two below
    std::int32_t scenario_ = 0;
    std::string stage_;
};

}  // namespace galaxy::bench
