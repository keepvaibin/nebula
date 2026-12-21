// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// resolution_fit.h beyond render_config_tests.cpp's cases: least squares over noisy samples, the clamps, the budget, the
// pixel counts and the cap above the output.
#include "galaxy/render/resolution_fit.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {
void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}
bool near(double a, double b, double tolerance = 1e-9) {
    return std::fabs(a - b) < tolerance;
}
}  // namespace

int main() {
    namespace render = galaxy::render;
    try {
        {
            // Two points give the line through them: 2 ms fixed, 4 ms a megapixel.
            const double pixels[] = {0.5e6, 1.0e6};
            const double ms[] = {4.0, 6.0};
            const render::GpuTimeFit fit = render::fit_gpu_time(pixels, ms, 2u);
            check(fit.valid && near(fit.a_ms, 2.0) && near(fit.b_ms_per_pixel, 4e-6, 1e-15), "two points");
            check(near(render::predicted_gpu_ms(fit, 2.0e6), 10.0), "prediction on the line");
        }
        {
            // Least squares over noisy points stays on the trend.
            const double pixels[] = {0.4e6, 0.9e6, 2.0e6};
            const double ms[] = {3.5, 6.1, 10.4};
            const render::GpuTimeFit fit = render::fit_gpu_time(pixels, ms, 3u);
            check(fit.valid && fit.b_ms_per_pixel > 3.5e-6 && fit.b_ms_per_pixel < 4.5e-6, "three noisy points");
        }
        {
            const double pixels[] = {1.0e6, -1.0};
            const double ms[] = {5.0, 6.0};
            check(!render::fit_gpu_time(pixels, ms, 1u).valid, "one point is no line");
            check(!render::fit_gpu_time(pixels, ms, 2u).valid, "a negative pixel count is refused");
            const double bad_ms[] = {5.0, NAN};
            const double sizes[] = {0.5e6, 1.0e6};
            check(!render::fit_gpu_time(sizes, bad_ms, 2u).valid, "a time that is not a number is refused");
        }
        {
            // A faster big run than small run (noise): flat at the mean, never a negative slope.
            const double pixels[] = {0.5e6, 1.0e6};
            const double ms[] = {3.0, 2.8};
            const render::GpuTimeFit fit = render::fit_gpu_time(pixels, ms, 2u);
            check(fit.valid && fit.b_ms_per_pixel == 0.0 && near(fit.a_ms, 2.9), "a negative slope is flat");
            // A line that would cross below zero keeps its slope with no fixed part.
            const double steep[] = {0.5, 3.0};
            const render::GpuTimeFit origin = render::fit_gpu_time(pixels, steep, 2u);
            check(origin.valid && origin.a_ms == 0.0 && origin.b_ms_per_pixel > 0.0, "a negative intercept is 0");
        }
        check(near(render::fit_budget_ms(), render::kFitFrameShare * 1000.0 / 60.0), "the budget is a share of the 60 Hz step");
        {
            const double p480 = render::scene_pixels(480u, 1920u, 1080u);
            check(near(p480, 853.0 * 480.0) || near(p480, 854.0 * 480.0), "480 lines of 16:9");
            check(near(render::scene_pixels(0u, 1920u, 1080u), 1920.0 * 1080.0), "match display is the output");
            check(near(render::scene_pixels(2160u, 1920u, 1080u), 3840.0 * 2160.0), "2160 lines above a 1080 output");
        }
        {
            // 1 ms + 10 ms a megapixel on a 1920x1080 output, budget 13.3 ms: 720 (0.92 Mpx) = 10.2 ms fits, match display
            // (2.07 Mpx) = 21.7 does not.
            const render::GpuTimeFit fit{1.0, 10e-6, true};
            const double budget = render::fit_budget_ms();
            check(render::largest_fitting_height(fit, 1920u, 1080u, 1.0, budget) == 720u, "the largest height that fits");
            check(render::largest_fitting_height(fit, 1920u, 1080u, 1.4, budget) == 480u, "a heavier stage lowers it");
            check(render::largest_fitting_height(fit, 1920u, 1080u, 4.0, budget) == 480u, "nothing fits: the 480 floor");
            const render::GpuTimeFit fast{0.1, 0.1e-6, true};
            check(render::largest_fitting_height(fast, 1920u, 1080u, 1.0, budget, 1440u) == 1440u, "never above the cap");
            check(render::largest_fitting_height(fast, 1920u, 1080u, 1.0, budget) == 0u, "no cap: match display");
        }
        {
            // RB-32: the tracer's scene-sized images go with the scene's pixels, from what it holds at its own size.
            const double held = 998.0e6, held_pixels = 3840.0 * 2160.0;
            check(render::tracer_resident_bytes(held, held_pixels, held_pixels) == held, "the tracer at its own size holds what it holds");
            check(std::abs(render::tracer_resident_bytes(held, held_pixels, 1920.0 * 1080.0) - held / 4.0) < 1.0,
                  "a quarter of the pixels, a quarter of its bytes");
            check(render::tracer_resident_bytes(0.0, held_pixels, held_pixels) == 0.0 && render::tracer_resident_bytes(held, 0.0, held_pixels) == 0.0,
                  "no tracer images: nothing to count");
            // 1440p to 4K: the scene's growth alone is a fraction of the tracer's, so a budget that takes the first and not
            // both was let in before (the tracer unseen) and is refused now.
            const double from = 2560.0 * 1440.0, to = 3840.0 * 2160.0;
            const double scene = render::scene_resident_bytes(to, 1u, 8.0) - render::scene_resident_bytes(from, 1u, 8.0);
            const double tracer = render::tracer_resident_bytes(held, held_pixels, to) - render::tracer_resident_bytes(held, held_pixels, from);
            check(tracer > scene, "the tracer's growth passes the scene targets' (the sum it was missing)");
        }
        {
            // Sizes no memory holds are the largest number, never a small one.
            using render::kNoMemoryHolds;
            check(render::add_bytes(kNoMemoryHolds, 1u) == kNoMemoryHolds && render::add_bytes(kNoMemoryHolds - 1u, 1u) == kNoMemoryHolds &&
                      render::add_bytes(2u, 3u) == 5u, "a sum past the end stays at it");
            check(render::times_bytes(std::uint64_t{1} << 40u, std::uint64_t{1} << 40u) == kNoMemoryHolds && render::times_bytes(0u, kNoMemoryHolds) == 0u &&
                      render::times_bytes(6u, 7u) == 42u, "a product past the end too");
            check(render::image_bytes({1u, 1u}, 4u) == 65536u && render::image_bytes({3840u, 2160u}, 4u) == 33'177'600u + 49'152u,
                  "a picture is placed in rows of 256 bytes and pieces of 64 KB");
            check(render::image_bytes({0xffffffffu, 0xffffffffu}, 8u) == kNoMemoryHolds, "a picture past the end");
            render::PictureMemory now, huge;
            now.scene = now.target = now.output = {1920u, 1080u};
            huge = now;
            huge.scene = huge.target = {0xffffffffu, 0xffffffffu};
            check(render::total_bytes(render::picture_bytes(huge)) == kNoMemoryHolds &&
                      !render::picture_fits(now, huge, 0u, kNoMemoryHolds), "no budget holds it");
        }
        {
            // The scene stays 1920x1080 while the internal resolution goes from 1080 lines at 100 % to 2160 at 50 %: the larger
            // target is asked for, so it is counted, with and without a temporal upscaler.
            render::PictureMemory now;
            now.scene = now.target = {1920u, 1080u};
            now.output = {1920u, 1080u};
            now.temporal = true;
            render::PictureMemory then = now;
            then.target = {3840u, 2160u};
            const std::uint64_t held = render::total_bytes(render::picture_bytes(now)), wanted = render::total_bytes(render::picture_bytes(then));
            const std::uint64_t grown = 3u * 1920u * 1080u * render::kUpscalerTexelBytes + 3840u * 2160u * 4u;
            check(wanted > held && wanted - held >= grown && wanted - held < grown + (1u << 20u), "the target's histories and its own picture");
            check(render::picture_bytes(now).scene == render::picture_bytes(then).scene, "the scene's are the same");
            const std::uint64_t others = 500u << 20u;
            const std::uint64_t usage = others + held;
            // Settled: within nine tenths of the budget.
            const auto tight = static_cast<std::uint64_t>(static_cast<double>(others + wanted) / 0.9);
            check(!render::picture_fits(now, then, usage, tight - (1u << 20u)), "a budget a little under what it settles at refuses it");
            check(render::picture_fits(now, then, usage, usage + wanted + (1u << 20u)), "a budget that holds both takes it");
            // While the change is made, what it replaces still lives: a budget that holds the new alone is not enough.
            const render::PictureBytes b = render::picture_bytes(then);
            const std::uint64_t made = b.upscaler + b.target;
            check(static_cast<double>(others + wanted) <= 0.9 * static_cast<double>(usage + made - 1u) ||
                      !render::picture_fits(now, then, usage, usage + made - 1u), "the old and the new together are held to the budget");
            check(render::picture_fits(then, now, others + wanted, 1u), "a change that gives back more than it takes is always taken");
            check(render::picture_fits(now, now, usage, 1u), "and one that asks for nothing");
            // Not enlarged by anything: the target is a number, no picture of its own.
            render::PictureMemory plain = now, plain_then = now;
            plain.temporal = plain_then.temporal = false;
            plain_then.target = {3840u, 2160u};
            check(render::total_bytes(render::picture_bytes(plain)) == render::total_bytes(render::picture_bytes(plain_then)),
                  "without an upscaler the same scene takes the same memory");
            // Samples and the tracer's images go with the scene.
            render::PictureMemory traced = now, traced_then = now;
            traced.tracer_held = traced_then.tracer_held = 250.0e6;
            traced.tracer_pixels = traced_then.tracer_pixels = 1920.0 * 1080.0;
            traced_then.scene = {3840u, 2160u};
            check(render::picture_bytes(traced_then).tracer == 1'000'000'000u, "four times the pixels, four times the tracer's images");
            render::PictureMemory sampled = now;
            sampled.samples = 4u;
            check(render::picture_bytes(sampled).scene - render::picture_bytes(now).scene ==
                      3u * (render::image_bytes(now.scene, 4u) + render::image_bytes(now.scene, 8u)), "a sample is a colour and a depth");
        }
    } catch (const std::exception& failure) {
        std::cerr << "resolution_fit: " << failure.what() << '\n';
        return 1;
    }
    std::cout << "resolution_fit: all checks passed\n";
    return 0;
}
