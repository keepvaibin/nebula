// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/pbr/hdr_post.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>
#include <utility>

namespace galaxy::pbr {
namespace {

std::uint32_t over(std::uint32_t pixels, std::uint32_t group) { return (pixels + group - 1) / group; }

// As a linear, clamped sampler reads a picture at `uv`.
float3 sample(const BloomPicture& p, float u, float v) {
    const float x = u * static_cast<float>(p.width) - 0.5f, y = v * static_cast<float>(p.height) - 0.5f;
    const float fx = std::floor(x), fy = std::floor(y);
    const float ax = x - fx, ay = y - fy;
    const auto at = [&](float px, float py) {
        const int ix = std::clamp(static_cast<int>(px), 0, p.width - 1), iy = std::clamp(static_cast<int>(py), 0, p.height - 1);
        const float3 c = p.at(ix, iy);
        const bool whole = std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z);
        return whole ? max(c, float3()) : float3();
    };
    return lerp(lerp(at(fx, fy), at(fx + 1.0f, fy), ax), lerp(at(fx, fy + 1.0f), at(fx + 1.0f, fy + 1.0f), ax), ay);
}

// The lens's reads of the scene's depth, as hdr_lens.hlsl away_at.
struct LensDepth {
    std::span<const float> depth;
    const PostFrame& f;
    const PostLens& l;
    float away(float u, float v) const {
        const float hu = saturate(u), hv = saturate(v);
        const uint x = std::min(static_cast<uint>(hu * static_cast<float>(f.scene_size.x)), f.scene_size.x - 1);
        const uint y = std::min(static_cast<uint>(hv * static_cast<float>(f.scene_size.y)), f.scene_size.y - 1);
        return lens_away(l, depth[std::size_t{y} * f.scene_size.x + x]);
    }
};

}  // namespace

void post_lens_of(const NebulaScreenLens& r, float clock, PostChoices& c) {
    const auto held = [](float v, float least, float most) { return std::isfinite(v) ? std::clamp(v, least, most) : least; };
    PostLens& l = c.lens;
    l = PostLens{};
    l.clock = std::isfinite(clock) ? clock : 0.0f;
    l.focus_most = held(r.focus_most, 0.0f, 0.05f);
    l.focus_near = held(r.focus_near, 1e-3f, 1e9f);
    l.focus_far = held(r.focus_far, 0.0f, 1e9f);
    l.sweep_centre = {held(r.sweep_centre[0], -1.0f, 1.0f), held(r.sweep_centre[1], -1.0f, 1.0f)};
    l.sweep_length = held(r.sweep_length, 0.0f, 0.9f);
    l.sweep_keep = held(r.sweep_keep, 0.0f, 0.98f);
    l.sweep_beyond = held(r.sweep_beyond, 0.0f, 1e9f);
    l.haze_strength = held(r.haze_strength, 0.0f, 0.05f);
    l.haze_near = held(r.haze_near, 0.0f, 1e9f);
    l.frost = held(r.frost, 0.0f, 1.0f);
    const float3 tint{held(r.grade_tint[0], 0.0f, 1e3f), held(r.grade_tint[1], 0.0f, 1e3f), held(r.grade_tint[2], 0.0f, 1e3f)};
    const float grey = pbr_luminance(tint);
    l.grade_tint = grey > 1e-6f ? tint / grey : float3(1.0f, 1.0f, 1.0f);
    l.grade_share = grey > 1e-6f ? held(r.grade_share, 0.0f, 1.0f) : 0.0f;
    const float edge = held(r.field_edge[3], 0.0f, 1.0f);
    l.field_glow = pbr_srgb_decode({held(r.field_edge[0], 0.0f, 1.0f), held(r.field_edge[1], 0.0f, 1.0f), held(r.field_edge[2], 0.0f, 1.0f)}) * edge;
    l.field_width = held(r.field_width, 0.0f, 0.2f);
    l.field_inside = r.field_inside != 0 ? 1u : 0u;
    for (uint n = 0; n < std::min<uint>(r.field_count, kLensShapes); ++n) {
        const NebulaLensShape& from = r.field_shapes[n];
        if (from.kind < kLensSphere || from.kind > kLensConeDown || !(from.least_scale > 0.0f)) {
            continue;  // a volume the game's own test takes as nothing
        }
        LensShape& s = l.shapes[l.field_count++];
        for (int row = 0; row < 3; ++row) {
            s.rows[row] = {from.rows[row][0], from.rows[row][1], from.rows[row][2], from.rows[row][3]};
        }
        s.size = {from.radius, from.height, from.least_scale, static_cast<float>(from.kind)};
    }
    // The beams: each face standing in one takes the game's colour (decoded) by its alpha; its air across its mean width
    // sends kLensBeamAir of that.
    for (uint n = 0; n < std::min<uint>(r.beam_count, kLensBeams); ++n) {
        const NebulaLensBeam& from = r.beams[n];
        const float sides = from.radius_from + from.radius_to;
        if (!(from.height > 0.0f) || !(from.least_scale > 0.0f) || !(sides > 0.0f) || !(from.radius_from >= 0.0f) || !(from.radius_to >= 0.0f) ||
            !std::isfinite(sides + from.height + from.least_scale)) {
            continue;
        }
        LensBeam& b = l.beams[l.beam_count++];
        for (int row = 0; row < 3; ++row) {
            b.rows[row] = {from.rows[row][0], from.rows[row][1], from.rows[row][2], from.rows[row][3]};
        }
        b.size = {from.radius_from, from.radius_to, from.height, from.least_scale};
        const float3 colour = pbr_srgb_decode({held(from.colour[0], 0.0f, 1.0f), held(from.colour[1], 0.0f, 1.0f), held(from.colour[2], 0.0f, 1.0f)}) *
                              held(from.colour[3], 0.0f, 1.0f);
        b.light = {colour.x, colour.y, colour.z, kLensBeamAir};
    }
    c.flare *= held(r.flare, 0.0f, 1.0f);
}

