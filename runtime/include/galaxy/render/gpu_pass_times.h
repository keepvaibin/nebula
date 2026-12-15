// SPDX-License-Identifier: GPL-3.0-only
// The GPU's time by pass, one way for every renderer (P-022): the passes they mark, the time each frame's marks give
// each pass, the settings page's running averages, the logs' window and the benchmark's hook. A renderer keeps only
// its API's part: where it marks and how it reads its timestamps back.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::render {

struct GpuPassTime;

// The passes a renderer can mark; each marks those it has. Count is no pass: a mark of it ends the one before.
enum class GpuPass : std::uint8_t {
    Scene, Resolve, FramePass, DisplayCopy, Bloom, SceneAa, SceneAo, Upscale, Present, Camera,
    AoDistance, AoOcclusion, AoDenoise, AoUpsample, AoApply,
    Uploads,  // texture uploads ahead of the frame (Metal times them in a command buffer of their own)
    Poses,    // the compose pass (compose_rows.hlsl): the rows of the blocks it makes
    Count
};
inline constexpr std::size_t kGpuPassCount = static_cast<std::size_t>(GpuPass::Count);

// The settings page's names ("frame read") and the logs' ("frame-read"), by pass.
extern const char* const kGpuPassPageNames[kGpuPassCount];
extern const char* const kGpuPassLogNames[kGpuPassCount];

using GpuPassMs = std::array<double, kGpuPassCount>;

// The ticks from one GPU timestamp to a later one, where the counter holds `valid_bits` bits (Vulkan's
// timestampValidBits, 36 to 64 with the bits above zero; 64 on Direct3D and Metal): an interval across the counter's
// wrap is whole. None for one that goes backwards (a reset), which reads as more than half of the counter.
[[nodiscard]] constexpr std::optional<std::uint64_t> timestamp_ticks(std::uint64_t first, std::uint64_t last,
                                                                     unsigned valid_bits = 64u) noexcept {
    const std::uint64_t mask = valid_bits >= 64u ? ~std::uint64_t{0} : (std::uint64_t{1} << valid_bits) - 1u;
    const std::uint64_t ticks = (last - first) & mask;
    if (ticks > mask / 2u) {
        return std::nullopt;
    }
    return ticks;
}

// One frame's time by pass from its marks: interval i, from ticks[i] to ticks[i + 1], is the work that fills it, so it
// goes to marks[i], the pass that began at its first timestamp (a scope's end marks the outer pass, so work after it is
// the outer pass's). `ticks` holds interval_count + 1 timestamps of a counter of `valid_bits` bits (timestamp_ticks);
// an interval that goes backwards is skipped, and a mark of Count bills nothing.
GpuPassMs gpu_pass_ms(const std::uint64_t* ticks, const GpuPass* marks, unsigned interval_count, double ms_per_tick,
                      unsigned valid_bits = 64u) noexcept;

// One pass's stretch of a GPU's clock, from its first work to its last.
struct GpuStretch {
    double begin = 0.0, end = 0.0;
    std::size_t pass = 0u;  // the caller's number
};
// The time of passes that run beside each other: an Apple GPU draws one pass while it sorts the next one's triangles, and
// starts a frame before it ends the last. Their stretches, added up, count the shared time once for each pass: a frame of
// 64 ms told 378 ms of passes. Each pass is given the time from the end of the work that ended before it (or its own
// beginning, when later) to its own end, so all of them add up to the time the GPU worked and no more. `until`: the end of
// the work before these on the same clock; returns it moved past them. `give(pass, time)`. `ran` is left in order of end.
template <typename Give>
double give_own_times(std::span<GpuStretch> ran, double until, Give&& give) {
    std::stable_sort(ran.begin(), ran.end(), [](const GpuStretch& a, const GpuStretch& b) { return a.end < b.end; });
    for (const GpuStretch& one : ran) {
        if (const double own = one.end - std::max(one.begin, until); own > 0.0) {
            give(one.pass, own);
        }
        until = std::max(until, one.end);
    }
    return until;
}

