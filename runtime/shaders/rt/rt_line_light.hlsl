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
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;  // (the list has a line's segments side by side: its record is read once)
    [loop] for (uint w = 0u; w < kLineWords; ++w) {
        const uint2 pair = line_word(pixel, patch_ + 9u + (w >> 1u));
        uint bits = (w & 1u) != 0u ? pair.y : pair.x;
        [loop] while (bits != 0u) {
            const uint word = line_word(pixel, w * 32u + firstbitlow(bits)).x;
            bits &= bits - 1u;
            if (word >> 16u != last) {
                last = word >> 16u;
                line_ = lamp_line(last);
            }
            sum += line_.slot == on.self ? float4(0.0f, 0.0f, 0.0f, 0.0f) : line_adds(line_, word & 0xFFFFu, on.s.at, on.s.smooth_);
        }
    }
    return float4(sum.rgb, sum.a > 0.0f ? min(dot(sum.rgb, kLuminance) / sum.a, kNoOccluder) : kNoOccluder);
}
// Their highlight, and one of the lines drawn by it (`u` a number from 0 to 1, what is left of it after). `laid`: what they lay there.
float4 lines_shine(int2 pixel, LineOn on, float laid, inout float u, out uint shown_) {
    const bool under = (g_more.z & 4096u) != 0u;
    float3 shine = float3(0.0f, 0.0f, 0.0f);
    float all = 0.0f, near_ = 0.0f;
    shown_ = kLineNone;
    const float3 mirror = on.face.n * (2.0f * dot(on.face.n, on.face.to_eye)) - on.face.to_eye;
    const PbrSurface turned = pbr_lit_on(on.made, 0.0f, on.face.turn.by);
    const float2 alphas = pbr_alphas(turned.roughness, turned.anisotropy);
    const float coat = turned.coat > 0.0f ? turned.coat_roughness * turned.coat_roughness : alphas.x;
    const float sharp = max(min(coat, min(alphas.x, alphas.y)), kPbrAlphaLeast), dull = max(max(coat, max(alphas.x, alphas.y)), sharp);
    const float gloss = line_gloss(dot(on.mirrored, kLuminance), on.body, abs(dot(on.face.n, on.face.to_eye)));
    const uint quarter = (uint(pixel.x) >> 3u & 1u) + (uint(pixel.y) >> 3u & 1u) * 2u;
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;
    RtStrandFace face = on.face;
    float spread = -1.0f;  // the line's thickness over its way, as face.wide has it: worked out again where it has changed by a tenth
    [loop] for (uint word_ = 0u; word_ < kLineWords; ++word_) {
        const uint2 pair = line_word(pixel, patch_at(pixel) + 12u + (word_ >> 1u));
        uint bits = (word_ & 1u) != 0u ? pair.y : pair.x;
        [loop] while (bits != 0u) {
            const uint2 word = line_word(pixel, word_ * 32u + firstbitlow(bits));
            bits &= bits - 1u;
            if (word.x >> 16u != last) {
                last = word.x >> 16u;
                line_ = lamp_line(last);
                face.shares = float2(shade_lamp_share(line_.met, on.made.roughness), shade_lamp_share(line_.met, on.made.coat_roughness));
            }
            if (line_.slot == on.self) {
                continue;
            }
            const float r = sqrt(line_.r2), least = laid / max(dot(line_.colour, kLuminance) * gloss, 1e-20f);
            // (The patch says how finely: every pixel of it takes the same segments, so its threads stay together.)
            RtStrandWalk walk = rt_strand_walk_from(line_.first, line_.count, word.x & 0xFFFFu);
            const uint row = word.y >> (20u + quarter * 3u) & 7u, until = min(walk.piece + (1u << max(walk.level, row)), line_.count);
            walk.level = row;
            [loop] for (; walk.piece < until; walk.piece += 1u << row) {
                const RtSeen seen = rt_segment_seen(rt_strand_at(walk), on.s.at);
                if (!(line_shines(seen, mirror, 0.0f, sharp, dull, 0.0f, r).most > kLineShows * least)) {
                    continue;
                }
                const float way = max(length(seen.foot + seen.way * max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f))), 1.0f);
                if (abs(r / way - spread) > 0.1f * spread) {
                    spread = r / way;
                    face.wide = pbr_look_lit(pbr_lit_on(on.made, spread, face.turn.by), on.face.wide);
                }
                const float3 mine = rt_strand_shine_of(seen, face, line_.r2, line_.reach2) * line_.colour * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)) / on.mirrored;
                const float bright = dot(mine * on.mirrored, kLuminance);
                if (bright > 0.0f) {
                    shine += mine;
                    all += bright;
                    near_ += bright / way;
                    const float chance = bright / all;
                    if (u < chance) {
                        shown_ = word.x >> 16u;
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
// The segment of line `index` its highlight's shadow ray goes to: one by what it lays there, as for its light, so a line has one shadow.
uint line_shade(uint index, LineOn on, uint seed) {
    const LampLine line_ = lamp_line(index);
    RtStrandWalk walk = rt_strand_walk(line_.first, line_.count, on.s.smooth_, kRtStrandDull, kRtStrandRayFine);
    uint pick = kLineNone;
    float sum = 0.0f;
    [loop] while (walk.piece < line_.count) {
        const RtSeen seen = rt_strand_next(walk, on.s.at, line_.r2, line_.reach2);
        RtStrandLight lays = rt_strand_none();
        rt_strand_lay(lays, seen, on.s.smooth_, line_.r2, line_.reach2);
        sum += lays.share;
        seed = rt_hash(seed);
        if (rt_unit(seed) * sum < lays.share) {
            pick = walk.at | index << 16u;
        }
    }
    return pick;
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

void line_light_at(uint2 id) {
    uint width, height;
    g_light.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const uint many = line_word(pixel, kLineHead).x;
    const float4 material = g_material.Load(int3(pixel, 0));
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    if (lamps_left_out(pixel, g_guide, int2(width, height), material, item)) {
        return;  // (the lamps' pass reads none there)
    }
    float4 light = float4(0.0f, 0.0f, 0.0f, kNoOccluder), shine = light;
    uint pick = kLineNone, shown_ = kLineNone;
    [branch] if (guide.a != 0.0f && many != 0u) {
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
        float u = rt_sample(id, s_lamps_frame, kSampleLightDisc | kSampleSecond).x;
        [branch] if (on.shines) {
            shine = lines_shine(pixel, on, dot(light.rgb, kLuminance), u, shown_);
            shine.rgb = rt_radiance(shine.rgb * on.mirrored, 32.0f) / on.mirrored;
        }
        const float body = dot(light.rgb, kLuminance) * on.body, faces = dot(shine.rgb * on.mirrored, kLuminance);
        [branch] if (body > 0.0f && (shown_ == kLineNone || rt_unit(rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 6151u)) * (body + faces) < body)) {
            pick = line_draw(pixel, many, on, rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 12289u));
        }
        if (pick == kLineNone && shown_ != kLineNone) {
            pick = line_shade(shown_, on, rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 24593u));
        }
    }
    g_light[id] = rt_finite(light);
    g_shine[id] = rt_finite(shine);
    g_pick[id] = pick;
}

// On the checkerboard (rt_lines.hlsli lamps_left_out) a thread a pair of pixels side by side, the one lit first, as in rt_lights.hlsl.
[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    const bool pairs = g_pass.y != 0u;
    const uint lit = (thread.y ^ g_more.y) & 1u;
    [loop] for (uint k = 0u; k < (pairs ? 2u : 1u); ++k) {
        line_light_at(pairs ? uint2(thread.x * 2u + (lit ^ k), thread.y) : thread.xy);
    }
}
