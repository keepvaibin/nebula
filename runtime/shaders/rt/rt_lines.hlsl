// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The segments of the glowing lines that light a tile of 16 x 16 pixels, and the light of those far off on each quarter of it (rt_lines.hlsli). A group a
// tile, its threads each a part of every step: four pixels, read once and kept; a quarter of a line's tree; a run of the segments found (line_run), so what a
// line's segments have in common is worked out once; and an eighth of three of the 24 sums of what is far. What they find together goes to the shared memory
// once a wave, or once a thread, never once a pixel or a segment. Little shared memory: with 23 KB a group the card ran so few groups at once that they
// waited on memory for most of the pass.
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

// What a quarter's pixels lie within, all of it as the most of a number that sorts as it does (the least of one: of its complement, so 0 is none yet):
// from kOfPlace the box their places lie in and from kOfNormal the one their normals do, least then most; from kOfWay the box their mirrored ways lie in;
// from kOfSharp the least width of its wide lobes and of its sharp ones, from kOfDull the most (0: it has none); kOfGloss the most it mirrors of all it shows;
// from kOfSelf the slots of its own that light nothing there; from kOfItem its items (0: the sky, or past the picture); and from kOfRoom how far its places
// and its normals lie from their middles, and its places from its plane.
static const uint kOfPlace = 0u, kOfNormal = 8u, kOfWay = 14u, kOfSharp = 20u, kOfDull = 22u, kOfGloss = 24u, kOfSelf = 25u, kOfItem = 27u, kOfLooks = 32u, kOfRoom = 32u, kOfAll = 36u;
groupshared uint s_most[4u * kOfAll];
groupshared uint s_near;            // whether a line reaches the tile at all: where none does nothing but its places is looked at
groupshared uint s_all[kLineCuts];  // how many segments, by how many rows are left out
groupshared uint s_found[2];        // how many stand in s_word: by the whole trees, and without the rows that did not fit
groupshared uint s_word[kLineMost];
groupshared float s_run[64], s_eight[8];  // the chance of a thread's run of them, and of eight threads'
groupshared uint s_lays[4], s_close[4u * kLineWords], s_show[8u * kLineWords];  // what they lay on each quarter, in 65536ths; which are near; which show, in the wide lobes then in the sharp ones
groupshared uint s_rows[3u * 64u];  // the rows of the tree their highlights are summed from, 3 bits each of the eighth a thread has, for the quarter and lobe it has
groupshared uint s_bends[8];        // how far off four pixels would be for each quarter, in 65536ths of what the lines show: its light and its wide lobes, then its sharp ones
groupshared uint2 s_far[3u * 64u];  // a thread's parts of what is far (line_part)

