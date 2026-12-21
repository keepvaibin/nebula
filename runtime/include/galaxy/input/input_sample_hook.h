// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The moment a frame's input is read (A2.1): the host's input read calls note_input_sampled() once it has the pads, the
// mouse and the motion sensors; a low latency vendor that measures input to photon latency (Reflex PCL's controller
// input sample, XeLL's input sample, galaxy/math/latency_policy.h) installs its marker here. Nothing installed: nothing
// runs (one relaxed load).

#include <atomic>

namespace galaxy::input {

using InputSampledFn = void (*)() noexcept;

inline std::atomic<InputSampledFn> g_input_sampled{nullptr};

inline void install_input_sampled(InputSampledFn fn) noexcept { g_input_sampled.store(fn, std::memory_order_release); }

inline void note_input_sampled() noexcept {
    if (const InputSampledFn fn = g_input_sampled.load(std::memory_order_acquire); fn != nullptr) {
        fn();
    }
}

}  // namespace galaxy::input
