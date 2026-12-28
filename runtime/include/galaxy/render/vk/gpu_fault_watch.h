// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A GPU fault some drivers never report (ARM's Mali: no VK_ERROR_DEVICE_LOST): the frames' timestamps are no longer
// written. After kFailures failed reads in a row, following at least one good one, the per-pass marks are switched on;
// when they cover a failing frame, one line is logged. Once per incident: a good read ends it.

#include <cstdint>
#include <string>

namespace galaxy::render::vk {

struct GpuFaultWatch {
    static constexpr std::uint32_t kFailures = 5u;
    // Failed reads between the marks' start and the line: every frame slot has recorded them by then.
    static constexpr std::uint32_t kMarkFrames = 4u;

    std::uint64_t good = 0u;
    std::uint32_t failed = 0u;
    bool reported = false;

    // The pass marks are wanted: an incident is under way and its line is not written yet.
    [[nodiscard]] bool marks_wanted() const noexcept { return failed >= kFailures && !reported; }
    // One frame's timestamps read or not. True once per incident: log the line now.
    bool note(bool read) noexcept {
        if (read) {
            ++good;
            failed = 0u;
            reported = false;
            return false;
        }
        if (good == 0u || reported) {
            return false;
        }
        if (++failed < kFailures + kMarkFrames) {
            return false;
        }
        reported = true;
        return true;
    }
};

// The pass marks of a failing frame, read with availability: `pairs` holds each mark's value and whether it was written,
// `labels` the pass each mark begins (the last mark is the frame's end). A mark is written once all work before it is done.
[[nodiscard]] inline std::string describe_pass_marks(const std::uint64_t* pairs, const char* const* labels, unsigned count) {
    if (count == 0u) {
        return "no pass marks";
    }
    unsigned first = count, written = 0u, later = 0u;
    for (unsigned i = 0; i < count; ++i) {
        if (pairs[2u * i + 1u] != 0u) {
            ++written;
            later += i > first ? 1u : 0u;
        } else if (first == count) {
            first = i;
        }
    }
    std::string text = "pass marks " + std::to_string(written) + " of " + std::to_string(count) + " written";
    if (first == count) {
        return text + ": every pass finished";
    }
    if (first == 0u) {
        text += ": not the frame's first";
    } else {
        text += std::string(": last finished ") + (first >= 2u ? labels[first - 2u] : "none") + ", first unfinished " +
                labels[first - 1u];
    }
    return later != 0u ? text + " (" + std::to_string(later) + " later marks written)" : text;
}

}  // namespace galaxy::render::vk
