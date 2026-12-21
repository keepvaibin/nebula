// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The settings a benchmark step asks for and whether two are the same (benchmark.cpp), kept apart from the run so they are
// tested on their own (benchmark_tests.cpp).

#include "galaxy/benchmark_plan.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/resolution_governor.h"

#include <cstdint>

namespace galaxy::bench {

// A probe step's settings from the run's own: the scene at the probe's exact lines, with nothing that would draw it at any
// other size (no upscaler, the render scale whole, dynamic resolution off), and the optional passes off but the one it prices.
[[nodiscard]] inline render::RenderConfig probe_config(render::RenderConfig cfg, ProbeCase which) {
    cfg.chosen.upscaler = render::UpscalerChoice::Off;
    cfg.chosen.render_scale = 100u;
    cfg.upscaler = 0u;
    cfg.internal_height = which == ProbeCase::Large ? 720u : 480u;
    cfg.dynamic_resolution = false;
    cfg.chosen.frame_generation = render::FrameGeneration::Off;
    cfg.frame_generation = 0u;
    cfg.sharpness = 0u;
    cfg.msaa_samples = which == ProbeCase::Msaa ? 4u : 1u;
    cfg.ambient_occlusion = which == ProbeCase::Ao;
    cfg.ambient_occlusion_ssao = false;
    cfg.enhanced_lighting = which == ProbeCase::Enhanced;
    cfg.per_pixel_lighting = false;
    cfg.aa_mode = which == ProbeCase::Smaa ? 1u : 0u;
    cfg.smaa_quality = 2u;
    cfg.bloom = which == ProbeCase::Bloom ? 100u : 0u;
    return cfg;
}

// Two settings alike in everything that draws or presents the picture: every field, the choices and the six ray tracing
// levels among them. The window's size follows the window (the output's size is checked apart, Window::output_moved).
[[nodiscard]] inline bool same_settings(render::RenderConfig a, const render::RenderConfig& b) {
    a.window_width = b.window_width;
    a.window_height = b.window_height;
    return a == b;
}

// The scene's pixels in one picture, from the size its targets are made at (present_clock.h g_scene_extent) and dynamic
// resolution's share of a side in sixteenths; 0 before the first scene.
[[nodiscard]] inline std::uint64_t drawn_pixels(std::uint64_t extent, unsigned sixteenths) {
    const auto width = static_cast<unsigned>(extent >> 32u);
    const auto height = static_cast<unsigned>(extent & 0xFFFFFFFFu);
    if (width == 0u || height == 0u) return 0u;
    if (sixteenths >= 16u) return std::uint64_t{width} * height;
    const auto [w, h] = render::resolution_rectangle(width, height, sixteenths);
    return std::uint64_t{w} * h;
}

}  // namespace galaxy::bench
