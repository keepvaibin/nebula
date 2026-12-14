// SPDX-License-Identifier: GPL-3.0-only
// The tracer's twelve-pass frame on two queues and the transient heap its images share (rt_frame_graph.h).
#include "galaxy/render/rt/rt_frame_graph.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace galaxy::render::rt {

namespace {

using P = FgPass;

// By FgPass. Budgets: audit 05 section 13.10 (2560x1440 traced, High, RTX 5090): row 1 (0.03) over its three passes,
// row 3 (0.10) over the displacement, the splats, the refits and the top level; rows 1-10 sum to the worst scene's
// 2.96; the built-in filters' 0.45 ms over five passes; Ray Reconstruction's measured 3.05 ms at 4K Quality.
constexpr FgPassInfo kInfo[kFgPassCount] = {
    {"pose", FgQueue::AsyncCompute, 1u, false, false, 0.01f},
    {"water-fft", FgQueue::AsyncCompute, 1u, false, false, 0.01f},
    {"ripple-wake", FgQueue::AsyncCompute, 1u, false, false, 0.01f},
    {"clipmap-displace", FgQueue::AsyncCompute, 3u, false, false, 0.01f},
    {"caustic-splats", FgQueue::AsyncCompute, 3u, false, false, 0.01f},
    {"blas-refits", FgQueue::AsyncCompute, 3u, false, false, 0.04f},
    {"visibility", FgQueue::Graphics, 2u, false, false, 0.12f},
    {"async-wait", FgQueue::Graphics, 3u, false, false, 0.0f},
    {"tlas", FgQueue::Graphics, 3u, false, false, 0.04f},
    {"surface", FgQueue::Graphics, 4u, false, false, 0.25f},
    {"world-cache", FgQueue::Graphics, 5u, true, false, 0.15f},
    {"restir-direct", FgQueue::Graphics, 6u, true, false, 0.45f},
    {"unified-path", FgQueue::Graphics, 7u, true, false, 0.80f},
    {"water-walk", FgQueue::Graphics, 8u, true, false, 0.95f},
    {"volume", FgQueue::Graphics, 9u, true, false, 0.05f},
    {"finish-16", FgQueue::Graphics, 10u, false, false, 0.06f},
    {"dlss-rr", FgQueue::Graphics, 11u, false, true, 3.05f},
    {"denoise-temporal", FgQueue::Graphics, 11u, false, true, 0.09f},
    {"denoise-variance", FgQueue::Graphics, 11u, false, true, 0.09f},
    {"denoise-atrous-1", FgQueue::Graphics, 11u, false, true, 0.09f},
    {"denoise-atrous-2", FgQueue::Graphics, 11u, false, true, 0.09f},
    {"denoise-atrous-4", FgQueue::Graphics, 11u, false, true, 0.09f},
    {"post", FgQueue::Graphics, 12u, false, false, 0.35f},
};

// The compute queue's passes in their dependency order: the poses and the water's spectrum and ripples before the
// displacement and the splats that read them, every vertex written before the one batch of refits.
constexpr FgPass kAsync[] = {P::Pose, P::WaterFft, P::RippleWake, P::ClipmapDisplace, P::CausticSplats, P::BlasRefits};
constexpr FgPass kTraced[] = {P::Surface, P::WorldCache, P::RestirDirect, P::UnifiedPath, P::WaterWalk, P::Volume, P::Finish16};
constexpr FgPass kBuiltIn[] = {P::DenoiseTemporal, P::DenoiseVariance, P::DenoiseAtrous0, P::DenoiseAtrous1, P::DenoiseAtrous2};

bool is_builtin(FgPass pass) noexcept {
    return std::find(std::begin(kBuiltIn), std::end(kBuiltIn), pass) != std::end(kBuiltIn);
}

// The graphics passes the timeline should hold, in order.
std::vector<FgPass> expected_graphics(FgDenoiser denoiser, bool async) {
    std::vector<FgPass> out{P::Visibility};
    if (async) {
        out.push_back(P::AsyncWait);
    } else {
        out.insert(out.end(), std::begin(kAsync), std::end(kAsync));
    }
    out.push_back(P::Tlas);
    out.insert(out.end(), std::begin(kTraced), std::end(kTraced));
    if (denoiser == FgDenoiser::RayReconstruction) {
        out.push_back(P::DlssRr);
    } else {
        out.insert(out.end(), std::begin(kBuiltIn), std::end(kBuiltIn));
    }
    out.push_back(P::Post);
    return out;
}

std::uint32_t index_of(const std::vector<FgStep>& steps, FgPass pass) noexcept {
    for (std::uint32_t i = 0; i < steps.size(); ++i) {
        if (steps[i].pass == pass) {
            return i;
        }
    }
    return ~0u;
}

std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) noexcept {
    return alignment == 0u ? value : (value + alignment - 1u) / alignment * alignment;
}

