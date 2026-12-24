// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the glowing lines lay and show at each pixel, unshadowed, by its tile's segments (rt_lines.hlsli), and the segment its shadow ray goes to.
// Their light on a body has no noise and does not turn with the eye, so where neither the surface nor a line of the tile moved the frame before's is this
// frame's. It is summed afresh where that is not so, where a line stands close, and on one tile of 8 x 8 in eight by turn: whole waves, and what the resampling
// smears is never older than eight frames. The highlight turns with the eye: it is summed every frame, over the segments that can show it.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"
#include "rt_lines.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_light_before : register(t12);
Texture2D<float4> g_guide_before : register(t13);
Texture2D<float4> g_material : register(t14);
Texture2D<float4> g_base : register(t15);
Texture2D<uint2> g_line_tiles : register(t16);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_light : register(u0);  // rgb on a white body; a how far off they are, the nearer counting the more
RT_FORMAT(rgba16f) RWTexture2D<float4> g_shine : register(u1);  // rgb their highlight over what the surface mirrors; a how far off
RT_FORMAT(r32ui) RWTexture2D<uint> g_pick : register(u2);       // the segment and its line, as a tile's; kLineNone: none

static const float kLineClose = 24.0f;  // pixels: a line so near its light bends within what resampling smears

uint2 line_word(int2 pixel, uint n) {
    return g_line_tiles.Load(int3(line_texel(uint2(pixel) >> 4u, n), 0));
}
// The frame before's at the pixel's place, a -1 where it is none.
float4 light_before(int2 pixel, RtSurface s, float4 motion) {
    const float4 none = float4(0.0f, 0.0f, 0.0f, -1.0f);
    if (!rt_history() || !(motion.z > 1.0f)) {
        return none;
    }
    // A place of the world that stood still is where the camera's move alone puts it.
    const float2 was = float2(pixel) + 0.5f + motion.xy;
    const float3 before = rt_eye_ray(g_ray_before, was) * motion.z;
    const float3 still = float3(dot(g_before[0].xyz, s.at) + g_before[0].w, dot(g_before[1].xyz, s.at) + g_before[1].w, dot(g_before[2].xyz, s.at) + g_before[2].w);
    if (length(before - still) > 0.25f + 0.001f * motion.z) {
        return none;
    }
    const float3 facing = float3(dot(g_before[0].xyz, s.smooth_), dot(g_before[1].xyz, s.smooth_), dot(g_before[2].xyz, s.smooth_));
    uint across, high;
    g_guide_before.GetDimensions(across, high);
    const float2 corner = was - 0.5f, part = frac(corner);
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float all = 0.0f;
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const int2 by = int2(k & 1u, k >> 1u), at = int2(floor(corner)) + by;
        const float weight = (by.x != 0 ? part.x : 1.0f - part.x) * (by.y != 0 ? part.y : 1.0f - part.y);
        if (weight < 1e-3f || any(at < 0) || at.x >= int(across) || at.y >= int(high)) {
            continue;
        }
        const float4 there = g_guide_before.Load(int3(at, 0)), light = g_light_before.Load(int3(at, 0));
        const float3 place = rt_eye_ray(g_ray_before, float2(at) + 0.5f) * there.r;
        if (there.a != 0.0f && light.a > 0.0f && abs(dot(facing, place - before)) < 0.003f * motion.z + 1.0f && dot(facing, rt_unpack_normal(there.a)) > 0.95f) {
            sum += light * weight;
            all += weight;
        }
    }
    return all > 0.5f ? sum / all : none;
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
// Their light there: all the tile's segments.
float4 lines_light(int2 pixel, uint many, LineOn on) {
    const bool under = (g_more.z & 4096u) != 0u;
    float3 light = float3(0.0f, 0.0f, 0.0f);
    float all = 0.0f, near_ = 0.0f;
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;
    [loop] for (uint n = 0u; n < many; ++n) {
        const uint word = line_word(pixel, n).x;
        [branch] if (word >> 16u != last) {
            last = word >> 16u;
            line_ = lamp_line(last);
        }
        const RtStrandLight lays = line_lays(line_, word & 0xFFFFu, on.s.at, on.s.smooth_);
        if (line_.slot != on.self && lays.share > 0.0f) {
            const float way = max(length(lays.to), 1.0f), bright = dot(line_.colour, kLuminance) * lays.share;
            light += line_.colour * lays.share * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f));
            all += bright;
            near_ += bright / way;
        }
    }
    return float4(light, near_ > 0.0f ? min(all / near_, kNoOccluder) : kNoOccluder);
}
// Their highlight, and one of those segments drawn by it (`u` a number from 0 to 1, what is left of it after). `laid`: what they lay there.
float4 lines_shine(int2 pixel, LineOn on, float laid, inout float u, out uint pick) {
    const bool under = (g_more.z & 4096u) != 0u;
    const uint quarter = (uint(pixel.x) >> 3u & 1u) + (uint(pixel.y) >> 3u & 1u) * 2u;
    float3 shine = float3(0.0f, 0.0f, 0.0f);
    float all = 0.0f, near_ = 0.0f;
    pick = kLineNone;
    const float3 mirror = on.face.n * (2.0f * dot(on.face.n, on.face.to_eye)) - on.face.to_eye;
    const PbrSurface turned = pbr_lit_on(on.made, 0.0f, on.face.turn.by);
    const float2 alphas = pbr_alphas(turned.roughness, turned.anisotropy);
    const float coat = turned.coat > 0.0f ? turned.coat_roughness * turned.coat_roughness : alphas.x;
    const float sharp = max(min(coat, min(alphas.x, alphas.y)), kPbrAlphaLeast), dull = max(max(coat, max(alphas.x, alphas.y)), sharp);
    const float gloss = line_gloss(dot(on.mirrored, kLuminance), on.body, abs(dot(on.face.n, on.face.to_eye)));
    [loop] for (uint word_ = 0u; word_ < 8u; ++word_) {
        const uint2 pair = line_word(pixel, kLineMasks + quarter * 4u + (word_ >> 1u));
        uint bits = (word_ & 1u) != 0u ? pair.y : pair.x;
        [loop] while (bits != 0u) {
            const uint word = line_word(pixel, word_ * 32u + firstbitlow(bits)).x;
            bits &= bits - 1u;
            const LampLine line_ = lamp_line(word >> 16u);
            const RtSeen seen = rt_segment_seen(word & 0xFFFFu, on.s.at);
            const float r = sqrt(line_.r2), faced = dot(line_.colour, kLuminance) * line_faced(seen, line_.r2, 0.0f);
            if (line_.slot == on.self || !(line_shines(seen, mirror, 0.0f, sharp, dull, faced, 0.0f, r) * gloss > kLineShows * laid)) {
                continue;
            }
            RtStrandLight lays = rt_strand_none();
            rt_strand_lay(lays, seen, on.s.smooth_, line_.r2, line_.reach2);
            if (!(lays.share > 0.0f)) {
                continue;
            }
            const float way = max(length(lays.to), 1.0f);
            RtStrandFace face = on.face;
            face.shares = float2(shade_lamp_share(line_.met, on.made.roughness), shade_lamp_share(line_.met, on.made.coat_roughness));
            face.wide = pbr_look_lit(pbr_lit_on(on.made, r / way, face.turn.by), face.wide);
            const float3 mine = rt_strand_shine_under(line_.first, line_.count, word & 0xFFFFu, on.s.at, face, line_.r2, line_.reach2) * line_.colour *
                                (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)) / on.mirrored;
            const float bright = dot(mine * on.mirrored, kLuminance);
            if (bright > 0.0f) {
                shine += mine;
                all += bright;
                near_ += bright / way;
                const float chance = bright / all;
                if (u < chance) {
                    pick = word;
                    u /= chance;
                } else {
                    u = (u - chance) / max(1.0f - chance, 1e-6f);
                }
            }
        }
    }
    return float4(shine, near_ > 0.0f ? min(all / near_, kNoOccluder) : kNoOccluder);
}
// A segment by what it lays there: a few of the tile's, each by the tile's chance of it, and one of them by what it lays here over that chance.
uint line_draw(int2 pixel, uint many, float total, LineOn on, uint seed) {
    uint pick = kLineNone;
    float sum = 0.0f;
    [loop] for (uint k = 0u; k < 12u && (k < 3u || pick == kLineNone); ++k) {
        seed = rt_hash(seed + k * 7919u + 1u);
        const float at = (float(k % 3u) + rt_unit(seed)) / 3.0f * total;
        uint low = 0u, high = many - 1u;
        [loop] while (low < high) {
            const uint middle = (low + high) >> 1u;
            if (asfloat(line_word(pixel, middle).y) > at) {
                high = middle;
            } else {
                low = middle + 1u;
            }
        }
        const uint2 word = line_word(pixel, low);
        const float chance = asfloat(word.y) - (low != 0u ? asfloat(line_word(pixel, low - 1u).y) : 0.0f);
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
    const uint2 head = line_word(pixel, kLineHead);
    const uint many = head.x & 0xFFFFu;
    float4 light = float4(0.0f, 0.0f, 0.0f, kNoOccluder), shine = light;
    uint pick = kLineNone;
    [branch] if (guide.a != 0.0f && many != 0u) {
        const float4 motion = g_motion.Load(int3(pixel, 0)), material = g_material.Load(int3(pixel, 0));
        const uint item = g_item_map.Load(int3(pixel, 0)).x;
        LineOn on;
        on.s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), motion.w);
        on.made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
        const float3 look = rt_safe_normalize(on.s.at, float3(0.0f, 0.0f, -1.0f));
        const PbrLook shown = mirror_look(item, on.made, -dot(dot(on.s.smooth_, look) < 0.0f ? on.s.smooth_ : on.s.normal, look), 0.0f, kRtFlat);
        on.face = rt_strand_face(on.s.smooth_, -look, on.made, shown, mirror_turn(g_guide, g_normals, pixel, guide, on.s.smooth_), float2(1.0f, 1.0f));
        on.self = line_self(item, on.s.slot);
        on.shines = rt_part(kPartLights) >= 2u && mirror_lit(uint(material.b * 255.0f + 0.5f));
        on.body = max(dot(shown.diffuse + shown.sheen, kLuminance), 0.02f);
        on.mirrored = max(pbr_mirrors(shown), 1e-3f);
        // Five tiles on each frame, not one: a picture that slid by a tile a frame would keep pace with the next one's turn.
        const uint2 tile = id.xy >> 3u;
        const bool due = ((tile.x + tile.y * 3u + g_more.y * 5u) & 7u) == 0u;
        light = due || (head.x >> 31u) != 0u ? float4(0.0f, 0.0f, 0.0f, -1.0f) : light_before(pixel, on.s, motion);
        [branch] if (light.a < kLineClose * on.s.away * abs(g_ray.x)) {
            light = lines_light(pixel, many, on);
        }
        float u = rt_sample(id.xy, g_more.y, kSampleLightDisc | kSampleSecond).x;
        [branch] if (on.shines) {
            shine = lines_shine(pixel, on, dot(light.rgb, kLuminance), u, pick);
            shine.rgb = rt_radiance(shine.rgb * on.mirrored, 32.0f) / on.mirrored;
        }
        const float body = dot(light.rgb, kLuminance) * on.body, faces = dot(shine.rgb * on.mirrored, kLuminance);
        [branch] if (body > 0.0f && (pick == kLineNone || rt_unit(rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 6151u)) * (body + faces) < body)) {
            const uint drawn = line_draw(pixel, many, asfloat(head.y), on, rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 12289u));
            pick = drawn != kLineNone ? drawn : pick;
        }
    }
    g_light[id.xy] = rt_finite(light);
    g_shine[id.xy] = rt_finite(shine);
    g_pick[id.xy] = pick;
}
