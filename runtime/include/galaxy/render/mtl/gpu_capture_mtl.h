// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// One frame of the Metal renderer written as a GPU trace (.gputrace) that Xcode opens, for a check at a Mac or of the iOS
// Simulator: every command buffer of that frame, its bound buffers and textures and its pipelines (WP-A2).
//
//   NEBULA_MTL_CAPTURE_FRAME=<n>    the renderer's n-th frame (counted from 0) is written
//   NEBULA_MTL_CAPTURE_PATH=<file>  where (default: nebula-frame-<n>.gputrace in the working folder)
//
// Metal writes a trace only when the program runs with MTL_CAPTURE_ENABLED=1 in its environment (or MetalCaptureEnabled in
// its Info.plist): without it the start is refused, and the log says so. The log line "[metal] capture written <path>"
// names the trace once the frame is committed.

#include "galaxy/render/mtl/mtl_context.h"

#include <cstdint>
#include <string>

namespace galaxy::render::mtl {

class GpuCapture {
public:
    // Reads the environment once.
    GpuCapture() noexcept;
    // Frame `frame` begins on `queue` (an id<MTLCommandQueue>): the capture starts when it is the one asked for.
    void frame_begins(Object queue, std::uint64_t frame) noexcept;
    // The frame's command buffers are committed: a capture running stops, and the trace is written.
    void frame_ends() noexcept;
    [[nodiscard]] bool wanted() const noexcept { return wanted_; }

private:
    bool wanted_ = false;
    bool running_ = false;
    bool done_ = false;
    std::uint64_t frame_ = 0u;
    std::string path_;
};

}  // namespace galaxy::render::mtl
