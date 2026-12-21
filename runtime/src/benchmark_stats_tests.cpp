// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/benchmark_stats.h"
#include "galaxy/strict_json.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool value, const char* label) {
    if (!value) throw std::runtime_error(label);
}

bool near(double a, double b, double tolerance = 1e-9) {
    return std::abs(a - b) <= tolerance;
}
}  // namespace

// The headline judges the game's own steps as well as the pictures (P-089): with interpolation the pictures keep
// coming at a high rate while the game's steps fall behind, and the pictures alone said "fits".
void verdict_tests() {
    namespace bench = galaxy::bench;
    bench::FrameStats pictures;
    pictures.frames = 1000u;
    pictures.low_1_fps = 140.0;
    bench::FrameStats steps;
    steps.frames = 600u;
    steps.low_1_fps = 59.5;
    check(std::string(bench::verdict_of(pictures, steps, false)) == "fits", "pictures and steps at 60: fits");
    steps.low_1_fps = 45.0;
    check(std::string(bench::verdict_of(pictures, steps, true)) == "cpu_bound",
          "interpolated pictures at 140 while the steps fall to 45: not fits, the processor's");
    check(std::string(bench::verdict_of(pictures, steps, false)) == "below_target", "not fits, not a thread's: below");
    steps.low_1_fps = 59.5;
    pictures.low_1_fps = 50.0;
    check(std::string(bench::verdict_of(pictures, steps, false)) == "below_target", "steps at 60, pictures below: below");
    steps.frames = 0u;
    check(std::string(bench::verdict_of(pictures, steps, false)) == "none", "no steps counted: none");
}

// The steps a verdict judges (step_spans): a step clock of fixed moments woken late and then early holds 60 (the
// Adreno 740 run of 12-06: steps at 60.000 a second, the slowest 1% between two at 17.4 ms, the game thread's worst
// 6 ms, said "cpu_bound"); steps that each take longer than a step do not.
void step_span_tests() {
    namespace bench = galaxy::bench;
    std::vector<double> woken;
    for (int i = 0; i < 3000; ++i) {
        // Every 50th step woken 1.4 ms late, the next as early: the moments do not move.
        woken.push_back(i % 50 == 0 ? 1000.0 / 60.0 + 1.4 : i % 50 == 1 ? 1000.0 / 60.0 - 1.4 : 1000.0 / 60.0);
    }
    check(bench::frame_stats(woken).low_1_fps < bench::kFitsLowFps, "step by step, the late wake-ups fall below 58");
    const std::vector<double> spans = bench::step_spans(woken);
    check(spans.size() == woken.size() - bench::kStepSpan + 1u, "a span ends at each step from the sixth");
    // A span that ends on the late step holds 1.4 / 6 ms more: 59.2 a second at the slow end.
    check(bench::frame_stats(spans).low_1_fps >= 59.0, "over spans, a late wake-up and the early one after it hold 60");
    const std::vector<double> slow(3000u, 18.0);
    check(bench::frame_stats(bench::step_spans(slow)).low_1_fps < bench::kFitsLowFps, "steps of 18 ms do not hold 60");
    std::vector<double> behind(woken);
    for (std::size_t i = 1000u; i < 1060u; ++i) behind[i] = 20.0;  // a second that cannot keep the rate
    check(bench::frame_stats(bench::step_spans(behind)).low_1_fps < bench::kFitsLowFps, "a second behind is seen");
    check(bench::step_spans(std::vector<double>(bench::kStepSpan - 1u, 16.0)).empty(), "fewer steps than a span: none");
    check(near(bench::step_spans(std::vector<double>{10.0, 20.0, 10.0, 20.0, 10.0, 20.0, 40.0}).back(),
               (20.0 + 10.0 + 20.0 + 10.0 + 20.0 + 40.0) / 6.0),
          "a span is its six steps' time per step");
}