// A float as a number that sorts as it does, and back.
uint line_sorted(float v) {
    const uint u = asuint(v);
    return (u & 0x80000000u) != 0u ? ~u : u | 0x80000000u;
}
float line_unsorted(uint u) {
    return asfloat((u & 0x80000000u) != 0u ? u & 0x7FFFFFFFu : ~u);
}
uint patch_most(uint q, uint of) {
    return s_most[q * kOfAll + of];
}
bool patch_there(uint q) {
    return patch_most(q, kOfPlace + 3u) != 0u;
}
float3 patch_low(uint q) {
    return float3(line_unsorted(~patch_most(q, kOfPlace)), line_unsorted(~patch_most(q, kOfPlace + 1u)), line_unsorted(~patch_most(q, kOfPlace + 2u)));
}
float3 patch_high(uint q) {
    return float3(line_unsorted(patch_most(q, kOfPlace + 3u)), line_unsorted(patch_most(q, kOfPlace + 4u)), line_unsorted(patch_most(q, kOfPlace + 5u)));
}
// A box of ways or normals, from -1 to 1 in 16 bits: least (`side` 0) or most (1).
float3 patch_box(uint q, uint of, uint side) {
    const uint3 at = uint3(patch_most(q, of + side * 3u), patch_most(q, of + side * 3u + 1u), patch_most(q, of + side * 3u + 2u));
    return float3(side == 0u ? ~at : at) / 32767.0f - 1.0f;
}
LinePatch patch_of(uint q) {
    LinePatch patch_;
    patch_.at = patch_there(q) ? 0.5f * (patch_low(q) + patch_high(q)) : float3(0.0f, 0.0f, 0.0f);
    const float2 kept = rt_oct(rt_safe_normalize(patch_box(q, kOfNormal, 0u) + patch_box(q, kOfNormal, 1u), float3(0.0f, 0.0f, 1.0f)));  // as the pixels read it: its two ways follow from it
    patch_.n = rt_unoct(float2(f16tof32(f32tof16(kept.x)), f16tof32(f32tof16(kept.y))));
    patch_.room = max(asfloat(patch_most(q, kOfRoom)), 0.01f);
    patch_.turn = max(asfloat(patch_most(q, kOfRoom + 1u)), 1e-3f);
    return patch_;
}
// Four of a thread's bounds to its quarter's (`of` on): the most of its wave's first, so a wave goes to the shared memory once. `wave`: a bit for each quarter
// its threads have. (Vulkan promises the arithmetic of a wave, not its votes: rt_vk_backend.cpp.)
void patch_put(uint wave, uint quarter, uint of, uint4 most) {
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        [branch] if ((wave >> q & 1u) != 0u) {
            const uint4 all_ = WaveActiveMax(most * (q == quarter ? 1u : 0u));
            if (WaveIsFirstLane()) {
                [unroll] for (uint c = 0u; c < 4u; ++c) {
                    InterlockedMax(s_most[q * kOfAll + of + c], all_[c]);
                }
            }
        }
    }
}
// What a pixel's surface adds to its quarter's bounds.
void line_look(uint2 pixel, float4 guide, RtSurface s, inout uint most[kOfLooks]) {
    const uint item = guide.a == 0.0f ? 0u : g_item_map.Load(int3(pixel, 0)).x;
    most[kOfItem] = max(most[kOfItem], ~item);
    most[kOfItem + 1u] = max(most[kOfItem + 1u], item);
    if (guide.a == 0.0f) {
        return;
    }
    const float4 material = g_material.Load(int3(pixel, 0));
    const bool shines = line_mirrors(material);
    const float3 look = normalize(s.at);
    const uint3 facing = uint3((s.smooth_ + 1.0f) * 32767.0f), way = uint3((look - s.smooth_ * (2.0f * dot(s.smooth_, look)) + 1.0f) * 32767.0f);
    const uint self = line_self(item, s.slot);
    if (self != kLineNone) {
        most[kOfSelf] = max(most[kOfSelf], ~self);
        most[kOfSelf + 1u] = max(most[kOfSelf + 1u], self);
    }
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        most[kOfNormal + c] = max(most[kOfNormal + c], ~facing[c]);
        most[kOfNormal + 3u + c] = max(most[kOfNormal + 3u + c], facing[c]);
        if (shines) {
            most[kOfWay + c] = max(most[kOfWay + c], ~way[c]);
            most[kOfWay + 3u + c] = max(most[kOfWay + 3u + c], way[c]);
        }
    }
    if (shines) {
        const PbrSurface made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
        const PbrLook shown = mirror_look(item, made, abs(dot(s.smooth_, look)), 0.0f, kRtFlat);
        const float2 alphas = pbr_alphas(made.roughness, made.anisotropy);
        const float2 body = float2(min(alphas.x, alphas.y), max(alphas.x, alphas.y));
        const bool wide = material.r >= kHalfRough;
        if (wide) {
            most[kOfSharp] = max(most[kOfSharp], ~asuint(clamp(body.x, kPbrAlphaLeast, 1.0f)));
            most[kOfDull] = max(most[kOfDull], asuint(body.y));
        }
        if (!wide || made.coat > 0.0f) {
            const float coat = made.coat > 0.0f ? made.coat_roughness * made.coat_roughness : body.x;
            most[kOfSharp + 1u] = max(most[kOfSharp + 1u], ~asuint(clamp(wide ? coat : min(coat, body.x), kPbrAlphaLeast, 1.0f)));
            most[kOfDull + 1u] = max(most[kOfDull + 1u], asuint(max(wide ? coat : max(coat, body.y), kPbrAlphaLeast)));
        }
        most[kOfGloss] = max(most[kOfGloss], asuint(line_gloss(dot(pbr_mirrors(shown), kLuminance), dot(shown.diffuse + shown.sheen, kLuminance), abs(dot(s.smooth_, look)))));
    }
}
void line_put(uint found[16], uint many, uint line_, uint list) {
    uint slot;
    InterlockedAdd(s_found[list], many, slot);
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
    const uint list = cut != 0u ? 1u : 0u;
    uint4 all_ = uint4(0u, 0u, 0u, 0u);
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
        uint found[16], many = 0u;
        [loop] while (walk.piece < end) {
            const uint piece = walk.piece;
            rt_strand_next(walk, ball.xyz, line_.r2, line_.reach2);
            const uint covers = walk.at < line_.first + line_.count ? 1u : 1u << (walk.top - firstbithigh(walk.at - line_.first - line_.count + 1u));
            if ((piece & (covers - 1u)) != 0u) {
                continue;  // an earlier quarter's
            }
            [unroll] for (uint c = 0u; c < kLineCuts; ++c) {
                all_[c] += (piece & ((1u << c) - 1u)) == 0u ? 1u : 0u;
            }
            found[many++] = walk.at;
            if (many == 16u) {
                line_put(found, many, n >> 2u, list);
                many = 0u;
            }
        }
        if (many != 0u) {
            line_put(found, many, n >> 2u, list);
        }
    }
    [branch] if (cut == 0u) {
        all_ = WaveActiveSum(all_);
        if (WaveIsFirstLane()) {
            [unroll] for (uint c = 0u; c < kLineCuts; ++c) {
                InterlockedAdd(s_all[c], all_[c]);
            }
        }
    }
}
// The part of the list a thread has, `n` of `parts`: one run of it, so of a line's segments side by side.
uint2 line_run(uint many, uint n, uint parts) {
    return uint2(many * n / parts, many * (n + 1u) / parts);
}
// For the segments of a thread's eighth of the list, in quarter `q` and one kind of lobe (`lobe` 0 its wide ones, 4 its sharp ones):
// which show a highlight there, and the row of the line's tree each is summed from: the highest joint over it that stands for its pieces wherever in the
// quarter; else a row under it, as fine as the lobe asks. A joint is summed by the first segment under it; one that shows nowhere there by none. So a line's
// tree is walked once for all its segments: what a joint settles, the next segments under it are not looked at for (a line far off is settled whole, by its
// top), and the walk goes on from the joints not yet looked at. And which of every second segment are near, its light not to be taken from the quarter's six points.
void line_rows(uint flat, uint many) {
    const uint of = flat & 7u, q = of & 3u, lobe = of >> 2u;
    const uint2 run = line_run(many, flat >> 3u, 8u);
    const LinePatch patch_ = patch_of(q);
    const float3 low = patch_box(q, kOfWay, 0u), high = patch_box(q, kOfWay, 1u), mirror = 0.5f * (low + high);
    const float dull_ = asfloat(patch_most(q, kOfDull + lobe)), sharp = asfloat(~patch_most(q, kOfSharp + lobe)), dull = max(dull_, sharp), spread = 0.5f * length(high - low);
    const float laid = max(float(s_lays[q]) / 65536.0f, kLineFaint), gloss = asfloat(patch_most(q, kOfGloss)), rise = asfloat(patch_most(q, kOfRoom + 2u)), rough = sqrt(dull_);
    const uint self_low = ~patch_most(q, kOfSelf), self_high = patch_most(q, kOfSelf + 1u);
    uint3 rows = uint3(0u, 0u, 0u);
    uint2 close_ = uint2(0u, 0u), show = close_;
    uint bends = 0u, off_ = 0u, last = kLineNone, from = 0u, until = 0u;
    LampLine line_ = (LampLine)0;
    float r = 0.0f, power = 0.0f, share = 0.0f, least = 0.0f;
    [loop] for (uint k = run.x; k < run.y && patch_there(q); ++k) {
        const uint word = s_word[k], in_ = (k >> 5u) - (run.x >> 5u);
        const bool same = word >> 16u == last;
        if (!same) {
            last = word >> 16u;
            line_ = lamp_line(last);
            r = sqrt(line_.r2);
            power = dot(line_.colour, kLuminance);
            // (What the mirrors' rays show of the line's body its highlight does not: all of it in a polished face.)
            share = dull_ > 0.0f ? shade_lamp_share(line_.met, rough) : 0.0f;
            least = laid / max(power * gloss * share, 1e-20f);
        }
        [branch] if ((k & 1u) == lobe) {
            const RtSeen seen = rt_segment_seen(word & 0xFFFFu, patch_.at);
            const float off = power * line_faced(seen, line_.r2, patch_.room) * line_fit_off(seen, patch_.n, r, patch_.room, patch_.turn, rise) / laid;
            if ((line_.slot >= self_low && line_.slot <= self_high) || off > kLineShows[line_level()]) {
                off_ += uint(min(off, 1.0f) * 65536.0f);
                close_[in_] |= 1u << (k & 31u);
            }
        }
        RtStrandWalk walk = rt_strand_walk_from(line_.first, line_.count, word & 0xFFFFu);
        const uint piece = walk.piece, own = min(walk.level, walk.top);
        if (!(share > 0.0f) || (same && piece >= from && piece < until)) {
            continue;
        }
        [loop] for (walk.level = line_row_from(same && piece == until, piece, walk.top);; --walk.level) {
            walk.piece = piece >> walk.level << walk.level;
            RtSeen seen = rt_segment_seen(rt_strand_at(walk), patch_.at);
            LineShines shines = line_shines(seen, mirror, spread, sharp, dull, patch_.room, r);
            const bool shows = shines.most > kLineShows[line_level()] * least;
            if (!shows || walk.level <= own || line_whole(seen, shines, least, line_.reach2)) {
                from = walk.piece;
                until = from + (1u << walk.level);
                [branch] if (shows && from == piece) {
                    uint row = walk.level;
                    bends += uint(min(line_bends(seen, shines, patch_.turn, patch_.room, length(patch_.at)) / least, 1.0f) * 65536.0f);
                    show[in_] |= 1u << (k & 31u);
                    [loop] while (row != 0u && !line_whole(seen, shines, least, line_.reach2)) {
                        shines.bent *= 0.25f;  // (half as long, a bend strays a quarter as far)
                        seen.half_ *= 0.5f;
                        --row;
                    }
                    rows[(k - run.x) >> 3u] |= row << (((k - run.x) & 7u) * 3u);
                }
                break;
            }
        }
    }
    [unroll] for (uint w = 0u; w < 3u; ++w) {
        s_rows[flat * 3u + w] = rows[w];
    }
    [unroll] for (uint b = 0u; b < 2u; ++b) {
        const uint at = min((run.x >> 5u) + b, kLineWords - 1u);
        if (close_[b] != 0u) {
            InterlockedOr(s_close[q * kLineWords + at], close_[b]);
        }
        if (show[b] != 0u) {
            InterlockedOr(s_show[of * kLineWords + at], show[b]);
        }
    }
    InterlockedAdd(s_bends[q], off_);
    InterlockedAdd(s_bends[of], bends);
}
// The rows of segment `k` for the eight, as line_rows left them: 3 bits each.
uint line_rowed(uint many, uint k) {
    const uint part = (k * 8u + 7u) / many, n = k - line_run(many, part, 8u).x;
    uint rows = 0u;
    [unroll] for (uint of = 0u; of < 8u; ++of) {
        rows |= (s_rows[(part * 8u + of) * 3u + (n >> 3u)] >> ((n & 7u) * 3u) & 7u) << (of * 3u);
    }
    return rows;
}

