// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/sky_post_gpu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <optional>
#include <set>

namespace galaxy::pbr {
namespace {

using I = GpuImage;

constexpr std::uint32_t kPictureSide = 512;     // texels a face of the sky about the eye
constexpr std::uint32_t kDepthLevels = 7;       // of Depths: a texel of the last one is 128 of the picture's pixels wide
constexpr std::uint32_t kConstantsAlign = 256;
constexpr std::uint32_t kPassConstants = 256;   // rt_frame.hlsli PassConstants, whole
constexpr std::array<std::uint32_t, 4> kNoBytes{};

std::uint32_t over(std::uint32_t pixels, std::uint32_t by) { return (pixels + by - 1) / by; }
std::uint32_t levels_of(std::uint32_t most) { return static_cast<std::uint32_t>(std::bit_width(std::max(most, 1u))); }
std::uint32_t at_level(std::uint32_t size, std::uint32_t level) { return std::max(size >> level, 1u); }

bool renderers(I image) { return image >= I::Depth && image <= I::Output; }
bool stages(I image) { return image >= I::SkyCube && image <= I::Probes; }

template <typename T>
std::span<const std::byte> bytes_of(const T& list) {
    return std::as_bytes(std::span(list));
}

// ssr_trace.hlsl PbrStep.
struct Step {
    uint2 from, to;
    uint level;
    uint spare[3];
};
static_assert(sizeof(Step) == 32);

I image_of(PostImage image, I light) {
    switch (image) {
        case PostImage::Light: return light;
        case PostImage::Depth: return I::Depth;
        case PostImage::Bins: return I::Bins;
        case PostImage::Eye: return I::Eye;
        case PostImage::Upscaled: return I::Upscaled;
        case PostImage::Bloom: return I::Bloom;
        case PostImage::BloomWide: return I::BloomWide;
        case PostImage::Bloomed: return I::Bloomed;
        case PostImage::Signal: return I::Signal;
        case PostImage::Sharpened: return I::Bloomed;
        case PostImage::Interface: return I::Interface;
        case PostImage::Noise: return I::Noise;
        case PostImage::Output: return I::Output;
        case PostImage::Lens: return I::Lens;
        case PostImage::Lensed: return I::Lensed;
        case PostImage::LensHalf: return I::LensHalf;
        case PostImage::None: break;
    }
    return I::None;
}

// The images a frame works on, the same for as long as the sizes, the stage and the choices are.
std::vector<GpuTarget> targets_of(PictureMode mode, const GpuView& v, const GpuStage& stage, const EnhancedChoices& c, const PostLens& lens) {
    std::vector<GpuTarget> out;
    const auto plane = [&out](I image, GpuFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t levels = 1, bool kept = false) {
        out.push_back({image, format, GpuShape::Plane, width, height, 1, levels, 0, kept});
    };
    const auto buffer = [&out](I image, std::size_t bytes, std::uint32_t stride, bool kept) {
        out.push_back({image, GpuFormat::Buffer, GpuShape::Buffer, static_cast<std::uint32_t>(bytes), 1, 1, 1, stride, kept});
    };
    const std::uint32_t w = v.eye.width, h = v.eye.height, hw = over(w, 2), hh = over(h, 2);
    const bool stars = stage.sky != nullptr && !stage.sky->stars.empty();

    const std::uint32_t side = stage.sky != nullptr ? stage.sky->side : 1;
    out.push_back({I::SkyCube, GpuFormat::Rgb9e5, GpuShape::Cube, side, side, 6, stage.sky != nullptr ? static_cast<std::uint32_t>(stage.sky->mips.size()) : 1, 0, true});
    if (stars) {
        buffer(I::StarCells, stage.sky->cells.size_bytes(), sizeof(PakCell), true);
        buffer(I::Stars, stage.sky->stars.size_bytes(), sizeof(PakStar), true);
    }
    plane(I::Lit, GpuFormat::Rgba16f, w, h);
    if (stars) {
        plane(I::Light, GpuFormat::Rgba16f, w, h);
    }
    if (mode == PictureMode::Traced) {
        if (stars) {
            plane(I::SkyBase, GpuFormat::Rgba16f, kPictureSide * 3, kPictureSide * 2);
        }
        plane(I::SkyPicture, GpuFormat::Rgba16f, kPictureSide * 3, kPictureSide * 2, 1, true);
    } else {
        buffer(I::Probes, stage.light.probes != nullptr ? stage.light.probes->bytes().size() : sizeof kNoBytes, 0, true);
        buffer(I::Decals, std::size_t{kPbrDecalsMost} * sizeof(PbrDecal), sizeof(PbrDecal), false);
        buffer(I::FrameData, sizeof(PbrFrame) + kPbrLampsMost * sizeof(PbrLamp) + std::size_t{over(w, kPbrLampTile)} * over(h, kPbrLampTile) * sizeof(uint4), 0, false);
        out.push_back({I::SunMaps, c.sun_bits == 16 ? GpuFormat::D16 : GpuFormat::D32, GpuShape::Array, c.sun_side, c.sun_side, kPbrSunMaps, 1, 0, true});
        const AtlasSize atlas = lamp_atlas_size(c.lamp_side);
        plane(I::LampAtlas, GpuFormat::D16, atlas.width, atlas.height, 1, true);
        // A level's texels are the level's above halved and rounded up: the first is made wide enough for every one.
        const std::uint32_t levels = std::min(kDepthLevels, levels_of(std::max(hw, hh))), whole = 1u << (levels - 1);
        plane(I::Depths, GpuFormat::Rg32f, over(hw, whole) * whole, over(hh, whole) * whole, levels);
        // A stage with none baked has one place, which nothing reads.
        buffer(I::Gathered, (stage.light.probes != nullptr ? std::size_t{hw} * hh : 1) * sizeof(PbrProbeKept), sizeof(uint4), false);
        plane(I::OcclusionRaw, GpuFormat::Rgba8, hw, hh);
        plane(I::OcclusionA, GpuFormat::Rgba16f, hw, hh, 1, true);
        plane(I::OcclusionB, GpuFormat::Rgba16f, hw, hh, 1, true);
        if (!c.whole) {
            plane(I::SunRaw, GpuFormat::Rg8, w, h);
            plane(I::SunSeen, GpuFormat::R8, w, h);
            plane(I::Colour, GpuFormat::Rgba8, w, h);
            plane(I::Face, GpuFormat::R32ui, w, h);
            plane(I::Numbers, GpuFormat::Rgba8, w, h);
            plane(I::OwnLight, GpuFormat::Rg11b10f, w, h);
            const std::uint32_t lw = std::max(w / 2, 1u), lh = std::max(h / 2, 1u);
            plane(I::Mirrors, GpuFormat::Rgba16f, hw, hh);
            plane(I::LightBefore, GpuFormat::Rgba16f, lw, lh, std::min(kDepthLevels, levels_of(std::max(lw, lh))), true);
        }
    }

    const std::uint32_t pw = v.width, ph = v.height;
    buffer(I::Bins, kEyeBins * sizeof(uint), sizeof(uint), true);
    buffer(I::Eye, sizeof(PostEye), sizeof(PostEye), true);
    // As post_plan's halvings.
    plane(I::Bloom, GpuFormat::Rgba16f, at_level(pw, 1), at_level(ph, 1), kBloomLevels);
    plane(I::BloomWide, GpuFormat::Rgba16f, at_level(pw, 1), at_level(ph, 1), kBloomLevels - 1);
    plane(I::Bloomed, GpuFormat::Rgba16f, pw, ph);
    plane(I::Signal, GpuFormat::Rgba16f, pw, ph);
    plane(I::Noise, GpuFormat::R32f, kNoiseSide, kNoiseSide, 1, true);
    // As post_plan's lens: the last pass writes Lensed, the one before it Lens.
    const std::size_t lens_passes = lens_entries(lens).size();
    if (lens_passes > 0) {
        plane(I::Lensed, GpuFormat::Rgba16f, pw, ph);
    }
    if (lens_passes > 1) {
        plane(I::Lens, GpuFormat::Rgba16f, pw, ph);
    }
    if (lens.focus_most > 0.0f) {
        plane(I::LensHalf, GpuFormat::Rgba16f, std::max(pw / 2, 1u), std::max(ph / 2, 1u));
    }
    return out;
}

const GpuTarget* find(std::span<const GpuTarget> targets, I image) {
    const auto at = std::find_if(targets.begin(), targets.end(), [image](const GpuTarget& t) { return t.image == image; });
    return at == targets.end() ? nullptr : &*at;
}

// The sky's constants: for the view, or for the faces about the eye.
SkyFrame sky_frame(const GpuView& v, const GpuStage& stage, bool picture) {
    SkyFrame f{};
    const CelestialState& now = *stage.light.now;
    const Celestial& record = now.record();
    const float3 right = v.eye.view[0], up = v.eye.view[1], forward = -v.eye.view[2];
    f.right = picture ? right : right * v.half_width;
    f.up = picture ? up : up * v.half_height;
    f.forward = forward;
    f.pixel_angle = picture ? 0.0f : 2.0f * v.half_height / static_cast<float>(v.eye.height);
    // The rows that take a stage's way to the sky's are across what they do to its axes.
    const float3 x = stage_to_sky(record, {1.0f, 0.0f, 0.0f}), y = stage_to_sky(record, {0.0f, 1.0f, 0.0f}), z = stage_to_sky(record, {0.0f, 0.0f, 1.0f});
    f.turn_x = {x.x, y.x, z.x};
    f.turn_y = {x.y, y.y, z.y};
    f.turn_z = {x.z, y.z, z.z};
    f.sky_scale = stage.sky != nullptr ? now.sky_scale() / 100.0f : 0.0f;
    f.star_count = stage.sky != nullptr ? static_cast<std::uint32_t>(stage.sky->stars.size()) : 0u;
    if (picture) {
        f.size = {kPictureSide * 3, kPictureSide * 2};
        return f;
    }
    f.far_depth = v.eye.depth.z;
    f.size = {v.eye.width, v.eye.height};
    f.jitter = v.jitter;
    f.body_count = record.body_count;
    for (std::uint32_t n = 0; n < record.body_count; ++n) {
        const CelestialBody& b = record.body[n];
        f.body[n] = {b.toward, b.angular_radius, now.illuminance(n) / 100.0f, static_cast<uint>(b.kind)};
    }
    return f;
}

// Puts a list together: its constants, and before each pass the images it uses changed to that use.
class Builder {
public:
    using States = std::map<std::pair<I, std::uint32_t>, GpuState>;
    Builder(GpuPlan& plan, States& states) : plan_(plan), states_(states) {}