// Froxels: core/rt_walk.h kRtFroxels (the light volume's 96 x 54 x 48).
constexpr std::uint32_t kFroxels[3] = {96u, 54u, 48u};

}  // namespace

const FgPassInfo& fg_pass_info(FgPass pass) noexcept {
    const auto i = static_cast<std::size_t>(pass);
    return kInfo[i < kFgPassCount ? i : 0u];
}

FgTimeline build_timeline(const FgOptions& options) {
    FgTimeline t;
    t.denoiser = options.denoiser;
    t.async = options.async;
    const FgFaults& f = options.faults;
    for (const FgPass pass : expected_graphics(options.denoiser, options.async)) {
        if (pass == P::AsyncWait && f.drop_async_wait) {
            continue;
        }
        FgStep step{pass, FgQueue::Graphics, ~0u, pass == P::AsyncWait ? options.frame_fence : 0u};
        t.graphics.push_back(step);
        if (pass == P::DlssRr && f.both_denoisers) {
            for (const FgPass filter : kBuiltIn) {
                t.graphics.push_back({filter, FgQueue::Graphics, ~0u, 0u});
            }
        }
    }
    if (f.wait_after_tlas) {
        const std::uint32_t wait = index_of(t.graphics, P::AsyncWait), tlas = index_of(t.graphics, P::Tlas);
        if (wait != ~0u && tlas != ~0u) {
            std::swap(t.graphics[wait], t.graphics[tlas]);
        }
    }
    if (options.async) {
        const std::uint32_t visibility = index_of(t.graphics, P::Visibility);
        for (const FgPass pass : kAsync) {
            FgStep step{pass, FgQueue::AsyncCompute, visibility, 0u};
            if (pass == P::WaterFft && f.async_beside_denoiser) {
                const std::uint32_t rr = index_of(t.graphics, P::DlssRr);
                step.beside = rr != ~0u ? rr : index_of(t.graphics, P::DenoiseTemporal);
            }
            if (pass == P::CausticSplats && f.async_beside_rays) {
                step.beside = index_of(t.graphics, P::UnifiedPath);
            }
            t.async_steps.push_back(step);
        }
        t.fence_signal = options.frame_fence;
        t.async_steps.back().fence = options.frame_fence;
    }
    return t;
}