// What holds the pictures: a rate they cannot pass, else the busiest part, and how far the name can be trusted.
void limiter_tests() {
    namespace bench = galaxy::bench;
    const auto steady = [](double hz) { return bench::frame_stats(std::vector<double>(1200u, 1000.0 / hz)); };
    const auto limits = [](double refresh, unsigned interval, double limit, bool game_paced, bool generated) {
        bench::RateLimits l;
        l.refresh_hz = refresh;
        l.vsync_interval = interval;
        l.frame_limit = limit;
        l.game_paced = game_paced;
        l.generated = generated;
        return l;
    };
    const auto is = [](const bench::Ceiling& c, const char* limiter, bool frame_limit) {
        return c.limiter != nullptr && std::string(c.limiter) == limiter && c.frame_limit == frame_limit;
    };
    // The player's own 60: theirs whether pictures are made between the game's steps or not.
    check(is(bench::ceiling_of(steady(60.0), limits(144.0, 0u, 60.0, false, true)), "waiting", true),
          "a 60 limit with interpolation is the player's limit, never the game's frames");
    check(is(bench::ceiling_of(steady(60.0), limits(144.0, 0u, 60.0, false, false)), "waiting", true),
          "a 60 limit without pictures between is the player's too");
    check(is(bench::ceiling_of(steady(120.0), limits(240.0, 0u, 120.0, false, true)), "waiting", true), "a 120 limit");
    check(is(bench::ceiling_of(steady(60.0), limits(144.0, 1u, 60.0, false, true)), "waiting", true),
          "a 60 limit under VSync on a faster display");
    // The 60 nobody chose.
    check(is(bench::ceiling_of(steady(60.0), limits(144.0, 0u, 0.0, false, false)), "game frames", false),
          "no limit and no pictures between: the game's own 60");
    check(is(bench::ceiling_of(steady(60.0), limits(240.0, 0u, 60.0, true, false)), "game frames", false),
          "the 60 that frame generation runs on is the game's");
    check(bench::ceiling_of(steady(60.0), limits(144.0, 0u, 0.0, false, true)).limiter == nullptr,
          "60 with pictures made between and no limit is no ceiling");
    // The display.
    check(is(bench::ceiling_of(steady(60.0), limits(60.0, 1u, 60.0, false, true)), "display", false), "VSync at 60 is the display's");
    check(is(bench::ceiling_of(steady(72.0), limits(144.0, 2u, 0.0, false, true)), "display", false), "every second refresh");
    check(is(bench::ceiling_of(steady(60.0), limits(60.0, 0u, 60.0, false, true)), "waiting", true),
          "the limit and the refresh alike without VSync: the limit");
    check(bench::ceiling_of(steady(97.0), limits(144.0, 1u, 120.0, false, true)).limiter == nullptr, "under every limit: none");
    check(bench::ceiling_of(bench::FrameStats{}, limits(60.0, 1u, 60.0, false, false)).limiter == nullptr, "no pictures: none");

    const bench::Ceiling open;
    const auto named = [&](double frame, double gpu, double render, double game) {
        return std::string(bench::limiter_of(frame, gpu, render, game, open));
    };
    check(named(10.0, 9.0, 4.0, 3.0) == "gpu" && named(10.0, 4.0, 9.0, 3.0) == "render thread" && named(10.0, 4.0, 3.0, 9.0) == "game thread",
          "the busiest part");
    check(named(10.0, 1.0, 1.0, 1.0) == "waiting", "nothing busy half the frame: waiting");
    check(named(10.0, -1.0, 9.0, 2.0) == "render thread", "no GPU times: the busiest of what is known");

    using Basis = bench::LimiterBasis;
    check(bench::limiter_basis("render thread", true, false) == Basis::Measured && bench::limiter_basis("render thread", false, false) == Basis::Estimated,
          "a thread named without the GPU's times is an estimate");
    check(bench::limiter_basis("waiting", false, false) == Basis::Undetermined, "nothing busy and no GPU times: not determined");
    check(bench::limiter_basis("waiting", false, true) == Basis::Measured && bench::limiter_basis("display", false, false) == Basis::Measured,
          "a rate that held is measured without GPU times");
    // The verdict's processor: a measured thread alone. A busier GPU may stand beside an estimate.
    check(bench::thread_bound("game thread", Basis::Measured) && bench::thread_bound("render thread", Basis::Measured), "a measured thread");
    check(!bench::thread_bound("render thread", Basis::Estimated) && !bench::thread_bound("gpu", Basis::Measured) &&
              !bench::thread_bound("waiting", Basis::Measured) && !bench::thread_bound("display", Basis::Measured),
          "an estimate, the GPU, a limit and the display are not the processor");
    // Steps that fall behind are told on their own, and name no cause.
    check(bench::simulation_of(steady(60.0)) == bench::Simulation::Holds && bench::simulation_of(steady(50.0)) == bench::Simulation::Behind &&
              bench::simulation_of(bench::FrameStats{}) == bench::Simulation::Unknown,
          "the game's steps judged apart");
    check(std::string(bench::verdict_of(steady(140.0), steady(50.0), bench::thread_bound("gpu", Basis::Measured))) == "below_target",
          "steps behind while the GPU is the limit: never called the processor's");
}

