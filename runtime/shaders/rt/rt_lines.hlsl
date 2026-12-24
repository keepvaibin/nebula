// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The segments of the glowing lines that light a tile of 16 x 16 pixels, and the light of those far off on each quarter of it (rt_lines.hlsli). A group a
// tile: its threads look at four pixels each, walk a quarter of a line's tree each, weigh a few of the segments found each, and sum half of them at one of
// the six points each. Little shared memory: with 23 KB a group the card ran so few groups at once that they waited on memory for most of the pass.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"
#include "rt_lines.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_material : register(t11);
Texture2D<float4> g_base : register(t12);
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_tiles_out : register(u0);

static const float kLineLeast = 0.0005f;  // of a white face's light: a line under it lays none
static const float kLineFaint = 0.04f;    // of a white face's light: where the lines lay less, what each may leave out is as if they laid this
static const uint kLineCuts = 4u;         // how many rows of the trees a tile past kLineMost segments may leave out, and none

// Of each quarter: the box its places lie in and the one its normals do, and how far from their middles; the slots of its own that light nothing there.
groupshared uint s_place_low[12], s_place_high[12], s_normal_low[12], s_normal_high[12], s_room[4], s_turn[4], s_rise[4], s_self_low[4], s_self_high[4];
// The box its mirrored ways lie in; the least and the most width of its wide lobes, then of its sharp ones (none: a most of 0); the most it mirrors of all it shows.
groupshared uint s_low[12], s_high[12], s_sharp[8], s_dull[8], s_gloss[4];
groupshared uint s_all[kLineCuts];  // how many segments, by how many rows are left out
groupshared uint s_found;           // how many stand in s_word
groupshared uint s_word[kLineMost];
groupshared float s_chance[kLineMost];
groupshared uint s_lays[4], s_close[4u * kLineWords], s_show[8u * kLineWords];  // what they lay on each quarter, in 65536ths; which are near, which show (as s_sharp has them)
groupshared uint s_rows[kLineMost];  // the rows of the tree their highlights are summed from: 3 bits a quarter, wide lobes then sharp ones
groupshared float4 s_sum[48];
groupshared uint s_item_low[4], s_item_high[4];  // the items in each quarter (0: the sky, or past the picture)
groupshared uint s_bends[8];  // how far off four pixels would be for each quarter, in 65536ths of what the lines show: its light and its wide lobes, then its sharp ones
groupshared uint s_near;  // whether a line reaches the tile at all: where none does nothing but its places is looked at

