// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests of the GPU's time by pass (gpu_pass_times.h, P-022), the one copy every renderer uses: the billing of each
// interval between two timestamps, of spans that overlap (gpu_pass_times_spans.h, Metal's command buffers and encoders),
// the settings page's running averages and their clearing, the logs' window, the benchmark's hook, and the frame
// table's buckets for the tracer's passes.
#include "galaxy/render/gpu_pass_times.h"
#include "gpu_pass_times_spans.h"

#include "galaxy/benchmark.h"
#include "galaxy/render_api.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace galaxy::render;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

bool near(double a, double b) {
    return std::fabs(a - b) < 1e-6;
}

void test_billing() {
    // Scene from 0 to 10, bloom from 10 to 14, the scene again (a scope's end) from 14 to 20, present 20 to 21.
    const std::uint64_t ticks[] = {0u, 10u, 14u, 20u, 21u};
    const GpuPass marks[] = {GpuPass::Scene, GpuPass::Bloom, GpuPass::Scene, GpuPass::Present};
    const GpuPassMs ms = gpu_pass_ms(ticks, marks, 4u, 0.5);
    check(near(ms[static_cast<std::size_t>(GpuPass::Scene)], 8.0), "an interval goes to the pass that began at its start");
    check(near(ms[static_cast<std::size_t>(GpuPass::Bloom)], 2.0), "a scope's interval is its own");
    check(near(ms[static_cast<std::size_t>(GpuPass::Present)], 0.5), "the last interval ends at the last timestamp");
    check(near(ms[static_cast<std::size_t>(GpuPass::Resolve)], 0.0), "a pass not marked has no time");

    // A counter that went back (a reset) skips its interval; a mark of Count bills nothing.
    const std::uint64_t back[] = {100u, 90u, 95u, 99u};
    const GpuPass marks2[] = {GpuPass::Scene, GpuPass::Count, GpuPass::Bloom};
    const GpuPassMs ms2 = gpu_pass_ms(back, marks2, 3u, 1.0);
    check(near(ms2[static_cast<std::size_t>(GpuPass::Scene)], 0.0), "an interval that goes backwards is skipped");
    check(near(ms2[static_cast<std::size_t>(GpuPass::Bloom)], 4.0), "the interval after a skipped one is billed");
    double sum = 0.0;
    for (double v : ms2) sum += v;
    check(near(sum, 4.0), "a mark of Count bills nothing");
    check(gpu_pass_ms(back, marks2, 0u, 1.0) == GpuPassMs{}, "no intervals, no time");
}

void test_timestamp_wrap() {
    // A 36-bit counter (Vulkan's least timestampValidBits) that wraps between two marks: the interval is whole.
    constexpr std::uint64_t top = (std::uint64_t{1} << 36u) - 1u;
    check(timestamp_ticks(top - 9u, 20u, 36u) == std::optional<std::uint64_t>{30u},
          "an interval across the wrap is whole");
    check(timestamp_ticks(5u, 5u, 36u) == std::optional<std::uint64_t>{0u}, "two marks at once: no ticks");
    check(!timestamp_ticks(100u, 90u, 36u).has_value(), "a counter that goes back gives no interval");
    check(!timestamp_ticks(100u, 90u).has_value() && timestamp_ticks(90u, 100u) == std::optional<std::uint64_t>{10u},
          "a 64-bit counter: forward is the difference, backward none");
    // A frame's passes across the wrap, billed as the plain counter would have billed them.
    const std::uint64_t ticks[] = {top - 3u, 6u, 16u};
    const GpuPass marks[] = {GpuPass::Scene, GpuPass::Present};
    const GpuPassMs ms = gpu_pass_ms(ticks, marks, 2u, 1.0, 36u);
    check(near(ms[static_cast<std::size_t>(GpuPass::Scene)], 10.0) && near(ms[static_cast<std::size_t>(GpuPass::Present)], 10.0),
          "the passes of a frame across the counter's wrap keep their time");
}

double sum_of(const std::vector<double>& values) {
    double sum = 0.0;
    for (const double v : values) sum += v;
    return sum;
}