std::vector<std::string> validate_timeline(const FgTimeline& t) {
    std::vector<std::string> why;
    const auto say = [&](std::string reason) { why.push_back(std::move(reason)); };
    const std::vector<FgPass> expected = expected_graphics(t.denoiser, t.async);
    if (t.graphics.size() != expected.size()) {
        say("the graphics queue holds " + std::to_string(t.graphics.size()) + " steps, not the " + std::to_string(expected.size()) +
            " of 13.10's order");
    }
    for (std::size_t i = 0; i < std::min(expected.size(), t.graphics.size()); ++i) {
        if (t.graphics[i].pass != expected[i]) {
            say(std::string("graphics step ") + std::to_string(i) + " is " + fg_pass_info(t.graphics[i].pass).name + ", not " +
                fg_pass_info(expected[i]).name);
            break;
        }
        if (t.graphics[i].queue != FgQueue::Graphics) {
            say(std::string(fg_pass_info(t.graphics[i].pass).name) + " is listed on the graphics queue as another queue's");
        }
    }
    // One denoiser.
    std::uint32_t rr = 0u, filters = 0u;
    for (const FgStep& s : t.graphics) {
        rr += s.pass == P::DlssRr ? 1u : 0u;
        filters += is_builtin(s.pass) ? 1u : 0u;
    }
    if (t.denoiser == FgDenoiser::RayReconstruction && (rr != 1u || filters != 0u)) {
        say("Ray Reconstruction runs with the built-in filters still dispatched (R8), or not once");
    }
    if (t.denoiser == FgDenoiser::BuiltIn) {
        const std::uint32_t first = index_of(t.graphics, P::DenoiseTemporal);
        bool in_order = rr == 0u && filters == std::size(kBuiltIn) && first != ~0u && first + std::size(kBuiltIn) <= t.graphics.size();
        for (std::size_t k = 0; in_order && k < std::size(kBuiltIn); ++k) {
            in_order = t.graphics[first + k].pass == kBuiltIn[k];
        }
        if (!in_order) {
            say("the built-in denoiser is not its five 16-bit filters in order (temporal, variance, three a-trous) alone");
        }
    }
    const std::uint32_t visibility = index_of(t.graphics, P::Visibility), tlas = index_of(t.graphics, P::Tlas);
    const std::uint32_t wait = index_of(t.graphics, P::AsyncWait);
    if (tlas == ~0u) {
        say("no top-level build");
    }
    for (std::uint32_t i = 0; i < t.graphics.size(); ++i) {
        if (fg_pass_info(t.graphics[i].pass).rays && (tlas == ~0u || i < tlas)) {
            say(std::string(fg_pass_info(t.graphics[i].pass).name) + " traces before the top level is built");
        }
    }
    if (t.async) {
        std::uint32_t waits = 0u;
        for (const FgStep& s : t.graphics) {
            waits += s.pass == P::AsyncWait ? 1u : 0u;
        }
        if (waits != 1u || wait == ~0u) {
            say("the graphics queue does not wait once on the compute queue (AsyncWait) before the top level");
        } else {
            if (tlas != ~0u && wait > tlas) {
                say("AsyncWait comes after the top-level build: the refits are not waited for");
            }
            if (visibility != ~0u && wait < visibility) {
                say("AsyncWait comes before Pass 2: nothing overlaps the compute queue");
            }
            if (t.graphics[wait].fence != t.fence_signal || t.fence_signal == 0u) {
                say("AsyncWait waits for fence value " + std::to_string(t.graphics[wait].fence) + ", the compute queue signals " +
                    std::to_string(t.fence_signal));
            }
        }
        if (t.async_steps.size() != std::size(kAsync)) {
            say("the compute queue holds " + std::to_string(t.async_steps.size()) + " steps, not the six of the simulation");
        }
        for (std::size_t k = 0; k < t.async_steps.size(); ++k) {
            const FgStep& s = t.async_steps[k];
            const char* name = fg_pass_info(s.pass).name;
            if (k < std::size(kAsync) && s.pass != kAsync[k]) {
                say(std::string("compute step ") + std::to_string(k) + " is " + name + ", out of dependency order");
            }
            if (s.queue != FgQueue::AsyncCompute) {
                say(std::string(name) + " is listed on the compute queue as the graphics queue's");
            }
            if (s.beside >= t.graphics.size()) {
                say(std::string(name) + " overlaps no graphics step");
                continue;
            }
            const FgPass beside = t.graphics[s.beside].pass;
            if (fg_pass_info(beside).denoiser) {
                say(std::string(name) + " runs beside the denoiser (" + fg_pass_info(beside).name + "): compute there costs 15-17% more");
            } else if (fg_pass_info(beside).rays) {
                say(std::string(name) + " runs beside a ray pass (" + fg_pass_info(beside).name + "): compute there costs 22-27% more");
            } else if (beside != P::Visibility) {
                say(std::string(name) + " runs beside " + fg_pass_info(beside).name + ", not Pass 2");
            }
            if (wait != ~0u && s.beside > wait) {
                say(std::string(name) + " runs after the graphics queue's wait for it");
            }
        }
        if (!t.async_steps.empty() && t.async_steps.back().fence != t.fence_signal) {
            say("the compute queue's last step does not signal the frame's fence value");
        }
    } else {
        if (!t.async_steps.empty() || wait != ~0u || t.fence_signal != 0u) {
            say("a frame without an async queue still waits on or signals one");
        }
        for (const FgPass pass : kAsync) {
            const std::uint32_t at = index_of(t.graphics, pass);
            if (at == ~0u || at < visibility || at > tlas) {
                say(std::string(fg_pass_info(pass).name) + " is not on the graphics queue between Pass 2 and the top level");
            }
        }
    }
    return why;
}