// A float as a number that sorts as it does, and back.
uint line_sorted(float v) {
    const uint u = asuint(v);
    return (u & 0x80000000u) != 0u ? ~u : u | 0x80000000u;
}
float line_unsorted(uint u) {
    return asfloat((u & 0x80000000u) != 0u ? u & 0x7FFFFFFFu : ~u);
}
bool patch_there(uint q) {
    return s_place_low[q * 3u] <= s_place_high[q * 3u];
}
LinePatch patch_of(uint q) {
    float3 low, high, turned;
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        low[c] = line_unsorted(s_place_low[q * 3u + c]);
        high[c] = line_unsorted(s_place_high[q * 3u + c]);
        turned[c] = float(s_normal_low[q * 3u + c] + s_normal_high[q * 3u + c]) - 65534.0f;
    }
    LinePatch patch_;
    patch_.at = 0.5f * (low + high);
    const float2 kept = rt_oct(rt_safe_normalize(turned, float3(0.0f, 0.0f, 1.0f)));  // as the pixels read it: its two ways follow from it
    patch_.n = rt_unoct(float2(f16tof32(f32tof16(kept.x)), f16tof32(f32tof16(kept.y))));
    patch_.room = max(asfloat(s_room[q]), 0.01f);
    patch_.turn = max(asfloat(s_turn[q]), 1e-3f);
    return patch_;
}
void place_look(uint2 pixel, uint q) {
    const float4 guide = g_guide.Load(int3(pixel, 0));
    if (guide.a != 0.0f) {
        const float3 at = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
        [unroll] for (uint c = 0u; c < 3u; ++c) {
            InterlockedMin(s_place_low[q * 3u + c], line_sorted(at[c]));
            InterlockedMax(s_place_high[q * 3u + c], line_sorted(at[c]));
        }
    }
}
void line_look(uint2 pixel, uint q) {
    const float4 guide = g_guide.Load(int3(pixel, 0));
    if (guide.a == 0.0f) {
        InterlockedMin(s_item_low[q], 0u);
        return;
    }
    const RtSurface s = rt_surface(int2(pixel), guide, g_normals.Load(int3(pixel, 0)), 0.0f);
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    InterlockedMin(s_item_low[q], item);
    InterlockedMax(s_item_high[q], item);
    const float4 material = g_material.Load(int3(pixel, 0));
    const bool shines = line_mirrors(material);
    const float3 look = normalize(s.at), way = look - s.smooth_ * (2.0f * dot(s.smooth_, look));
    const uint self = line_self(item, s.slot);
    if (self != kLineNone) {
        InterlockedMin(s_self_low[q], self);
        InterlockedMax(s_self_high[q], self);
    }
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        InterlockedMin(s_normal_low[q * 3u + c], uint((s.smooth_[c] + 1.0f) * 32767.0f));
        InterlockedMax(s_normal_high[q * 3u + c], uint((s.smooth_[c] + 1.0f) * 32767.0f));
        if (shines) {
            InterlockedMin(s_low[q * 3u + c], uint((way[c] + 1.0f) * 32767.0f));
            InterlockedMax(s_high[q * 3u + c], uint((way[c] + 1.0f) * 32767.0f));
        }
    }
    if (shines) {
        const PbrSurface made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
        const PbrLook shown = mirror_look(item, made, abs(dot(s.smooth_, look)), 0.0f, kRtFlat);
        const float2 alphas = pbr_alphas(made.roughness, made.anisotropy);
        const float2 body = float2(min(alphas.x, alphas.y), max(alphas.x, alphas.y));
        const bool wide = material.r >= kHalfRough;
        if (wide) {
            InterlockedMin(s_sharp[q], asuint(max(body.x, kPbrAlphaLeast)));
            InterlockedMax(s_dull[q], asuint(body.y));
        }
        if (!wide || made.coat > 0.0f) {
            const float coat = made.coat > 0.0f ? made.coat_roughness * made.coat_roughness : body.x;
            InterlockedMin(s_sharp[q + 4u], asuint(max(wide ? coat : min(coat, body.x), kPbrAlphaLeast)));
            InterlockedMax(s_dull[q + 4u], asuint(max(wide ? coat : max(coat, body.y), kPbrAlphaLeast)));
        }
        InterlockedMax(s_gloss[q], asuint(line_gloss(dot(pbr_mirrors(shown), kLuminance), dot(shown.diffuse + shown.sheen, kLuminance), abs(dot(s.smooth_, look)))));
    }
}
void patch_look(uint2 pixel, uint q) {
    const float4 guide = g_guide.Load(int3(pixel, 0));
    if (guide.a != 0.0f) {
        const RtSurface s = rt_surface(int2(pixel), guide, g_normals.Load(int3(pixel, 0)), 0.0f);
        const LinePatch patch_ = patch_of(q);
        InterlockedMax(s_room[q], asuint(length(s.at - patch_.at)));
        InterlockedMax(s_turn[q], asuint(length(s.smooth_ - patch_.n)));
        InterlockedMax(s_rise[q], asuint(abs(dot(s.at - patch_.at, patch_.n))));
    }
}
void line_put(uint found[16], uint many, uint line_) {
    uint slot;
    InterlockedAdd(s_found, many, slot);
    [loop] for (uint k = 0u; k < many && slot + k < kLineMost; ++k) {
        s_word[slot + k] = found[k] | line_ << 16u;
    }
}
// Whether a line lays anything anywhere in the ball.
bool line_reaches(LampLine line_, float4 ball) {
    const float way = length(line_.middle - ball.xyz) - ball.w, clear_ = max(way - line_.bound, 0.0f);
    return way < line_.reach && dot(line_.colour, kLuminance) * line_.r2 > kLineLeast * (clear_ * clear_ + line_.r2);
}
// The lines' segments for the tile, no finer than the trees' row `cut`. A thread has a quarter of a line; a joint that stands for more is the first's.
// The first walk (`cut` 0) also counts what is left for every cut.
void line_find(uint thread, float4 ball, uint cut) {
    [loop] for (uint n = thread; n < min(g_grid.w, 512u) * 4u; n += 64u) {
        const LampLine line_ = lamp_line(n >> 2u);
        if (!line_reaches(line_, ball)) {
            continue;
        }
        RtStrandWalk walk = rt_strand_walk(line_.first, line_.count, ball.xyz, kRtStrandDull, line_level() == 0u ? kRtStrandFine : kRtStrandRayFine);
        const uint rows = walk.top - min(walk.top, 2u), end = min(((n & 3u) + 1u) << rows, line_.count);
        walk.piece = (n & 3u) << rows;
        walk.room = ball.w;
        walk.least = min(cut, walk.top);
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
// The row of the tree a quarter takes segment `at` from in a highlight (`lobe` 0 its wide lobes', 4 its sharp ones'): the highest joint over it that stands for
// its pieces wherever in the quarter, or shows nowhere in it; else a row under it, as fine as the lobe asks. x the row; y whether it is to be summed, by this
// segment (a joint's first: the same joint is found from all under it). `bends`: line_bends of that joint.
uint2 line_row(uint q, uint lobe, LampLine line_, uint at, LinePatch patch_, float least, out float bends) {
    const float3 low = float3(s_low[q * 3u], s_low[q * 3u + 1u], s_low[q * 3u + 2u]) / 32767.0f - 1.0f;
    const float3 high = float3(s_high[q * 3u], s_high[q * 3u + 1u], s_high[q * 3u + 2u]) / 32767.0f - 1.0f;
    const float sharp = asfloat(s_sharp[q + lobe]), dull = max(asfloat(s_dull[q + lobe]), sharp);
    RtStrandWalk walk = rt_strand_walk_from(line_.first, line_.count, at);
    const uint piece = walk.piece, own = min(walk.level, walk.top);
    [loop] for (walk.level = walk.top;; --walk.level) {
        walk.piece = piece >> walk.level << walk.level;
        RtSeen seen = rt_segment_seen(rt_strand_at(walk), patch_.at);
        LineShines shines = line_shines(seen, 0.5f * (low + high), 0.5f * length(high - low), sharp, dull, patch_.room, sqrt(line_.r2));
        const bool shows = shines.most > kLineShows[line_level()] * least;
        if (!shows || walk.level == own || line_whole(seen, shines, least, line_.reach2)) {
            uint row = walk.level;
            bends = shows ? line_bends(seen, shines, patch_.turn, patch_.room, length(patch_.at)) : 0.0f;
            [loop] while (shows && row != 0u && !line_whole(seen, shines, least, line_.reach2)) {
                shines.bent *= 0.25f;  // (half as long, a bend strays a quarter as far)
                seen.half_ *= 0.5f;
                --row;
            }
            return uint2(row, shows && walk.piece == piece ? 1u : 0u);
        }
    }
}

// How densely a quarter's pixels are worked out (rt_lines.hlsli line_own): bits 0-1 for its light and its wide lobes, 2-3 for its sharp ones. Four pixels stand for
// it where it is one item's, as rough all over, and what the lines show bends little over it.
uint line_rates(uint q) {
    const uint2 wide = uint2(s_sharp[q], s_dull[q]), sharp = uint2(s_sharp[q + 4u], s_dull[q + 4u]);
    const bool one = s_item_low[q] == s_item_high[q] && s_item_low[q] != 0u && (wide.y == 0u || sharp.y == 0u || mirror_coated(s_item_low[q]));
    const bool even = one && (wide.y == 0u || asfloat(wide.x) >= 0.96f * asfloat(wide.y)), fine = one && (sharp.y == 0u || asfloat(sharp.x) >= 0.96f * asfloat(sharp.y));
    const float2 bends = float2(s_bends[q], s_bends[q + 4u]) / 65536.0f;
    const uint level = line_level();
    return (even && bends.x <= kLineSmooth[level] ? 2u : (even && bends.x <= kLinePairs[level]) || level != 0u ? 1u : 3u) |
           (fine && bends.y <= kLineSmooth[level] ? 2u : (fine && bends.y <= kLinePairs[level]) || level != 0u ? 1u : 0u) << 2u;
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    if (flat < 4u * kLineWords) {
        s_close[flat] = 0u;
    }
    if (flat < 8u * kLineWords) {
        s_show[flat] = 0u;
    }
    if (flat < 8u) {
        s_sharp[flat] = 0x3F800000u;
        s_dull[flat] = 0u;
    }
    if (flat < 12u) {
        s_low[flat] = s_normal_low[flat] = 0xFFFFu;
        s_place_low[flat] = 0xFFFFFFFFu;
        s_high[flat] = s_normal_high[flat] = s_place_high[flat] = 0u;
    }
    if (flat < 4u) {
        s_self_low[flat] = 0xFFFFFFFFu;
        s_item_low[flat] = 0xFFFFFFFFu;
        s_item_high[flat] = s_bends[flat] = s_bends[flat + 4u] = 0u;
        s_self_high[flat] = s_gloss[flat] = s_lays[flat] = s_all[flat] = s_room[flat] = s_turn[flat] = s_rise[flat] = 0u;
    }
    if (flat == 0u) {
        s_found = s_near = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const uint quarter = (thread.x >> 2u) + (thread.y >> 2u) * 2u;
    uint width, height;
    g_guide.GetDimensions(width, height);
    float4 ball = float4(0.0f, 0.0f, 0.0f, 0.0f);  // about all four quarters
    LinePatch patches[4];
    [unroll] for (uint look = 0u; look < 3u; ++look) {
        [branch] if (look == 0u || s_near != 0u) {
            [unroll] for (uint p = 0u; p < 4u; ++p) {
                const uint2 pixel = group.xy * 16u + thread.xy * 2u + uint2(p & 1u, p >> 1u);
                if (pixel.x < width && pixel.y < height) {
                    if (look == 0u) {
                        place_look(pixel, quarter);
                    } else if (look == 1u) {
                        line_look(pixel, quarter);
                    } else {
                        patch_look(pixel, quarter);
                    }
                } else if (look == 1u) {
                    InterlockedMin(s_item_low[quarter], 0u);
                }
            }
        }
        GroupMemoryBarrierWithGroupSync();
        [branch] if (look == 0u) {
            float3 low = float3(1e30f, 1e30f, 1e30f), high = -low;
            [unroll] for (uint q = 0u; q < 4u; ++q) {
                if (patch_there(q)) {
                    [unroll] for (uint c = 0u; c < 3u; ++c) {
                        low[c] = min(low[c], line_unsorted(s_place_low[q * 3u + c]));
                        high[c] = max(high[c], line_unsorted(s_place_high[q * 3u + c]));
                    }
                }
            }
            if (low.x <= high.x) {
                ball = float4(0.5f * (low + high), 0.5f * length(high - low));
                [loop] for (uint n = flat; n < min(g_grid.w, 512u); n += 64u) {
                    if (line_reaches(lamp_line(n), ball)) {
                        InterlockedOr(s_near, 1u);
                    }
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        patches[q] = patch_of(q);
    }
    const bool shows = s_near != 0u;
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
    // Each segment's chance to be drawn: what it lays on the quarters, and some of what it would lay on a face that looks at it (none has no chance).
    [loop] for (uint n = flat; n < many; n += 64u) {
        const LampLine line_ = lamp_line(s_word[n] >> 16u);
        const float power = dot(line_.colour, kLuminance);
        float chance = 0.05f * power * line_faced(rt_segment_seen(s_word[n] & 0xFFFFu, ball.xyz), line_.r2, ball.w);
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            const float lays = patch_there(q) ? line_lays(line_, s_word[n] & 0xFFFFu, patches[q].at, patches[q].n).share * power : 0.0f;
            InterlockedAdd(s_lays[q], uint(min(lays, 256.0f) * 65536.0f));
            chance += lays;
        }
        s_chance[n] = chance;
    }
    GroupMemoryBarrierWithGroupSync();
    [loop] for (uint k = flat; k < many; k += 64u) {
        const LampLine line_ = lamp_line(s_word[k] >> 16u);
        const float r = sqrt(line_.r2), power = dot(line_.colour, kLuminance);
        uint rows = 0u;
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            if (patch_there(q)) {
                const RtSeen seen = rt_segment_seen(s_word[k] & 0xFFFFu, patches[q].at);
                const float faced = power * line_faced(seen, line_.r2, patches[q].room), laid = max(float(s_lays[q]) / 65536.0f, kLineFaint);
                const bool own = line_.slot >= s_self_low[q] && line_.slot <= s_self_high[q];
                const float off = faced * line_fit_off(seen, patches[q].n, r, patches[q].room, patches[q].turn, asfloat(s_rise[q])) / laid;
                if (own || off > kLineShows[line_level()]) {
                    InterlockedAdd(s_bends[q], uint(min(off, 1.0f) * 65536.0f));
                    InterlockedOr(s_close[q * kLineWords + (k >> 5u)], 1u << (k & 31u));
                }
                [unroll] for (uint lobe = 0u; lobe < 8u; lobe += 4u) {
                    // (What the mirrors' rays show of the line's body its highlight does not: all of it in a polished face.)
                    const float share = s_dull[q + lobe] != 0u ? shade_lamp_share(line_.met, sqrt(asfloat(s_dull[q + lobe]))) : 0.0f;
                    if (share > 0.0f) {
                        const float least = laid / max(power * asfloat(s_gloss[q]) * share, 1e-20f);
                        float bends;
                        const uint2 start = line_row(q, lobe, line_, s_word[k] & 0xFFFFu, patches[q], least, bends);
                        rows |= start.x << (q * 3u + lobe * 3u);
                        if (start.y != 0u) {
                            InterlockedAdd(s_bends[q + lobe], uint(min(bends / least, 1.0f) * 65536.0f));
                            InterlockedOr(s_show[(q + lobe) * kLineWords + (k >> 5u)], 1u << (k & 31u));
                        }
                    }
                }
            }
        }
        s_rows[k] = rows;
    }
    GroupMemoryBarrierWithGroupSync();
    // What is far, at the six points of each quarter: a thread one point and every second segment.
    [branch] if (flat < 48u) {
        const uint q = flat >> 1u & 3u, at_ = flat >> 3u;
        const LineCorner corner = line_corner(at_);
        float3 t, b;
        rt_basis(patches[q].n, t, b);
        const float3 place = patches[q].at + corner.place * patches[q].room, face = normalize(patches[q].n + (t * corner.turn.x + b * corner.turn.y) * patches[q].turn);
        float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
        [loop] for (uint i = flat & 1u; i < many && patch_there(q); i += 2u) {
            if ((s_close[q * kLineWords + (i >> 5u)] >> (i & 31u) & 1u) == 0u) {
                sum += line_adds(lamp_line(s_word[i] >> 16u), s_word[i] & 0xFFFFu, place, face);
            }
        }
        s_sum[flat] = sum;
    }
    GroupMemoryBarrierWithGroupSync();
    if (flat == 63u) {
        g_tiles_out[line_texel(group.xy, kLineHead)] = uint2(many, line_rates(0u) | line_rates(1u) << 4u | line_rates(2u) << 8u | line_rates(3u) << 12u);
    }
    if (many == 0u) {
        return;
    }
    float all = 0.0f, up_to = 0.0f;
    [loop] for (uint m = 0u; m < many; ++m) {
        all += s_chance[m];
    }
    [loop] for (uint e = 0u; e < many; ++e) {
        up_to += s_chance[e];
        if ((e & 63u) == flat) {
            g_tiles_out[line_texel(group.xy, e)] = uint2(s_word[e] | (s_rows[e] >> 12u) << 25u, (s_rows[e] & 0xFFFu) << 20u | (s_rows[e] >> 19u & 31u) << 15u | uint(min(up_to / max(all, 1e-20f), 1.0f) * float(kLineChances)));
        }
    }
    if (flat < 4u) {
        const uint to = kLinePatches + flat * kLinePatch;
        const LinePatch patch_ = patches[flat];
        g_tiles_out[line_texel(group.xy, to)] = asuint(patch_.at.xy);
        g_tiles_out[line_texel(group.xy, to + 1u)] = asuint(float2(patch_.at.z, patch_.room));
        g_tiles_out[line_texel(group.xy, to + 2u)] = line_pack(float4(rt_oct(patch_.n), patch_.turn, float(s_lays[flat]) / 65536.0f));
        [unroll] for (uint w = 0u; w < kLineWords; w += 2u) {
            g_tiles_out[line_texel(group.xy, to + 9u + (w >> 1u))] = uint2(s_close[flat * kLineWords + w], s_close[flat * kLineWords + w + 1u]);
            g_tiles_out[line_texel(group.xy, to + 12u + (w >> 1u))] = uint2(s_show[flat * kLineWords + w], s_show[flat * kLineWords + w + 1u]);
            g_tiles_out[line_texel(group.xy, to + 15u + (w >> 1u))] = uint2(s_show[(flat + 4u) * kLineWords + w], s_show[(flat + 4u) * kLineWords + w + 1u]);
        }
    }
    if (flat < 48u && (flat & 1u) == 0u) {
        g_tiles_out[line_texel(group.xy, kLinePatches + (flat >> 1u & 3u) * kLinePatch + 3u + (flat >> 3u))] = line_pack(s_sum[flat] + s_sum[flat + 1u]);
    }
}
