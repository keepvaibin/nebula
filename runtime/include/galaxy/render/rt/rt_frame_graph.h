// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The tracer's frame: twelve passes on two queues (audit 05 section 13.10), the transient images they hand on, and the
// one placed heap those images share (audit 05 section 8).
//
// The async compute queue carries the frame's simulation and its structure refits: poses, the batched FFT of the water's
// spectrum, the fused ripple and wake step, the clipmap displacement, the caustic splats and the batched refits. Measured
// on an RTX 5090 (audit 05's probe), compute beside raster or shadow maps is 59-76% free and refits 89-99%; compute
// beside filters costs 15-17% more and beside rays 22-27% more. So those passes overlap Pass 2 (visibility and shadow
// maps) alone, never a ray pass and never the denoiser, and the graphics queue waits once on the compute queue's
// timeline fence (AsyncWait) before it builds the top-level structure that the refits feed. A device without an async
// queue runs the same passes on the graphics queue before the top-level build, each output waited for there.
//
// Graphics, in order: visibility, the wait, the top level, the baked-material surface, the jittered world cache, ReSTIR
// direct light, the unified path ray, the clear-tile multi-interface water walk, the volume, the 16-bit finish, then
// either Ray Reconstruction on the linear-HDR picture or the five 16-bit built-in filters (temporal, variance, three
// a-trous), then post. Never both denoisers in one frame.
//
// Transient images live from their first pass to their last. The heap plan gives each an offset in one heap such that
// two images whose lives overlap never share a byte; where an image takes memory another used earlier in the frame, an
// aliasing barrier ends the first and begins the second before the second's first pass. History images (read next
// frame) are never aliased: they keep memory of their own.

#include "galaxy/render/rt/rt_backend.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace galaxy::render::rt {

enum class FgQueue : std::uint8_t { Graphics, AsyncCompute };
enum class FgDenoiser : std::uint8_t { RayReconstruction, BuiltIn };

enum class FgPass : std::uint8_t {
    // Async compute (or the graphics queue's serial fallback), beside Visibility only.
    Pose,              // skinned and posed vertices (rt_pose.hlsl)
    WaterFft,          // the water spectrum's batched FFT (water_fft_batched.hlsl)
    RippleWake,        // the fused ripple and wake step (water_ripple_fused.hlsl)
    ClipmapDisplace,   // the clipmap rings' displacement (water_displace_clipmap.hlsl)
    CausticSplats,     // the caustic photon splats (water_caustics_splat.hlsl)
    BlasRefits,        // every moving structure refitted in one batch
    // Graphics.
    Visibility,        // Pass 2: the visibility buffer, motion, the first water surface, the shadow maps
    AsyncWait,         // the graphics queue waits on the compute queue's fence value of this frame
    Tlas,              // the top-level structure
    Surface,           // the baked-material surface pass (one map per material: no interpreter)
    WorldCache,        // the jittered world radiance cache's update and resolve
    RestirDirect,      // ReSTIR direct light: the sun and the binned emitters
    UnifiedPath,       // one path ray: diffuse and specular lobes, metal-in-metal bounce
    WaterWalk,         // the clear-tile multi-interface water and glass walk
    Volume,            // the light volume
    Finish16,          // the 16-bit finish: the traced light composed, linear HDR
    DlssRr,            // Ray Reconstruction (its guides and the evaluate call)
    DenoiseTemporal,   // built-in filter 1: reprojection, 7x7 clamp, history cut by changed light
    DenoiseVariance,   // built-in filter 2: the variance estimate
    DenoiseAtrous0,    // built-in filters 3-5: three a-trous passes, step 1, 2, 4 (radius follows the lobe)
    DenoiseAtrous1,
    DenoiseAtrous2,
    Post,              // exposure, bloom, tone map, sharpen, HUD
    Count,
};
inline constexpr std::size_t kFgPassCount = static_cast<std::size_t>(FgPass::Count);

struct FgPassInfo {
    const char* name = "";
    FgQueue queue = FgQueue::Graphics;  // where it runs with an async queue
    std::uint8_t timeline = 0u;         // its row in audit 05 section 13.10 (1-12)
    bool rays = false;                  // traces rays (never beside async compute)
    bool denoiser = false;              // a filter of the denoiser (never beside async compute)
    float budget_ms = 0.0f;             // 13.10's target, 2560x1440 traced, RTX 5090
};
[[nodiscard]] const FgPassInfo& fg_pass_info(FgPass pass) noexcept;

