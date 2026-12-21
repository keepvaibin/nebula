// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What the benchmark's run panel draws of the last moments while a run goes on: the frame times as a line and where the
// time goes, the processor's parts beside the graphics card's. The render thread notes each picture, the GPU's read-backs
// as they come; the panel reads it every step. Kept apart from the run so it is tested on its own
// (benchmark_live_tests.cpp). Not for several threads at once: benchmark.cpp holds one lock round it.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace galaxy::bench {

// The line: the last kLiveColumns pieces of kLiveColumnNs, each the longest frame that was on screen in it.
inline constexpr std::size_t kLiveColumns = 96u;
inline constexpr std::uint64_t kLiveColumnNs = 25'000'000u;  // 2.4 seconds in all
// The bars: over this long at least.
inline constexpr std::uint64_t kLiveBarsNs = 500'000'000u;

// Where a frame's time goes: the processor's threads, then the graphics card's work.
enum class LiveBucket : unsigned { GameThread, RenderThread, Audio, Scene, RayTracing, Effects, Output, Count };
inline constexpr std::size_t kLiveBuckets = static_cast<std::size_t>(LiveBucket::Count);
inline constexpr std::size_t kLiveCpuBuckets = 3u;  // the first of them are the processor's

// The bucket of a renderer's GPU pass (the names gpu_pass_label.h knows). The ray tracer's time lies inside "scene" and
// is told apart (LiveTimes::tracer_frame).
[[nodiscard]] constexpr LiveBucket live_bucket(std::string_view pass) noexcept {
    if (pass == "scene" || pass == "resolve" || pass == "uploads") return LiveBucket::Scene;
    if (pass == "bloom" || pass == "scene aa" || pass == "scene ao" || pass.substr(0u, 3u) == "ao " || pass == "upscale" ||
        pass == "camera") {
        return LiveBucket::Effects;
    }
    return LiveBucket::Output;  // the copies, the present, and a pass no one has named yet
}

struct LiveSample {
    // Oldest first, the newest whole piece last; 0: no frame was shown then.
    std::array<float, kLiveColumns> frame_ms{};
    // Milliseconds for each shown picture; below 0: not known.
    std::array<float, kLiveBuckets> bucket_ms{-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f};
};

class LiveTimes {
public:
    void clear() noexcept { *this = LiveTimes{}; }

    // Whether a picture at `ns` is due a note of the threads' clocks with it (reading them costs a system call each).
    [[nodiscard]] bool clocks_due(std::uint64_t ns) const noexcept {
        return marks_ == 0u || ns >= mark(0u).ns + kMarkNs;
    }
    // A new picture on screen at `ns`.
    void picture(std::uint64_t ns) noexcept {
        if (last_ns_ != 0u && ns > last_ns_) {
            const float ms = static_cast<float>(static_cast<double>(ns - last_ns_) / 1e6);
            // Every piece the frame was on screen in: a long one shows as long as it took, not as a spike.
            const std::uint64_t to = ns / kLiveColumnNs;
            std::uint64_t from = last_ns_ / kLiveColumnNs;
            if (to - from >= kLiveColumns) from = to - kLiveColumns + 1u;
            for (std::uint64_t at = from; at <= to; ++at) {
                Column& column = columns_[at % columns_.size()];
                if (column.at != at) column = {at, 0.0f};
                column.ms = std::max(column.ms, ms);
            }
        }
        last_ns_ = std::max(last_ns_, ns);
        ++now_.pictures;
    }
    // The threads' processor clocks at that picture, in their own units (< 0: not known).
    void clocks(std::uint64_t ns, std::int64_t game, std::int64_t render, std::int64_t audio) noexcept {
        now_.ns = ns;
        now_.cpu = {game, render, audio};
        ring_[marks_++ % ring_.size()] = now_;
    }
    // One frame's GPU passes, as read back.
    void gpu_frame(const char* const* names, const double* ms, std::size_t count) noexcept {
        for (std::size_t i = 0u; i < count; ++i) {
            if (ms[i] > 0.0 && std::isfinite(ms[i])) now_.gpu_ms[static_cast<std::size_t>(live_bucket(names[i]))] += ms[i];
        }
        ++now_.gpu_frames;
    }
    // One frame's ray tracing, the whole of it, as read back.
    void tracer_frame(double ms) noexcept {
        if (ms > 0.0 && std::isfinite(ms)) now_.gpu_ms[static_cast<std::size_t>(LiveBucket::RayTracing)] += ms;
    }

    // `unit_ns`: nanoseconds in one unit of the threads' clocks (0: not known yet).
    [[nodiscard]] LiveSample read(std::uint64_t now_ns, double unit_ns) const noexcept {
        LiveSample out;
        const std::uint64_t newest = now_ns / kLiveColumnNs;  // still filling: the line ends at the one before it
        for (std::size_t i = 0u; i < kLiveColumns; ++i) {
            const std::uint64_t back = kLiveColumns - i;
            if (newest < back) continue;
            const Column& column = columns_[(newest - back) % columns_.size()];
            if (column.at == newest - back) out.frame_ms[i] = column.ms;
        }
        if (marks_ < 2u) return out;
        // From the newest mark back to the first one far enough before it.
        const Mark& to = mark(0u);
        if (now_ns > to.ns + kLiveBarsNs * 2u) return out;  // nothing shown for a second: what it held is not now
        std::size_t back = 1u;
        while (back + 1u < std::min(marks_, ring_.size()) && to.ns - mark(back).ns < kLiveBarsNs) ++back;
        const Mark& from = mark(back);
        if (to.pictures > from.pictures && unit_ns > 0.0) {
            const double pictures = static_cast<double>(to.pictures - from.pictures);
            for (std::size_t i = 0u; i < kLiveCpuBuckets; ++i) {
                if (from.cpu[i] >= 0 && to.cpu[i] >= from.cpu[i]) {
                    out.bucket_ms[i] = static_cast<float>(static_cast<double>(to.cpu[i] - from.cpu[i]) * unit_ns / 1e6 / pictures);
                }
            }
        }
        if (to.gpu_frames > from.gpu_frames) {
            const double frames = static_cast<double>(to.gpu_frames - from.gpu_frames);
            for (std::size_t i = kLiveCpuBuckets; i < kLiveBuckets; ++i) {
                out.bucket_ms[i] = static_cast<float>((to.gpu_ms[i] - from.gpu_ms[i]) / frames);
            }
            float& scene = out.bucket_ms[static_cast<std::size_t>(LiveBucket::Scene)];
            float& tracing = out.bucket_ms[static_cast<std::size_t>(LiveBucket::RayTracing)];
            tracing = std::min(tracing, scene);
            scene -= tracing;
        }
        return out;
    }

private:
    static constexpr std::uint64_t kMarkNs = 31'250'000u;  // 32 notes a second
    struct Column {
        std::uint64_t at = 0u;
        float ms = 0.0f;
    };
    // The sums so far, as they stood at one picture.
    struct Mark {
        std::uint64_t ns = 0u, pictures = 0u, gpu_frames = 0u;
        std::array<std::int64_t, kLiveCpuBuckets> cpu{-1, -1, -1};
        std::array<double, kLiveBuckets> gpu_ms{};
    };
    // The mark `back` before the newest.
    [[nodiscard]] const Mark& mark(std::size_t back) const noexcept { return ring_[(marks_ - 1u - back) % ring_.size()]; }

    std::array<Column, kLiveColumns * 2u> columns_{};
    std::array<Mark, 24u> ring_{};
    std::size_t marks_ = 0u;
    Mark now_;
    std::uint64_t last_ns_ = 0u;
};

}  // namespace galaxy::bench
