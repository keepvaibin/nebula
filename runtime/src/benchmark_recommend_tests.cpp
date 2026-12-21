// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/benchmark_recommend.h"
#include "galaxy/render/render_config.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}

using galaxy::bench::Feature;
using galaxy::bench::Measured;

// A 1920x1080 output, the player at the defaults (panel lines, bloom 100, nothing else), the probe's stage the
// heaviest (scale 1), a steady frame (tail 1: the floor 1.1 is used).
Measured device(double fixed, double per_mpixel, double msaa, double ao, double enhanced, double smaa, double bloom) {
    Measured m;
    m.base = {fixed, per_mpixel / 1e6, true};
    const double prices[] = {msaa, ao, enhanced, smaa, bloom};
    for (std::size_t i = 0; i < galaxy::bench::kFeatureCount; ++i) m.price_per_mpixel[i] = prices[i];
    m.output_width = 1920u;
    m.output_lines = 1080u;
    m.current = {};
    m.current_pixels = galaxy::render::scene_pixels(0u, 1920u, 1080u);
    m.worst_gpu_ms = galaxy::bench::probe_ms(m, m.current, m.current_pixels);
    m.tail = 1.0;
    return m;
}
}  // namespace

int main() {
    namespace bench = galaxy::bench;
    try {
        {
            const bench::Recommendation r = bench::recommend(device(1.0, 1.0, 0.5, 0.5, 0.5, 0.5, 0.5));
            check(r.valid && r.fits && !r.cpu_bound, "a capable GPU fits");
            check(r.choice.internal_height == 0u, "every pass at the panel's lines (1440 with them does not fit)");
            check(r.choice.msaa_samples == 4u && r.choice.ambient_occlusion && r.choice.enhanced_lighting &&
                      r.choice.aa == 1u && r.choice.smaa_quality == 2u && r.choice.bloom == 100u,
                  "every measured pass on");
        }
        {
            const bench::Recommendation r = bench::recommend(device(0.5, 0.5, 0.1, 0.1, 0.1, 0.1, 0.1));
            check(r.fits && r.choice.internal_height == 2160u, "a strong GPU renders above the panel (cap 2x, 2160)");
        }
        {
            const bench::Recommendation r = bench::recommend(device(2.0, 10.0, 4.0, 3.0, 2.0, 1.0, 0.5));
            check(r.fits && r.choice.internal_height == 720u, "a weak GPU gives up every pass, then lines: 720");
            check(r.choice.msaa_samples == 1u && !r.choice.ambient_occlusion && !r.choice.enhanced_lighting &&
                      r.choice.aa == 0u && r.choice.bloom == 0u,
                  "passes given up before lines below the panel");
            check(r.predicted_ms <= galaxy::render::fit_budget_ms(), "the prediction is within the budget");
        }
        {
            // The order: with only MSAA's price too high, MSAA goes and everything after it stays.
            const bench::Recommendation r = bench::recommend(device(1.0, 3.0, 6.0, 0.2, 0.2, 0.2, 0.2));
            check(r.fits && r.choice.internal_height == 0u && r.choice.msaa_samples == 1u && r.choice.ambient_occlusion &&
                      r.choice.enhanced_lighting && r.choice.aa == 1u && r.choice.bloom == 100u,
                  "MSAA is the first pass given up");
        }
        {
            // 2D: nothing holds 60 (480 lines with every pass off: (10 + 20 x 0.41) x 1.1 = 20.0 ms past 13.3); the GPU is
            // the limit, so the choice is for 30 a second, the richest within 26.7 ms.
            const bench::Recommendation r = bench::recommend(device(10.0, 20.0, 1.0, 1.0, 1.0, 1.0, 1.0));
            check(r.valid && r.fits && r.choice.max_fps == bench::kHalfRateFps && r.budget_ms > 26.6 && r.budget_ms < 26.7 &&
                      r.predicted_ms <= r.budget_ms && r.choice.internal_height >= 480u && r.choice.internal_height < 1080u,
                  "nothing holds 60: the richest choice that holds 30, max_fps 30");
            const bench::Recommendation full = bench::recommend(device(1.0, 1.0, 0.5, 0.5, 0.5, 0.5, 0.5));
            check(full.choice.max_fps == 0u && full.budget_ms < 13.4, "a choice that holds 60 leaves the frame rate");
        }
        {
            const bench::Recommendation r = bench::recommend(device(30.0, 40.0, 1.0, 1.0, 1.0, 1.0, 1.0));
            check(r.valid && !r.fits && r.choice.internal_height == 480u && r.choice.max_fps == bench::kHalfRateFps,
                  "nothing holds even 30: the smallest choice at 30, said not to fit");
        }
        {
            // The game thread past its step: 30 cannot help it; the 60 choice, CPU-bound.
            Measured m = device(10.0, 20.0, 1.0, 1.0, 1.0, 1.0, 1.0);
            m.worst_game_cpu_ms = 14.0;
            const bench::Recommendation r = bench::recommend(m);
            check(r.cpu_bound && std::string_view(r.cpu_thread) == "game" && r.choice.max_fps == 0u && !r.fits,
                  "a game thread past its step gets no 30 choice");
            // The render thread past it while the game holds: 30 halves the render thread's pictures too.
            m.worst_game_cpu_ms = 4.0;
            m.worst_render_cpu_ms = 14.0;
            const bench::Recommendation half = bench::recommend(m);
            check(half.choice.max_fps == bench::kHalfRateFps && !half.cpu_bound && half.fits, "a render thread past its step: 30");
        }
        {
            Measured m = device(1.0, 1.0, 0.5, 0.5, 0.5, 0.5, 0.5);
            m.worst_game_cpu_ms = 15.0;
            m.worst_render_cpu_ms = 4.0;
            const bench::Recommendation r = bench::recommend(m);
            check(r.cpu_bound && std::string_view(r.cpu_thread) == "game" && !r.fits, "a CPU-bound device is told so");
            check(r.choice.internal_height == 0u && r.choice.ambient_occlusion, "the GPU choice is still made");
        }
        {
            Measured m = device(1.0, 1.0, 0.5, 0.5, 0.5, 0.5, 0.5);
            m.worst_gpu_ms *= 2.0;  // a stage twice the probe's cost
            const bench::Recommendation r = bench::recommend(m);
            check(r.fits && r.choice.msaa_samples == 1u, "a heavier stage than the probe's lowers the choice");
        }
        {
            Measured m = device(1.0, 1.0, -1.0, 0.5, -1.0, 0.5, 0.5);
            const bench::Recommendation r = bench::recommend(m);
            check(r.choice.msaa_samples == 1u && !r.choice.enhanced_lighting && r.choice.ambient_occlusion,
                  "a pass the probe did not measure stays off");
        }
        {
            Measured m = device(2.0, 10.0, 4.0, 3.0, 2.0, 1.0, 0.5);
            m.upscaler = true;
            m.current.internal_height = 1080u;
            m.current_pixels = galaxy::render::scene_pixels(720u, 1920u, 1080u);
            m.worst_gpu_ms = bench::probe_ms(m, m.current, m.current_pixels);
            const bench::Recommendation r = bench::recommend(m);
            check(r.height_left_out && r.choice.internal_height == 1080u, "an upscaler keeps its height");
        }
        {
            Measured m = device(1.0, 1.0, 0.5, 0.5, 0.5, 0.5, 0.5);
            m.tail = 2.0;
            check(bench::recommend(m).choice.msaa_samples == 1u, "a long tail counts against the choice");
            m.base.valid = false;
            check(!bench::recommend(m).valid, "no probe line, no recommendation");
        }
        {
            // 2D, video memory: the peak at the player's settings (panel lines, no MSAA) with the scene's size-dependent
            // bytes traded for the choice's (24 bytes a pixel without MSAA, 60 with 4 samples) within 90% of the budget.
            constexpr double kMiB = 1024.0 * 1024.0;
            const Measured told = device(1.0, 1.0, 0.5, 0.5, 0.5, 0.5, 0.5);
            const bench::Recommendation free = bench::recommend(told);
            check(free.memory_fits && free.predicted_vram == 0.0 && free.choice.msaa_samples == 4u,
                  "no budget told: no memory rule, MSAA 4 as the time allows");

            Measured m = told;
            m.vram_peak = 1500.0 * kMiB;
            m.vram_budget = 1700.0 * kMiB;  // MSAA 4 at 1920x1080: 1500 - 47.5 + 118.7 = 1571 MB, past 1530
            bench::Recommendation r = bench::recommend(m);
            check(r.fits && r.memory_fits && r.choice.internal_height == 0u && r.choice.msaa_samples == 1u &&
                      r.choice.ambient_occlusion && r.choice.enhanced_lighting && r.choice.aa == 1u,
                  "MSAA 4 past the memory: MSAA goes, the panel's lines and the other passes stay");
            check(r.predicted_vram > 0.0 && r.predicted_vram <= 0.9 * m.vram_budget, "the predicted memory is within 90%");

            m.vram_budget = 1650.0 * kMiB;  // 1485 MB: the player's own 1500 does not fit; 720 lines: 1474
            r = bench::recommend(m);
            check(r.memory_fits && r.choice.internal_height == 720u && r.choice.msaa_samples == 1u && !r.choice.ambient_occlusion &&
                      r.choice.bloom == 0u,
                  "the panel's lines past the memory with every pass off: lines below the panel that fit, 720");

            Measured strong = device(0.5, 0.5, 0.1, 0.1, 0.1, 0.1, 0.1);
            strong.vram_peak = 1000.0 * kMiB;
            strong.vram_budget = 1400.0 * kMiB;  // 2160 with MSAA 4: 1427 MB, past 1260; 1440: 1164
            r = bench::recommend(strong);
            check(r.fits && r.memory_fits && r.choice.internal_height == 1440u && r.choice.msaa_samples == 4u,
                  "above the panel only as far as the memory goes: 1440, not 2160");
        }
        {
            // A player on FXAA is not priced as SMAA (the heavy factor would shrink); auto is.
            const bench::Measured m = device(1.0, 1.0, 0.5, 0.5, 0.5, 2.0, 0.5);
            bench::Choice fxaa = m.current, smaa_auto = m.current, smaa = m.current;
            fxaa.aa = 3u;
            smaa_auto.aa = 2u;
            smaa.aa = 1u;
            check(bench::probe_ms(m, fxaa, m.current_pixels) == bench::probe_ms(m, m.current, m.current_pixels) &&
                      bench::probe_ms(m, smaa_auto, m.current_pixels) == bench::probe_ms(m, smaa, m.current_pixels) &&
                      bench::probe_ms(m, smaa, m.current_pixels) > bench::probe_ms(m, m.current, m.current_pixels),
                  "FXAA carries no SMAA price, auto does");
        }
        {
            // The result reader takes what write_result writes, and nothing else.
            const std::string head = "{\"schema\":4,\"app\":{\"version\":\"2.0.0\",\"commit\":null},\"status\":\"complete\",";
            const std::string rec =
                "\"recommendation\":{\"budget_ms\":13.333,\"predicted_ms\":11.000,\"fits\":true,\"cpu_bound\":false,"
                "\"cpu_thread\":null,\"height_left_out\":false,\"settings\":[{\"key\":\"internal_height\",\"current\":0,"
                "\"recommended\":720},{\"key\":\"msaa_samples\",\"current\":4,\"recommended\":1},{\"key\":"
                "\"ambient_occlusion\",\"current\":1,\"recommended\":0},{\"key\":\"enhanced_lighting\",\"current\":0,"
                "\"recommended\":1},{\"key\":\"aa\",\"current\":3,\"recommended\":1},{\"key\":\"smaa_quality\",\"current\":"
                "1,\"recommended\":2},{\"key\":\"bloom\",\"current\":100,\"recommended\":0}]},\"summary\":{}}";
            galaxy::render::RenderConfig c{};
            c.vsync_interval = 1u;
            check(bench::parse_recommendation(head + rec, c) && c.internal_height == 720u && c.msaa_samples == 1u &&
                      !c.ambient_occlusion && c.enhanced_lighting && c.aa_mode == 1u && c.smaa_quality == 2u &&
                      c.bloom == 0u && c.vsync_interval == 1u,
                  "the reader takes every recommended key, the others stay");
            galaxy::render::RenderConfig d{};
            const galaxy::render::RenderConfig before = d;
            std::string aborted = head + rec;
            aborted.replace(aborted.find("complete"), 8, "aborted");
            check(!bench::parse_recommendation(aborted, d), "an unfinished run gives nothing");
            check(!bench::parse_recommendation(head + "\"recommendation\":null}", d), "no recommendation, nothing");
            std::string odd = head + rec;
            odd.replace(odd.find("\"recommended\":720"), 17, "\"recommended\":600");
            check(!bench::parse_recommendation(odd, d) && d.internal_height == before.internal_height,
                  "a height that is not a value refuses the whole result");
            std::string other = head + rec;
            other.replace(other.find("\"schema\":4"), 10, "\"schema\":1");
            check(!bench::parse_recommendation(other, d), "another schema is not read");
            const std::string whole = head + rec;
            check(!bench::parse_recommendation(whole.substr(0, whole.size() - 1u), d), "a cut file is not read");
            std::string twice = head + rec;
            twice.replace(twice.find("\"summary\":{}"), 12, "\"status\":\"complete\"");
            check(!bench::parse_recommendation(twice, d), "a repeated key refuses the whole result");
            std::string fraction = head + rec;
            fraction.replace(fraction.find("\"recommended\":720"), 17, "\"recommended\":720.5");
            check(!bench::parse_recommendation(fraction, d), "a fractional value refuses the whole result");
            std::string upscaled = head + rec;
            const std::string height_row = "{\"key\":\"internal_height\",\"current\":0,\"recommended\":720},";
            upscaled.erase(upscaled.find(height_row), height_row.size());
            galaxy::render::RenderConfig e{};
            e.internal_height = 1080u;
            check(bench::parse_recommendation(upscaled, e) && e.internal_height == 1080u && e.msaa_samples == 1u,
                  "height left out (an upscaler): the player's height stays");
            // A recommended height is the scene's own lines: a render scale beside it would draw less than was predicted.
            galaxy::render::RenderConfig scaled{};
            scaled.chosen.render_scale = 50u;
            check(bench::parse_recommendation(head + rec, scaled) && scaled.internal_height == 720u && scaled.chosen.render_scale == 100u,
                  "the render scale goes to 100 with a recommended height");
            std::string told = head + rec;
            told.insert(told.find(height_row) + height_row.size(), "{\"key\":\"render_scale\",\"current\":50,\"recommended\":100},");
            scaled.chosen.render_scale = 50u;
            check(bench::parse_recommendation(told, scaled) && scaled.chosen.render_scale == 100u, "and a result that tells it is read");
            told.replace(told.find("\"recommended\":100"), 17, "\"recommended\":101");
            check(!bench::parse_recommendation(told, d), "no other scale is recommended");
            std::string unknown = head + rec;
            unknown.replace(unknown.find("\"bloom\""), 7, "\"blur\"");
            check(!bench::parse_recommendation(unknown, d), "an unknown key refuses the whole result");
            // 2D: the 30 choice sets the frame rate and turns generated frames off; no other rate is a value.
            std::string half = head + rec;
            const std::string bloom_row = "{\"key\":\"bloom\",\"current\":100,\"recommended\":0}";
            half.insert(half.find(bloom_row) + bloom_row.size(), ",{\"key\":\"max_fps\",\"current\":60,\"recommended\":30}");
            galaxy::render::RenderConfig f{};
            f.frame_generation = 1u;
            check(bench::parse_recommendation(half, f) && f.max_fps == 30.0f && f.frame_generation == 0u && f.internal_height == 720u,
                  "max_fps 30: the rate set, generated frames off");
            galaxy::render::RenderConfig g{};
            std::string other_rate = half;
            other_rate.replace(other_rate.find("\"recommended\":30"), 17, "\"recommended\":45");
            check(!bench::parse_recommendation(other_rate, g) && g.max_fps == galaxy::render::RenderConfig{}.max_fps,
                  "a frame rate other than 30 refuses the whole result");
        }
        check(bench::kGiveUp[0] == bench::GiveUp::HeightAbovePanel && bench::kGiveUp[6] == bench::GiveUp::HeightBelowPanel,
              "the order starts and ends with lines");
        {
            // 8K is a size to choose, never one to recommend: on a 4K panel the most is its own lines, on an 8K one too.
            for (const unsigned lines : {1080u, 1440u, 2160u, 4320u}) {
                Measured fast = device(0.1, 0.02, 0.001, 0.001, 0.001, 0.001, 0.001);
                fast.output_lines = lines;
                fast.output_width = lines * 16u / 9u;
                fast.current_pixels = galaxy::render::scene_pixels(0u, fast.output_width, lines);
                fast.worst_gpu_ms = bench::probe_ms(fast, fast.current, fast.current_pixels);
                const bench::Recommendation r = bench::recommend(fast);
                check(r.valid && r.fits && r.choice.internal_height == (lines < 2160u ? 2160u : 0u),
                      "the fastest GPU: 2160 lines on a smaller panel, the panel's own from there");
            }
            // A 4K panel and a GPU that cannot hold it: a step below, and nothing of 8K's.
            Measured slow = device(1.0, 3.0, 0.5, 0.5, 0.5, 0.5, 0.5);
            slow.output_width = 3840u;
            slow.output_lines = 2160u;
            slow.current_pixels = galaxy::render::scene_pixels(0u, 3840u, 2160u);
            slow.worst_gpu_ms = bench::probe_ms(slow, slow.current, slow.current_pixels);
            const bench::Recommendation r = bench::recommend(slow);
            check(r.valid && r.fits && r.choice.internal_height >= 480u && r.choice.internal_height < 2160u, "below the panel's lines");
        }
    } catch (const std::exception& failure) {
        std::cerr << "benchmark_recommend: " << failure.what() << '\n';
        return 1;
    }
    std::cout << "benchmark_recommend: all checks passed\n";
    return 0;
}