    template <typename T>
    GpuBind constants(std::uint32_t number, const T& value, std::uint32_t room = sizeof(T)) {
        GpuBind b{GpuUse::Constants, number};
        b.at = static_cast<std::uint32_t>(plan_.constants.size());
        b.bytes = std::max(room, static_cast<std::uint32_t>(sizeof(T)));
        plan_.constants.resize(b.at + over(b.bytes, kConstantsAlign) * kConstantsAlign);
        std::memcpy(plan_.constants.data() + b.at, &value, sizeof value);
        return b;
    }
    static GpuBind read(std::uint32_t number, I image, std::uint32_t level = 0, std::uint32_t levels = 0) { return {GpuUse::Read, number, image, level, levels}; }
    static GpuBind write(std::uint32_t number, I image, std::uint32_t level = 0) { return {GpuUse::Write, number, image, level, 1}; }
    static GpuBind sampler(std::uint32_t number, GpuSampler kind) {
        GpuBind b{GpuUse::Sampler, number};
        b.sampler = kind;
        return b;
    }

    GpuPass& compute(GpuPart part, const char* file, const char* entry, std::vector<GpuBind> binds, std::uint32_t x, std::uint32_t y, bool scene = false) {
        GpuPass p;
        p.part = part;
        p.file = file;
        p.entry = entry;
        p.binds = std::move(binds);
        p.scene = scene;
        p.groups[0] = x, p.groups[1] = y;
        for (const GpuBind& b : p.binds) {
            if (b.use == GpuUse::Read || b.use == GpuUse::Write) {
                change(p, b.image, b.level, b.levels, b.use == GpuUse::Read ? GpuState::Read : GpuState::Write);
            }
        }
        return plan_.passes.emplace_back(std::move(p));
    }
    void work(GpuWork work, GpuPart part, I image, GpuState state, std::uint32_t index = 0) {
        GpuPass p;
        p.work = work;
        p.part = part;
        p.image = image;
        p.index = index;
        change(p, image, 0, 0, state);
        plan_.passes.push_back(std::move(p));
    }
    void also(GpuPass& p, const GpuBind& read) {
        change(p, read.image, read.level, read.levels, GpuState::Read);
        p.binds.push_back(read);
    }
    void renderer(RendererStep step, I image = I::None, GpuState state = GpuState::Write) {
        GpuPass p;
        p.work = GpuWork::Renderer;
        p.step = step;
        p.image = image;
        change(p, image, 0, 0, state);
        plan_.passes.push_back(std::move(p));
    }

private:
    void change(GpuPass& p, I image, std::uint32_t level, std::uint32_t levels, GpuState to) {
        if (image == I::None || renderers(image)) {
            return;
        }
        const std::uint32_t all = find(plan_.targets, image)->levels;
        const std::uint32_t last = levels == 0 ? all : level + levels;
        std::vector<GpuChange> each;
        for (std::uint32_t n = level; n < last; ++n) {
            GpuState& is = states_.try_emplace({image, n}, GpuState::New).first->second;
            if (is != to || to == GpuState::Write) {
                each.push_back({image, n, is, to});
                is = to;
            }
        }
        const bool whole = each.size() == all && std::all_of(each.begin(), each.end(), [&](const GpuChange& c) { return c.from == each.front().from; });
        if (whole) {
            p.changes.push_back({image, kEveryLevel, each.front().from, to});
        } else {
            p.changes.insert(p.changes.end(), each.begin(), each.end());
        }
    }