std::vector<const char*> lens_entries(const PostLens& l) {
    std::vector<const char*> out;
    if (l.field_count > 0 || l.beam_count > 0) {
        out.push_back("field");
    }
    if (l.haze_strength > 0.0f || l.frost > 0.0f) {
        out.push_back("haze");
    }
    if (l.focus_most > 0.0f) {
        out.push_back("focus");
    }
    if (l.sweep_length > 0.0f || l.grade_share > 0.0f) {
        out.push_back("sweep");
    }
    return out;
}

BloomPicture post_lens(const BloomPicture& light, std::span<const float> depth, const PostFrame& f, const PostLens& l) {
    BloomPicture from = light;
    const LensDepth d{depth, f, l};
    const float w = static_cast<float>(light.width), h = static_cast<float>(light.height);
    for (const char* entry : lens_entries(l)) {
        const std::string_view e = entry;
        BloomPicture to(light.width, light.height);
        // As hdr_lens.hlsl halve.
        BloomPicture half;
        if (e == "focus") {
            half = BloomPicture(std::max(light.width / 2, 1), std::max(light.height / 2, 1));
            for (int y = 0; y < half.height; ++y) {
                for (int x = 0; x < half.width; ++x) {
                    float3 sum;
                    for (int n = 0; n < 4; ++n) {
                        const float3 c = from.at(std::min(x * 2 + (n & 1), light.width - 1), std::min(y * 2 + (n >> 1), light.height - 1));
                        sum = sum + ((std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z)) ? max(c, float3()) : float3());
                    }
                    half.at(x, y) = sum * 0.25f;
                }
            }
        }
        for (int y = 0; y < light.height; ++y) {
            for (int x = 0; x < light.width; ++x) {
                const float u = (static_cast<float>(x) + 0.5f) / w, v = (static_cast<float>(y) + 0.5f) / h;
                const float3 own = sample(from, u, v);
                float3& out = to.at(x, y);
                if (e == "field") {
                    const float z = d.away(u, v);
                    out = lens_lit(f, l, max(from.at(x, y), float3()), lens_place(f, float2(u, v), z), z);
                } else if (e == "haze") {
                    const float2 off = lens_haze_offset(f, l, float2(u, v), d.away(u, v));
                    const float mu = u + off.x, mv = v + off.y;
                    const bool behind = lens_haze_depth(l, d.away(mu, mv)) > 0.0f || lens_frost_edge(f, l, float2(u, v)) > 0.0f;
                    out = lens_frost(f, l, behind ? sample(from, mu, mv) : own, float2(u, v));
                } else if (e == "focus") {
                    const float z = d.away(u, v);
                    const float mine = lens_circle(l, z) * h, most = l.focus_most * h;
                    const float3 kept = max(from.at(x, y), float3());
                    if (lens_focus_mix(mine) <= 0.0f) {
                        out = kept;
                        continue;
                    }
                    float weight = lens_own_weight(mine);
                    float3 sum = sample(half, u, v) * weight;
                    for (uint n = 0; n < kLensDisc; ++n) {
                        const float2 at = lens_disc(n) * most;
                        const float su = u + at.x / w, sv = v + at.y / h;
                        const float zs = d.away(su, sv);
                        const float sw = lens_disc_weight(std::sqrt(at.x * at.x + at.y * at.y), lens_circle(l, zs) * h, mine, zs > z);
                        sum = sum + sample(half, su, sv) * sw;
                        weight += sw;
                    }
                    out = lerp(kept, sum / std::max(weight, 1e-6f), lens_focus_mix(mine));
                } else {
                    float3 c = own;
                    if (l.sweep_length > 0.0f) {
                        float3 sum;
                        float weight = 0.0f;
                        for (uint n = 0; n < kLensSweep; ++n) {
                            const float sw = lens_sweep_weight(l, n);
                            const float2 at = lens_sweep_place(l, float2(u, v), n);
                            sum = sum + sample(from, at.x, at.y) * sw;
                            weight += sw;
                        }
                        c = lerp(own, sum / std::max(weight, 1e-6f), lens_sweep_depth(l, d.away(u, v)));
                    }
                    out = lens_grade(l, c);
                }
            }
        }
        from = std::move(to);
    }
    return from;
}