// ---- Images.

const std::vector<FgImage>& fg_images() noexcept {
    using F = ImageFormat;
    using S = FgScale;
    static const std::vector<FgImage> images = {
        // Pass 2.
        {"Nebula RT Item Map", F::Rg32ui, S::Full, P::Visibility, P::Finish16},
        {"Nebula RT Motion", F::Rg16f, S::Full, P::Visibility, P::Post},
        {"Nebula RT Water Vis", F::R32ui, S::Full, P::Visibility, P::WaterWalk},
        // The surface (one baked map per material).
        {"Nebula RT Normal", F::Rgba16f, S::Full, P::Surface, P::DenoiseAtrous2},
        {"Nebula RT Material", F::Rgba8, S::Full, P::Surface, P::Finish16},
        {"Nebula RT Base", F::Rgba16f, S::Full, P::Surface, P::DenoiseAtrous2},
        // Direct light, the path ray, the water walk, the volume.
        {"Nebula RT Direct Diffuse", F::Rgba16f, S::Full, P::RestirDirect, P::Finish16},
        {"Nebula RT Direct Specular", F::Rgba16f, S::Full, P::RestirDirect, P::Finish16},
        {"Nebula RT Path Diffuse", F::Rgba16f, S::Full, P::UnifiedPath, P::Finish16},
        {"Nebula RT Path Specular", F::Rgba16f, S::Full, P::UnifiedPath, P::Finish16},
        {"Nebula RT Hit Distance", F::R16f, S::Full, P::UnifiedPath, P::DenoiseAtrous2},
        {"Nebula RT Clear", F::Rgba16f, S::Full, P::WaterWalk, P::Finish16},
        {"Nebula RT Clear Guide", F::Rgba16f, S::Full, P::WaterWalk, P::DenoiseAtrous2},
        {"Nebula RT Scatter", F::Rgba16f, S::Froxel, P::Volume, P::Finish16},
        // The finish: linear HDR, before any tone curve (R1).
        {"Nebula RT Lit", F::Rgba16f, S::Full, P::Finish16, P::Post},
        // Ray Reconstruction's guides (16-bit linear albedos: R6), written by its guide pass.
        {"Nebula RT Guide Diffuse Albedo", F::Rgba16f, S::Full, P::DlssRr, P::DlssRr, false, true, false},
        {"Nebula RT Guide Specular Albedo", F::Rgba16f, S::Full, P::DlssRr, P::DlssRr, false, true, false},
        {"Nebula RT Guide Normal Roughness", F::Rgba16f, S::Full, P::DlssRr, P::DlssRr, false, true, false},
        {"Nebula RT Guide Specular Motion", F::Rg16f, S::Full, P::DlssRr, P::DlssRr, false, true, false},
        {"Nebula RT Guide Reactive", F::R8, S::Full, P::DlssRr, P::DlssRr, false, true, false},
        // The built-in filters' working images.
        {"Nebula RT Temporal Diffuse", F::Rgba16f, S::Full, P::DenoiseTemporal, P::DenoiseAtrous0, false, false, true},
        {"Nebula RT Temporal Specular", F::Rgba16f, S::Full, P::DenoiseTemporal, P::DenoiseAtrous0, false, false, true},
        {"Nebula RT Variance", F::R16f, S::Full, P::DenoiseVariance, P::DenoiseAtrous2, false, false, true},
        {"Nebula RT Atrous A", F::Rgba16f, S::Full, P::DenoiseAtrous0, P::DenoiseAtrous1, false, false, true},
        {"Nebula RT Atrous B", F::Rgba16f, S::Full, P::DenoiseAtrous1, P::DenoiseAtrous2, false, false, true},
        {"Nebula RT Denoised", F::Rgba16f, S::Full, P::DenoiseAtrous2, P::Post, false, false, true},
        // History (read next frame): memory of its own. ReSTIR's reservoirs and the guide its reuse reprojects by; the
        // built-in denoiser's four (audit 05 section 9.4): diffuse, specular, moments, the surface it was made on.
        {"Nebula RT Reservoirs", F::Rgba16f, S::Full, P::RestirDirect, P::RestirDirect, true},
        {"Nebula RT Guide History", F::Rgba16f, S::Full, P::Surface, P::RestirDirect, true},
        {"Nebula RT Diffuse History", F::Rgba16f, S::Full, P::DenoiseTemporal, P::DenoiseAtrous0, true, false, true},
        {"Nebula RT Specular History", F::Rgba16f, S::Full, P::DenoiseTemporal, P::DenoiseAtrous0, true, false, true},
        {"Nebula RT Moments History", F::Rgba16f, S::Full, P::DenoiseTemporal, P::DenoiseVariance, true, false, true},
        {"Nebula RT Surface History", F::Rgba16f, S::Full, P::DenoiseTemporal, P::DenoiseTemporal, true, false, true},
    };
    return images;
}

