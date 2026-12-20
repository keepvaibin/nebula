// SPDX-License-Identifier: GPL-3.0-only
// The water's compute work of one frame, scheduled (water_compute.h): every pass on the async compute queue beside
// Pass 2 and the shadow maps, one fence before the TLAS build, the outputs acquired by the graphics queue, the BLAS
// refitted in place under the clipmap's TLAS snap, the caustics in the stage sun's light space.
#include "galaxy/render/water/water_compute.h"

#include "galaxy/render/pbr/celestial.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>

namespace galaxy::render::water {

namespace {

// The thread groups of each entry (the shaders' [numthreads] and their grids).
constexpr std::uint32_t kFftSize = WaveSpectrum::kSize;     // 256: one group a row or a column
constexpr std::uint32_t kFftMipBlocks = 4;                  // a cascade's 64^2 blocks, each way
constexpr std::uint32_t kRippleGroups = 512 / 16;           // a grid's 16 x 16 tiles across
constexpr std::uint32_t kVertexGroup = 64;                  // displace_*, ribbon_plunge
constexpr std::uint32_t kCausticsTileGroups = kCausticsSize / 16;   // clear, resolve: 16 x 16 texels a group
constexpr std::uint32_t kCausticsSplatGroups = 2 * kCausticsSize / 16;   // two photons a texel each way
constexpr std::uint32_t kCausticsSlices = 3;                // fixed-point red, green, blue accumulators
constexpr std::uint32_t kRibbonGroup = 8;

constexpr std::uint32_t ceil_div(std::uint32_t a, std::uint32_t b) noexcept {
    return (a + b - 1u) / b;
}

// A planar body drawn as a clipmap (water_displace_clipmap.hlsl displace_clipmap); the falls are ribbons; the rest
// are surface meshes (OceanRing's channel, the spheres, the mesh bodies).
bool uses_clipmap(FluidBodyKind k) noexcept {
    return k == FluidBodyKind::Bowl || k == FluidBodyKind::AreaBox || k == FluidBodyKind::AreaCylinder ||
           k == FluidBodyKind::Pool;
}

constexpr std::array<WaterResource, 6> kGraphicsReads{WaterResource::Cascades,  WaterResource::RippleShade,
                                                      WaterResource::DisplacedVertices, WaterResource::Blas,
                                                      WaterResource::Caustics, WaterResource::RibbonAtlas};

bool graphics_reads(WaterResource r) noexcept {
    return std::find(kGraphicsReads.begin(), kGraphicsReads.end(), r) != kGraphicsReads.end();
}

const char* resource_name(WaterResource r) noexcept {
    switch (r) {
    case WaterResource::Cascades: return "cascades";
    case WaterResource::RippleState: return "ripple state";
    case WaterResource::RippleShade: return "ripple shade";
    case WaterResource::DisplacedVertices: return "displaced vertices";
    case WaterResource::Blas: return "water BLAS";
    case WaterResource::CausticsAccum: return "caustics accumulators";
    case WaterResource::Caustics: return "caustics";
    case WaterResource::RibbonAtlas: return "ribbon atlas";
    case WaterResource::Splashes: return "splashes";
    case WaterResource::BlasVertices: return "BLAS slot corners";
    }
    return "?";
}

const char* phase_name(GraphicsPhase p) noexcept {
    switch (p) {
    case GraphicsPhase::VisibilityAndShadows: return "Pass 2 (visibility and shadows)";
    case GraphicsPhase::TlasBuild: return "the TLAS build";
    case GraphicsPhase::Lighting: return "lighting";
    case GraphicsPhase::Denoise: return "the denoiser";
    case GraphicsPhase::Composite: return "composite";
    }
    return "?";
}

float dot3(Vec3 a, Vec3 b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

std::string format(const char* f, auto... args) {
    char text[256];
    std::snprintf(text, sizeof text, f, args...);
    return text;
}

}  // namespace

const char* water_pass_name(WaterPass pass) noexcept {
    switch (pass) {
    case WaterPass::FftRows: return "fft_rows";
    case WaterPass::FftColumns: return "fft_columns";
    case WaterPass::FftMips: return "fft_mips";
    case WaterPass::RippleFused: return "ripple_fused";
    case WaterPass::DisplaceClipmap: return "displace_clipmap";
    case WaterPass::DisplaceSurface: return "displace_surface";
    case WaterPass::BlasGather: return "gather_blas";
    case WaterPass::BlasRefit: return "blas_refit";
    case WaterPass::CausticsClear: return "caustics_clear";
    case WaterPass::CausticsSplat: return "caustics_splat";
    case WaterPass::CausticsResolve: return "caustics_resolve";
    case WaterPass::RibbonMaterial: return "ribbon_material";
    case WaterPass::RibbonPlunge: return "ribbon_plunge";
    }
    return "?";
}

bool is_wave_pass(WaterPass pass) noexcept {
    return pass == WaterPass::FftRows || pass == WaterPass::FftColumns || pass == WaterPass::FftMips;
}

bool is_water_simulation(WaterPass) noexcept {
    return true;  // every water pass: none may share the GPU with the denoiser (audit 05 §13.10)
}

std::optional<Vec3> caustics_toward(const galaxy::pbr::Celestial& celestial) noexcept {
    if (celestial.interior()) {
        return std::nullopt;  // light comes in through the portals alone: no sun on any water
    }
    std::optional<Vec3> best;
    float most = 0.0f;
    for (const galaxy::pbr::CelestialBody& b : celestial.bodies()) {
        const float lum = 0.2126f * b.illuminance.x + 0.7152f * b.illuminance.y + 0.0722f * b.illuminance.z;
        const Vec3 t{b.toward.x, b.toward.y, b.toward.z};
        const float l = length(t);
        if (lum > most && l > 0.0f && std::isfinite(l)) {
            most = lum;
            best = t * (1.0f / l);
        }
    }
    return best;
}

CausticsLight caustics_light(Vec3 toward, Vec3 focus) noexcept {
    CausticsLight c;
    c.toward = normalize(toward);
    c.sun_dir = c.toward * -1.0f;
    // The axes from the sun alone (the stage's up where the sun is not overhead, its x where it is), so they never
    // turn with the camera or the player: the photon grid stands still on the bed.
    const Vec3 reference = std::fabs(c.toward.y) < 0.99f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    c.right = normalize(cross(reference, c.sun_dir));
    c.up = cross(c.sun_dir, c.right);
    const Vec2 at{dot3(focus, c.right), dot3(focus, c.up)};
    const float texels[2] = {kCausticsFineTexel, kCausticsCoarseTexel};
    for (std::uint32_t k = 0; k < 2; ++k) {
        CausticsCascade& cascade = c.cascades[k];
        cascade.texel = texels[k];
        cascade.size = kCausticsSize;
        const float half = 0.5f * static_cast<float>(kCausticsSize);
        cascade.origin = {(std::floor(at.x / cascade.texel) - half) * cascade.texel,
                          (std::floor(at.y / cascade.texel) - half) * cascade.texel};
    }
    return c;
}

RingBlasLayout ring_blas_layout(const Boundary& boundary, std::uint32_t ring) noexcept {
    RingBlasLayout layout;
    layout.ring = ring;
    Vec2 lo;
    Vec2 hi;
    if (ring + 1u != kClipmapRings || !region_bounds(boundary, lo, hi)) {
        return layout;
    }
    // The apron grows until its square covers the bounds from the ring's centre. The centre lies within two quads
    // below the eye (ring_centre) and the eye within the bounds (clipmap_eye), so the reach any eye needs is at most the
    // bounds' extent and two quads.
    const float s = ring_quad(ring);
    const float need = std::max(hi.x - lo.x, hi.y - lo.y) + 2.0f * s;
    const float half = static_cast<float>(kClipmapQuads / 2);
    float q = s;
    while (q * half < need) {
        q *= 2.0f;
        ++layout.levels;
    }
    return layout;
}

Vec2 clipmap_eye(const Boundary& boundary, Vec2 eye) noexcept {
    Vec2 lo;
    Vec2 hi;
    if (!region_bounds(boundary, lo, hi)) {
        return eye;
    }
    return {std::clamp(eye.x, lo.x, hi.x), std::clamp(eye.y, lo.y, hi.y)};
}

namespace {

// A ring-local point's cell in the layout: its level (the finest square holding it) and cell; false outside them all.
bool blas_cell(const RingBlasLayout& layout, double x, double y, std::uint32_t& cell) noexcept {
    const double half = static_cast<double>(kBlasCellsAcross / 2);
    double q = static_cast<double>(ring_quad(layout.ring));
    for (std::uint32_t level = 0; level < layout.levels; ++level, q *= 2.0) {
        if (std::fabs(x) < half * q && std::fabs(y) < half * q) {
            const auto cx = static_cast<std::uint32_t>(std::clamp(std::floor(x / q) + half, 0.0, 2.0 * half - 1.0));
            const auto cy = static_cast<std::uint32_t>(std::clamp(std::floor(y / q) + half, 0.0, 2.0 * half - 1.0));
            cell = (level * kBlasCellsAcross + cy) * kBlasCellsAcross + cx;
            return true;
        }
    }
    return false;
}

}  // namespace

RingBlasSlots ring_blas_slots(const ClipmapRing& ring, const RingBlasLayout& layout) {
    RingBlasSlots out;
    out.corners.assign(std::size_t{layout.triangles()} * 3u, kBlasNoVertex);
    std::vector<std::uint32_t> filled(layout.cells(), 0u);
    for (std::size_t t = 0; t + 2 < ring.indices.size(); t += 3) {
        const std::uint32_t a = ring.indices[t];
        const std::uint32_t b = ring.indices[t + 1];
        const std::uint32_t c = ring.indices[t + 2];
        // The centroid lies inside the triangle, and every triangle of the mesh lies inside one cell of its square
        // (the clip only cuts a grid triangle smaller; the apron's fans stay in their quad).
        const double x = (static_cast<double>(ring.vertices[a].local.x) + ring.vertices[b].local.x + ring.vertices[c].local.x) / 3.0;
        const double y = (static_cast<double>(ring.vertices[a].local.y) + ring.vertices[b].local.y + ring.vertices[c].local.y) / 3.0;
        std::uint32_t cell = 0;
        if (!blas_cell(layout, x, y, cell)) {
            ++out.stray;
            continue;
        }
        const std::uint32_t k = filled[cell]++;
        out.most_in_a_cell = std::max(out.most_in_a_cell, k + 1u);
        if (k >= kBlasSlotsPerCell) {
            ++out.overflow;
            continue;
        }
        const std::size_t slot = std::size_t{cell} * kBlasSlotsPerCell + k;
        out.corners[slot * 3u] = a;
        out.corners[slot * 3u + 1u] = b;
        out.corners[slot * 3u + 2u] = c;
        ++out.used;
    }
    return out;
}

Vec2 blas_slot_rest(const RingBlasLayout& layout, std::uint32_t slot) noexcept {
    const std::uint32_t cell = slot / kBlasSlotsPerCell;
    const std::uint32_t per_level = kBlasCellsAcross * kBlasCellsAcross;
    const std::uint32_t level = cell / per_level;
    const std::uint32_t at = cell % per_level;
    const float q = ring_quad(layout.ring) * static_cast<float>(1u << level);
    const float half = static_cast<float>(kBlasCellsAcross / 2);
    return {(static_cast<float>(at % kBlasCellsAcross) - half + 0.5f) * q, (static_cast<float>(at / kBlasCellsAcross) - half + 0.5f) * q};
}

std::array<Vec3, 3> blas_slot_corners(const RingBlasLayout& layout, std::uint32_t slot, const std::array<Vec3, 3>* placed, Vec3 side,
                                      Vec3 front) noexcept {
    const std::uint32_t level = slot / (kBlasSlotsPerCell * kBlasCellsAcross * kBlasCellsAcross);
    const float speck = ring_quad(layout.ring) * static_cast<float>(1u << level) * kBlasSpeck;
    Vec3 at;
    if (placed != nullptr) {
        const std::array<Vec3, 3>& p = *placed;
        if (length(cross(p[1] - p[0], p[2] - p[0])) >= speck * speck) {
            return p;
        }
        at = p[0];
    } else {
        const Vec2 rest = blas_slot_rest(layout, slot);
        at = side * rest.x + front * rest.y;
    }
    return {at, at + side * speck, at + front * speck};
}

TlasInstanceSnap ring_instance(const FluidBodyDesc& body, std::uint32_t body_index, std::uint32_t ring, Vec2 eye) noexcept {
    TlasInstanceSnap s;
    s.body = body_index;
    s.ring = ring;
    s.plane_translation = ring_centre(ring, eye);
    s.world_translation = body.origin + body.side * s.plane_translation.x + body.front * s.plane_translation.y;
    return s;
}

WaterComputePlan plan_water_compute(const WaterFramePlan& frame, const std::vector<WaterComputeBody>& bodies,
                                    const WaterComputeInput& input, const ComputeFaults& faults) {
    WaterComputePlan plan;
    plan.frame = input.frame;
    plan.serial = !input.async_compute;
    plan.buffer = static_cast<std::uint32_t>(input.frame & 1u);
    if (faults.stale_buffer) {
        plan.buffer ^= 1u;
    }
    plan.now = input.last;
    if (frame.waves) {
        plan.now.waves = input.last.waves ^ 1u;
        plan.now.waves_made = true;
    }
    if (frame.ripple_step) {
        plan.now.ripples = input.last.ripples ^ 1u;
        plan.now.ripples_made = true;
        plan.wake_substep = frame.wake_substep;
        plan.ripple_decay = frame.ripple_decay;
    }
    if (frame.ripple_reset) {
        plan.now.ripples_made = false;
    }
    if (faults.state_by_frame) {
        plan.now.waves = plan.now.ripples = static_cast<std::uint32_t>(input.frame & 1u);
    }
    const WaterQueue queue = plan.serial ? WaterQueue::Graphics : WaterQueue::AsyncCompute;
    const auto add = [&](WaterPass pass, const char* shader, const char* entry, std::array<std::uint32_t, 3> groups,
                         std::vector<WaterResource> reads, std::vector<WaterResource> writes) -> ComputeDispatch& {
        ComputeDispatch d;
        d.pass = pass;
        d.queue = queue;
        d.overlaps = GraphicsPhase::VisibilityAndShadows;
        d.shader = shader;
        d.entry = entry;
        d.groups = groups;
        d.buffer = is_wave_pass(pass) ? plan.now.waves : pass == WaterPass::RippleFused ? plan.now.ripples : plan.buffer;
        d.reads = std::move(reads);
        d.writes = std::move(writes);
        plan.dispatches.push_back(std::move(d));
        return plan.dispatches.back();
    };

    // 1. The wave sets, batched: rows, columns, mips.
    if (frame.waves) {
        const char* fft = "water_fft_batched.hlsl";
        constexpr std::uint32_t sets = static_cast<std::uint32_t>(WaveSpectrum::kTiles.size());
        add(WaterPass::FftRows, fft, "fft_rows", {kFftSize, sets, 1u}, {}, {WaterResource::Cascades});
        add(WaterPass::FftColumns, fft, "fft_columns", {kFftSize, sets, 1u}, {WaterResource::Cascades}, {WaterResource::Cascades});
        // The blocks in x and y, the sets in z, as the shader takes them: given the sets in y, every group was the first set's, and
        // the other sets' mips were never written.
        add(WaterPass::FftMips, fft, "fft_mips", {kFftMipBlocks, kFftMipBlocks, sets}, {WaterResource::Cascades}, {WaterResource::Cascades});
        if (faults.beside_denoiser) {
            for (ComputeDispatch& d : plan.dispatches) {
                d.overlaps = GraphicsPhase::Denoise;
            }
        }
    }

    // 2. The falls of visible bodies: their material atlas, then their plunge splashes, which the ripple step takes.
    const auto body_plan = [&](std::uint32_t index) -> const WaterBodyPlan* {
        for (const WaterBodyPlan& p : frame.bodies) {
            if (p.body == index) {
                return &p;
            }
        }
        return nullptr;
    };
    for (const WaterComputeBody& b : bodies) {
        const WaterBodyPlan* p = body_plan(b.index);
        if (!b.fall || p == nullptr || !p->visible) {
            continue;
        }
        const char* ribbon = "waterfall_ribbon.hlsl";
        if (input.falls_read) {
            add(WaterPass::RibbonMaterial, ribbon, "ribbon_material",
                {ceil_div(b.fall_atlas_across, kRibbonGroup), ceil_div(b.fall_atlas_along, kRibbonGroup), 1u}, {},
                {WaterResource::RibbonAtlas})
                .body = b.index;
        }
        if (frame.ripple_step) {
            add(WaterPass::RibbonPlunge, ribbon, "ribbon_plunge", {ceil_div(b.fall_plunge_samples, kVertexGroup), 1u, 1u}, {},
                {WaterResource::Splashes})
                .body = b.index;
        }
    }

    // 3. The ripple and wake grids, one fused dispatch a game step (O4): both, so that the copy written holds both (the wake
    // grid carried over on the step it rests).
    if (frame.ripple_step) {
        add(WaterPass::RippleFused, "water_ripple_fused.hlsl", "ripple_fused",
            {kRippleGroups, kRippleGroups, 2u}, {WaterResource::RippleState, WaterResource::Splashes},
            {WaterResource::RippleState, WaterResource::RippleShade});
    }

    // 4. The bodies displaced (O9 and O10), each ring or surface followed by its BLAS refit (O8), and every visible
    // clipmap body's ring instances (the snap follows the eye whether the vertices moved or not).
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const WaterComputeBody& b = bodies[i];
        const WaterBodyPlan* p = body_plan(b.index);
        if (b.fall || p == nullptr || !p->visible) {
            continue;
        }
        const Vec2 eye = i < input.body_eyes.size() ? input.body_eyes[i] : Vec2{};
        if (uses_clipmap(b.desc.kind)) {
            for (std::uint32_t ring = 0; ring < kClipmapRings; ++ring) {
                plan.instances.push_back(ring_instance(b.desc, b.index, ring, eye));
            }
        }
        if (!p->displaced) {
            continue;
        }
        const std::vector<WaterResource> displace_reads{WaterResource::Cascades, WaterResource::RippleShade};
        // The refit: a ring's after its slot gather (its fixed slot count), a surface's straight from its vertices.
        const auto refit = [&](std::uint32_t ring, std::uint32_t primitives, bool gathered) {
            if (gathered) {
                ComputeDispatch& g = add(WaterPass::BlasGather, "water_displace_clipmap.hlsl", "gather_blas",
                                         {ceil_div(primitives, kVertexGroup), 1u, 1u}, {WaterResource::DisplacedVertices},
                                         {WaterResource::BlasVertices});
                g.body = b.index;
                g.ring = ring;
            }
            ComputeDispatch& d = add(WaterPass::BlasRefit, "", "refit", {1u, 1u, 1u},
                                     {gathered ? WaterResource::BlasVertices : WaterResource::DisplacedVertices}, {WaterResource::Blas});
            d.body = b.index;
            d.ring = ring;
            plan.blas.push_back({b.index, ring, faults.rebuild_blas ? BlasOp::Rebuild : BlasOp::Refit, primitives});
        };
        if (uses_clipmap(b.desc.kind)) {
            for (std::uint32_t ring = 0; ring < kClipmapRings; ++ring) {
                const std::uint32_t vertices = b.ring_vertices[ring];
                if (vertices == 0u) {
                    continue;  // a ring the boundary clipped away whole
                }
                ComputeDispatch& d = add(WaterPass::DisplaceClipmap, "water_displace_clipmap.hlsl", "displace_clipmap",
                                         {ceil_div(vertices, kVertexGroup), 1u, 1u}, displace_reads,
                                         {WaterResource::DisplacedVertices});
                d.body = b.index;
                d.ring = ring;
                if (p->refit) {
                    refit(ring, b.ring_blas_triangles[ring], true);
                }
            }
        } else if (b.surface_vertices > 0u) {
            ComputeDispatch& d = add(WaterPass::DisplaceSurface, "water_displace_clipmap.hlsl", "displace_surface",
                                     {ceil_div(b.surface_vertices, kVertexGroup), 1u, 1u}, displace_reads,
                                     {WaterResource::DisplacedVertices});
            d.body = b.index;
            if (p->refit) {
                refit(0u, b.surface_triangles, false);
            }
        }
    }