PostFrame post_frame(const PostView& v, const StageLight& light, float exposure_low, float exposure_high, const Display& display, const PostChoices& c) {
    const StageLight::Sun& sun = light.sun();
    PostFrame f{};
    f.size = {v.width, v.height};
    f.scene_size = {v.scene_width, v.scene_height};
    f.seconds = v.seconds;
    f.shot = v.shot;
    f.white_low = exposure_low;
    f.white_high = exposure_high;
    f.sun_toward = StageLight::to_eye(v.view, sun.toward);
    f.sun_radius = sun.body == kNoSun ? 0.0f : sun.angular_radius;
    f.sun_light = sun.illuminance / 100.0f;
    f.flare = c.flare;
    f.half_view = {v.half_width, v.half_height};
    f.far_depth = v.far_depth;
    f.sharpen = c.sharpen >= 0.0f ? saturate(c.sharpen) : rcas_strength(static_cast<float>(v.height) / static_cast<float>(std::max(v.scene_height, 1u)));
    f.paper = display.signal == DisplaySignal::Srgb ? kPbrReferenceNits : max(display.paper, 1.0f);
    f.headroom = display.headroom();
    f.signal = static_cast<uint>(display.signal);
    f.steps = c.output_bits == 0 || display.signal == DisplaySignal::ScRgb ? 0.0f : static_cast<float>((1u << c.output_bits) - 1u);
    f.grade_slope = c.grade_slope;
    f.grade_saturation = c.saturation;
    f.grade_offset = c.grade_offset;
    f.number = v.number;
    f.grade_power = c.grade_power;
    f.own_exposure = c.own_exposure;
    return f;
}