std::uint32_t fg_texel_bytes(ImageFormat format) noexcept {
    switch (format) {
    case ImageFormat::R8: return 1u;
    case ImageFormat::R16f:
    case ImageFormat::R16ui: return 2u;
    case ImageFormat::Rgba8:
    case ImageFormat::Rg16f:
    case ImageFormat::Rgb10a2:
    case ImageFormat::R32ui: return 4u;
    case ImageFormat::Rgba16f:
    case ImageFormat::Rg32ui:
    case ImageFormat::Rg32f: return 8u;
    case ImageFormat::Rgba32f:
    case ImageFormat::Rgba32ui: return 16u;
    }
    return 4u;
}

FgFootprint fg_estimated_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) noexcept {
    constexpr std::uint64_t kPlacement = 65536u;  // D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT; Vulkan's is at most this
    const std::uint64_t bytes = std::uint64_t{fg_texel_bytes(format)} * width * height * (depth > 1u ? depth : 1u);
    return {align_up(bytes, kPlacement), kPlacement};
}

void fg_image_extent(const FgImage& image, std::uint32_t width, std::uint32_t height, std::uint32_t& w, std::uint32_t& h,
                     std::uint32_t& depth) noexcept {
    switch (image.scale) {
    case FgScale::Full: w = width, h = height, depth = 1u; break;
    case FgScale::Half: w = (width + 1u) / 2u, h = (height + 1u) / 2u, depth = 1u; break;
    case FgScale::Froxel: w = kFroxels[0], h = kFroxels[1], depth = kFroxels[2]; break;
    }
}