// The frame's twelve buckets (audit 05 section 13.10): what the raster's passes above, the tracer's passes
// (core/rt_walk.h kRtNodes) and the frame graph's (rt/rt_frame_graph.h) are added up into, so that one table covers the
// whole frame whichever of them drew it. In the frame's order.
enum class FrameBucket : std::uint8_t {
    AsyncSimulation,  // poses, water (spectrum, ripples, displacement), caustics, structure refits
    Visibility,       // the scene's raster: the visibility buffer, motion, the first water surface, the shadow maps
    TopLevel,         // the top-level structure
    Surface,          // the surfaces of what is visible, from baked materials
    WorldCache,       // the world radiance cache's update and resolve
    DirectLight,      // the sun and the emitters (ReSTIR)
    Paths,            // the path ray: sky, bounce light and reflections
    Water,            // the water and glass walk
    Volume,           // the light volume
    Finish,           // the traced light composed
    Denoise,          // Ray Reconstruction, or the built-in filters, and the upscaler
    Post,             // exposure, bloom, tone map, sharpen, the HUD, the present's copy
    Count
};
inline constexpr std::size_t kFrameBucketCount = static_cast<std::size_t>(FrameBucket::Count);

// The buckets' keys in a result file ("async_simulation") and their names in a summary ("Async simulation").
extern const char* const kFrameBucketKeys[kFrameBucketCount];
extern const char* const kFrameBucketNames[kFrameBucketCount];

// The bucket of a pass by its name: the page's and the logs' names of GpuPass, the tracer's and the frame graph's. A
// name no table lists is Count: the caller reports it, never adds it to a bucket it might not belong to.
[[nodiscard]] FrameBucket frame_bucket(std::string_view pass) noexcept;

// One pass's milliseconds a frame.
struct PassMs {
    std::string_view name;
    double ms = 0.0;
};

// A frame's time by bucket. The tracer records inside one of the raster's passes, whose time therefore holds the
// tracer's: `walk_ms` is taken out of that pass (`holder`) before the tracer's own passes are added, so that nothing is
// counted twice and nothing is lost.
struct FrameTable {
    std::array<double, kFrameBucketCount> ms{};
    std::array<bool, kFrameBucketCount> ran{};  // a pass of the bucket was timed
    double frame_ms = 0.0;                      // the graphics queue's frame: the raster's passes as they were given
    double async_ms = 0.0;                      // passes given as the compute queue's, in no frame_ms
    double untimed_ms = 0.0;                    // the tracer's walk less its passes: work between them (barriers, builds)
    bool traced = false;
    std::vector<std::string> unnamed;           // passes no bucket takes (frame_bucket), with no time added
};
[[nodiscard]] FrameTable frame_table(std::span<const PassMs> raster, std::span<const PassMs> tracer, double walk_ms,
                                     std::string_view holder, std::span<const PassMs> compute = {});

// Why a table is refused; empty: it is whole.
//   a pass no bucket takes;
//   a bucket `needed` names that no timed pass reached (a pass that lost its timer reads as free);
//   the buckets and untimed_ms not adding up to frame_ms and async_ms within kFrameTableSlackMs or 1%;
//   the tracer's passes taking longer than the walk that held them, or the walk longer than its holder.
inline constexpr double kFrameTableSlackMs = 0.02;
using FrameBucketSet = std::uint32_t;  // a bit a bucket
[[nodiscard]] constexpr FrameBucketSet bucket_bit(FrameBucket bucket) noexcept {
    return FrameBucketSet{1u} << static_cast<unsigned>(bucket);
}
// What a frame must have timed: a traced one the whole chain (water only where `water`), a raster one its scene and post.
[[nodiscard]] FrameBucketSet needed_buckets(bool traced, bool water) noexcept;
[[nodiscard]] std::vector<std::string> check_frame_table(const FrameTable& table, FrameBucketSet needed);