// One step of a queue's list. `beside` (async steps): the graphics step it overlaps. `fence`: AsyncWait's value, and
// the value the compute queue signals after its last step.
struct FgStep {
    FgPass pass = FgPass::Visibility;
    FgQueue queue = FgQueue::Graphics;
    std::uint32_t beside = ~0u;   // index into FgTimeline::graphics
    std::uint64_t fence = 0u;
};

struct FgTimeline {
    FgDenoiser denoiser = FgDenoiser::RayReconstruction;
    bool async = true;                 // an async compute queue carries the simulation
    std::uint64_t fence_signal = 0u;   // what the compute queue signals after its last step (0: serial)
    std::vector<FgStep> graphics;      // in submission order
    std::vector<FgStep> async_steps;   // in submission order on the compute queue
};

// Planted faults for the invariant tests (never set in the engine).
struct FgFaults {
    bool async_beside_denoiser = false;  // the water FFT moved beside the first denoiser filter
    bool async_beside_rays = false;      // the caustic splats moved beside the path ray
    bool drop_async_wait = false;        // no AsyncWait before the top level
    bool wait_after_tlas = false;        // the wait placed after the top-level build
    bool both_denoisers = false;         // the built-in filters still dispatched under Ray Reconstruction (R8)
    bool alias_overlap = false;          // the heap plan puts two images of overlapping lives at one offset
    bool drop_alias_barrier = false;     // an image reuses memory with no aliasing barrier
};

struct FgOptions {
    FgDenoiser denoiser = FgDenoiser::RayReconstruction;
    bool async = true;                  // the device has an async compute queue
    std::uint64_t frame_fence = 1u;     // the compute queue's fence value of this frame (rises by one a frame)
    FgFaults faults{};
};

[[nodiscard]] FgTimeline build_timeline(const FgOptions& options);

// The timeline's invariants, each a reason it is refused (empty: sound):
//   the graphics passes in 13.10's order; exactly one denoiser, Ray Reconstruction alone or the five built-in filters in
//   order; every async step beside Visibility only, never beside a ray pass or a filter; the compute queue's steps in
//   their dependency order (poses and water before the refits); one AsyncWait, after Visibility and before Tlas, for the
//   value the compute queue signals; serial (no async queue): the six passes on the graphics queue between Visibility
//   and Tlas, no wait and no fence.
[[nodiscard]] std::vector<std::string> validate_timeline(const FgTimeline& timeline);

// ---- Transient images and the heap they share.

enum class FgScale : std::uint8_t { Full, Half, Froxel };
struct FgImage {
    const char* name = "";
    ImageFormat format = ImageFormat::Rgba16f;
    FgScale scale = FgScale::Full;
    FgPass first = FgPass::Visibility;  // written first
    FgPass last = FgPass::Visibility;   // read last
    bool history = false;               // read again next frame: memory of its own, never aliased
    bool rr_only = false;               // made only under Ray Reconstruction
    bool builtin_only = false;          // made only under the built-in denoiser
};
// The frame's images (traced resolution), in the order the passes make them.
[[nodiscard]] const std::vector<FgImage>& fg_images() noexcept;

// The bytes an image takes and the alignment its offset needs in a heap (Backend::image_footprint on a device).
struct FgFootprint {
    std::uint64_t bytes = 0u;
    std::uint64_t alignment = 0u;
};
using FgFootprintOf = std::function<FgFootprint(ImageFormat, std::uint32_t width, std::uint32_t height, std::uint32_t depth)>;
// The portable estimate both APIs meet or beat for UAV textures: texel bytes rounded up to 64 KiB, aligned to 64 KiB.
[[nodiscard]] FgFootprint fg_estimated_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height,
                                                 std::uint32_t depth) noexcept;
[[nodiscard]] std::uint32_t fg_texel_bytes(ImageFormat format) noexcept;
// The image's size at traced `width` x `height` (froxels: rt_walk.h kRtFroxels).
void fg_image_extent(const FgImage& image, std::uint32_t width, std::uint32_t height, std::uint32_t& w, std::uint32_t& h,
                     std::uint32_t& depth) noexcept;