void test_overlapping_spans() {
    // A traced frame on Metal as Apple M6 timed it: the scene's buffer (the tracer inside) from 0 to 145 ms; the post
    // buffers the GPU took up at 5 ms while they waited on it, each ending after it; the present's last.
    const std::vector<TimedSpan> frame = {{0.0, 145.0}, {5.0, 145.4}, {5.1, 145.9}, {5.2, 146.3}, {5.3, 146.5}, {5.4, 147.0}};
    double raw = 0.0;
    for (const TimedSpan& span : frame) raw += span.end - span.begin;
    check(raw > 5.0 * 145.0, "the spans as given add up to five frames (the fault this billing removes)");
    const std::vector<double> billed = exclusive_spans(frame);
    check(billed.size() == frame.size(), "a time for each span, in their order");
    check(sum_of(billed) <= 147.0 + 1e-9, "the billed spans add up to at most the first begin to the last end");
    check(near(sum_of(billed), 147.0), "and to their union: no time is lost");
    check(near(billed[0], 145.0), "the time two spans share goes to the one given first (the work still running)");
    check(near(billed[1], 0.4) && near(billed[2], 0.5) && near(billed[3], 0.4) && near(billed[4], 0.2) && near(billed[5], 0.5),
          "a span that started while earlier work ran is billed only what it ran alone");
    for (std::size_t i = 0; i < frame.size(); ++i) {
        check(billed[i] >= 0.0 && billed[i] <= frame[i].end - frame[i].begin + 1e-9, "no span is billed more than its own length");
    }

    // Spans apart are billed whole; one wholly inside an earlier one nothing; one that began before the earlier one
    // (a buffer submitted first but started later) keeps its leading part.
    const std::vector<double> apart = exclusive_spans(std::vector<TimedSpan>{{0.0, 2.0}, {3.0, 4.5}});
    check(near(apart[0], 2.0) && near(apart[1], 1.5), "spans that do not meet are each billed whole");
    const std::vector<double> nested = exclusive_spans(std::vector<TimedSpan>{{0.0, 10.0}, {2.0, 3.0}});
    check(near(nested[0], 10.0) && near(nested[1], 0.0), "a later span inside an earlier one is billed nothing");
    const std::vector<double> leading = exclusive_spans(std::vector<TimedSpan>{{4.0, 10.0}, {1.0, 6.0}});
    check(near(leading[0], 6.0) && near(leading[1], 3.0), "a later span's time before the earlier one began is its own");
    const std::vector<double> swapped = exclusive_spans(std::vector<TimedSpan>{{1.0, 6.0}, {4.0, 10.0}});
    check(near(swapped[0], 5.0) && near(swapped[1], 4.0), "the order given decides who is billed the shared time");

    // A span that ends before it begins, or is not finite, has no time and takes none from the others.
    const double nan = std::nan("");
    const std::vector<double> bad = exclusive_spans(std::vector<TimedSpan>{{5.0, 1.0}, {nan, 3.0}, {0.0, 2.0}, {1.0, 1.0}});
    check(bad[0] == 0.0 && bad[1] == 0.0 && near(bad[2], 2.0) && bad[3] == 0.0, "a span that is not whole is left out");
    check(exclusive_spans(std::vector<TimedSpan>{}).empty(), "no spans, no times");

    // The page's passes from such a frame, billed as RendererMtl::read_timed bills them: their sum is never over the
    // frame's GPU time (end - start).
    const GpuPass passes[] = {GpuPass::Scene, GpuPass::Bloom, GpuPass::Camera, GpuPass::FramePass, GpuPass::DisplayCopy, GpuPass::Present};
    GpuPassMs ms{};
    for (std::size_t i = 0; i < billed.size(); ++i) ms[static_cast<std::size_t>(passes[i])] += billed[i];
    double pass_sum = 0.0;
    for (const double v : ms) pass_sum += v;
    check(pass_sum <= 147.0 + 1e-9 && near(ms[static_cast<std::size_t>(GpuPass::Present)], 0.5),
          "the passes add up to at most the frame's GPU time");
}

void test_tracer_buckets() {
    // Every pass the tracer times has a bucket (core/rt_walk.h kRtNodes): the variance passes of two filters since
    // replaced were missing, and every traced frame's table was refused for them.
    const char* const tracer[] = {"denoise-preblur", "denoise-gradient", "denoise-confidence", "denoise-temporal", "denoise-blur", "denoise-postblur", "clear", "transmit",
                                  "transmit-raw", "reflect-out-raw", "apply-raw",
                                  "sun-clear", "sun-soft-1", "sun-soft-2", "surface-clear", "primary-vis-clear", "clear-time",
                                  // transmit's and clear's further dispatches, timed apart (core/rt_walk.h kRtTimedExtraNames)
                                  "transmit-glass", "transmit-fall", "clear-glass", "clear-fall"};
    for (const char* name : tracer) {
        check(frame_bucket(name) != FrameBucket::Count, name);
    }
    check(frame_bucket("denoise-preblur") == FrameBucket::Denoise && frame_bucket("denoise-postblur") == FrameBucket::Denoise,
          "the denoiser's passes are its bucket's");
    check(frame_bucket("no-such-pass") == FrameBucket::Count, "a name no table lists has no bucket");
}

void test_names() {
    for (std::size_t pass = 0u; pass < kGpuPassCount; ++pass) {
        check(kGpuPassPageNames[pass] != nullptr && kGpuPassLogNames[pass] != nullptr, "every pass has both names");
        check(std::strchr(kGpuPassLogNames[pass], ' ') == nullptr, "a log name has no space");
    }
    check(std::strcmp(kGpuPassPageNames[static_cast<std::size_t>(GpuPass::FramePass)], "frame read") == 0, "the page's name");
    check(std::strcmp(kGpuPassLogNames[static_cast<std::size_t>(GpuPass::FramePass)], "frame-read") == 0, "the log's name");
}

GpuPassMs frame(double scene, double bloom) {
    GpuPassMs ms{};
    ms[static_cast<std::size_t>(GpuPass::Scene)] = scene;
    ms[static_cast<std::size_t>(GpuPass::Bloom)] = bloom;
    return ms;
}

