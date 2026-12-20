#pragma once

// The GPU's time a frame as a line in the 3D scene's pixels (gpu_ms = a + b x pixels) and the internal height it
// recommends. One fit for every caller: the first start's calibration (render_core.cpp) and the benchmark. Pure.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "galaxy/render/render_config.h"

namespace galaxy::render {

struct GpuTimeFit {
    double a_ms = 0.0;            // the part no pixel count moves
    double b_ms_per_pixel = 0.0;  // never below 0
    bool valid = false;           // at least two distinct pixel counts, finite times
};

// The least-squares line through `count` samples (pixels[i], ms[i]).
[[nodiscard]] inline GpuTimeFit fit_gpu_time(const double* pixels, const double* ms, std::size_t count) noexcept {
    GpuTimeFit fit;
    if (count < 2u) {
        return fit;
    }
    double mean_p = 0.0, mean_t = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        if (!(pixels[i] >= 0.0) || !(ms[i] >= 0.0) || pixels[i] > 1e12 || ms[i] > 1e6) {
            return fit;
        }
        mean_p += pixels[i];
        mean_t += ms[i];
    }
    mean_p /= static_cast<double>(count);
    mean_t /= static_cast<double>(count);
    double spread = 0.0, together = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        spread += (pixels[i] - mean_p) * (pixels[i] - mean_p);
        together += (pixels[i] - mean_p) * (ms[i] - mean_t);
    }
    // One pixel count alone (or counts closer than a pixel apart) fixes no slope.
    if (!(spread >= static_cast<double>(count))) {
        return fit;
    }
    fit.b_ms_per_pixel = together > 0.0 ? together / spread : 0.0;
    fit.a_ms = mean_t - fit.b_ms_per_pixel * mean_p;
    if (fit.a_ms < 0.0) {
        fit.a_ms = 0.0;
    }
    fit.valid = true;
    return fit;
}

[[nodiscard]] inline double predicted_gpu_ms(const GpuTimeFit& fit, double pixels) noexcept {
    return fit.a_ms + fit.b_ms_per_pixel * pixels;
}

// Video memory: a scene size (a new internal resolution, the benchmark's choice) may bring the device's usage to this share
// of its budget, no further (the rest: the driver, the compositor, other programs).
inline constexpr double kFitMemoryShare = 0.9;
// The video memory a scene of `pixels` keeps that scales with its size: colour (4 bytes) and depth (`depth_bytes`: 4 for
// D24S8, 8 for D32F with stencil, as drivers pad it) for each of its `samples`, and at most the display picture pair plus
// one full-picture copy (12 bytes).
[[nodiscard]] inline double scene_resident_bytes(double pixels, unsigned samples, double depth_bytes) noexcept {
    return ((4.0 + depth_bytes) * static_cast<double>(samples != 0u ? samples : 1u) + 12.0) * pixels;
}

// The tracer's images at a scene of `pixels`: the bytes it holds for its scene-sized images (`held`, made for a scene of
// `held_pixels`; rt_shaders.h g_rt_scaled_bytes), in proportion. 0 when it holds none. Left out, a larger size was let in
// with the tracer's passes unseen (998 MB at 4K: RB-32).
[[nodiscard]] inline double tracer_resident_bytes(double held, double held_pixels, double pixels) noexcept {
    return held > 0.0 && held_pixels > 0.0 && pixels > 0.0 ? held * pixels / held_pixels : 0.0;
}

// The video memory of one picture's sizes (SceneExtents on an output), everything that lives at the same time: what a change of
// the internal resolution, the render scale or the upscaler asks for. Whole bytes in checked arithmetic: a size no memory
// holds is the largest number there is, never a small one.
struct PictureMemory {
    Extent scene{}, target{}, output{};
    unsigned samples = 1u;       // the scene's
    unsigned color_bytes = 4u;   // a texel of the scene's format (8: float, for HDR output)
    unsigned depth_bytes = 8u;
    bool temporal = false;       // a temporal upscaler makes the target
    bool spatial = false;        // a spatial one does
    double tracer_held = 0.0;    // the tracer's images (tracer_resident_bytes), made for a scene of tracer_pixels
    double tracer_pixels = 0.0;
};
struct PictureBytes {
    std::uint64_t scene = 0u;     // colour and depth for each sample, the resolved picture and the display pair
    std::uint64_t tracer = 0u;
    std::uint64_t upscaler = 0u;  // a temporal upscaler's histories and the scene's motion targets
    std::uint64_t target = 0u;    // the internal resolution's picture, where it is not the output's
    std::uint64_t output = 0u;    // the output's picture and depth, where the scene is not drawn in them
};
inline constexpr std::uint64_t kNoMemoryHolds = std::numeric_limits<std::uint64_t>::max();
[[nodiscard]] constexpr std::uint64_t add_bytes(std::uint64_t a, std::uint64_t b) noexcept {
    return a > kNoMemoryHolds - b ? kNoMemoryHolds : a + b;
}
[[nodiscard]] constexpr std::uint64_t times_bytes(std::uint64_t a, std::uint64_t b) noexcept {
    return a != 0u && b > kNoMemoryHolds / a ? kNoMemoryHolds : a * b;
}
// One texture as a device places it: rows of 256 bytes, the whole in pieces of 64 KB.
[[nodiscard]] constexpr std::uint64_t image_bytes(Extent size, std::uint64_t texel) noexcept {
    const auto whole = [](std::uint64_t bytes, std::uint64_t piece) {
        return bytes > kNoMemoryHolds - piece ? kNoMemoryHolds : (bytes + piece - 1u) / piece * piece;
    };
    return whole(times_bytes(whole(times_bytes(size.first, texel), 256u), size.second), 64u * 1024u);
}
// What a temporal upscaler keeps for each texel of its target and of its scene: at most this of the ones the game holds (two
// half-float histories with locks and luminance; motion, the reactive mask, the effects layer and its own copies).
inline constexpr unsigned kUpscalerTexelBytes = 48u;