std::vector<PostPass> post_plan(const PostFrame& f, const BloomSettings& bloom, const PostLens& lens) {
    using I = PostImage;
    std::vector<PostPass> out;
    out.push_back({"hdr_exposure.hlsl", "histogram", {{I::Light}}, {{I::Bins}}, over(f.scene_size.x, 16), over(f.scene_size.y, 16), false, {}});
    out.push_back({"hdr_exposure.hlsl", "settle", {{I::None}, {I::Depth}}, {{I::Bins}, {I::Eye}}, 1, 1, false, {}});

    // The lens: each pass reads the one before, the last writes Lensed, so two images take every turn.
    const std::vector<const char*> entries = lens_entries(lens);
    I picture = I::Upscaled;
    for (std::size_t n = 0; n < entries.size(); ++n) {
        const I to = (entries.size() - n) % 2 == 1 ? I::Lensed : I::Lens;
        const bool focus = std::string_view(entries[n]) == "focus";
        if (focus) {
            out.push_back({"hdr_lens.hlsl", "halve", {{picture}}, {{I::LensHalf}}, over(std::max(f.size.x / 2, 1u), 8), over(std::max(f.size.y / 2, 1u), 8), false, {}});
        }
        PostPass p{"hdr_lens.hlsl", entries[n], {{picture}, {I::Depth}, {focus ? I::LensHalf : I::None}}, {{to}}, over(f.size.x, 8), over(f.size.y, 8), false, {}};
        p.lens = true;
        // The field reads the picture by Load alone (hdr_lens.hlsl light_at is the others'): it is given no sampler.
        p.samples = std::string_view(entries[n]) != "field";
        out.push_back(p);
        picture = to;
    }

    std::array<uint2, kBloomLevels> size;
    uint2 from = f.size;
    for (uint n = 0; n < kBloomLevels; ++n) {
        size[n] = {std::max(from.x / 2, 1u), std::max(from.y / 2, 1u)};
        from = size[n];
    }
    const auto step = [&](const char* entry, PostUse read, PostUse same, PostUse write, uint2 read_size, uint2 to, bool first, float share) {
        const BloomStep s{{1.0f / static_cast<float>(read_size.x), 1.0f / static_cast<float>(read_size.y)}, to, first ? 1u : 0u, share, bloom.radius, 0.0f};
        out.push_back({"karis_bloom.hlsl", entry, {read, same}, {write}, over(to.x, 8), over(to.y, 8), true, s});
    };
    for (uint n = 0; n < kBloomLevels; ++n) {
        step("down", n == 0 ? PostUse{picture} : PostUse{I::Bloom, n - 1}, {}, {I::Bloom, n}, n == 0 ? f.size : size[n - 1], size[n], n == 0, 0.0f);
    }
    for (uint n = kBloomLevels - 1; n > 0; --n) {
        step("up", {n == kBloomLevels - 1 ? I::Bloom : I::BloomWide, n}, {I::Bloom, n - 1}, {I::BloomWide, n - 1}, size[n], size[n - 1], false, bloom.spread);
    }
    step("mix", {I::BloomWide, 0}, {picture}, {I::Bloomed}, size[0], f.size, false, bloom.share);

    const std::uint32_t across = over(f.size.x, 8), down = over(f.size.y, 8);
    out.push_back({"hdr_post_composite.hlsl", "tone", {{I::Bloomed}, {I::Eye}}, {{I::Signal}}, across, down, false, {}});
    out.push_back({"rcas_sharpen.hlsl", "main", {{I::Signal}}, {{I::Sharpened}}, across, down, false, {}});
    out.push_back({"hdr_post_composite.hlsl", "finish", {{I::Sharpened}, {I::None}, {I::Interface}, {I::Noise}}, {{I::None}, {I::Output}}, across, down, false, {}});
    return out;
}

std::vector<float> blue_noise_tile() {
    constexpr std::uint32_t kSide = kNoiseSide, kAll = kSide * kSide, kFirst = kAll / 10;
    // How near a point is to every other, round the tile's edges: a bell of 1.5 pixels.
    std::array<float, kAll> bell;
    for (std::uint32_t n = 0; n < kAll; ++n) {
        const auto away = [](std::uint32_t d) { return static_cast<float>(std::min(d, kSide - d)); };
        const float x = away(n % kSide), y = away(n / kSide);
        bell[n] = std::exp(-(x * x + y * y) / (2.0f * 1.5f * 1.5f));
    }
    std::vector<float> near_(kAll, 0.0f);
    std::vector<bool> set(kAll, false);
    const auto change = [&](std::uint32_t at, bool on) {
        set[at] = on;
        const float by = on ? 1.0f : -1.0f;
        const std::uint32_t ax = at % kSide, ay = at / kSide;
        for (std::uint32_t y = 0; y < kSide; ++y) {
            for (std::uint32_t x = 0; x < kSide; ++x) {
                near_[y * kSide + x] += by * bell[((y - ay) & (kSide - 1)) * kSide + ((x - ax) & (kSide - 1))];
            }
        }
    };
    // The most crowded of the set points, or the emptiest of the others.
    const auto find = [&](bool among_set) {
        std::uint32_t best = kAll;
        for (std::uint32_t n = 0; n < kAll; ++n) {
            if (set[n] == among_set && (best == kAll || (among_set ? near_[n] > near_[best] : near_[n] < near_[best]))) {
                best = n;
            }
        }
        return best;
    };
    std::uint32_t random = 0x9E3779B9u;
    for (std::uint32_t n = 0; n < kFirst;) {
        random ^= random << 13, random ^= random >> 17, random ^= random << 5;
        if (const std::uint32_t at = random % kAll; !set[at]) {
            change(at, true);
            ++n;
        }
    }
    // The first points moved about until none is crowded.
    for (std::uint32_t turn = 0; turn < kAll; ++turn) {
        const std::uint32_t crowded = find(true);
        change(crowded, false);
        const std::uint32_t empty = find(false);
        change(empty, true);
        if (empty == crowded) {
            break;
        }
    }
    const std::vector<bool> first_set = set;
    const std::vector<float> first_near = near_;
    std::vector<std::uint32_t> rank(kAll, 0);
    for (std::uint32_t n = kFirst; n-- > 0;) {
        const std::uint32_t at = find(true);
        rank[at] = n;
        change(at, false);
    }
    set = first_set;
    near_ = first_near;
    for (std::uint32_t n = kFirst; n < kAll; ++n) {
        const std::uint32_t at = find(false);
        rank[at] = n;
        change(at, true);
    }
    std::vector<float> out(kAll);
    std::transform(rank.begin(), rank.end(), out.begin(), [](std::uint32_t r) { return (static_cast<float>(r) + 0.5f) / static_cast<float>(kAll); });
    return out;
}