int main() {
    namespace bench = galaxy::bench;
    try {
        verdict_tests();
        limiter_tests();
        step_span_tests();
        {
            // 990 frames of 10 ms and 10 of 50 ms: 10.4 s in all.
            std::vector<double> frames(990u, 10.0);
            frames.insert(frames.begin() + 500, 10u, 50.0);
            const bench::FrameStats s = bench::frame_stats(frames);
            check(s.frames == 1000u && near(s.seconds, 10.4), "every frame counted");
            check(near(s.average_fps, 1000.0 / 10.4), "average FPS is frames over time, not the mean of per-frame FPS");
            check(near(s.average_ms, 10.4), "average frame time");
            check(near(s.p50_ms, 10.0) && near(s.p99_ms, 10.0) && near(s.p999_ms, 50.0) && near(s.worst_ms, 50.0),
                  "nearest-rank percentiles");
            check(near(s.low_10_fps, 100000.0 / 1400.0), "the 10% low: 10 frames of 50 ms and 90 of 10 ms");
            check(near(s.low_1_fps, 20.0), "the 1% low averages the slowest 10 frames (50 ms each)");
            check(near(s.low_01_fps, 20.0), "the 0.1% low takes the slowest frame");
            check(s.stutters == 10u, "frames over 25 ms are stutters");
        }
        {
            // The 1% low is the average time of the slowest 1%, not its slowest frame.
            std::vector<double> frames(198u, 5.0);
            frames.push_back(10.0);
            frames.push_back(30.0);
            const bench::FrameStats s = bench::frame_stats(frames);
            check(near(s.low_10_fps, 20000.0 / 130.0), "the slowest 20 of 200 frames: 30, 10 and 18 of 5 ms");
            check(near(s.low_1_fps, 2000.0 / 40.0), "the slowest two of 200 frames: 20 ms on average, 50 FPS");
            check(near(s.low_01_fps, 1000.0 / 30.0), "fewer than 1000 frames: the 0.1% low is the slowest frame");
            check(s.stutters == 1u && near(s.worst_ms, 30.0), "one stutter");
        }
        {
            const bench::FrameStats none = bench::frame_stats({});
            check(none.frames == 0u && none.average_fps == 0.0 && none.low_10_fps == 0.0 && none.low_1_fps == 0.0,
                  "no frames: all zero");
            const bench::FrameStats bad = bench::frame_stats({0.0, -3.0, NAN, INFINITY, 16.0});
            check(bad.frames == 1u && near(bad.average_fps, 62.5), "zero, negative and non-finite times are left out");
            check(bench::frame_stats({25.0}).stutters == 0u && bench::frame_stats({25.001}).stutters == 1u,
                  "a stutter is longer than 25 ms");
        }
        {
            check(bench::percentile({}, 0.5) == 0.0, "an empty list's percentile");
            const std::vector<double> sorted{1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
            check(bench::percentile(sorted, 0.0) == 1.0 && bench::percentile(sorted, 0.5) == 5.0 &&
                      bench::percentile(sorted, 0.95) == 10.0 && bench::percentile(sorted, 1.0) == 10.0 &&
                      bench::percentile(sorted, 2.0) == 10.0,
                  "percentile ranks");
            const bench::Spread s = bench::spread({3.0, 1.0, 2.0, -1.0, NAN});
            check(s.count == 3u && near(s.average, 2.0) && near(s.p99, 3.0) && near(s.worst, 3.0),
                  "a spread leaves out unknown values");
        }
        {
            bench::FrameFacts f;
            f.frame_ms = 40.0;
            f.gpu_ms = 35.0;
            f.pipelines = 1u;
            f.read_bytes = 4096u;
            check(bench::cause_of(f) == bench::Cause::Pipeline, "a pipeline built names the frame first");
            f.pipelines = 0u;
            check(bench::cause_of(f) == bench::Cause::DiscRead, "then a disc read");
            f.read_bytes = 0u;
            f.textures = 2u;
            check(bench::cause_of(f) == bench::Cause::Texture, "then a texture made");
            f.textures = 0u;
            check(bench::cause_of(f) == bench::Cause::Gpu, "then the busiest part");
            f.render_ms = 38.0;
            check(bench::cause_of(f) == bench::Cause::RenderThread, "the busiest of the three");
            f.game_ms = 39.0;
            check(bench::cause_of(f) == bench::Cause::GameThread, "the game thread");
            f.gpu_ms = f.render_ms = f.game_ms = 5.0;
            check(bench::cause_of(f) == bench::Cause::Waiting, "nothing took half the frame: waiting");
            f.gpu_ms = f.render_ms = f.game_ms = -1.0;
            check(bench::cause_of(f) == bench::Cause::Waiting, "nothing known: waiting");
            check(std::string(bench::cause_name(bench::Cause::DiscRead)) == "disc read", "cause names");
        }
        {
            std::vector<bench::FrameList> lists(3u);
            lists[0] = {0u, "CosmosGardenGalaxy", {16.67, 4.21, 0.0, 700.0, 0.004}};
            lists[1] = {1u, "AstroGalaxy", {}};
            lists[2] = {1u, "HeavenlyBeachGalaxy", std::vector<double>(5000u, 2.5)};
            const std::string bytes = bench::encode_frame_lists(lists);
            std::vector<bench::FrameList> back;
            check(bench::decode_frame_lists(bytes, back) && back.size() == 3u, "the frame lists read back");
            check(back[0].part == 0u && back[0].stage == "CosmosGardenGalaxy" && back[0].frame_ms.size() == 5u &&
                      near(back[0].frame_ms[0], 16.67, 1e-6) && near(back[0].frame_ms[1], 4.21, 1e-6) &&
                      back[0].frame_ms[2] == 0.0 && near(back[0].frame_ms[3], 655.35, 1e-6) && back[0].frame_ms[4] == 0.0,
                  "10 microsecond units, longer frames stored as 655.35 ms");
            check(back[1].frame_ms.empty() && back[2].frame_ms.size() == 5000u && back[2].part == 1u, "empty and long lists");
            check(bytes.size() == 12u + (2u + 18u + 4u + 10u) + (2u + 11u + 4u) + (2u + 19u + 4u + 10000u), "compact");
            for (std::size_t cut = 0; cut < bytes.size(); cut += 97u) {
                check(!bench::decode_frame_lists(std::string_view(bytes).substr(0, cut), back) && back.empty(),
                      "a cut file is refused whole");
            }
            check(!bench::decode_frame_lists(bytes + "x", back), "trailing bytes are refused");
            std::string other = bytes;
            other[0] = 'X';
            check(!bench::decode_frame_lists(other, back), "another file is refused");
            other = bytes;
            other[4] = 2;
            check(!bench::decode_frame_lists(other, back), "another version is refused");
            const std::vector<bench::FrameList> odd{{2u, "A", {1.0}}, {0u, std::string(300u, 'a'), {1.0}}, {0u, "a\nb", {1.0}}};
            check(bench::decode_frame_lists(bench::encode_frame_lists(odd), back) && back.empty(),
                  "lists that cannot be stored are left out");
        }
        {
            galaxy::json::Value v;
            check(galaxy::json::parse("{\"a\":[1,2.5,\"x\",null,true],\"b\":{\"c\":-3}}", v), "strict JSON reads");
            check(v.find("a") != nullptr && v.find("a")->items.size() == 5u && v.find("b")->find("c")->number == -3.0 &&
                      v.find("z") == nullptr && v.find("a")->find("x") == nullptr,
                  "members by name");
            check(!galaxy::json::parse("{\"a\":1,\"a\":2}", v) && !galaxy::json::parse("[1,]", v) &&
                      !galaxy::json::parse("\"\\n\"", v) && !galaxy::json::parse("1 2", v) &&
                      !galaxy::json::parse(std::string(20u, '[') + std::string(20u, ']'), v),
                  "duplicate keys, trailing commas, control characters, two values and deep nesting are refused");
        }
    } catch (const std::exception& failure) {
        std::cerr << "benchmark_stats: " << failure.what() << '\n';
        return 1;
    }
    std::cout << "benchmark_stats: all checks passed\n";
    return 0;
}