    // 5. The caustics (O5) in the stage sun's light space: fine every frame, coarse every second, none without a sun, and
    // none in a frame whose picture reads none (the tracer's).
    if (input.sun.has_value() && (frame.caustics_fine || frame.caustics_coarse) && (input.caustics_read || faults.unread_caustics)) {
        CausticsLight light = caustics_light(*input.sun, input.focus);
        light.cascades[0].run = frame.caustics_fine;
        light.cascades[1].run = frame.caustics_coarse;
        const std::size_t first = plan.dispatches.size();
        const char* caustics = "water_caustics_splat.hlsl";
        for (std::uint32_t c = 0; c < 2; ++c) {
            if (!light.cascades[c].run) {
                continue;
            }
            add(WaterPass::CausticsClear, caustics, "caustics_clear", {kCausticsTileGroups, kCausticsTileGroups, kCausticsSlices}, {},
                {WaterResource::CausticsAccum})
                .cascade = c;
            add(WaterPass::CausticsSplat, caustics, "caustics_splat", {kCausticsSplatGroups, kCausticsSplatGroups, 1u},
                {WaterResource::Cascades, WaterResource::RippleShade}, {WaterResource::CausticsAccum})
                .cascade = c;
            add(WaterPass::CausticsResolve, caustics, "caustics_resolve", {kCausticsTileGroups, kCausticsTileGroups, 1u},
                {WaterResource::CausticsAccum}, {WaterResource::Caustics})
                .cascade = c;
        }
        if (faults.beside_denoiser) {
            for (std::size_t k = first; k < plan.dispatches.size(); ++k) {
                plan.dispatches[k].overlaps = GraphicsPhase::Denoise;
            }
        }
        plan.caustics = light;
    }

