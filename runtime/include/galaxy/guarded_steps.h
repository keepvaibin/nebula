// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Work on a thread of its own whose end somebody waits for: an exception out of a thread ends the process, and one that
// skips the last steps leaves the page saying the work still runs (C-14). Each step is run whatever the one before it
// did, and a failure is said and answered, never passed on.
#pragma once

#include <cstddef>
#include <cstdio>
#include <exception>
#include <utility>
#include <vector>

namespace galaxy {

// `step` run; false, with why on stderr, when it threw.
template <class Step>
bool guarded_step(const char* what, Step&& step) noexcept {
    try {
        std::forward<Step>(step)();
        return true;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[threads] %s failed: %s\n", what, error.what());
    } catch (...) {
        std::fprintf(stderr, "[threads] %s failed\n", what);
    }
    return false;
}

// Every step in turn, each on its own: the last ones (an answer, a flag somebody waits for) always run.
template <class... Steps>
void guarded_steps(const char* what, Steps&&... steps) noexcept {
    (guarded_step(what, std::forward<Steps>(steps)), ...);
}

// One outcome for each of `count` items, in order: `make(i)`, or `failed(i)` for one that threw.
template <class Outcome, class Make, class Failed>
std::vector<Outcome> guarded_outcomes(const char* what, std::size_t count, Make&& make, Failed&& failed) noexcept {
    std::vector<Outcome> outcomes;
    for (std::size_t i = 0; i < count; ++i) {
        if (!guarded_step(what, [&] { outcomes.push_back(make(i)); })) {
            guarded_step(what, [&] { outcomes.push_back(failed(i)); });
        }
    }
    return outcomes;
}

}  // namespace galaxy
