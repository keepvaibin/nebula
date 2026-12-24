// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The segments of the glowing lines that light a tile of 16 x 16 pixels (rt_lines.hlsli). A group a tile, a line a thread. Little shared memory: with 23 KB
// a group the card ran so few groups at once that they waited on memory for most of the pass.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"
#include "rt_lines.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_material : register(t11);
Texture2D<float4> g_base : register(t12);
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_tiles_out : register(u0);

static const float kLineLeast = 0.0005f;  // of a white face's light: a line under it lays none
static const float kLineShows = 0.0005f;  // of what the lines show there: a segment whose highlight is under it has none
static const uint kLineCuts = 4u;         // how many rows of the trees a tile past kLineMost segments may leave out, and none

groupshared uint s_nearest, s_farthest, s_changed, s_total;  // the eye's distances of what the tile shows, a float's bits
// Of each quarter: a pixel of it, the box its mirrored ways lie in, the least and the most width of its lobes, the most it mirrors over what its body shows.
groupshared uint s_pixel[4], s_low[12], s_high[12], s_sharp[4], s_dull[4], s_gloss[4];
groupshared uint s_many[512];     // each line's segments, 7 bits a cut
groupshared float s_lays[256];    // what each thread's lines lay on the quarters' pixels
groupshared uint s_word[kLineMost];
groupshared float s_chance[kLineMost];
groupshared uint s_show[32];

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
    InterlockedMax(s_gloss[quarter], asuint(dot(pbr_mirrors(shown), kLuminance) / (4.0f * max(abs(dot(face, look)), 0.1f) * max(dot(shown.diffuse + shown.sheen, kLuminance), 0.02f))));
}
// The ball about the piece of the eye's view between the nearest and the farthest: its eight corners'.
float4 tile_ball(uint2 tile) {
    const float near_ = asfloat(s_nearest), far_ = asfloat(s_farthest);
    const float3 low = rt_eye_ray(g_ray, float2(tile * 16u)), high = rt_eye_ray(g_ray, float2(tile * 16u + 16u));
    const float3 middle = 0.5f * (low + high) * (0.5f * (near_ + far_));
    const float room = max(length(high * far_ - middle), length(high * near_ - middle));
    return float4(middle, max(room, max(length(low * far_ - middle), length(low * near_ - middle))) * 1.02f + 0.01f * far_ + 4.0f);
}
RtStrandWalk line_walk(LampLine line_, float4 ball, uint cut) {
    RtStrandWalk walk = rt_strand_walk(line_.first, line_.count, ball.xyz, kRtStrandDull, kRtStrandFine);
    walk.room = ball.w;
    walk.least = min(cut, walk.top);
    return walk;
}
// The lines' segments counted, for each cut: one that stands for others under the cut's row counts once for all of them.
void line_count(uint thread, float4 ball, LinePlace on[4]) {
    float lays[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    [loop] for (uint n = thread; n < min(g_grid.w, 512u); n += 64u) {
        const LampLine line_ = lamp_line(n);
        const float way = length(line_.middle - ball.xyz) - ball.w, clear_ = max(way - line_.bound, 0.0f), power = dot(line_.colour, kLuminance);
        if (!(way < line_.reach)) {
            continue;
        }
        if (line_.changed) {
            InterlockedOr(s_changed, 1u);
        }
        if (!(power * line_.r2 > kLineLeast * (clear_ * clear_ + line_.r2))) {
            continue;
        }
        uint many = 0u;
        RtStrandWalk walk = line_walk(line_, ball, 0u);
        [loop] while (walk.piece < line_.count) {
            const uint piece = walk.piece;
            rt_strand_next(walk, ball.xyz, line_.r2, line_.reach2);
            [unroll] for (uint cut = 0u; cut < kLineCuts; ++cut) {
                many += (piece & ((1u << cut) - 1u)) == 0u ? 1u << (cut * 7u) : 0u;
            }
            [unroll] for (uint q = 0u; q < 4u; ++q) {
                lays[q] += on[q].there ? line_lays(line_, walk.at, on[q].at, on[q].n).share * power : 0.0f;
            }
        }
        s_many[n] = many;
    }
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        s_lays[thread * 4u + q] = lays[q];
    }
}
// Whether a segment's highlight can show in a quarter: `lays` its light there, `shows` all of theirs. Its lobe at the way in the box nearest to it, as wide
// as makes it brightest.
bool line_shows(uint quarter, RtSeen seen, float lays, float shows, float room, float r) {
    if (s_dull[quarter] == 0u) {
        return false;
    }
    const float3 low = float3(s_low[quarter * 3u], s_low[quarter * 3u + 1u], s_low[quarter * 3u + 2u]) / 32767.0f - 1.0f;
    const float3 high = float3(s_high[quarter * 3u], s_high[quarter * 3u + 1u], s_high[quarter * 3u + 2u]) / 32767.0f - 1.0f;
    const float3 mirror = 0.5f * (low + high);
    const float u0 = seen.s - seen.half_, u1 = seen.s + seen.half_, along = dot(mirror, seen.way), up = dot(mirror, seen.foot);
    const float3 to = seen.foot + seen.way * (up > 0.0f ? max(u0, min(u1, dot(seen.foot, seen.foot) * along / up)) : (along > 0.0f ? u1 : u0));
    const float far_ = max(length(to), 1.0f);
    const float off = 0.5f * max(length(to / far_ - mirror) - 0.5f * length(high - low) - (room + seen.stray + r) / far_, 0.0f);
    const float a = clamp(off, asfloat(s_sharp[quarter]), asfloat(s_dull[quarter])), lobe = a / (a * a + off * off);
    return lays * lobe * lobe * asfloat(s_gloss[quarter]) > kLineShows * shows;
}
void line_list(uint thread, uint2 tile, float4 ball, LinePlace on[4]) {
    uint all[4] = {0u, 0u, 0u, 0u};
    const uint lines = min(g_grid.w, 512u);
    [loop] for (uint k = 0u; k < lines; ++k) {
        [unroll] for (uint c = 0u; c < kLineCuts; ++c) {
            all[c] += s_many[k] >> (c * 7u) & 127u;
        }
    }
    uint cut = 0u;
    [loop] while (cut + 1u < kLineCuts && all[cut] > kLineMost) {
        ++cut;
    }
    float shows[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    [loop] for (uint t = 0u; t < 64u; ++t) {
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            shows[q] += s_lays[t * 4u + q];
        }
    }
    uint from = 0u;
    [loop] for (uint n = 0u; n < lines; ++n) {
        const uint many = s_many[n] >> (cut * 7u) & 127u;
        [branch] if ((n & 63u) == thread && many != 0u) {
            const LampLine line_ = lamp_line(n);
            const float power = dot(line_.colour, kLuminance);
            RtStrandWalk walk = line_walk(line_, ball, cut);
            [loop] for (uint slot = from; walk.piece < line_.count && slot < kLineMost; ++slot) {
                rt_strand_next(walk, ball.xyz, line_.r2, line_.reach2);
                // Its chance: what it lays on the quarters' pixels, and some of what it would lay on a face that looks at it (no pixel's segment has none).
                const RtSeen seen = rt_segment_seen(walk.at, ball.xyz);
                const float nearest = max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f)), clear_ = max(sqrt(dot(seen.foot, seen.foot) + nearest * nearest) - ball.w, 0.0f);
                const float faced = power * seen.share * line_.r2 / (clear_ * clear_ + line_.r2);
                float chance = 0.05f * faced;
                [unroll] for (uint q = 0u; q < 4u; ++q) {
                    if (on[q].there) {
                        chance += line_lays(line_, walk.at, on[q].at, on[q].n).share * power;
                        if (line_shows(q, seen, faced, shows[q], ball.w, sqrt(line_.r2))) {
                            InterlockedOr(s_show[q * 8u + (slot >> 5u)], 1u << (slot & 31u));
                        }
                    }
                }
                s_word[slot] = walk.at | n << 16u;
                s_chance[slot] = chance;
            }
        }
        from += many;
    }
    if (thread == 0u) {
        s_total = min(from, kLineMost);
    }
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    [unroll] for (uint c = 0u; c < 8u; ++c) {
        s_many[flat * 8u + c] = 0u;
    }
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
        s_dull[flat] = s_gloss[flat] = 0u;
    }
    if (flat == 0u) {
        s_nearest = 0x7F7FFFFFu;
        s_farthest = s_changed = s_total = 0u;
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
    LinePlace on[4];
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        on[q] = line_place(group.xy, q);
    }
    if (shows) {
        line_count(flat, ball, on);
    }
    GroupMemoryBarrierWithGroupSync();
    if (shows) {
        line_list(flat, group.xy, ball, on);
    }
    GroupMemoryBarrierWithGroupSync();
    const uint many = s_total;
    float all = 0.0f;
    [loop] for (uint n = 0u; n < many; ++n) {
        all += s_chance[n];
        if ((n & 63u) == flat) {
            g_tiles_out[line_texel(group.xy, n)] = uint2(s_word[n], asuint(all));
        }
    }
    if (flat < 16u) {
        g_tiles_out[line_texel(group.xy, kLineMasks + flat)] = uint2(s_show[flat * 2u], s_show[flat * 2u + 1u]);
    }
    if (flat == 16u) {
        g_tiles_out[line_texel(group.xy, kLineHead)] = uint2(many | s_changed << 31u, asuint(all));
    }
}