void test_averages() {
    GpuPassTimes times;
    GpuPassTime out[kGpuPassCount]{};
    check(times.page_times(out, kGpuPassCount) == 0u, "no frame, no time on the page");
    check(times.begin_frame(true) && times.timed(), "a frame asked to time is timed");
    times.add_frame(frame(4.0, 0.0), true);
    check(times.page_times(out, kGpuPassCount) == 1u && std::strcmp(out[0].name, "scene") == 0 && near(out[0].ms, 4.0),
          "the first frame is taken as it is, and only the passes that ran are listed");
    times.add_frame(frame(14.0, 2.0), true);
    check(times.page_times(out, kGpuPassCount) == 2u && near(out[0].ms, 5.0) && near(out[1].ms, 2.0),
          "each later frame moves the average a tenth of the way; a pass's first frame is its own");
    times.add_frame(frame(5.0, 0.0), true);
    check(times.page_times(out, kGpuPassCount) == 2u && near(out[1].ms, 2.0), "a frame without the pass leaves its average");
    check(times.page_times(out, 1u) == 1u, "at most the capacity asked");

    check(!times.begin_frame(false) && !times.timed(), "a frame not asked to time is not");
    check(times.page_times(out, kGpuPassCount) == 0u, "timing turned off clears the page");
    times.begin_frame(true);
    times.add_frame(frame(1.0, 0.0), true);
    check(times.page_times(out, kGpuPassCount) == 1u && near(out[0].ms, 1.0), "timing again starts the average afresh");
}

void test_window() {
    GpuPassTimes times;
    check(times.take_window_field().empty() && times.take_window_list().empty(), "no frame timed: nothing to log");
    times.begin_frame(true);
    times.add_frame(frame(2.0, 1.0), true);
    times.add_frame(frame(4.0, 0.0), false);
    check(times.window_frames() == 2u, "the window counts the timed frames");
    const std::string field = times.take_window_field();
    check(field == " gpu-pass-ms=scene:3.000,bloom:0.500", "the present statistics' field: ms a timed frame, the passes that ran");
    check(times.window_frames() == 0u && times.take_window_field().empty(), "taking the window starts it again");
    times.add_frame(frame(1.0, 0.0), true);
    check(times.take_window_list() == " scene=1.000", "the list form");
}

const char* const* g_names = nullptr;
std::size_t g_count = 0u;
double g_scene = -1.0;
bool g_game = false;

void hook(const char* const* names, const double* ms, std::size_t count, bool game_frame) {
    g_names = names;
    g_count = count;
    g_scene = ms[static_cast<std::size_t>(GpuPass::Scene)];
    g_game = game_frame;
}

void test_benchmark_hook() {
    galaxy::bench::g_gpu_frame_hook.store(hook, std::memory_order_release);
    GpuPassTimes times;
    times.begin_frame(true);
    times.add_frame(frame(3.0, 0.0), false);
    check(g_names == kGpuPassPageNames && g_count == kGpuPassCount && near(g_scene, 3.0) && !g_game,
          "the benchmark sees each frame's passes by the page's names, and whether it was a game step's");
    galaxy::bench::g_gpu_frame_hook.store(nullptr, std::memory_order_release);
}

void test_frame_time() {
    FrameGpuTime time;
    check(time.scene_ema_ms() == 0.0 && time.generated_ema_ms() == 0.0, "no frame, no time");
    time.add(10.0, true, false);
    check(near(time.scene_ema_ms(), 10.0) && time.generated_ema_ms() == 0.0, "the first scene frame is taken as it is");
    time.add(20.0, true, false);
    check(near(time.scene_ema_ms(), 11.0), "a scene frame moves the scene's average a tenth of the way");
    time.add(5.0, false, false);
    check(near(time.scene_ema_ms(), 11.0), "a frame without the scene leaves the scene's average");
    time.add(4.0, false, true);
    time.add(8.0, true, true);
    check(near(time.generated_ema_ms(), 4.4) && near(time.scene_ema_ms(), 10.7),
          "a generated frame moves its own average, and the scene's when it drew the scene");
    double total = 0.0;
    std::uint64_t samples = 0u;
    time.take_generated(total, samples);
    check(near(total, 12.0) && samples == 2u, "the generated frames' total and count");
    time.take_generated(total, samples);
    check(total == 0.0 && samples == 0u, "taken, the total starts again");
    time.reset_generated_ema();
    time.add(6.0, false, true);
    check(near(time.generated_ema_ms(), 6.0), "after a reset the next generated frame is taken as it is");
    time.reset_scene_ema();
    check(time.scene_ema_ms() == 0.0 && near(time.generated_ema_ms(), 6.0), "the scene's reset leaves the generated average");
}

}  // namespace

int main() {
    test_billing();
    test_timestamp_wrap();
    test_overlapping_spans();
    test_tracer_buckets();
    test_names();
    test_averages();
    test_window();
    test_benchmark_hook();
    test_frame_time();
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    std::printf("gpu pass times: all passed\n");
    return 0;
}
