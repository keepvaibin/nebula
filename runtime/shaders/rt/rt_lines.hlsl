// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The segments of the glowing lines that light a tile of 16 x 16 pixels (rt_lines.hlsli). A group a tile: its threads look at four pixels each, then walk a
// quarter of a line's tree each, then weigh a few of the segments found each. Little shared memory: with 23 KB a group the card ran so few groups at once
// that they waited on memory for most of the pass.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"
#include "rt_lines.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_material : register(t11);
Texture2D<float4> g_base : register(t12);
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_tiles_out : register(u0);

static const float kLineLeast = 0.0005f;  // of a white face's light: a line under it lays none
static const uint kLineCuts = 4u;         // how many rows of the trees a tile past kLineMost segments may leave out, and none

groupshared uint s_nearest, s_farthest, s_changed;  // the eye's distances of what the tile shows, a float's bits
// Of each quarter: a pixel of it, the box its mirrored ways lie in, the least and the most width of its lobes, the most it mirrors over what its body shows.
groupshared uint s_pixel[4], s_low[12], s_high[12], s_sharp[4], s_dull[4], s_gloss[4];
groupshared uint s_all[kLineCuts];  // how many segments, by how many rows are left out
groupshared uint s_found;           // how many stand in s_word
groupshared uint s_word[kLineMost];
groupshared float s_chance[kLineMost];
groupshared uint s_lays[4], s_show[32];  // what they lay on the quarters' pixels, in 65536ths; and which show there