    // 6. The barriers. What the compute work wrote that the graphics queue reads.
    std::vector<WaterResource> handed;
    for (const ComputeDispatch& d : plan.dispatches) {
        for (const WaterResource r : d.writes) {
            if (graphics_reads(r) && std::find(handed.begin(), handed.end(), r) == handed.end()) {
                handed.push_back(r);
            }
        }
    }
    std::sort(handed.begin(), handed.end());
    if (plan.dispatches.empty()) {
        return plan;
    }
    if (plan.serial) {
        // One queue: a UAV-to-read barrier for the outputs before the TLAS build, no fence.
        plan.barriers.push_back({BarrierKind::UavToRead, WaterQueue::Graphics, GraphicsPhase::TlasBuild, 0u, plan.buffer, handed});
        return plan;
    }
    plan.barriers.push_back({BarrierKind::ComputeSignal, WaterQueue::AsyncCompute, GraphicsPhase::TlasBuild, input.fence_value,
                             plan.buffer, {}});
    if (!faults.drop_async_wait) {
        plan.barriers.push_back({BarrierKind::AsyncWait, WaterQueue::Graphics, GraphicsPhase::TlasBuild, input.fence_value,
                                 plan.buffer, {}});
    }
    if (input.separate_families && !faults.drop_acquire) {
        plan.barriers.push_back({BarrierKind::GraphicsAcquire, WaterQueue::Graphics, GraphicsPhase::TlasBuild, input.fence_value,
                                 plan.buffer, handed});
    }
    return plan;
}

std::vector<std::string> validate_water_compute(const WaterComputePlan& plan, const std::vector<WaterComputeBody>& bodies,
                                                const WaterComputeInput& input) {
    std::vector<std::string> v;
    const std::uint32_t parity = static_cast<std::uint32_t>(input.frame & 1u);
    if (plan.serial != !input.async_compute) {
        v.push_back(plan.serial ? "serial with an async compute queue" : "async work on a device with no async queue");
    }
    if (plan.buffer != parity) {
        v.push_back(format("frame %llu writes buffer %u, which frame %llu's graphics read", static_cast<unsigned long long>(input.frame),
                           plan.buffer, static_cast<unsigned long long>(input.frame - 1u)));
    }
    const WaterQueue queue = plan.serial ? WaterQueue::Graphics : WaterQueue::AsyncCompute;
    const auto first_of = [&](WaterPass pass, auto&& match) -> std::ptrdiff_t {
        for (std::size_t i = 0; i < plan.dispatches.size(); ++i) {
            if (plan.dispatches[i].pass == pass && match(plan.dispatches[i])) {
                return static_cast<std::ptrdiff_t>(i);
            }
        }
        return -1;
    };
    const auto last_of = [&](WaterPass pass, auto&& match) -> std::ptrdiff_t {
        for (std::size_t i = plan.dispatches.size(); i-- > 0;) {
            if (plan.dispatches[i].pass == pass && match(plan.dispatches[i])) {
                return static_cast<std::ptrdiff_t>(i);
            }
        }
        return -1;
    };
    const auto any = [](const ComputeDispatch&) { return true; };
    for (std::size_t i = 0; i < plan.dispatches.size(); ++i) {
        const ComputeDispatch& d = plan.dispatches[i];
        if (is_water_simulation(d.pass) && d.overlaps != GraphicsPhase::VisibilityAndShadows) {
            v.push_back(format("%s runs beside %s, not Pass 2 (visibility and shadows)", water_pass_name(d.pass), phase_name(d.overlaps)));
        }
        if (d.queue != queue) {
            v.push_back(format("%s is on the %s queue", water_pass_name(d.pass), d.queue == WaterQueue::Graphics ? "graphics" : "compute"));
        }
        const bool lasting = is_wave_pass(d.pass) || d.pass == WaterPass::RippleFused;
        const std::uint32_t writes = is_wave_pass(d.pass) ? input.last.waves ^ 1u : d.pass == WaterPass::RippleFused ? input.last.ripples ^ 1u : parity;
        if (d.buffer != writes) {
            v.push_back(lasting ? format("%s writes the copy its last step wrote", water_pass_name(d.pass))
                                : format("%s writes buffer %u in frame %llu", water_pass_name(d.pass), d.buffer,
                               static_cast<unsigned long long>(input.frame)));
        }
    }
    // What the frame's readers take: the copy just written where a state was stepped, else the one it already had.
    const auto stepped = [&](auto&& match) { return std::any_of(plan.dispatches.begin(), plan.dispatches.end(), match); };
    if (plan.now.waves != (input.last.waves ^ (stepped([](const ComputeDispatch& d) { return is_wave_pass(d.pass); }) ? 1u : 0u))) {
        v.push_back("the waves' readers take a copy that is not the last one written");
    }
    if (plan.now.ripples != (input.last.ripples ^ (stepped([](const ComputeDispatch& d) { return d.pass == WaterPass::RippleFused; }) ? 1u : 0u))) {
        v.push_back("the ripples' readers take a copy that is not the last one written");
    }
    // The order of dependencies.
    const auto before = [&](std::ptrdiff_t a, std::ptrdiff_t b, const char* what) {
        if (a >= 0 && b >= 0 && a > b) {
            v.push_back(what);
        }
    };
    const std::ptrdiff_t rows = first_of(WaterPass::FftRows, any), columns = first_of(WaterPass::FftColumns, any);
    const std::ptrdiff_t mips_last = last_of(WaterPass::FftMips, any);
    before(rows, columns, "fft_columns before fft_rows");
    before(columns, first_of(WaterPass::FftMips, any), "fft_mips before fft_columns");
    if ((rows >= 0) != (columns >= 0) || (rows >= 0) != (mips_last >= 0)) {
        v.push_back("an FFT batch without its three dispatches");
    }
    const std::ptrdiff_t ripple = first_of(WaterPass::RippleFused, any);
    for (std::size_t i = 0; i < plan.dispatches.size(); ++i) {
        const ComputeDispatch& d = plan.dispatches[i];
        const auto at = static_cast<std::ptrdiff_t>(i);
        if (d.pass == WaterPass::DisplaceClipmap || d.pass == WaterPass::DisplaceSurface || d.pass == WaterPass::CausticsSplat) {
            before(mips_last, at, "a pass reads the cascades before fft_mips wrote them");
        }
        if (d.pass == WaterPass::DisplaceClipmap || d.pass == WaterPass::DisplaceSurface) {
            before(ripple, at, "a displacement before the ripple step");
        }
        if (d.pass == WaterPass::RibbonPlunge) {
            before(at, ripple, "the ripple step before a fall's plunge splashes");
            before(first_of(WaterPass::RibbonMaterial, [&](const ComputeDispatch& x) { return x.body == d.body; }), at,
                   "a fall's plunge before its material");
        }
        if (d.pass == WaterPass::CausticsSplat || d.pass == WaterPass::CausticsResolve) {
            const auto same = [&](const ComputeDispatch& x) { return x.cascade == d.cascade; };
            const std::ptrdiff_t clear = first_of(WaterPass::CausticsClear, same);
            if (clear < 0 || clear > at) {
                v.push_back("caustics splatted or resolved before their clear");
            }
            if (d.pass == WaterPass::CausticsResolve) {
                const std::ptrdiff_t splat = first_of(WaterPass::CausticsSplat, same);
                if (splat < 0 || splat > at) {
                    v.push_back("caustics resolved before their splat");
                }
            }
        }
    }
    // The BLAS: refits only, each after its ring's displacement, one a ring.
    std::set<std::pair<std::uint32_t, std::uint32_t>> seen;
    for (const BlasUpdate& b : plan.blas) {
        if (b.op != BlasOp::Refit) {
            v.push_back(format("body %u ring %u: a BLAS rebuild requested (refit only: O8)", b.body, b.ring));
        }
        if (!seen.insert({b.body, b.ring}).second) {
            v.push_back(format("body %u ring %u: refitted twice", b.body, b.ring));
        }
        const auto same = [&](const ComputeDispatch& x) { return x.body == b.body && x.ring == b.ring; };
        std::ptrdiff_t displace = first_of(WaterPass::DisplaceClipmap, same);
        if (displace < 0) {
            displace = first_of(WaterPass::DisplaceSurface, same);
        }
        const std::ptrdiff_t refit = first_of(WaterPass::BlasRefit, same);
        if (displace < 0 || refit < 0 || refit < displace) {
            v.push_back(format("body %u ring %u: the refit is not after its displacement", b.body, b.ring));
        }
        const auto body = std::find_if(bodies.begin(), bodies.end(), [&](const WaterComputeBody& x) { return x.index == b.body; });
        if (body == bodies.end()) {
            v.push_back(format("body %u: a BLAS update for no body", b.body));
            continue;
        }
        const bool ring_blas = displace >= 0 && plan.dispatches[static_cast<std::size_t>(displace)].pass == WaterPass::DisplaceClipmap;
        const std::uint32_t fixed = ring_blas ? body->ring_blas_triangles[std::min(b.ring, kClipmapRings - 1u)] : body->surface_triangles;
        if (b.primitive_count != fixed || fixed == 0u) {
            v.push_back(format("body %u ring %u: refitted with %u triangles, its BLAS has %u (the topology is fixed)", b.body,
                               b.ring, b.primitive_count, fixed));
        }
        if (ring_blas) {
            const std::ptrdiff_t gather = first_of(WaterPass::BlasGather, same);
            if (gather < 0 || gather < displace || gather > refit) {
                v.push_back(format("body %u ring %u: the refit does not read this frame's slot gather", b.body, b.ring));
            }
        }
    }
    for (const ComputeDispatch& d : plan.dispatches) {
        if (d.pass == WaterPass::BlasRefit && seen.count({d.body, d.ring}) == 0u) {
            v.push_back(format("body %u ring %u: a refit dispatch with no BLAS update", d.body, d.ring));
        }
    }
    // The barriers.
    std::vector<WaterResource> handed;
    for (const ComputeDispatch& d : plan.dispatches) {
        for (const WaterResource r : d.writes) {
            if (graphics_reads(r) && std::find(handed.begin(), handed.end(), r) == handed.end()) {
                handed.push_back(r);
            }
        }
    }
    const auto count_kind = [&](BarrierKind k) {
        return std::count_if(plan.barriers.begin(), plan.barriers.end(), [&](const WaterBarrier& b) { return b.kind == k; });
    };
    const auto covers = [&](const WaterBarrier& b) {
        for (const WaterResource r : handed) {
            if (std::find(b.resources.begin(), b.resources.end(), r) == b.resources.end()) {
                return std::string(resource_name(r));
            }
        }
        return std::string();
    };
    if (!plan.dispatches.empty()) {
        if (plan.serial) {
            if (count_kind(BarrierKind::ComputeSignal) + count_kind(BarrierKind::AsyncWait) != 0) {
                v.push_back("a fence on one queue");
            }
            const auto it = std::find_if(plan.barriers.begin(), plan.barriers.end(),
                                         [](const WaterBarrier& b) { return b.kind == BarrierKind::UavToRead; });
            if (it == plan.barriers.end() || it->before != GraphicsPhase::TlasBuild) {
                v.push_back("no UAV-to-read barrier before the TLAS build");
            } else if (const std::string missing = covers(*it); !missing.empty()) {
                v.push_back("the UAV-to-read barrier leaves out the " + missing);
            }
        } else {
            std::ptrdiff_t signal = -1, wait = -1;
            for (std::size_t i = 0; i < plan.barriers.size(); ++i) {
                const WaterBarrier& b = plan.barriers[i];
                if (b.kind == BarrierKind::ComputeSignal && b.queue == WaterQueue::AsyncCompute && b.fence_value == input.fence_value) {
                    signal = static_cast<std::ptrdiff_t>(i);
                }
                if (b.kind == BarrierKind::AsyncWait && b.queue == WaterQueue::Graphics && b.before == GraphicsPhase::TlasBuild &&
                    b.fence_value == input.fence_value) {
                    wait = static_cast<std::ptrdiff_t>(i);
                }
            }
            if (count_kind(BarrierKind::ComputeSignal) != 1 || signal < 0) {
                v.push_back("not one compute signal of this frame's fence");
            }
            if (count_kind(BarrierKind::AsyncWait) != 1 || wait < 0) {
                v.push_back("no AsyncWait on this frame's fence before the TLAS build");
            } else if (signal > wait) {
                v.push_back("the AsyncWait before the fence is signalled");
            }
            if (input.separate_families) {
                const auto it = std::find_if(plan.barriers.begin(), plan.barriers.end(),
                                             [](const WaterBarrier& b) { return b.kind == BarrierKind::GraphicsAcquire; });
                if (it == plan.barriers.end() || it->before != GraphicsPhase::TlasBuild || it->buffer != parity) {
                    v.push_back("no GraphicsAcquire of this frame's outputs before the TLAS build");
                } else if (const std::string missing = covers(*it); !missing.empty()) {
                    v.push_back("the GraphicsAcquire leaves out the " + missing);
                } else if (std::distance(plan.barriers.begin(), it) < wait) {
                    v.push_back("the GraphicsAcquire before the AsyncWait");
                }
            }
        }
    }
    // The caustics: only for a picture that reads them, and from the stage's sun, never another.
    if (!input.caustics_read) {
        for (const ComputeDispatch& d : plan.dispatches) {
            if (d.pass == WaterPass::CausticsClear || d.pass == WaterPass::CausticsSplat || d.pass == WaterPass::CausticsResolve) {
                v.push_back(format("%s runs in a frame that reads no caustics", d.entry));
                break;
            }
        }
    }
    if (plan.caustics.has_value()) {
        const CausticsLight& c = *plan.caustics;
        if (!input.sun.has_value()) {
            v.push_back("caustics with no sun");
        } else {
            const Vec3 t = normalize(*input.sun);
            if (std::fabs(c.toward.x - t.x) > 1e-6f || std::fabs(c.toward.y - t.y) > 1e-6f || std::fabs(c.toward.z - t.z) > 1e-6f ||
                std::fabs(dot3(c.sun_dir, c.toward) + 1.0f) > 1e-5f) {
                v.push_back("the caustics' light is not the stage's sun");
            }
        }
        if (std::fabs(dot3(c.right, c.sun_dir)) > 1e-5f || std::fabs(dot3(c.up, c.sun_dir)) > 1e-5f || std::fabs(dot3(c.right, c.up)) > 1e-5f) {
            v.push_back("the caustics' light space is not orthonormal");
        }
    }
    return v;
}

}  // namespace galaxy::render::water