namespace {

bool image_in(const FgImage& image, FgDenoiser denoiser) noexcept {
    return !(image.rr_only && denoiser != FgDenoiser::RayReconstruction) && !(image.builtin_only && denoiser != FgDenoiser::BuiltIn);
}

// The step an image's pass runs at; a denoiser's filter absent under this denoiser: the timeline's last denoiser step.
std::uint32_t step_of(const FgTimeline& t, FgPass pass) noexcept {
    const std::uint32_t at = index_of(t.graphics, pass);
    if (at != ~0u || !fg_pass_info(pass).denoiser) {
        return at;
    }
    std::uint32_t last = ~0u;
    for (std::uint32_t i = 0; i < t.graphics.size(); ++i) {
        if (fg_pass_info(t.graphics[i].pass).denoiser) {
            last = i;
        }
    }
    return last;
}

bool lives_meet(const FgPlacement& a, const FgPlacement& b) noexcept { return !(a.last < b.first || b.last < a.first); }
bool bytes_meet(const FgPlacement& a, const FgPlacement& b) noexcept {
    return a.offset < b.offset + b.bytes && b.offset < a.offset + a.bytes;
}

// The image that held `p`'s memory last before it: the latest-ending overlapping image that ends before p begins; when
// p is the first this frame, the latest-ending overlapping image of all (the previous frame's last).
std::uint32_t memory_before(const std::vector<FgPlacement>& placed, const FgPlacement& p) noexcept {
    std::uint32_t best = ~0u, best_any = ~0u;
    std::uint32_t best_last = 0u, best_any_last = 0u;
    for (const FgPlacement& q : placed) {
        if (q.image == p.image || !bytes_meet(p, q)) {
            continue;
        }
        if (q.last < p.first && (best == ~0u || q.last >= best_last)) {
            best = q.image, best_last = q.last;
        }
        if (best_any == ~0u || q.last >= best_any_last) {
            best_any = q.image, best_any_last = q.last;
        }
    }
    return best != ~0u ? best : best_any;
}

}  // namespace

FgHeapPlan pack_transient_heap(std::vector<FgPlacement> transients, std::vector<FgPlacement> own, const FgFaults& faults) {
    FgHeapPlan plan;
    for (const FgPlacement& p : transients) {
        plan.committed_bytes += align_up(p.bytes, p.alignment);
    }
    for (const FgPlacement& p : own) {
        plan.committed_bytes += align_up(p.bytes, p.alignment);
        plan.own_bytes += align_up(p.bytes, p.alignment);
    }
    plan.own = std::move(own);
    // Largest first; each at the lowest aligned offset clear of every placed image whose life meets its own.
    std::stable_sort(transients.begin(), transients.end(), [](const FgPlacement& a, const FgPlacement& b) { return a.bytes > b.bytes; });
    for (FgPlacement& p : transients) {
        std::vector<const FgPlacement*> busy;
        for (const FgPlacement& q : plan.placed) {
            if (lives_meet(p, q)) {
                busy.push_back(&q);
            }
        }
        std::sort(busy.begin(), busy.end(), [](const FgPlacement* a, const FgPlacement* b) { return a->offset < b->offset; });
        std::uint64_t offset = 0u;
        for (const FgPlacement* q : busy) {
            if (align_up(offset, p.alignment) + p.bytes <= q->offset) {
                break;
            }
            offset = std::max(offset, q->offset + q->bytes);
        }
        p.offset = align_up(offset, p.alignment);
        plan.placed.push_back(p);
        plan.heap_bytes = std::max(plan.heap_bytes, p.offset + p.bytes);
    }
    if (faults.alias_overlap) {
        for (std::size_t a = 0; a < plan.placed.size(); ++a) {
            for (std::size_t b = a + 1u; b < plan.placed.size(); ++b) {
                if (lives_meet(plan.placed[a], plan.placed[b]) && !bytes_meet(plan.placed[a], plan.placed[b])) {
                    plan.placed[b].offset = plan.placed[a].offset;
                    a = b = plan.placed.size();
                }
            }
        }
    }
    // An aliasing barrier before each image's first step wherever its memory was another's (this frame's, or at the
    // frame's start the previous frame's last holder: memory_before).
    for (const FgPlacement& p : plan.placed) {
        const std::uint32_t before = memory_before(plan.placed, p);
        if (before != ~0u) {
            plan.barriers.push_back({p.first, before, p.image});
        }
    }
    std::stable_sort(plan.barriers.begin(), plan.barriers.end(), [](const FgAliasBarrier& a, const FgAliasBarrier& b) { return a.step < b.step; });
    if (faults.drop_alias_barrier && !plan.barriers.empty()) {
        plan.barriers.erase(plan.barriers.begin());
    }
    return plan;
}

