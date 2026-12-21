// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// benchmark_live.h: the run panel's line and bars from pictures, clocks and GPU read-backs at known times.
#include "galaxy/benchmark_live.h"

#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>

namespace {
namespace bench = galaxy::bench;
using bench::LiveBucket;

int s_failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++s_failures;
    }
}
bool near(double a, double b, double by = 0.01) { return std::fabs(a - b) <= by; }
double at(const bench::LiveSample& sample, LiveBucket bucket) { return sample.bucket_ms[static_cast<std::size_t>(bucket)]; }

constexpr std::uint64_t kMs = 1'000'000u;
constexpr const char* kPasses[] = {"scene", "ao trace", "bloom", "present", "a pass of tomorrow"};

// Pictures `step_ms` apart from `from` to `to`, each with 2 ms of the game's thread, 3 of the renderer's and half of one
// of audio (the clocks in tenths of a microsecond), and a GPU frame: 5 ms of scene (1.5 of them traced), 1 of effects,
// 0.5 of output.
void run(bench::LiveTimes& times, std::uint64_t from, std::uint64_t to, std::uint64_t step, std::int64_t& clock) {
    for (std::uint64_t ns = from; ns <= to; ns += step) {
        times.picture(ns);
        if (times.clocks_due(ns)) times.clocks(ns, clock * 2, clock * 3, clock / 2);
        clock += 10'000;  // one millisecond
        const double ms[] = {5.0, 0.75, 0.25, 0.3, 0.2};
        times.gpu_frame(kPasses, ms, std::size(ms));
        times.tracer_frame(1.5);
    }
}
}  // namespace

int main() {
    static_assert(bench::live_bucket("scene") == LiveBucket::Scene && bench::live_bucket("resolve") == LiveBucket::Scene);
    static_assert(bench::live_bucket("ao denoise") == LiveBucket::Effects && bench::live_bucket("upscale") == LiveBucket::Effects);
    static_assert(bench::live_bucket("present") == LiveBucket::Output && bench::live_bucket("?") == LiveBucket::Output);

    {
        const bench::LiveTimes none;
        const bench::LiveSample sample = none.read(10'000u * kMs, 100.0);
        for (const float ms : sample.frame_ms) expect(ms == 0.0f, "no picture: no line");
        for (const float ms : sample.bucket_ms) expect(ms < 0.0f, "no picture: nothing known");
    }

    // 100 pictures a second for three seconds.
    bench::LiveTimes times;
    std::int64_t clock = 0;
    const std::uint64_t start = 50'000u * kMs, end = start + 3'000u * kMs;
    run(times, start, end, 10u * kMs, clock);
    bench::LiveSample sample = times.read(end, 100.0);
    for (std::size_t i = 0u; i < bench::kLiveColumns; ++i) {
        expect(near(sample.frame_ms[i], 10.0), "a steady rate is a flat line: " + std::to_string(i) + " " + std::to_string(sample.frame_ms[i]));
    }
    expect(near(at(sample, LiveBucket::GameThread), 2.0), "the game thread's time a picture " + std::to_string(at(sample, LiveBucket::GameThread)));
    expect(near(at(sample, LiveBucket::RenderThread), 3.0), "the render thread's");
    expect(near(at(sample, LiveBucket::Audio), 0.5), "the mixing thread's");
    expect(near(at(sample, LiveBucket::Scene), 3.5), "the scene without its tracing " + std::to_string(at(sample, LiveBucket::Scene)));
    expect(near(at(sample, LiveBucket::RayTracing), 1.5), "the tracing");
    expect(near(at(sample, LiveBucket::Effects), 1.0), "the effects");
    expect(near(at(sample, LiveBucket::Output), 0.5), "the output, with a pass no one named yet");

    // The clocks' unit not known yet: the graphics card's bars alone.
    sample = times.read(end, 0.0);
    expect(at(sample, LiveBucket::GameThread) < 0.0 && at(sample, LiveBucket::Scene) > 0.0, "no unit: no processor bars");

    // One frame of 100 ms, then the steady rate again: as wide as it was long, as high, and it moves left as time goes.
    run(times, end + 100u * kMs, end + 500u * kMs, 10u * kMs, clock);
    sample = times.read(end + 500u * kMs, 100.0);
    std::size_t slow = 0u, last = 0u;
    for (std::size_t i = 0u; i < bench::kLiveColumns; ++i) {
        if (sample.frame_ms[i] > 50.0f) {
            expect(near(sample.frame_ms[i], 100.0), "the slow frame's height");
            ++slow;
            last = i;
        }
    }
    expect(slow == 5u, "the slow frame is as wide as it was long: " + std::to_string(slow));
    const std::size_t pieces = static_cast<std::size_t>(400u * kMs / bench::kLiveColumnNs);
    expect(last + pieces == bench::kLiveColumns, "it stands where it happened " + std::to_string(last));
    const bench::LiveSample later = times.read(end + 550u * kMs, 100.0);
    expect(later.frame_ms[last - 2u] > 50.0f && later.frame_ms[last - 1u] < 50.0f, "it moves left");
    expect(later.frame_ms[bench::kLiveColumns - 1u] == 0.0f, "nothing shown since: the line ends");

    // The pictures stop: the bars do not stay up.
    const bench::LiveSample stalled = times.read(end + 3'000u * kMs, 100.0);
    for (const float ms : stalled.bucket_ms) expect(ms < 0.0f, "a stall: nothing known");

    // The bars follow within their half second, and a burst a thousand a second costs no more clocks than 32 a second.
    std::uint64_t now = end + 4'000u * kMs;
    unsigned reads = 0u;
    for (unsigned i = 0u; i < 1000u; ++i, now += kMs) {
        times.picture(now);
        if (times.clocks_due(now)) {
            ++reads;
            times.clocks(now, clock * 2, clock * 3, clock / 2);
        }
        clock += 1'000;
    }
    expect(reads >= 31u && reads <= 33u, "clocks read 32 times a second: " + std::to_string(reads));
    sample = times.read(now, 100.0);
    expect(near(at(sample, LiveBucket::GameThread), 0.2, 0.002), "the new time within half a second");
    expect(at(sample, LiveBucket::Scene) < 0.0, "no read-back in it: not known");

    // A thread whose clock is not known.
    bench::LiveTimes partly;
    for (std::uint64_t ns = kMs * 1000u; ns < kMs * 2000u; ns += kMs * 40u) {
        partly.picture(ns);
        partly.clocks(ns, -1, static_cast<std::int64_t>(ns), -1);
    }
    sample = partly.read(kMs * 2000u, 1.0);
    expect(at(sample, LiveBucket::GameThread) < 0.0 && near(at(sample, LiveBucket::RenderThread), 40.0), "each thread on its own");

    times.clear();
    expect(times.read(now, 100.0).frame_ms[bench::kLiveColumns - 1u] == 0.0f, "a new run starts empty");

    if (s_failures == 0) std::printf("benchmark live: all passed\n");
    return s_failures == 0 ? 0 : 1;
}
