// SPDX-License-Identifier: GPL-3.0-only
// What a renderer of this game gives the enhanced picture's list each frame (sky_post_gpu.h): the tables its tracer's passes
// read, and its own images. sky_post_seat_d3d12.h and sky_post_seat_vk.h run the list with it, out of the renderer's own
// rings.
#pragma once

#include <array>
#include <cstddef>
#include <span>

#include "galaxy/render/pbr/sky_post_gpu.h"
#include "galaxy/render/rt/rt_backend.h"

namespace galaxy::pbr {

struct SkyPostScene {
    // As the tracer's passes have them: `constants` (b0), `buffers[0]` (t1, the items) and `mesh` (t21 to t29). The items a
    // pixel can show have kItemSurface. Nothing else of it is read.
    render::rt::PassBinds tables;
    std::span<const GpuCaster> casters;
    // GpuImage::Depth to Output, each in the use a compute program has for it: read, and written for Output. Visibility is
    // the tracer's own (item + 1, the triangle), not the raster's, whose word names the frame's draw.
    static constexpr std::size_t kImages = static_cast<std::size_t>(GpuImage::Output) - static_cast<std::size_t>(GpuImage::Depth) + 1;
    std::array<render::rt::TextureView, kImages> images{};
    render::rt::TextureView& image(GpuImage i) { return images[static_cast<std::size_t>(i) - static_cast<std::size_t>(GpuImage::Depth)]; }
    const render::rt::TextureView& image(GpuImage i) const { return images[static_cast<std::size_t>(i) - static_cast<std::size_t>(GpuImage::Depth)]; }
};

// More than this in one piece (a stage's sky, its baked light) has memory of its own: a ring keeps the room of its fullest
// frame.
inline constexpr std::size_t kSkyPostRingPiece = std::size_t{256} << 10;

}  // namespace galaxy::pbr
