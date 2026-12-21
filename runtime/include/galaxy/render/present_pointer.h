// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// The pointer and the finger as they are at a picture's moment, for the draws that follow them (NebulaFrameMove, G2.6:
// P-078, P-163). The host that reads input sets the reader; without one nothing moves (the step's place is drawn).
#include <atomic>
#include <cstdint>

namespace galaxy::render {

struct PresentPointer {
    float x = 0.0f;                // -1..1 across the picture, right
    float y = 0.0f;                // -1..1 down the picture, down
    std::uint64_t sampled_ns = 0;  // the steady clock when the host read it
    std::uint64_t sequence = 0;    // the controls' sample it is or is newer than (one more each time the pointer moved)
};

// `source`: NEBULA_MOVE_POINTER or NEBULA_MOVE_FINGER. False: nothing to draw it at (no pointer on the picture, no
// finger down); the draws then stay at the step's place.
using PresentPointerReader = bool (*)(std::uint32_t source, PresentPointer& out) noexcept;
inline std::atomic<PresentPointerReader> g_present_pointer_reader{nullptr};

inline void set_present_pointer_reader(PresentPointerReader reader) noexcept {
    g_present_pointer_reader.store(reader, std::memory_order_release);
}

// The reader's source for player 1's pointer as the last controls sample took it (no newer reading): the step's.
constexpr std::uint32_t kStepPointer = 0x100u;

// --diagnostics pointer-latency: a stamp's serial from the sample it shows, so each sample is timed once, at the first
// picture that shows it: a list's (the step's sample) sequence * kPointerSerialRoom, a picture's newer reading of the same
// sample one more for each place it read (at most kPointerSerialRoom - 1).
constexpr std::uint64_t kPointerSerialRoom = 1024u;

[[nodiscard]] inline bool read_present_pointer(std::uint32_t source, PresentPointer& out) noexcept {
    const PresentPointerReader reader = g_present_pointer_reader.load(std::memory_order_acquire);
    return reader != nullptr && reader(source, out);
}

}  // namespace galaxy::render