float post_meter(std::span<const float3> light, const PostFrame& f) {
    std::array<float, kEyeBins> bins{};
    for (const float3& c : light) {
        const bool whole = std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z);
        bins[eye_bin(whole ? pbr_luminance(max(c, float3())) * kPbrReferenceNits : 0.0f)] += 1.0f;
    }
    const auto all = static_cast<float>(light.size());
    float before = 0.0f, counted = 0.0f, sum = 0.0f;
    for (uint k = 0; k < kEyeBins; ++k) {
        const float part = eye_counted(before, bins[k], all);
        sum += part * eye_bin_middle(k);
        counted += part;
        before += bins[k];
    }
    return counted > 0.0f ? sum / counted : log2(f.white_low * kPbrMidGrey);
}

std::vector<float3> post_picture(const BloomPicture& light, const PostFrame& f, const BloomSettings& settings, PostEye& eye, float sun_seen, const PostInterface& over_,
                                 std::span<const float> noise) {
    return post_picture(light, {}, f, settings, PostLens{}, eye, sun_seen, over_, noise);
}

std::vector<float3> post_picture(const BloomPicture& light, std::span<const float> depth, const PostFrame& f, const BloomSettings& settings, const PostLens& lens,
                                 PostEye& eye, float sun_seen, const PostInterface& over_, std::span<const float> noise) {
    eye = eye_settle(eye, f, post_meter(light.light, f), sun_seen * flare_edge(f));
    const BloomPicture bloomed = bloom(lens_entries(lens).empty() ? light : post_lens(light, depth, f, lens), settings);
    BloomPicture signal(light.width, light.height);
    for (int y = 0; y < light.height; ++y) {
        for (int x = 0; x < light.width; ++x) {
            const float px = (static_cast<float>(x) + 0.5f) / static_cast<float>(light.width) * 2.0f - 1.0f;
            const float py = (static_cast<float>(y) + 0.5f) / static_cast<float>(light.height) * 2.0f - 1.0f;
            const float3 d = normalize(float3(px * f.half_view.x, -py * f.half_view.y, -1.0f));
            signal.at(x, y) = post_tone(f, eye, max(bloomed.at(x, y), float3()), flare_light(f, d, eye.sun_seen));
        }
    }
    const auto held = [&](int x, int y) -> const float3& { return signal.at(std::clamp(x, 0, light.width - 1), std::clamp(y, 0, light.height - 1)); };
    // As hdr_post_composite.hlsl noise().
    const auto tile = [&](std::uint32_t x, std::uint32_t y, std::uint32_t which) {
        const float v = noise[std::size_t{y % kNoiseSide} * kNoiseSide + x % kNoiseSide] + static_cast<float>(f.number & 63u) * 0.61803399f + static_cast<float>(which) * 0.5f;
        return v - std::floor(v);
    };
    const auto three = [&](std::uint32_t x, std::uint32_t y, std::uint32_t which) {
        return noise.empty() ? float3(0.5f, 0.5f, 0.5f)
                             : float3(tile(x + which * 37, y + which * 17, which), tile(x + 11 + which * 5, y + 23, which), tile(x + 29, y + 7 + which * 13, which));
    };
    std::vector<float3> out(light.light.size());
    for (int y = 0; y < light.height; ++y) {
        for (int x = 0; x < light.width; ++x) {
            const std::size_t n = static_cast<std::size_t>(y) * light.width + x;
            const float3 sharp = rcas_sharpen(held(x, y - 1), held(x - 1, y), held(x, y), held(x + 1, y), held(x, y + 1), f.sharpen);
            const float3 whole = post_interface(f, sharp, over_.art.empty() ? float3() : over_.art[n], over_.cover.empty() ? 0.0f : over_.cover[n]);
            const auto ux = static_cast<std::uint32_t>(x), uy = static_cast<std::uint32_t>(y);
            out[n] = post_round(f, whole, three(ux, uy, 0), three(ux, uy, 1));
        }
    }
    return out;
}

}  // namespace galaxy::pbr