struct LinePlace {
    float3 at, n;
    bool there;
};
LinePlace line_place(uint2 tile, uint quarter) {
    LinePlace place = (LinePlace)0;
    place.there = s_pixel[quarter] < 256u;
    if (place.there) {
        const int2 pixel = int2(tile * 16u + uint2(s_pixel[quarter] & 15u, s_pixel[quarter] >> 4u));
        const RtSurface s = rt_surface(pixel, g_guide.Load(int3(pixel, 0)), g_normals.Load(int3(pixel, 0)), 0.0f);
        place.at = s.at;
        place.n = s.smooth_;
    }
    return place;
}
void line_look(uint2 pixel, uint quarter, uint n) {
    const float4 guide = g_guide.Load(int3(pixel, 0));
    if (guide.a == 0.0f) {
        return;
    }
    InterlockedMin(s_nearest, asuint(max(guide.r, 0.0f)));
    InterlockedMax(s_farthest, asuint(max(guide.r, 0.0f)));
    InterlockedMin(s_pixel[quarter], n);
    const float4 material = g_material.Load(int3(pixel, 0));
    if (rt_part(kPartLights) < 2u || !mirror_lit(uint(material.b * 255.0f + 0.5f))) {
        return;
    }
    const float3 look = normalize(rt_eye_ray(g_ray, float2(pixel) + 0.5f)), face = rt_unoct(g_normals.Load(int3(pixel, 0)).rg);
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    const PbrSurface s = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
    const PbrLook shown = mirror_look(item, s, abs(dot(face, look)), 0.0f, kRtFlat);
    const uint3 way = uint3((look - face * (2.0f * dot(face, look)) + 1.0f) * 32767.0f);
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        InterlockedMin(s_low[quarter * 3u + c], way[c]);
        InterlockedMax(s_high[quarter * 3u + c], way[c]);
    }
    const float2 alphas = pbr_alphas(s.roughness, s.anisotropy);
    const float coat = s.coat > 0.0f ? s.coat_roughness * s.coat_roughness : alphas.x;
    InterlockedMin(s_sharp[quarter], asuint(max(min(coat, min(alphas.x, alphas.y)), kPbrAlphaLeast)));
    InterlockedMax(s_dull[quarter], asuint(max(coat, max(alphas.x, alphas.y))));
    InterlockedMax(s_gloss[quarter], asuint(line_gloss(dot(pbr_mirrors(shown), kLuminance), dot(shown.diffuse + shown.sheen, kLuminance), abs(dot(face, look)))));
}
// The ball about the piece of the eye's view between the nearest and the farthest: its eight corners'.
float4 tile_ball(uint2 tile) {
    const float near_ = asfloat(s_nearest), far_ = asfloat(s_farthest);
    const float3 low = rt_eye_ray(g_ray, float2(tile * 16u)), high = rt_eye_ray(g_ray, float2(tile * 16u + 16u));
    const float3 middle = 0.5f * (low + high) * (0.5f * (near_ + far_));
    const float room = max(length(high * far_ - middle), length(high * near_ - middle));
    return float4(middle, max(room, max(length(low * far_ - middle), length(low * near_ - middle))) * 1.02f + 0.01f * far_ + 4.0f);
}
void line_put(uint found[16], uint many, uint line_) {
    uint slot;
    InterlockedAdd(s_found, many, slot);
    [loop] for (uint k = 0u; k < many && slot + k < kLineMost; ++k) {
        s_word[slot + k] = found[k] | line_ << 16u;
    }
}
// The lines' segments for the tile, no finer than the trees' row `cut`. A thread has a quarter of a line; a joint that stands for more is the first's.
// The first walk (`cut` 0) also counts what is left for every cut.
void line_find(uint thread, float4 ball, uint cut) {
    [loop] for (uint n = thread; n < min(g_grid.w, 512u) * 4u; n += 64u) {
        const LampLine line_ = lamp_line(n >> 2u);
        const float way = length(line_.middle - ball.xyz) - ball.w, clear_ = max(way - line_.bound, 0.0f);
        if (!(way < line_.reach)) {
            continue;
        }
        if (line_.changed) {
            InterlockedOr(s_changed, 1u);
        }
        RtStrandWalk walk = rt_strand_walk(line_.first, line_.count, ball.xyz, kRtStrandDull, kRtStrandFine);
        const uint rows = walk.top - min(walk.top, 2u), end = min(((n & 3u) + 1u) << rows, line_.count);
        walk.piece = (n & 3u) << rows;
        walk.room = ball.w;
        walk.least = min(cut, walk.top);
        if (!(dot(line_.colour, kLuminance) * line_.r2 > kLineLeast * (clear_ * clear_ + line_.r2))) {
            continue;
        }
        uint found[16], many = 0u, all[kLineCuts] = {0u, 0u, 0u, 0u};
        [loop] while (walk.piece < end) {
            const uint piece = walk.piece;
            rt_strand_next(walk, ball.xyz, line_.r2, line_.reach2);
            const uint covers = walk.at < line_.first + line_.count ? 1u : 1u << (walk.top - firstbithigh(walk.at - line_.first - line_.count + 1u));
            if ((piece & (covers - 1u)) != 0u) {
                continue;  // an earlier quarter's
            }
            [unroll] for (uint c = 0u; c < kLineCuts; ++c) {
                all[c] += (piece & ((1u << c) - 1u)) == 0u ? 1u : 0u;
            }
            found[many++] = walk.at;
            if (many == 16u) {
                line_put(found, many, n >> 2u);
                many = 0u;
            }
        }
        line_put(found, many, n >> 2u);
        [unroll] for (uint c = 0u; c < kLineCuts && cut == 0u; ++c) {
            InterlockedAdd(s_all[c], all[c]);
        }
    }
}
// Whether a segment's highlight can show in a quarter.
bool line_shows(uint quarter, RtSeen seen, float faced, float shows, float room, float r) {
    if (s_dull[quarter] == 0u) {
        return false;
    }
    const float3 low = float3(s_low[quarter * 3u], s_low[quarter * 3u + 1u], s_low[quarter * 3u + 2u]) / 32767.0f - 1.0f;
    const float3 high = float3(s_high[quarter * 3u], s_high[quarter * 3u + 1u], s_high[quarter * 3u + 2u]) / 32767.0f - 1.0f;
    return line_shines(seen, 0.5f * (low + high), 0.5f * length(high - low), asfloat(s_sharp[quarter]), asfloat(s_dull[quarter]), faced, room, r) * asfloat(s_gloss[quarter]) >
           kLineShows * shows;
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    if (flat < 32u) {
        s_show[flat] = 0u;
    }
    if (flat < 12u) {
        s_low[flat] = 0xFFFFu;
        s_high[flat] = 0u;
    }
    if (flat < 4u) {
        s_pixel[flat] = 256u;
        s_sharp[flat] = 0x3F800000u;
        s_dull[flat] = s_gloss[flat] = s_lays[flat] = s_all[flat] = 0u;
    }
    if (flat == 0u) {
        s_nearest = 0x7F7FFFFFu;
        s_farthest = s_changed = s_found = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const uint quarter = (thread.x >> 2u) + (thread.y >> 2u) * 2u;
    uint width, height;
    g_guide.GetDimensions(width, height);
    [unroll] for (uint p = 0u; p < 4u; ++p) {
        const uint2 on_ = thread.xy * 2u + uint2(p & 1u, p >> 1u), pixel = group.xy * 16u + on_;
        if (pixel.x < width && pixel.y < height) {
            line_look(pixel, quarter, on_.y * 16u + on_.x);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const bool shows = s_farthest >= s_nearest;
    const float4 ball = shows ? tile_ball(group.xy) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (shows) {
        line_find(flat, ball, 0u);
    }
    GroupMemoryBarrierWithGroupSync();
    // More than the tile's room: again without the trees' lowest rows, as many as it takes.
    uint cut = 0u;
    [loop] while (cut + 1u < kLineCuts && s_all[cut] > kLineMost) {
        ++cut;
    }
    GroupMemoryBarrierWithGroupSync();
    if (cut != 0u && flat == 0u) {
        s_found = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (cut != 0u) {
        line_find(flat, ball, cut);
    }
    GroupMemoryBarrierWithGroupSync();
    const uint many = min(s_found, kLineMost);
    LinePlace on[4];
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        on[q] = line_place(group.xy, q);
    }
    // Each segment's chance to be drawn: what it lays on the quarters' pixels, and some of what it would lay on a face that looks at it (none has no chance).
    float faced[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    [loop] for (uint n = flat; n < many; n += 64u) {
        const LampLine line_ = lamp_line(s_word[n] >> 16u);
        const float power = dot(line_.colour, kLuminance), most = power * line_faced(rt_segment_seen(s_word[n] & 0xFFFFu, ball.xyz), line_.r2, ball.w);
        float chance = 0.05f * most;
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            const float lays = on[q].there ? line_lays(line_, s_word[n] & 0xFFFFu, on[q].at, on[q].n).share * power : 0.0f;
            InterlockedAdd(s_lays[q], uint(min(lays, 256.0f) * 65536.0f));
            chance += lays;
        }
        faced[n >> 6u] = most;
        s_chance[n] = chance;
    }
    GroupMemoryBarrierWithGroupSync();
    [loop] for (uint k = flat; k < many; k += 64u) {
        const RtSeen seen = rt_segment_seen(s_word[k] & 0xFFFFu, ball.xyz);
        const float r = sqrt(lamp_line(s_word[k] >> 16u).r2);
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            if (line_shows(q, seen, faced[k >> 6u], float(s_lays[q]) / 65536.0f, ball.w, r)) {
                InterlockedOr(s_show[q * 8u + (k >> 5u)], 1u << (k & 31u));
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    float all = 0.0f;
    [loop] for (uint m = 0u; m < many; ++m) {
        all += s_chance[m];
        if ((m & 63u) == flat) {
            g_tiles_out[line_texel(group.xy, m)] = uint2(s_word[m], asuint(all));
        }
    }
    if (flat < 16u) {
        g_tiles_out[line_texel(group.xy, kLineMasks + flat)] = uint2(s_show[flat * 2u], s_show[flat * 2u + 1u]);
    }
    if (flat == 16u) {
        g_tiles_out[line_texel(group.xy, kLineHead)] = uint2(many | s_changed << 31u, asuint(all));
    }
}