// Work on a GPU queue, in milliseconds on one clock both queues share.
struct GpuSpan {
    double begin_ms = 0.0, end_ms = 0.0;
    bool compute = false;  // the async compute queue's
};
// What the compute queue hid: `hidden_ms` of its work ran while the graphics queue worked, `exposed_ms` while that was
// idle (it made the frame longer). efficiency = hidden / async, 0 to 1; 0 with no async work. It says how much ran side
// by side, not what that cost the graphics queue: compute beside rays overlaps wholly and still makes the frame longer
// (audit 05 section 13.10), which only the same frame timed without the queue shows.
struct AsyncOverlap {
    double graphics_ms = 0.0, async_ms = 0.0, hidden_ms = 0.0, exposed_ms = 0.0;
    double frame_ms = 0.0;  // the two together: the time either worked
    double efficiency = 0.0;
};
// Spans in any order; one that ends before it begins, or that is not finite, is left out.
[[nodiscard]] AsyncOverlap async_overlap(std::span<const GpuSpan> spans);

class GpuPassTimes {
public:
    // Whether the frame about to begin times its passes (the diagnostics' gpu-passes or the settings page). Timing
    // turned off clears the page's averages, so the page shows none until it times again.
    bool begin_frame(bool timed) noexcept;
    [[nodiscard]] bool timed() const noexcept { return timed_; }

    // A timed frame's passes, read back once its fence passed (render thread): each pass the frame ran moves its page
    // average a tenth of the way (the first is taken as it is), the window adds them, and the benchmark sees them.
    // `game_frame`: the frame drew the scene for a game step (not an in-between picture, not a frame without the scene).
    void add_frame(const GpuPassMs& frame_ms, bool game_frame) noexcept;

    // The page's averages, the passes with one (any thread).
    std::size_t page_times(GpuPassTime* out, std::size_t capacity) const noexcept;

    // The window's milliseconds a timed frame for each pass that ran in it, then the window starts again; "" when no
    // frame was timed. As a list, " <log name>=<ms>" each; as the present statistics' field,
    // " gpu-pass-ms=<log name>:<ms>,...".
    std::string take_window_list();
    std::string take_window_field();
    [[nodiscard]] unsigned window_frames() const noexcept { return window_frames_; }

private:
    std::string take_window(bool field);

    std::array<std::atomic<float>, kGpuPassCount> average_{};
    GpuPassMs window_{};
    unsigned window_frames_ = 0u;
    bool timed_ = false;
};

// A frame's whole GPU time, billed once its fence passed (render thread; ledger P-022, part 4: one copy for the four
// renderers): the smoothed time of the frames that drew the scene (the dynamic resolution governor's measure) and of
// the frames that presented a generated picture (the interpolation's budget), each moved a tenth of the way by a frame
// (the first taken as it is), and the generated frames' total since take_generated (the benchmark's).
class FrameGpuTime {
public:
    void add(double gpu_ms, bool scene_drawn, bool generated) noexcept;
    [[nodiscard]] double scene_ema_ms() const noexcept { return scene_ema_ms_; }
    [[nodiscard]] double generated_ema_ms() const noexcept { return generated_ema_ms_; }
    // The scene's measure starts again (the renderer shut down: a new device is measured afresh).
    void reset_scene_ema() noexcept { scene_ema_ms_ = 0.0; }
    // The generated frames' measure starts again (a hold of the temporal upscaler lifted: they are measured again,
    // not by the cost that held it).
    void reset_generated_ema() noexcept { generated_ema_ms_ = 0.0; }
    // The generated frames' milliseconds and count since the last call.
    void take_generated(double& total_ms, std::uint64_t& samples) noexcept;

private:
    double scene_ema_ms_ = 0.0;
    double generated_ema_ms_ = 0.0;
    double generated_ms_ = 0.0;
    std::uint64_t generated_samples_ = 0u;
};

}  // namespace galaxy::render