[[nodiscard]] inline PictureBytes picture_bytes(const PictureMemory& m) noexcept {
    PictureBytes b;
    const std::uint64_t samples = m.samples != 0u ? m.samples : 1u;
    b.scene = add_bytes(times_bytes(samples, add_bytes(image_bytes(m.scene, m.color_bytes), image_bytes(m.scene, m.depth_bytes))),
                        times_bytes(3u, image_bytes(m.scene, m.color_bytes)));
    const double pixels = static_cast<double>(m.scene.first) * static_cast<double>(m.scene.second);
    const double tracer = tracer_resident_bytes(m.tracer_held, m.tracer_pixels, pixels);
    b.tracer = tracer >= 9.0e18 ? kNoMemoryHolds : static_cast<std::uint64_t>(tracer);
    if (m.temporal) {
        b.upscaler = add_bytes(image_bytes(m.target, kUpscalerTexelBytes), image_bytes(m.scene, kUpscalerTexelBytes));
    }
    if (m.target != m.output && (m.temporal || m.spatial)) {
        b.target = image_bytes(m.target, m.color_bytes);
    }
    if (m.scene != m.output || m.temporal || samples > 1u) {
        b.output = add_bytes(image_bytes(m.output, m.color_bytes), image_bytes(m.output, m.depth_bytes));
    }
    return b;
}
[[nodiscard]] inline std::uint64_t total_bytes(const PictureBytes& b) noexcept {
    return add_bytes(add_bytes(add_bytes(b.scene, b.tracer), add_bytes(b.upscaler, b.target)), b.output);
}
// Whether the device takes `then` in the place of `now`, with `usage` of its `budget` in use (now's share among it): settled,
// within kFitMemoryShare of the budget; and within the whole of it while the pictures it replaces still live, which the frames
// in flight read until they end. A change that needs no more than it gives back is always taken.
[[nodiscard]] inline bool picture_fits(const PictureMemory& now, const PictureMemory& then, std::uint64_t usage,
                                       std::uint64_t budget) noexcept {
    const PictureBytes a = picture_bytes(now), b = picture_bytes(then);
    const std::uint64_t held = total_bytes(a), wanted = total_bytes(b);
    if (wanted <= held) {
        return true;
    }
    const std::uint64_t settled = add_bytes(usage > held ? usage - held : 0u, wanted);
    std::uint64_t made = 0u;
    for (const auto part : {&PictureBytes::scene, &PictureBytes::tracer, &PictureBytes::upscaler, &PictureBytes::target,
                            &PictureBytes::output}) {
        made = add_bytes(made, a.*part == b.*part ? 0u : b.*part);
    }
    return wanted != kNoMemoryHolds && static_cast<double>(settled) <= kFitMemoryShare * static_cast<double>(budget) &&
           add_bytes(usage, made) <= budget;
}

// The 3D scene's pixels at internal height `height` (0: match display) on a `width` x `lines` output, as the renderer sizes
// it (internal_extent).
[[nodiscard]] inline double scene_pixels(unsigned height, unsigned width, unsigned lines, unsigned max_dimension = 16384u) {
    const auto [w, h] = internal_extent(width, lines, height, max_dimension);
    return static_cast<double>(w) * static_cast<double>(h);
}

// The heights a fit chooses among, lightest first: the INTERNAL RESOLUTION row's steps from 480 below the output's lines,
// match display (0), then the steps above the output's lines up to `max_height` (a caller that may render above the panel:
// the benchmark). The output's own height is match display, never a step of its own.
inline constexpr unsigned kFitLowestHeight = 480u;
// The share of the display's frame time the GPU may take (the rest: the compositor, frame-to-frame swings).
inline constexpr double kFitFrameShare = 0.8;
// The frame a choice must fit: that share of the game step. The game presents one picture a 60 Hz step unless interpolation
// adds frames, whatever the display's rate (0.8 x 16.67 = 13.3 ms).
[[nodiscard]] inline double fit_budget_ms() noexcept {
    return kFitFrameShare * 1000.0 / static_cast<double>(kGameStepsPerSecond);
}
// A measurement made in a light scene (the first start's: the title), scaled to the heaviest stages' (board rc.md, item 6).
// The benchmark times the stages themselves and passes its own worst-to-measured ratio.
inline constexpr double kFitHeavyStage = 2.5;

// The largest of those heights whose predicted time x `heavy_factor` stays within `budget_ms`; 480 when none does (the
// floor the game is meant to hold), 0 when the output has no more lines than 480 and `max_height` allows none above.
[[nodiscard]] inline unsigned largest_fitting_height(const GpuTimeFit& fit, unsigned width, unsigned lines, double heavy_factor,
                                                     double budget_ms, unsigned max_height = 0u) {
    const auto fits = [&](unsigned height) {
        return predicted_gpu_ms(fit, scene_pixels(height, width, lines)) * heavy_factor <= budget_ms;
    };
    unsigned chosen = lines <= kFitLowestHeight ? 0u : kFitLowestHeight;
    if (!fit.valid) {
        return chosen;
    }
    for (const unsigned height : kInternalHeights) {
        if (height >= kFitLowestHeight && height < lines && fits(height)) {
            chosen = height;
        }
    }
    if (!fits(0u)) {
        return chosen;
    }
    chosen = 0u;
    for (const unsigned height : kInternalHeights) {
        if (height > lines && height <= max_height && fits(height)) {
            chosen = height;
        }
    }
    return chosen;
}

}  // namespace galaxy::render