inline constexpr std::uint32_t kFgNotPlaced = ~0u;
struct FgPlacement {
    std::uint32_t image = 0u;       // index into fg_images()
    std::uint32_t first = 0u;       // its life, in FgTimeline::graphics steps (inclusive)
    std::uint32_t last = 0u;
    std::uint64_t offset = 0u;      // in the heap (history: kFgNotPlaced's row in `own` instead)
    std::uint64_t bytes = 0u;
    std::uint64_t alignment = 0u;
};
// Before graphics step `step`, `after` takes memory `before` held earlier in the frame.
struct FgAliasBarrier {
    std::uint32_t step = 0u;
    std::uint32_t before = 0u;  // index into fg_images()
    std::uint32_t after = 0u;
};
struct FgHeapPlan {
    std::uint64_t heap_bytes = 0u;            // the one placed heap
    std::vector<FgPlacement> placed;          // the transients in it
    std::vector<FgPlacement> own;             // the history images, committed each on its own
    std::vector<FgAliasBarrier> barriers;     // in step order
    std::uint64_t committed_bytes = 0u;       // what the same images take committed one by one (the old way)
    std::uint64_t own_bytes = 0u;             // the history images' memory
    [[nodiscard]] std::uint64_t total_bytes() const noexcept { return heap_bytes + own_bytes; }
    [[nodiscard]] std::uint64_t saved_bytes() const noexcept { return committed_bytes - total_bytes(); }
};

// The packing over lives the caller names (the walk's own images: core/rt_walk.cpp): each placement's `image` the
// caller's index, `first` and `last` its own step numbers, `bytes` and `alignment` its footprint (offset ignored).
// `own` is kept apart (committed each on its own). Offsets by size, largest first, each at the lowest aligned offset
// that overlaps no placed image whose life meets its own; an aliasing barrier before each image's first step from the
// image that held its memory last (this frame's, or the previous frame's last holder at the frame's start).
[[nodiscard]] FgHeapPlan pack_transient_heap(std::vector<FgPlacement> transients, std::vector<FgPlacement> own,
                                             const FgFaults& faults = {});
// A packing's invariants on its own (empty: sound): every placed image inside the heap and aligned; no two whose lives
// meet share a byte; every image whose memory another holds too has an aliasing barrier at its first step.
[[nodiscard]] std::vector<std::string> validate_packing(const FgHeapPlan& plan);
// Each image of the timeline's denoiser placed: lives from the graphics steps of its first and last pass; offsets by
// size, largest first, each at the lowest aligned offset that overlaps no placed image whose life meets its own.
[[nodiscard]] FgHeapPlan plan_transient_heap(const FgTimeline& timeline, std::uint32_t width, std::uint32_t height,
                                             const FgFootprintOf& footprint = fg_estimated_footprint,
                                             const FgFaults& faults = {});
// The plan's invariants (empty: sound): every placed image inside the heap and aligned; no two placed images whose lives
// meet share a byte; every image that takes memory another held earlier has an aliasing barrier from it before its first
// step, and no barrier names images whose memory or order says otherwise; no history image in the heap; the denoiser's
// images only under that denoiser.
[[nodiscard]] std::vector<std::string> validate_heap_plan(const FgHeapPlan& plan, const FgTimeline& timeline,
                                                          std::uint32_t width, std::uint32_t height,
                                                          const FgFootprintOf& footprint = fg_estimated_footprint);

// The plan made real on a back end: one heap, each transient a placed image at its offset, each history image its own;
// `images` by fg_images() index (kNoImage: not made under this denoiser). `begin_step` issues the aliasing barriers due
// before graphics step `step`.
class FgTransientHeap {
public:
    FgTransientHeap() = default;
    FgTransientHeap(const FgTransientHeap&) = delete;
    FgTransientHeap& operator=(const FgTransientHeap&) = delete;
    ~FgTransientHeap() = default;

    // False (and nothing kept) when the device refuses the heap or an image.
    [[nodiscard]] bool make(Backend& backend, const FgHeapPlan& plan, std::uint32_t width, std::uint32_t height);
    void free(Backend& backend) noexcept;
    void begin_step(Backend& backend, std::uint32_t step) const;
    [[nodiscard]] std::uint32_t image(std::size_t index) const noexcept {
        return index < images_.size() ? images_[index] : kNoImage;
    }
    [[nodiscard]] std::uint32_t heap() const noexcept { return heap_; }

private:
    std::uint32_t heap_ = kNoHeap;
    std::vector<std::uint32_t> images_;
    std::vector<FgAliasBarrier> barriers_;
};

}  // namespace galaxy::render::rt