std::vector<std::string> validate_packing(const FgHeapPlan& plan) {
    std::vector<std::string> why;
    const auto say = [&](std::string reason) { why.push_back(std::move(reason)); };
    for (std::size_t a = 0; a < plan.placed.size(); ++a) {
        const FgPlacement& p = plan.placed[a];
        if (p.alignment == 0u || p.offset % p.alignment != 0u || p.offset + p.bytes > plan.heap_bytes) {
            say("image " + std::to_string(p.image) + " is not aligned or not inside the heap");
        }
        bool shared = false, barrier = false;
        for (std::size_t b = 0; b < plan.placed.size(); ++b) {
            if (a == b || !bytes_meet(p, plan.placed[b])) {
                continue;
            }
            shared = true;
            if (b > a && lives_meet(p, plan.placed[b])) {
                say("images " + std::to_string(p.image) + " and " + std::to_string(plan.placed[b].image) + " share memory while both live");
            }
        }
        for (const FgAliasBarrier& x : plan.barriers) {
            barrier = barrier || (x.after == p.image && x.step == p.first);
        }
        if (shared && !barrier) {
            say("image " + std::to_string(p.image) + " takes memory another image held with no aliasing barrier before its first step");
        }
    }
    return why;
}

FgHeapPlan plan_transient_heap(const FgTimeline& t, std::uint32_t width, std::uint32_t height, const FgFootprintOf& footprint,
                               const FgFaults& faults) {
    const std::vector<FgImage>& images = fg_images();
    std::vector<FgPlacement> transients, own;
    for (std::uint32_t i = 0; i < images.size(); ++i) {
        const FgImage& image = images[i];
        if (!image_in(image, t.denoiser)) {
            continue;
        }
        std::uint32_t w = 0u, h = 0u, d = 1u;
        fg_image_extent(image, width, height, w, h, d);
        const FgFootprint size = footprint(image.format, w, h, d);
        const FgPlacement p{i, step_of(t, image.first), step_of(t, image.last), 0u, size.bytes, size.alignment};
        (image.history ? own : transients).push_back(p);
    }
    return pack_transient_heap(std::move(transients), std::move(own), faults);
}

std::vector<std::string> validate_heap_plan(const FgHeapPlan& plan, const FgTimeline& t, std::uint32_t width, std::uint32_t height,
                                            const FgFootprintOf& footprint) {
    std::vector<std::string> why;
    const auto say = [&](std::string reason) { why.push_back(std::move(reason)); };
    const std::vector<FgImage>& images = fg_images();
    const auto name = [&](std::uint32_t image) { return std::string(image < images.size() ? images[image].name : "?"); };
    std::uint64_t committed = 0u;
    std::vector<bool> seen(images.size(), false);
    const auto check_size = [&](const FgPlacement& p) {
        if (p.image >= images.size()) {
            say("a placement names no image");
            return;
        }
        seen[p.image] = true;
        std::uint32_t w = 0u, h = 0u, d = 1u;
        fg_image_extent(images[p.image], width, height, w, h, d);
        const FgFootprint size = footprint(images[p.image].format, w, h, d);
        if (size.bytes != p.bytes || size.alignment != p.alignment) {
            say(name(p.image) + " is placed with another size than its footprint");
        }
        committed += align_up(size.bytes, size.alignment);
        if (!image_in(images[p.image], t.denoiser)) {
            say(name(p.image) + " is made under the other denoiser");
        }
        if (p.first != step_of(t, images[p.image].first) || p.last != step_of(t, images[p.image].last) || p.first > p.last ||
            p.last >= t.graphics.size()) {
            say(name(p.image) + "'s life is not the steps of its passes");
        }
    };
    for (const FgPlacement& p : plan.placed) {
        check_size(p);
        if (p.image < images.size() && images[p.image].history) {
            say(name(p.image) + " is history and lies in the transient heap: the next frame reads what another image wrote");
        }
        if (p.alignment == 0u || p.offset % p.alignment != 0u) {
            say(name(p.image) + " is placed at a misaligned offset");
        }
        if (p.offset + p.bytes > plan.heap_bytes) {
            say(name(p.image) + " lies past the heap's end");
        }
    }
    for (const FgPlacement& p : plan.own) {
        check_size(p);
        if (p.image < images.size() && !images[p.image].history) {
            say(name(p.image) + " is transient and keeps memory of its own");
        }
    }
    for (std::uint32_t i = 0; i < images.size(); ++i) {
        if (image_in(images[i], t.denoiser) && !seen[i]) {
            say(name(i) + " is not made");
        }
    }
    if (committed != plan.committed_bytes) {
        say("the committed sum is not the images' footprints");
    }
    for (std::size_t a = 0; a < plan.placed.size(); ++a) {
        for (std::size_t b = a + 1u; b < plan.placed.size(); ++b) {
            if (lives_meet(plan.placed[a], plan.placed[b]) && bytes_meet(plan.placed[a], plan.placed[b])) {
                say(name(plan.placed[a].image) + " and " + name(plan.placed[b].image) + " share memory while both are alive");
            }
        }
    }
    for (const FgPlacement& p : plan.placed) {
        bool shared = false;
        for (const FgPlacement& q : plan.placed) {
            shared = shared || (q.image != p.image && bytes_meet(p, q));
        }
        bool barrier = false;
        for (const FgAliasBarrier& b : plan.barriers) {
            if (b.after != p.image) {
                continue;
            }
            const auto before = std::find_if(plan.placed.begin(), plan.placed.end(), [&](const FgPlacement& q) { return q.image == b.before; });
            barrier = barrier || (b.step == p.first && before != plan.placed.end() && bytes_meet(p, *before));
        }
        if (shared && !barrier) {
            say(name(p.image) + " takes memory another image held with no aliasing barrier before its first pass");
        }
    }
    for (const FgAliasBarrier& b : plan.barriers) {
        const auto after = std::find_if(plan.placed.begin(), plan.placed.end(), [&](const FgPlacement& q) { return q.image == b.after; });
        const auto before = std::find_if(plan.placed.begin(), plan.placed.end(), [&](const FgPlacement& q) { return q.image == b.before; });
        if (after == plan.placed.end() || before == plan.placed.end() || !bytes_meet(*after, *before) || b.step != after->first) {
            say("an aliasing barrier names images that share no memory, or is not at the later image's first step");
        }
    }
    return why;
}