// How densely a quarter's pixels are worked out (rt_lines.hlsli line_own): bits 0-1 for its light and its wide lobes, 2-3 for its sharp ones. Four pixels stand for
// it where it is one item's, as rough all over, and what the lines show bends little over it; one of each 2 x 2 where it bends more. Where it bends more than
// those can show, each pixel is worked out: at Ultra always, else for the sharp highlights alone, a wide lobe being smooth from pixel to pixel.
uint line_rates(uint q) {
    const uint item = ~patch_most(q, kOfItem);
    const float2 dull = asfloat(uint2(patch_most(q, kOfDull), patch_most(q, kOfDull + 1u))), sharp = asfloat(~uint2(patch_most(q, kOfSharp), patch_most(q, kOfSharp + 1u)));
    const bool one = item == patch_most(q, kOfItem + 1u) && item != 0u && (dull.x == 0.0f || dull.y == 0.0f || mirror_coated(item));
    const bool even = one && (dull.x == 0.0f || sharp.x >= 0.96f * dull.x), fine = one && (dull.y == 0.0f || sharp.y >= 0.96f * dull.y);
    const float2 bends = float2(s_bends[q], s_bends[q + 4u]) / 65536.0f;
    const uint level = line_level();
    const float smooth_ = kLineSmooth[level], pairs = kLinePairs[level];
    return (even && bends.x <= smooth_ ? 2u : (even && bends.x <= pairs) || level != 0u ? 1u : 0u) | (fine && bends.y <= smooth_ ? 2u : (fine || level != 0u) && bends.y <= pairs ? 1u : 0u) << 2u;
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 thread : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    [loop] for (uint z = flat; z < 4u * kOfAll; z += 64u) {
        s_most[z] = 0u;
    }
    if (flat < 8u * kLineWords) {
        s_show[flat] = 0u;
    }
    if (flat < 4u * kLineWords) {
        s_close[flat] = 0u;
    }
    if (flat < 8u) {
        s_bends[flat] = 0u;
    }
    if (flat < 4u) {
        s_lays[flat] = s_all[flat] = 0u;
    }
    if (flat == 0u) {
        s_found[0] = s_found[1] = s_near = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    // The thread's four pixels: read once, their places and normals kept to the end of the looks.
    const uint quarter = (thread.x >> 2u) + (thread.y >> 2u) * 2u;
    const uint wave = WaveActiveBitOr(1u << quarter);
    uint width, height;
    g_guide.GetDimensions(width, height);
    float4 guides[4];
    float3 at[4], facing[4];
    uint3 low_ = uint3(0u, 0u, 0u), high_ = low_;
    [unroll] for (uint p = 0u; p < 4u; ++p) {
        const uint2 pixel = group.xy * 16u + thread.xy * 2u + uint2(p & 1u, p >> 1u);
        guides[p] = pixel.x < width && pixel.y < height ? g_guide.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
        at[p] = facing[p] = float3(0.0f, 0.0f, 1.0f);
        if (guides[p].a != 0.0f) {
            const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guides[p].r;
            const uint3 sorted_ = uint3(line_sorted(place.x), line_sorted(place.y), line_sorted(place.z));
            low_ = max(low_, ~sorted_);
            high_ = max(high_, sorted_);
        }
    }
    patch_put(wave, quarter, kOfPlace, uint4(low_, high_.x));
    patch_put(wave, quarter, kOfPlace + 4u, uint4(high_.yz, 0u, 0u));
    GroupMemoryBarrierWithGroupSync();
    float4 ball = float4(0.0f, 0.0f, 0.0f, 0.0f);  // about all four quarters
    {
        float3 low = float3(1e30f, 1e30f, 1e30f), high = -low;
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            if (patch_there(q)) {
                low = min(low, patch_low(q));
                high = max(high, patch_high(q));
            }
        }
        bool near_ = false;
        if (low.x <= high.x) {
            ball = float4(0.5f * (low + high), 0.5f * length(high - low));
            [loop] for (uint n = flat; n < min(g_grid.w, 512u) && !near_; n += 64u) {
                near_ = line_reaches(lamp_line(n), ball);
            }
        }
        const uint reached = WaveActiveMax(near_ ? 1u : 0u);
        if (WaveIsFirstLane() && reached != 0u) {
            InterlockedOr(s_near, 1u);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const bool shows = s_near != 0u;
    [branch] if (shows) {
        uint most[kOfLooks];
        [unroll] for (uint z = 0u; z < kOfLooks; ++z) {
            most[z] = 0u;
        }
        [unroll] for (uint p = 0u; p < 4u; ++p) {
            const uint2 pixel = group.xy * 16u + thread.xy * 2u + uint2(p & 1u, p >> 1u);
            RtSurface s = (RtSurface)0;
            if (guides[p].a != 0.0f) {
                s = rt_surface(int2(pixel), guides[p], g_normals.Load(int3(pixel, 0)), 0.0f);
                at[p] = s.at;
                facing[p] = s.smooth_;
            }
            line_look(pixel, guides[p], s, most);
        }
        [unroll] for (uint of = kOfNormal; of < kOfLooks; of += 4u) {
            patch_put(wave, quarter, of, uint4(most[of], most[of + 1u], most[of + 2u], most[of + 3u]));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (shows) {
        const LinePatch patch_ = patch_of(quarter);
        float3 off = float3(0.0f, 0.0f, 0.0f);
        [unroll] for (uint p = 0u; p < 4u; ++p) {
            if (guides[p].a != 0.0f) {
                off = max(off, float3(length(at[p] - patch_.at), length(facing[p] - patch_.n), abs(dot(at[p] - patch_.at, patch_.n))));
            }
        }
        patch_put(wave, quarter, kOfRoom, uint4(asuint(off), 0u));
        line_find(flat, ball, 0u);
    }
    GroupMemoryBarrierWithGroupSync();
    // More than the tile's room: again without the trees' lowest rows, as many as it takes.
    uint cut = 0u;
    [loop] while (cut + 1u < kLineCuts && s_all[cut] > kLineMost) {
        ++cut;
    }
    if (cut != 0u) {
        line_find(flat, ball, cut);
    }
    GroupMemoryBarrierWithGroupSync();
    const uint many = min(s_found[cut != 0u ? 1u : 0u], kLineMost);
    LinePatch patches[4];
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        patches[q] = patch_of(q);
    }
    // Each segment's chance to be drawn: what it lays on the quarters, and some of what it would lay on a face that looks at it (none has no chance).
    const uint2 run = line_run(many, flat, 64u);  // (three at most: kLineMost over 64)
    float3 chance = float3(0.0f, 0.0f, 0.0f);
    uint4 laid = uint4(0u, 0u, 0u, 0u);
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;  // (the list has a line's segments side by side: its record is read once)
    [loop] for (uint n = run.x; n < run.y; ++n) {
        if (s_word[n] >> 16u != last) {
            last = s_word[n] >> 16u;
            line_ = lamp_line(last);
        }
        const RtSeen seen = rt_segment_seen(s_word[n] & 0xFFFFu, ball.xyz);
        const float power = dot(line_.colour, kLuminance);
        float4 lays = float4(0.0f, 0.0f, 0.0f, 0.0f);
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            lays[q] = patch_there(q) ? line_lays(line_, rt_segment_moved(seen, patches[q].at - ball.xyz), patches[q].n).share * power : 0.0f;
        }
        laid += uint4(min(lays, 256.0f) * 65536.0f);
        chance[min(n - run.x, 2u)] = 0.05f * power * line_faced(seen, line_.r2, ball.w) + lays.x + lays.y + lays.z + lays.w;
    }
    s_run[flat] = chance.x + chance.y + chance.z;
    laid = WaveActiveSum(laid);
    if (WaveIsFirstLane() && many != 0u) {
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            InterlockedAdd(s_lays[q], laid[q]);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    line_rows(flat, many);
    if (flat < 8u) {  // the chances added up in three steps: a thread's run, eight threads', and at the end what lies before each run
        float eight = 0.0f;
        [unroll] for (uint n = 0u; n < 8u; ++n) {
            eight += s_run[flat * 8u + n];
        }
        s_eight[flat] = eight;
    }
    GroupMemoryBarrierWithGroupSync();
    // What is far, at the six points of each quarter: a thread sums an eighth of the list at three of one quarter's.
    {
        const uint q = flat & 3u;
        const uint2 eighth = line_run(many, flat >> 3u, 8u);
        const LinePatch patch_ = patch_of(q);
        float3 t, b, place[3], face[3];
        float4 sum[3];
        rt_basis(patch_.n, t, b);
        [unroll] for (uint c = 0u; c < 3u; ++c) {
            const LineCorner corner = line_corner((flat >> 2u & 1u) * 3u + c);
            place[c] = corner.place * patch_.room;
            face[c] = normalize(patch_.n + (t * corner.turn.x + b * corner.turn.y) * patch_.turn);
            sum[c] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        last = kLineNone;
        [loop] for (uint i = eighth.x; i < eighth.y && patch_there(q); ++i) {
            if ((s_close[q * kLineWords + (i >> 5u)] >> (i & 31u) & 1u) == 0u) {
                if (s_word[i] >> 16u != last) {
                    last = s_word[i] >> 16u;
                    line_ = lamp_line(last);
                }
                const RtSeen seen = rt_segment_seen(s_word[i] & 0xFFFFu, patch_.at);
                [unroll] for (uint c = 0u; c < 3u; ++c) {
                    sum[c] += line_adds(line_, rt_segment_moved(seen, place[c]), face[c]);
                }
            }
        }
        [unroll] for (uint put = 0u; put < 3u; ++put) {
            s_far[flat * 3u + put] = line_part(sum[put], float3(1.0f, 1.0f, 1.0f));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (flat == 63u) {
        g_tiles_out[line_texel(group.xy, kLineHead)] = uint2(many, line_rates(0u) | line_rates(1u) << 4u | line_rates(2u) << 8u | line_rates(3u) << 12u);
    }
    if (many == 0u) {
        return;
    }
    float all = 0.0f, up_to = 0.0f;
    [unroll] for (uint e = 0u; e < 8u; ++e) {
        up_to += (e < flat >> 3u ? s_eight[e] : 0.0f) + (e < (flat & 7u) ? s_run[(flat & 56u) + e] : 0.0f);
        all += s_eight[e];
    }
    [loop] for (uint m = run.x; m < run.y; ++m) {
        up_to += chance[min(m - run.x, 2u)];
        const uint rows = line_rowed(many, m), drawn = m + 1u == many ? kLineChances : uint(min(up_to / max(all, 1e-20f), 1.0f) * float(kLineChances));
        g_tiles_out[line_texel(group.xy, m)] = uint2(s_word[m] | (rows >> 12u) << 25u, (rows & 0xFFFu) << 20u | (rows >> 19u & 31u) << 15u | drawn);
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
    if (flat < 24u) {
        const uint q = flat & 3u, corner = flat >> 2u;
        float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
        [unroll] for (uint n = 0u; n < 8u; ++n) {
            sum += line_parted(s_far[(n * 8u + corner / 3u * 4u + q) * 3u + corner % 3u], float3(1.0f, 1.0f, 1.0f));
        }
        g_tiles_out[line_texel(group.xy, kLinePatches + q * kLinePatch + 3u + corner)] = line_pack(sum);
    }
}
