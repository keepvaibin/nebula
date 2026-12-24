// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the glowing lines lay and show at each pixel, unshadowed, by its tile's segments (rt_lines.hlsli), and the segment its shadow ray goes to. All of it is
// this frame's own: no history, so nothing trails behind a line that moves, pulses or changes its colour.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"
#include "rt_lines.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_material : register(t11);
Texture2D<float4> g_base : register(t12);
Texture2D<uint2> g_line_tiles : register(t13);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_light : register(u0);  // rgb on a white body; a how far off they are, the nearer counting the more
RT_FORMAT(rgba16f) RWTexture2D<float4> g_shine : register(u1);  // rgb their highlight over what the surface mirrors; a how far off
RT_FORMAT(r32ui) RWTexture2D<uint> g_pick : register(u2);       // the segment and its line, as a tile's; kLineNone: none

uint2 line_word(int2 pixel, uint n) {
    return g_line_tiles.Load(int3(line_texel(uint2(pixel) >> 4u, n), 0));
}
uint patch_at(int2 pixel) {
    return kLinePatches + ((uint(pixel.x) >> 3u & 1u) + (uint(pixel.y) >> 3u & 1u) * 2u) * kLinePatch;
}

struct LineOn {
    RtSurface s;
    PbrSurface made;
    RtStrandFace face;
    uint self;
    bool shines;
    float body;
    float3 mirrored;
};
float4 line_halves(uint2 word) {
    return float4(f16tof32(word.x & 0xFFFFu), f16tof32(word.x >> 16u), f16tof32(word.y & 0xFFFFu), f16tof32(word.y >> 16u));
}
// Their light there: the patch's of those far off, and each near one's.
float4 lines_light(int2 pixel, LineOn on) {
    const uint patch_ = patch_at(pixel);
    const float2 across = asfloat(line_word(pixel, patch_)), far_ = asfloat(line_word(pixel, patch_ + 1u));
    const uint2 face = line_word(pixel, patch_ + 2u);
    const float3 n = rt_unoct(line_halves(face).xy);
    float3 t, b;
    rt_basis(n, t, b);
    const float3 place = (on.s.at - float3(across, far_.x)) / far_.y;
    const float2 turn = float2(dot(on.s.smooth_, t), dot(on.s.smooth_, b)) / asfloat(face.y);
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll] for (uint c = 0u; c < kLineCorners; ++c) {
        sum += line_halves(line_word(pixel, patch_ + 3u + c)) * line_corner_share(c, place, turn);
    }
    sum = max(sum, 0.0f);
    [loop] for (uint w = 0u; w < kLineWords; ++w) {
        const uint2 pair = line_word(pixel, patch_ + 9u + (w >> 1u));
        uint bits = (w & 1u) != 0u ? pair.y : pair.x;
        [loop] while (bits != 0u) {
            const uint word = line_word(pixel, w * 32u + firstbitlow(bits)).x;
            bits &= bits - 1u;
            const LampLine line_ = lamp_line(word >> 16u);
            sum += line_.slot == on.self ? float4(0.0f, 0.0f, 0.0f, 0.0f) : line_adds(line_, word & 0xFFFFu, on.s.at, on.s.smooth_);
        }
    }
    return float4(sum.rgb, sum.a > 0.0f ? min(dot(sum.rgb, kLuminance) / sum.a, kNoOccluder) : kNoOccluder);
}
// Their highlight, and one of those segments drawn by it (`u` a number from 0 to 1, what is left of it after). `laid`: what they lay there.
float4 lines_shine(int2 pixel, LineOn on, float laid, inout float u, out uint pick) {
    const bool under = (g_more.z & 4096u) != 0u;
    float3 shine = float3(0.0f, 0.0f, 0.0f);
    float all = 0.0f, near_ = 0.0f;
    pick = kLineNone;
    const float3 mirror = on.face.n * (2.0f * dot(on.face.n, on.face.to_eye)) - on.face.to_eye;
    const PbrSurface turned = pbr_lit_on(on.made, 0.0f, on.face.turn.by);
    const float2 alphas = pbr_alphas(turned.roughness, turned.anisotropy);
    const float coat = turned.coat > 0.0f ? turned.coat_roughness * turned.coat_roughness : alphas.x;
    const float sharp = max(min(coat, min(alphas.x, alphas.y)), kPbrAlphaLeast), dull = max(max(coat, max(alphas.x, alphas.y)), sharp);
    const float gloss = line_gloss(dot(on.mirrored, kLuminance), on.body, abs(dot(on.face.n, on.face.to_eye)));
    const uint quarter = (uint(pixel.x) >> 3u & 1u) + (uint(pixel.y) >> 3u & 1u) * 2u;
    [loop] for (uint word_ = 0u; word_ < kLineWords; ++word_) {
        const uint2 pair = line_word(pixel, patch_at(pixel) + 12u + (word_ >> 1u));
        uint bits = (word_ & 1u) != 0u ? pair.y : pair.x;
        [loop] while (bits != 0u) {
            const uint2 word = line_word(pixel, word_ * 32u + firstbitlow(bits));
            bits &= bits - 1u;
            const LampLine line_ = lamp_line(word.x >> 16u);
            if (line_.slot == on.self) {
                continue;
            }
            const float r = sqrt(line_.r2), least = laid / max(dot(line_.colour, kLuminance) * gloss, 1e-20f);
            RtStrandFace face = on.face;
            face.shares = float2(shade_lamp_share(line_.met, on.made.roughness), shade_lamp_share(line_.met, on.made.coat_roughness));
            RtStrandWalk walk = rt_strand_walk_from(line_.first, line_.count, word.x & 0xFFFFu);
            walk.level = word.y >> (20u + quarter * 3u) & 7u;
            const uint until = min(walk.piece + (1u << walk.level), line_.count);
            [loop] while (walk.piece < until) {
                const uint at_ = rt_strand_at(walk);
                const RtSeen seen = rt_segment_seen(at_, on.s.at);
                if (!line_takes(walk, seen, line_shines(seen, mirror, 0.0f, sharp, dull, 0.0f, r), least, line_.reach2)) {
                    continue;
                }
                const float way = max(length(seen.foot + seen.way * max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f))), 1.0f);
                face.wide = pbr_look_lit(pbr_lit_on(on.made, r / way, face.turn.by), on.face.wide);
                const float3 mine = rt_strand_shine_of(seen, face, line_.r2, line_.reach2) * line_.colour * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)) / on.mirrored;
                const float bright = dot(mine * on.mirrored, kLuminance);
                if (bright > 0.0f) {
                    shine += mine;
                    all += bright;
                    near_ += bright / way;
                    const float chance = bright / all;
                    if (u < chance) {
                        pick = at_ | (word.x & 0xFFFF0000u);
                        u /= chance;
                    } else {
                        u = (u - chance) / max(1.0f - chance, 1e-6f);
                    }
                }
            }
        }
    }
    return float4(shine, near_ > 0.0f ? min(all / near_, kNoOccluder) : kNoOccluder);
}
// The piece of a joint a shadow ray goes to: down its tree, to each half as often as it lays light there (a joint's own middle may be far from its pieces: a
// ring's is the hole in it).
uint line_piece(uint pick, LineOn on, uint seed) {
    const LampLine line_ = lamp_line(pick >> 16u);
    RtStrandWalk walk = rt_strand_walk_from(line_.first, line_.count, pick & 0xFFFFu);
    [loop] while (walk.level != 0u) {
        const RtSeen whole = rt_segment_seen(rt_strand_at(walk), on.s.at);
        if (whole.stray <= kRtStrandFine * max(length(whole.foot + whole.way * whole.s) - whole.half_, 1.0f)) {
            break;
        }
        --walk.level;
        RtStrandWalk other = walk;
        other.piece += 1u << walk.level;
        if (other.piece < line_.count) {
            const float a = line_lays(line_, rt_strand_at(walk), on.s.at, on.s.smooth_).share, b = line_lays(line_, rt_strand_at(other), on.s.at, on.s.smooth_).share;
            seed = rt_hash(seed);
            walk.piece = rt_unit(seed) * (a + b) < b ? other.piece : walk.piece;
        }
    }
    return rt_strand_at(walk) | (pick & 0xFFFF0000u);
}
// A segment by what it lays there: a few of the tile's, each by the tile's chance of it, and one of them by what it lays here over that chance.
uint line_draw(int2 pixel, uint many, LineOn on, uint seed) {
    uint pick = kLineNone;
    float sum = 0.0f;
    [loop] for (uint k = 0u; k < 12u && (k < 3u || pick == kLineNone); ++k) {
        seed = rt_hash(seed + k * 7919u + 1u);
        const uint at = min(uint((float(k % 3u) + rt_unit(seed)) / 3.0f * float(kLineChances)), kLineChances - 1u);
        uint low = 0u, high = many - 1u;
        [loop] while (low < high) {
            const uint middle = (low + high) >> 1u;
            if ((line_word(pixel, middle).y & kLineChances) > at) {
                high = middle;
            } else {
                low = middle + 1u;
            }
        }
        const uint2 word = line_word(pixel, low);
        const float chance = float((word.y & kLineChances) - (low != 0u ? line_word(pixel, low - 1u).y & kLineChances : 0u));
        const LampLine line_ = lamp_line(word.x >> 16u);
        const float lays = line_.slot == on.self ? 0.0f : line_lays(line_, word.x & 0xFFFFu, on.s.at, on.s.smooth_).share * dot(line_.colour, kLuminance);
        const float weight = chance > 0.0f ? lays / chance : 0.0f;
        sum += weight;
        seed = rt_hash(seed);
        if (rt_unit(seed) * sum < weight) {
            pick = word.x;
        }
    }
    return pick;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_light.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const uint many = line_word(pixel, kLineHead).x;
    float4 light = float4(0.0f, 0.0f, 0.0f, kNoOccluder), shine = light;
    uint pick = kLineNone;
    [branch] if (guide.a != 0.0f && many != 0u) {
        const float4 material = g_material.Load(int3(pixel, 0));
        const uint item = g_item_map.Load(int3(pixel, 0)).x;
        LineOn on;
        on.s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), 0.0f);
        on.made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
        const float3 look = rt_safe_normalize(on.s.at, float3(0.0f, 0.0f, -1.0f));
        const PbrLook shown = mirror_look(item, on.made, -dot(dot(on.s.smooth_, look) < 0.0f ? on.s.smooth_ : on.s.normal, look), 0.0f, kRtFlat);
        on.face = rt_strand_face(on.s.smooth_, -look, on.made, shown, mirror_turn(g_guide, g_normals, pixel, guide, on.s.smooth_), float2(1.0f, 1.0f));
        on.self = line_self(item, on.s.slot);
        on.shines = rt_part(kPartLights) >= 2u && mirror_lit(uint(material.b * 255.0f + 0.5f));
        on.body = max(dot(shown.diffuse + shown.sheen, kLuminance), 0.02f);
        on.mirrored = max(pbr_mirrors(shown), 1e-3f);
        light = lines_light(pixel, on);
        float u = rt_sample(id.xy, g_more.y, kSampleLightDisc | kSampleSecond).x;
        [branch] if (on.shines) {
            shine = lines_shine(pixel, on, dot(light.rgb, kLuminance), u, pick);
            shine.rgb = rt_radiance(shine.rgb * on.mirrored, 32.0f) / on.mirrored;
        }
        const float body = dot(light.rgb, kLuminance) * on.body, faces = dot(shine.rgb * on.mirrored, kLuminance);
        [branch] if (body > 0.0f && (pick == kLineNone || rt_unit(rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 6151u)) * (body + faces) < body)) {
            const uint drawn = line_draw(pixel, many, on, rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 12289u));
            pick = drawn != kLineNone ? drawn : pick;
        } else if (pick != kLineNone) {
            pick = line_piece(pick, on, rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 24593u));
        }
    }
    g_light[id.xy] = rt_finite(light);
    g_shine[id.xy] = rt_finite(shine);
    g_pick[id.xy] = pick;
}