bool FgTransientHeap::make(Backend& backend, const FgHeapPlan& plan, std::uint32_t width, std::uint32_t height) {
    free(backend);
    const std::vector<FgImage>& images = fg_images();
    images_.assign(images.size(), kNoImage);
    if (!plan.placed.empty()) {
        heap_ = backend.make_heap(plan.heap_bytes, "Nebula RT Transient Heap");
        if (heap_ == kNoHeap) {
            free(backend);
            return false;
        }
    }
    const auto make_one = [&](const FgPlacement& p, bool placed) {
        std::uint32_t w = 0u, h = 0u, d = 1u;
        fg_image_extent(images[p.image], width, height, w, h, d);
        images_[p.image] = placed ? backend.make_placed_image(heap_, p.offset, images[p.image].format, w, h, images[p.image].name, d)
                                  : backend.make_image(images[p.image].format, w, h, images[p.image].name, d);
        return images_[p.image] != kNoImage;
    };
    for (const FgPlacement& p : plan.placed) {
        if (!make_one(p, true)) {
            free(backend);
            return false;
        }
    }
    for (const FgPlacement& p : plan.own) {
        if (!make_one(p, false)) {
            free(backend);
            return false;
        }
    }
    barriers_ = plan.barriers;
    return true;
}

void FgTransientHeap::free(Backend& backend) noexcept {
    for (std::uint32_t& image : images_) {
        if (image != kNoImage) {
            backend.free_image(image);
            image = kNoImage;
        }
    }
    if (heap_ != kNoHeap) {
        backend.free_heap(heap_);
        heap_ = kNoHeap;
    }
    images_.clear();
    barriers_.clear();
}

void FgTransientHeap::begin_step(Backend& backend, std::uint32_t step) const {
    for (const FgAliasBarrier& b : barriers_) {
        if (b.step == step && b.before < images_.size() && b.after < images_.size()) {
            backend.alias(images_[b.before], images_[b.after]);
        }
    }
}

}  // namespace galaxy::render::rt