    GpuPlan& plan_;
    States& states_;
};

void fill_stage(GpuPlan& plan, const GpuStage& stage) {
    if (stage.sky != nullptr) {
        for (std::uint32_t level = 0; level < stage.sky->mips.size(); ++level) {
            for (std::uint32_t face = 0; face < 6; ++face) {
                plan.fills.push_back({I::SkyCube, level, face, stage.sky->mips[level].side * 4, std::as_bytes(stage.sky->face(level, face))});
            }
        }
        if (!stage.sky->stars.empty()) {
            plan.fills.push_back({I::StarCells, 0, 0, 0, std::as_bytes(stage.sky->cells)});
            plan.fills.push_back({I::Stars, 0, 0, 0, std::as_bytes(stage.sky->stars)});
        }
    } else {
        for (std::uint32_t face = 0; face < 6; ++face) {
            plan.fills.push_back({I::SkyCube, 0, face, 4, bytes_of(kNoBytes).first(4)});
        }
    }
    if (find(plan.targets, I::Probes) != nullptr) {
        plan.fills.push_back({I::Probes, 0, 0, 0, stage.light.probes != nullptr ? stage.light.probes->bytes() : bytes_of(kNoBytes)});
    }
}

}  // namespace

const char* gpu_image_name(GpuImage image) {
    static constexpr std::array<const char*, static_cast<std::size_t>(I::Count)> kNames{
        "none",       "depth",      "visibility",    "motion",      "interface",   "upscaled", "output",  "sky cube",   "star cells", "stars",
        "probes",     "frame data", "sun maps",      "lamp atlas",  "depths",      "sun raw",  "sun seen", "occlusion raw", "occlusion a", "occlusion b",
        "colour",     "face",       "numbers",       "own light",   "mirrors",     "gathered",    "lit",      "light",   "light before", "sky base",  "sky picture",
        "bins",       "eye",        "bloom",         "bloom wide",  "bloomed",     "signal",   "noise",   "lens",     "lensed",  "lens half", "decals"};
    return image < I::Count ? kNames[static_cast<std::size_t>(image)] : "?";
}

std::uint32_t gpu_format_bytes(GpuFormat format) {
    switch (format) {
        case GpuFormat::Buffer:
        case GpuFormat::R8: return 1;
        case GpuFormat::Rg8:
        case GpuFormat::R16:
        case GpuFormat::D16: return 2;
        case GpuFormat::Rg32f:
        case GpuFormat::Rgba16f: return 8;
        default: return 4;
    }
}

std::uint64_t GpuTarget::bytes() const {
    std::uint64_t sum = 0;
    for (std::uint32_t n = 0; n < levels; ++n) {
        sum += std::uint64_t{at_level(width, n)} * at_level(height, n) * gpu_format_bytes(format) * layers;
    }
    return sum;
}

std::span<const GpuProgram> gpu_programs() {
    static constexpr GpuProgram kPrograms[]{
        {"bent_gtao.hlsl", "main", "b0 t0 u0", false},
        {"bent_gtao.hlsl", "settle", "b0 t0 t1 t2 t3 u1", false},
        {"celestial_sky.hlsl", "main", "b0 t0 t1 u0 s0", false},
        {"celestial_sky.hlsl", "picture", "b0 t0 u0 s0", false},
        {"csm_shadows.hlsl", "even", "b0 t0 t2 u1", false},
        {"csm_shadows.hlsl", "main", "b0 t0 t1 u0 s0 s1", false},
        {"enhanced_shade.hlsl", "main", "t4* t5 t6 t7* t9 t10 t11 t12 t13 t14 t15 t16 t17 t18* u0 s1", true},
        {"enhanced_shade.hlsl", "surface", "t4* t6 u1 u2 u3 u4", true},
        {"enhanced_shade.hlsl", "whole", "b1 t4* t6 t7* t10 t16 t17 t18* t19 t20* t30 u0 s1 s2", true},
        {"hdr_exposure.hlsl", "histogram", "b0 t0 u0*", false},
        {"hdr_exposure.hlsl", "settle", "b0 t1 u0* u1*", false},
        {"hdr_lens.hlsl", "field", "b0 b1 t0 t1 u0", false},
        {"hdr_lens.hlsl", "focus", "b0 b1 t0 t1 t2 u0 s0", false},
        {"hdr_lens.hlsl", "halve", "b0 t0 u0", false},
        {"hdr_lens.hlsl", "haze", "b0 b1 t0 t1 u0 s0", false},
        {"hdr_lens.hlsl", "sweep", "b0 b1 t0 t1 u0 s0", false},
        {"hdr_post_composite.hlsl", "finish", "b0 t0 t2 t3 u1", false},
        {"hdr_post_composite.hlsl", "tone", "b0 t0 t1* u0", false},
        {"karis_bloom.hlsl", "down", "b0 t0 u0 s0", false},
        {"karis_bloom.hlsl", "mix", "b0 t0 t1 u0 s0", false},
        {"karis_bloom.hlsl", "up", "b0 t0 t1 u0 s0", false},
        {"local_shadows.hlsl", "main", "b1 t4* t5 t6 t12 t13 t14 t30 u0 s1 s2", true},
        {"probe_gather.hlsl", "main", "b0 t0 t1* u0*", false},
        {"rcas_sharpen.hlsl", "main", "b0 t0 u0", false},
        {"sky_stars.hlsl", "main", "b0 t0* t1* t2 t3 u0", false},
        {"sky_stars.hlsl", "picture", "b0 t0* t1* t3 u0", false},
        {"ssr_trace.hlsl", "keep", "b1 t5 u1", false},
        {"ssr_trace.hlsl", "main", "b0 t1 t2 t3 t4 t5 u1 s0", false},
        {"ssr_trace.hlsl", "pyramid", "b1 t1 u0", false},
        {"ssr_trace.hlsl", "pyramid_first", "b0 b1 t0 u0", false},
        {"surface_decals.hlsl", "main", "b1 t4* t5 t6 t20* u1 u2 u3", true},
    };
    return kPrograms;
}

std::span<const GpuProgram, 2> gpu_caster_programs() {
    static constexpr GpuProgram kPrograms[]{{"casters.hlsl", "corner", "", true}, {"casters.hlsl", "holes", "", true}};
    return kPrograms;
}

bool gpu_caster_in(const float4 (&clip)[4], const GpuCaster& c) {
    // The sides and the far end. What stands before the near end throws its shadow all the same: the depth is held there.
    const float4 m{c.middle.x, c.middle.y, c.middle.z, 1.0f};
    const auto within = [&](const float4& row, float sign) {
        const float4 p = clip[3] + row * sign;
        return dot(p, m) >= -c.radius * std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    };
    return within(clip[0], 1.0f) && within(clip[0], -1.0f) && within(clip[1], 1.0f) && within(clip[1], -1.0f) && within(clip[2], -1.0f);
}

std::vector<GpuRegister> gpu_registers(const GpuProgram& program) {
    std::vector<GpuRegister> out;
    for (const char* c = program.registers; *c != 0; ++c) {
        if (*c == '*') {
            out.back().buffer = true;
        } else if (*c >= '0' && *c <= '9') {
            out.back().number = out.back().number * 10 + static_cast<std::uint32_t>(*c - '0');
        } else if (*c != ' ') {
            out.push_back({*c == 'b' ? GpuUse::Constants : *c == 't' ? GpuUse::Read : *c == 'u' ? GpuUse::Write : GpuUse::Sampler, 0, false});
        }
    }
    return out;
}

void SkyPostGpu::choose(const EnhancedChoices& choices) { enhanced_.choose(choices); }
void SkyPostGpu::forget() {
    enhanced_.forget();
    made_.clear();
    state_.clear();
    sky_drawn_.clear();
    staged_ = false;
}

GpuPlan SkyPostGpu::plan(PictureMode mode, const GpuView& v, const GpuStage& stage, std::span<const Lamp> lamps, const Display& display, const PostChoices& post,
                         std::span<const PbrDecal> decals) {
    const EnhancedChoices& c = enhanced_.choices();
    GpuPlan out;
    out.mode = mode;
    out.shot = v.eye.shot;
    out.targets = targets_of(mode, v, stage, c, post.lens);
    const bool new_stage = !staged_ || stage.id != stage_;
    for (const GpuTarget& t : out.targets) {
        const GpuTarget* was = find(made_, t.image);
        if (was == nullptr || !(*was == t) || (new_stage && stages(t.image))) {
            out.fresh.push_back(t.image);
        }
    }
    const auto fresh = [&out](I image) { return std::find(out.fresh.begin(), out.fresh.end(), image) != out.fresh.end(); };
    for (auto at = state_.begin(); at != state_.end();) {
        at = find(out.targets, at->first.first) == nullptr || fresh(at->first.first) ? state_.erase(at) : std::next(at);
    }
    if (new_stage || fresh(I::SunMaps) || fresh(I::LampAtlas)) {
        enhanced_.forget();
    }
    made_ = out.targets;
    stage_ = stage.id;
    staged_ = true;

    Builder b(out, state_);
    // What was just made: the stage's own and the noise filled, what counts and what is kept from zeros.
    if (fresh(I::SkyCube)) {
        fill_stage(out, stage);
    }
    if (fresh(I::Noise)) {
        noise_ = noise_.empty() ? blue_noise_tile() : noise_;
        out.fills.push_back({I::Noise, 0, 0, kNoiseSide * 4, bytes_of(noise_)});
    }
    if (mode == PictureMode::Enhanced) {
        EnhancedStage with = stage.light;
        with.sky_levels = stage.sky != nullptr ? static_cast<std::uint32_t>(stage.sky->mips.size()) : 0;
        out.enhanced = enhanced_.plan(v.eye, with, lamps);
        out.frame_bytes = out.enhanced.bytes();
        out.fills.push_back({I::FrameData, 0, 0, 0, out.frame_bytes});
        // The decals: as many as the buffer holds, and a zero one for a frame with none (what `whole` binds is written).
        out.decals = static_cast<std::uint32_t>(std::min<std::size_t>(decals.size(), kPbrDecalsMost));
        const auto kept = std::as_bytes(decals.first(out.decals));
        out.decal_bytes.assign(kept.begin(), kept.end());
        out.decal_bytes.resize(std::max<std::size_t>(out.decal_bytes.size(), sizeof(PbrDecal)));
        out.fills.push_back({I::Decals, 0, 0, 0, out.decal_bytes});
    }
    for (std::uint32_t n = 0; n < out.fills.size(); ++n) {
        b.work(GpuWork::Fill, GpuPart::Renderer, out.fills[n].image, GpuState::Copy, n);
    }
    for (const I image : {I::Bins, I::Eye}) {
        if (fresh(image)) {
            b.work(GpuWork::Clear, GpuPart::Eye, image, GpuState::Copy);
        }
    }

    const bool stars = stage.sky != nullptr && !stage.sky->stars.empty();
    out.light = stars ? I::Light : I::Lit;
    const std::uint32_t w = v.eye.width, h = v.eye.height, across = over(w, 8), down = over(h, 8);
    const std::uint32_t half_across = over(over(w, 2), 8), half_down = over(over(h, 2), 8);
    const GpuBind smooth = Builder::sampler(0, GpuSampler::LinearClamp);
    b.renderer(RendererStep::Visibility);

    if (mode == PictureMode::Traced) {
        const SkyFrame about = sky_frame(v, stage, true);
        const auto words = std::as_bytes(std::span(&about, 1));
        out.sky_due = fresh(I::SkyPicture) || new_stage || !std::equal(words.begin(), words.end(), sky_drawn_.begin(), sky_drawn_.end());
        if (out.sky_due) {
            sky_drawn_.assign(words.begin(), words.end());
            const GpuBind frame = b.constants(0, about);
            const std::uint32_t x = over(kPictureSide * 3, 8), y = over(kPictureSide * 2, 8);
            b.compute(GpuPart::Sky, "celestial_sky.hlsl", "picture", {frame, b.read(0, I::SkyCube), smooth, b.write(0, stars ? I::SkyBase : I::SkyPicture)}, x, y);
            if (stars) {
                b.compute(GpuPart::Sky, "sky_stars.hlsl", "picture", {frame, b.read(0, I::StarCells), b.read(1, I::Stars), b.read(3, I::SkyBase), b.write(0, I::SkyPicture)}, x, y);
            }
        }
        // The tracer reads the picture at its t7.
        b.renderer(RendererStep::Trace, I::Lit);
        b.also(out.passes.back(), b.read(7, I::SkyPicture));
    } else {
        const EnhancedFrame& e = out.enhanced;
        for (std::uint32_t n = 0; n < e.sun.size(); ++n) {
            b.work(GpuWork::SunMap, GpuPart::SunMaps, I::SunMaps, GpuState::Target, n);
        }
        for (std::uint32_t n = 0; n < e.faces.size(); ++n) {
            b.work(GpuWork::LampFace, GpuPart::LampMaps, I::LampAtlas, GpuState::Target, n);
        }
        const GpuBind frame = b.constants(0, e.frame);
        const GpuBind nearer = Builder::sampler(c.whole ? 2 : 1, GpuSampler::NoNearer);

        uint2 from{w, h};
        for (std::uint32_t n = 0; n < find(out.targets, I::Depths)->levels; ++n) {
            const uint2 to{over(from.x, 2), over(from.y, 2)};
            const GpuBind step = b.constants(1, Step{from, to, n, {}});
            if (n == 0) {
                b.compute(GpuPart::Occlusion, "ssr_trace.hlsl", "pyramid_first", {frame, step, b.read(0, I::Depth), b.write(0, I::Depths, 0)}, over(to.x, 8), over(to.y, 8));
            } else {
                b.compute(GpuPart::Occlusion, "ssr_trace.hlsl", "pyramid", {step, b.read(1, I::Depths, n - 1, 1), b.write(0, I::Depths, n)}, over(to.x, 8), over(to.y, 8));
            }
            from = to;
        }
        if (!c.whole) {
            b.compute(GpuPart::SunShadow, "csm_shadows.hlsl", "main", {frame, b.read(0, I::Depth), b.read(1, I::SunMaps), smooth, nearer, b.write(0, I::SunRaw)}, across, down);
            b.compute(GpuPart::SunShadow, "csm_shadows.hlsl", "even", {frame, b.read(0, I::Depth), b.read(2, I::SunRaw), b.write(1, I::SunSeen)}, across, down);
        }
        const I kept = v.eye.number % 2 == 0 ? I::OcclusionA : I::OcclusionB, before = kept == I::OcclusionA ? I::OcclusionB : I::OcclusionA;
        b.compute(GpuPart::Occlusion, "bent_gtao.hlsl", "main", {frame, b.read(0, I::Depths), b.write(0, I::OcclusionRaw)}, half_across, half_down);
        b.compute(GpuPart::Occlusion, "bent_gtao.hlsl", "settle",
                  {frame, b.read(0, I::Depths), b.read(1, I::OcclusionRaw), b.read(2, I::Motion), b.read(3, before), b.write(1, kept)}, half_across, half_down);

        if (stage.light.probes != nullptr) {
            b.compute(GpuPart::Light, "probe_gather.hlsl", "main", {frame, b.read(0, I::Depths), b.read(1, I::Probes), b.write(0, I::Gathered)}, half_across, half_down);
        } else {
            b.work(GpuWork::Clear, GpuPart::Light, I::Gathered, GpuState::Copy);
        }
        const GpuBind gathered = b.read(7, I::Gathered);
        const GpuBind linear = Builder::sampler(1, GpuSampler::LinearClamp), data = b.read(4, I::FrameData), ids = b.read(6, I::Visibility);
        const uint4 decal_count{out.decals, 0, 0, 0};
        if (c.whole) {
            b.compute(GpuPart::Light, "enhanced_shade.hlsl", "whole",
                      {b.constants(1, decal_count, kPassConstants), b.read(20, I::Decals), data, ids, gathered, b.read(10, kept), b.read(16, I::Depths), b.read(17, I::SkyCube), b.read(18, I::Probes), b.read(19, I::SunMaps), b.read(30, I::LampAtlas),
                       linear, nearer, b.write(0, I::Lit)},
                      across, down, true);
        } else {
            b.compute(GpuPart::Surface, "enhanced_shade.hlsl", "surface",
                      {data, ids, b.write(1, I::Colour), b.write(2, I::Face), b.write(3, I::Numbers), b.write(4, I::OwnLight)}, across, down, true);
            // The decals on the surfaces before the mirrors and the light read them: each pixel's images in place.
            if (out.decals > 0) {
                b.compute(GpuPart::Surface, "surface_decals.hlsl", "main",
                          {b.constants(1, decal_count, kPassConstants), data, b.read(5, I::Depth), ids, b.read(20, I::Decals), b.write(1, I::Colour), b.write(2, I::Face),
                           b.write(3, I::Numbers)},
                          across, down, true);
            }
            b.compute(GpuPart::Mirrors, "ssr_trace.hlsl", "main",
                      {frame, b.read(1, I::Depths), b.read(2, I::Face), b.read(3, I::Numbers), b.read(4, I::Motion), b.read(5, I::LightBefore), smooth, b.write(1, I::Mirrors)},
                      half_across, half_down);
            const GpuBind depth = b.read(5, I::Depth), colour = b.read(12, I::Colour), face = b.read(13, I::Face), numbers = b.read(14, I::Numbers);
            b.compute(GpuPart::Light, "enhanced_shade.hlsl", "main",
                      {data, depth, ids, gathered, b.read(9, I::SunSeen), b.read(10, kept), b.read(11, I::Mirrors), colour, face, numbers, b.read(15, I::OwnLight),
                       b.read(16, I::Depths), b.read(17, I::SkyCube), b.read(18, I::Probes), linear, b.write(0, I::Lit)},
                      across, down, true);
            if (e.lamp_pixels.x > 0) {
                const uint4 first{e.lamp_first.x, e.lamp_first.y, 0, 0};
                b.compute(GpuPart::Lamps, "local_shadows.hlsl", "main",
                          {b.constants(1, first, kPassConstants), data, depth, ids, colour, face, numbers, b.read(30, I::LampAtlas), linear,
                           Builder::sampler(2, GpuSampler::NoNearer), b.write(0, I::Lit)},
                          over(e.lamp_pixels.x, 8), over(e.lamp_pixels.y, 8), true);
            }
        }
    }

    // The sky where nothing stands, and its stars.
    const GpuBind sky = b.constants(0, sky_frame(v, stage, false));
    b.compute(GpuPart::Sky, "celestial_sky.hlsl", "main", {sky, b.read(0, I::SkyCube), b.read(1, I::Depth), smooth, b.write(0, I::Lit)}, across, down);
    if (stars) {
        b.compute(GpuPart::Sky, "sky_stars.hlsl", "main",
                  {sky, b.read(0, I::StarCells), b.read(1, I::Stars), b.read(2, I::Depth), b.read(3, I::Lit), b.write(0, I::Light)}, across, down);
    }
    if (const GpuTarget* keep = find(out.targets, I::LightBefore)) {
        uint2 from{w, h};
        for (std::uint32_t n = 0; n < keep->levels; ++n) {
            const uint2 to{at_level(keep->width, n), at_level(keep->height, n)};
            b.compute(GpuPart::Mirrors, "ssr_trace.hlsl", "keep",
                      {b.constants(1, Step{from, to, n, {}}), n == 0 ? b.read(5, out.light) : b.read(5, I::LightBefore, n - 1, 1), b.write(1, I::LightBefore, n)}, over(to.x, 8),
                      over(to.y, 8));
            from = to;
        }
    }
    b.renderer(RendererStep::Air, out.light);

    // The last steps, the same list for both pictures.
    PostView last;
    last.width = v.width, last.height = v.height;
    last.scene_width = w, last.scene_height = h;
    last.seconds = v.eye.seconds;
    last.shot = static_cast<std::uint32_t>(v.eye.shot);
    last.number = v.eye.number;
    last.half_width = v.half_width, last.half_height = v.half_height;
    last.far_depth = v.eye.depth.z;
    std::copy(std::begin(v.eye.view), std::end(v.eye.view), last.view);
    const CelestialState& now = *stage.light.now;
    out.post = post_frame(last, *stage.light.light, now.exposure_low(), now.exposure_high(), display, post);
    out.bloom = post.bloom;
    out.lens = post.lens;
    out.lens.away = v.eye.depth;  // the depth target's terms are the renderer's
    const GpuBind post_words = b.constants(0, out.post);
    std::optional<GpuBind> lens_words;
    bool upscaled = false;
    for (const PostPass& p : post_plan(out.post, post.bloom, post.lens)) {
        if ((p.bloom || std::string_view(p.file) == "hdr_lens.hlsl") && !upscaled) {
            b.renderer(RendererStep::Upscale, out.light, GpuState::Read);
            upscaled = true;
        }
        const bool sharpens = std::string_view(p.file) == "rcas_sharpen.hlsl";
        if (sharpens) {
            b.renderer(RendererStep::Mods, I::Signal);
        }
        std::vector<GpuBind> binds{p.bloom ? b.constants(0, p.step) : post_words};
        if (p.lens) {
            if (!lens_words) {
                lens_words = b.constants(1, out.lens);
            }
            binds.push_back(*lens_words);
        }
        for (std::uint32_t n = 0; n < std::size(p.read); ++n) {
            if (const I image = image_of(p.read[n].image, out.light); image != I::None) {
                binds.push_back(b.read(n, image, p.read[n].level, 1));
            }
        }
        for (std::uint32_t n = 0; n < std::size(p.write); ++n) {
            if (const I image = image_of(p.write[n].image, out.light); image != I::None) {
                binds.push_back(b.write(n, image, p.write[n].level));
            }
        }
        if (p.bloom || p.samples) {
            binds.push_back(smooth);
        }
        const bool eye = std::string_view(p.file) == "hdr_exposure.hlsl";
        b.compute(eye ? GpuPart::Eye : p.bloom ? GpuPart::Bloom : GpuPart::Last, p.file, p.entry, std::move(binds), p.groups_x, p.groups_y);
    }
    b.renderer(RendererStep::Show);
    return out;
}

// ---- What a list is held to.
namespace {

std::string called(const GpuPass& p) { return std::string(p.file) + " " + p.entry; }
bool has(std::span<const I> images, I image) { return std::find(images.begin(), images.end(), image) != images.end(); }
bool is(const GpuPass& p, std::string_view entry) { return p.work == GpuWork::Compute && entry == p.entry; }

// The four rules of the header.
std::string rules_fault(const GpuPlan& plan) {
    // A cut reaches what keeps something.
    const auto shot = static_cast<std::uint32_t>(plan.shot);
    if (plan.post.shot != shot) {
        return "the eye is given another shot than the frame's";
    }
    const PbrFrame& f = plan.enhanced.frame;
    if (plan.mode == PictureMode::Enhanced && (f.shot != shot || ((f.flags & kPbrHistory) != 0) != plan.enhanced.history)) {
        return "the passes are given another shot than the frame's";
    }

    // The one list of last steps, whichever picture it is.
    std::vector<const GpuPass*> last;
    for (const GpuPass& p : plan.passes) {
        if (p.work == GpuWork::Compute && (p.part == GpuPart::Eye || p.part == GpuPart::Bloom || p.part == GpuPart::Last)) {
            last.push_back(&p);
        }
    }
    const std::vector<PostPass> want = post_plan(plan.post, plan.bloom, plan.lens);
    if (last.size() != want.size()) {
        return "the picture's last steps are " + std::to_string(last.size()) + " and not the " + std::to_string(want.size()) + " of post_plan";
    }
    for (std::size_t n = 0; n < want.size(); ++n) {
        const GpuPass& p = *last[n];
        const PostPass& q = want[n];
        bool same = std::string_view(p.file) == q.file && std::string_view(p.entry) == q.entry && p.groups[0] == q.groups_x && p.groups[1] == q.groups_y;
        for (const GpuBind& b : p.binds) {
            if (b.use == GpuUse::Constants) {
                const bool lens = q.lens && b.number == 1;
                const std::size_t size = q.bloom ? sizeof q.step : lens ? sizeof plan.lens : sizeof plan.post;
                if (b.at + size > plan.constants.size()) {
                    return called(p) + " has constants past their end";
                }
                const void* want_words = q.bloom ? static_cast<const void*>(&q.step) : lens ? static_cast<const void*>(&plan.lens) : &plan.post;
                same = same && std::memcmp(plan.constants.data() + b.at, want_words, size) == 0;
            } else if (b.use == GpuUse::Read) {
                same = same && b.number < std::size(q.read) && image_of(q.read[b.number].image, plan.light) == b.image && q.read[b.number].level == b.level;
            } else if (b.use == GpuUse::Write) {
                same = same && b.number < std::size(q.write) && image_of(q.write[b.number].image, plan.light) == b.image && q.write[b.number].level == b.level;
            }
        }
        if (!same) {
            return called(p) + " is not the step post_plan has there";
        }
    }

    // The sky about the eye before the tracer reads it.
    if (plan.mode == PictureMode::Traced) {
        bool traced = false, drawn = !plan.sky_due && !has(plan.fresh, I::SkyPicture);
        for (const GpuPass& p : plan.passes) {
            if (is(p, "picture") && traced) {
                return "the sky about the eye is drawn after the tracer read it";
            }
            drawn |= is(p, "picture") && std::any_of(p.binds.begin(), p.binds.end(), [](const GpuBind& b) { return b.use == GpuUse::Write && b.image == I::SkyPicture; });
            traced |= p.work == GpuWork::Renderer && p.step == RendererStep::Trace;
        }
        if (!traced || !drawn) {
            return "the tracer reads a sky that was not drawn for it";
        }
    }

    for (const I image : {I::Bins, I::Eye}) {
        if (has(plan.fresh, image) && std::none_of(plan.passes.begin(), plan.passes.end(), [image](const GpuPass& p) { return p.work == GpuWork::Clear && p.image == image; })) {
            return std::string(gpu_image_name(image)) + " does not start from zeros";
        }
    }
    return {};
}

}  // namespace

std::string gpu_plan_fault(const GpuPlan& plan) {
    if (std::string why = rules_fault(plan); !why.empty()) {
        return why;
    }
    // Each image in the use a pass has for it, and nothing read that nothing wrote.
    using One = std::pair<I, std::uint32_t>;
    std::map<One, GpuState> in;
    std::set<One> written;
    for (const GpuTarget& t : plan.targets) {
        for (std::uint32_t n = 0; n < t.levels && t.kept && !has(plan.fresh, t.image); ++n) {
            written.insert({t.image, n});
        }
    }
    const bool history = plan.mode == PictureMode::Enhanced && plan.enhanced.history;
    for (const GpuPass& p : plan.passes) {
        std::set<One> reads, writes;
        for (const GpuBind& b : p.binds) {
            if (b.use == GpuUse::Constants && (b.at % kConstantsAlign != 0 || b.bytes == 0 || std::size_t{b.at} + b.bytes > plan.constants.size())) {
                return called(p) + " has constants past their end";
            }
            if ((b.use == GpuUse::Read || b.use == GpuUse::Write) && !renderers(b.image)) {
                const GpuTarget* t = find(plan.targets, b.image);
                if (t == nullptr || b.level + std::max(b.levels, 1u) > t->levels) {
                    return called(p) + " binds " + gpu_image_name(b.image) + ", which is not made";
                }
                for (std::uint32_t n = b.level; n < (b.levels == 0 ? t->levels : b.level + b.levels); ++n) {
                    (b.use == GpuUse::Read ? reads : writes).insert({b.image, n});
                }
            }
        }
        for (const One& one : writes) {
            if (reads.contains(one)) {
                return called(p) + " reads and writes " + gpu_image_name(one.first);
            }
        }
        for (const GpuChange& c : p.changes) {
            const GpuTarget* t = find(plan.targets, c.image);
            if (t == nullptr) {
                return std::string(gpu_image_name(c.image)) + " changes its use and is not made";
            }
            for (std::uint32_t n = c.level == kEveryLevel ? 0 : c.level; n < (c.level == kEveryLevel ? t->levels : c.level + 1); ++n) {
                const auto at = in.find({c.image, n});
                if (at != in.end() ? at->second != c.from : (c.from == GpuState::New) != has(plan.fresh, c.image) && (c.from != GpuState::New || t->kept)) {
                    return std::string(gpu_image_name(c.image)) + " is not in the use it is taken from";
                }
                in[{c.image, n}] = c.to;
            }
        }
        // One that no pass of this frame has changed yet is as the last one left it.
        const auto wrong_use = [&](const One& one, GpuState want) {
            const auto at = in.find(one);
            return at != in.end() ? at->second != want : want != GpuState::Read || has(plan.fresh, one.first);
        };
        for (const One& one : reads) {
            if (wrong_use(one, GpuState::Read)) {
                return called(p) + " reads " + gpu_image_name(one.first) + " while it is in another use";
            }
            // The frame before's are not looked at where the frame's flags say there is none, and a map is drawn before
            // the flags or a lamp's number name it.
            const bool before = one.first == I::LightBefore || one.first == I::OcclusionA || one.first == I::OcclusionB;
            const bool map = one.first == I::SunMaps || one.first == I::LampAtlas;
            if (!written.contains(one) && !(before && !history) && !map) {
                return called(p) + " reads " + gpu_image_name(one.first) + ", which nothing wrote";
            }
        }
        for (const One& one : writes) {
            if (wrong_use(one, GpuState::Write)) {
                return called(p) + " writes " + gpu_image_name(one.first) + " while it is in another use";
            }
            written.insert(one);
        }
        if (p.work == GpuWork::Compute && (p.groups[0] == 0 || p.groups[1] == 0 || p.groups[2] == 0 || p.groups[0] > 65535 || p.groups[1] > 65535)) {
            return called(p) + " has no groups, or too many";
        }
        const bool renderer_writes = p.work == GpuWork::Renderer && p.step != RendererStep::Upscale && p.image != I::None;
        if (p.work == GpuWork::Clear || p.work == GpuWork::Fill || renderer_writes) {
            for (std::uint32_t n = 0; n < find(plan.targets, p.image)->levels; ++n) {
                written.insert({p.image, n});
            }
        }
    }
    if (plan.mode == PictureMode::Enhanced && (plan.enhanced.frame.flags & kPbrSunMapped) != 0 && has(plan.fresh, I::SunMaps) && plan.enhanced.sun.size() != kPbrSunMaps) {
        return "the sun's maps are read before they are drawn";
    }
    if (plan.mode == PictureMode::Enhanced) {
        return lamp_atlas_fault(plan.enhanced.lamps, plan.enhanced.faces, find(plan.targets, I::LampAtlas)->width / 12);
    }
    return {};
}

std::vector<std::string> gpu_bind_lines(std::span<const GpuPlan> plans) {
    std::set<std::string> out;
    for (const GpuPlan& plan : plans) {
        for (const GpuPass& p : plan.passes) {
            if (p.work == GpuWork::SunMap || p.work == GpuWork::LampFace) {
                for (const GpuProgram& drawn : gpu_caster_programs()) {
                    out.insert(std::string(drawn.file) + " " + drawn.entry + " scene");
                }
            }
            if (p.work != GpuWork::Compute) {
                continue;
            }
            std::string line = std::string(p.file) + " " + p.entry;
            std::vector<GpuBind> binds = p.binds;
            std::sort(binds.begin(), binds.end(), [](const GpuBind& a, const GpuBind& b) { return a.use != b.use ? a.use < b.use : a.number < b.number; });
            for (const GpuBind& b : binds) {
                line += std::string(" ") + "btus"[static_cast<int>(b.use)] + std::to_string(b.number);
            }
            out.insert(line + (p.scene ? " scene" : ""));
        }
    }
    return {out.begin(), out.end()};
}

}  // namespace galaxy::pbr
