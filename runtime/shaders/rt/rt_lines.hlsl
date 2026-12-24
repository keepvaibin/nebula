// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The segments of the glowing lines that light a tile of 16 x 16 pixels, and the light of those far off on each quarter of it (rt_lines.hlsli). A group a tile, its
// threads each a part of every step:
//   the lines whose light can reach the tile's part of the view at all: where none does, no pixel is read;
//   four pixels, read once, for all that the quarters' bounds need;
//   a quarter of a line's tree (line_find);
//   a run of three of the segments found: their chances;
//   an eighth of them for one quarter and one kind of lobe (line_weigh): which are near, the light of those far off, and which show a highlight;
//   and what is written.
// The shared memory is asked by one thread of a wave for all of it, never once a thread, a pixel or a segment, and what a thread alone found lies in its own place
// there. Little of it: with 23 KB a group the card ran so few groups at once that they waited on memory for most of the pass.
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
static const uint kLineThreads = 64u, kLineParts = 8u;  // of a group; how many of them share the list (line_weigh)

// What a quarter's pixels lie within, all of it as the most of a number that sorts as it does (the least of one: of its complement, so 0 is none yet):
// from kOfPlace the box their places lie in and from kOfNormal the one their normals do, least then most; from kOfWay the box their mirrored ways lie in;
// from kOfSharp the least width of its wide lobes and of its sharp ones, from kOfDull the most (0: it has none); from kOfSelf the slots of its own that light
// nothing there; from kOfItem its items (0: the sky, or past the picture); kOfGloss the most it mirrors of all it shows; kOfPlain whether a pixel shows no
// highlights; and from kOfRoom how far its places and its normals lie from their middles, and its places from its plane.
static const uint kOfPlace = 0u, kOfNormal = 6u, kOfWay = 12u, kOfSharp = 18u, kOfDull = 20u, kOfSelf = 22u, kOfItem = 24u, kOfGloss = 26u, kOfPlain = 27u, kOfRoom = 28u, kOfAll = 32u;
groupshared uint s_most[4u * kOfAll];
groupshared uint s_lanes, s_lines;          // the threads whose wave has its place in the group; the lines that reach the tile
groupshared uint s_found[kLineCuts + 1u];   // how many segments, by how many rows are left out; and how many the list without the rows that did not fit has
groupshared uint s_lays[4];                 // what they lay on each quarter, in 65536ths
groupshared uint s_line[kLineMost], s_word[kLineMost];
groupshared uint s_wave[kLineThreads];      // a thread's lines, a bit each; then a wave's chances, at the place of its first thread
// What each of line_weigh's threads found: which segments of its run show, and the rows of the tree their highlights are summed from, 3 bits each; which are near;
// how far off four pixels would be; and the light of those far off (line_part).
groupshared uint s_show[kLineThreads], s_rows[3u * kLineThreads], s_close[kLineThreads / 2u];
groupshared float s_bends[kLineThreads];
groupshared uint2 s_far[4u * kLineCorners * kLineParts];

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
// A ball about all four quarters; its size under 0: there is nothing in any.
float4 patch_ball() {
    float3 low = float3(1e30f, 1e30f, 1e30f), high = -low;
    [unroll] for (uint q = 0u; q < 4u; ++q) {
        if (patch_there(q)) {
            low = min(low, patch_low(q));
            high = max(high, patch_high(q));
        }
    }
    return low.x <= high.x ? float4(0.5f * (low + high), 0.5f * length(high - low)) : float4(0.0f, 0.0f, 0.0f, -1.0f);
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
// What a pixel adds to its quarter's bounds, all of it read here and nowhere else in the pass; its place and its normal. False: there is nothing at it.
bool line_look(uint2 pixel, uint2 size, inout uint most[kOfRoom], out float3 place, out float3 facing) {
    place = facing = float3(0.0f, 0.0f, 1.0f);
    const float4 guide = all(pixel < size) ? g_guide.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const bool there = guide.a != 0.0f;
    const uint item = there ? g_item_map.Load(int3(pixel, 0)).x : 0u;
    most[kOfItem] = max(most[kOfItem], ~item);
    most[kOfItem + 1u] = max(most[kOfItem + 1u], item);
    [branch] if (!there) {
        return false;
    }
    const RtSurface s = rt_surface(int2(pixel), guide, g_normals.Load(int3(pixel, 0)), 0.0f);
    const float4 material = g_material.Load(int3(pixel, 0));
    const bool shines = line_mirrors(material);
    const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
    const uint3 at = uint3(line_sorted(s.at.x), line_sorted(s.at.y), line_sorted(s.at.z)), turned = uint3((s.smooth_ + 1.0f) * 32767.0f);
    const uint3 way = uint3((look - s.smooth_ * (2.0f * dot(s.smooth_, look)) + 1.0f) * 32767.0f);
    const uint self = line_self(item, s.slot);
    if (self != kLineNone) {
        most[kOfSelf] = max(most[kOfSelf], ~self);
        most[kOfSelf + 1u] = max(most[kOfSelf + 1u], self);
    }
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        most[kOfPlace + c] = max(most[kOfPlace + c], ~at[c]);
        most[kOfPlace + 3u + c] = max(most[kOfPlace + 3u + c], at[c]);
        most[kOfNormal + c] = max(most[kOfNormal + c], ~turned[c]);
        most[kOfNormal + 3u + c] = max(most[kOfNormal + 3u + c], turned[c]);
        if (shines) {
            most[kOfWay + c] = max(most[kOfWay + c], ~way[c]);
            most[kOfWay + 3u + c] = max(most[kOfWay + 3u + c], way[c]);
        }
    }
    [branch] if (shines) {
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
    } else {
        most[kOfPlain] = 1u;
    }
    place = s.at;
    facing = s.smooth_;
    return true;
}

// How far from its middle a line lays anything at all; under any distance: nowhere.
float line_range(LampLine line_) {
    const float power = dot(line_.colour, kLuminance);
    return power > kLineLeast ? min(line_.reach, line_.bound + sqrt(line_.r2 * (power / kLineLeast - 1.0f))) : -1e30f;
}
// Whether that reaches a part of the view that the ways from `low` to `high` (rt_eye_ray's x and y) bound: its four sides and the eye's own plane.
bool line_in_view(LampLine line_, float2 low, float2 high) {
    const float range = line_range(line_);
    const float2 past_low = (line_.middle.xy + low * line_.middle.z) / sqrt(1.0f + low * low), past_high = -(line_.middle.xy + high * line_.middle.z) / sqrt(1.0f + high * high);
    return line_.middle.z < range && all(min(past_low, past_high) > -range);
}
// The rows of a line's tree that a quarter of it spans; and the row it goes down to at most, so that a quarter has 16 joints or pieces (a line has 64 pieces, so
// all of them; whatever count the list may say, a quarter stays within its two words).
uint line_quarter(LampLine line_) {
    return line_.count > 4u ? firstbithigh(line_.count - 1u) - 1u : 0u;
}
uint line_finest(uint rows) {
    return rows - min(rows, 4u);
}
// The segments of a quarter of a line (`from` its first piece) for the tile, no finer than its tree's row `least`: for each of 8 pieces, 3 bits each, the row of the
// joint that begins there, and from bit 24 whether one does. A joint that stands for more than the quarter is the first's.
uint2 line_find(LampLine line_, uint from, uint rows, float4 ball, uint least) {
    const uint finest = line_finest(rows);
    RtStrandWalk walk = rt_strand_walk(line_.first, line_.count, ball.xyz, kRtStrandDull, line_level() == 0u ? kRtStrandFine : kRtStrandRayFine);
    const uint end = min(from + (1u << rows), line_.count);
    walk.piece = from;
    walk.room = ball.w;
    walk.least = max(min(least, walk.top), finest);
    uint2 found = uint2(0u, 0u);
    [loop] while (walk.piece < end) {
        const uint piece = walk.piece, n = (piece - from) >> finest;
        rt_strand_next(walk, ball.xyz, line_.r2, line_.reach2);
        const uint row = walk.at < line_.first + line_.count ? 0u : walk.top - firstbithigh(walk.at - line_.first - line_.count + 1u);
        const uint here = (piece & ((1u << row) - 1u)) == 0u ? (row - min(row, finest)) << ((n & 7u) * 3u) | 1u << (24u + (n & 7u)) : 0u;
        found |= n < 8u ? uint2(here, 0u) : uint2(0u, here);
    }
    return found;
}
// Writes them to the list from `slot` on.
void line_put(LampLine line_, uint index, uint from, uint finest, uint2 found, uint slot) {
    RtStrandWalk walk = rt_strand_walk(line_.first, line_.count, float3(0.0f, 0.0f, 0.0f), kRtStrandDull, kRtStrandFine);
    [loop] for (uint half_ = 0u; half_ < 2u; ++half_) {
        const uint word = half_ == 0u ? found.x : found.y;
        uint starts = word >> 24u;
        [loop] while (starts != 0u && slot < kLineMost) {
            const uint n = firstbitlow(starts);
            starts &= starts - 1u;
            walk.piece = from + ((half_ * 8u + n) << finest);
            walk.level = finest + (word >> (n * 3u) & 7u);
            s_word[slot] = rt_strand_at(walk) | index << 16u;
            ++slot;
        }
    }
}
// The list of the segments of the tile's lines (`jobs` quarters of one) without the trees' `cut` lowest rows. A wave finds its places in it at once, so a line's
// segments lie side by side. The first list (`cut` 0) also counts what is left for every cut.
void line_list(uint own, uint jobs, float4 ball, uint cut) {
    static const uint kStarts[kLineCuts] = {0xFFFFu, 0x5555u, 0x1111u, 0x0101u};  // of 16 pieces, those that a row's joints begin at
    uint3 left = uint3(0u, 0u, 0u);
    [loop] for (uint n = own; n < (jobs + kLineThreads - 1u) / kLineThreads * kLineThreads; n += kLineThreads) {
        LampLine line_ = (LampLine)0;
        uint2 found = uint2(0u, 0u);
        uint index = 0u, from = 0u, rows = 0u;
        [branch] if (n < jobs) {
            index = s_line[n >> 2u];
            line_ = lamp_line(index);
            rows = line_quarter(line_);
            from = (n & 3u) << rows;
            [branch] if (length(line_.middle - ball.xyz) - ball.w < line_range(line_)) {
                found = line_find(line_, from, rows, ball, cut);
            }
        }
        const uint starts = found.x >> 24u | (found.y >> 24u) << 8u, many = countbits(starts);
        const uint before = WavePrefixSum(many), sum = WaveActiveSum(many);
        uint first = 0u;
        if (WaveIsFirstLane() && sum != 0u) {
            InterlockedAdd(s_found[cut != 0u ? kLineCuts : 0u], sum, first);
        }
        line_put(line_, index, from, line_finest(rows), found, WaveReadLaneFirst(first) + before);
        [unroll] for (uint c = 1u; c < kLineCuts; ++c) {
            left[c - 1u] += (from & ((1u << c) - 1u)) == 0u ? countbits(starts & kStarts[c]) : 0u;
        }
    }
    [branch] if (cut == 0u) {
        left = WaveActiveSum(left);
        if (WaveIsFirstLane()) {
            [unroll] for (uint c = 1u; c < kLineCuts; ++c) {
                InterlockedAdd(s_found[c], left[c - 1u]);
            }
        }
    }
}
// The part of the list a thread has, `n` of `parts`: one run of it, so of a line's segments side by side.
uint2 line_run(uint many, uint n, uint parts) {
    return uint2(many * n / parts, many * (n + 1u) / parts);
}
// For the segments of a thread's eighth of the list, in quarter `q` and one kind of lobe (`lobe` 0 its wide ones, 1 its sharp ones):
// Which are near, their light not to be taken from the quarter's six points; and the light of the others at some of the six, those of two places: all that it takes
// from the segment but the way the face looks is worked out once a place (LineAround).
// Which show a highlight there, and the row of the line's tree each is summed from: the highest joint over it that stands for its pieces wherever in the
// quarter; else a row under it, as fine as the lobe asks. A joint is summed by the first segment under it; one that shows nowhere there by none. So a line's
// tree is walked once for all its segments: what a joint settles, the next segments under it are not looked at for (a line far off is settled whole, by its
// top), and the walk goes on from the joints not yet looked at.
void line_weigh(uint own, uint many) {
    const uint q = own & 3u, lobe = own >> 2u & 1u, part = own >> 3u;
    const LinePatch patch_ = patch_of(q);
    const uint2 run = patch_there(q) ? line_run(many, part, kLineParts) : uint2(0u, 0u);
    const float3 low = patch_box(q, kOfWay, 0u), high = patch_box(q, kOfWay, 1u), mirror = 0.5f * (low + high);
    const float dull_ = asfloat(patch_most(q, kOfDull + lobe)), sharp = asfloat(~patch_most(q, kOfSharp + lobe)), dull = max(dull_, sharp), spread = 0.5f * length(high - low);
    const float laid = max(float(s_lays[q]) / 65536.0f, kLineFaint), gloss = asfloat(patch_most(q, kOfGloss)), rise = asfloat(patch_most(q, kOfRoom + 2u)), rough = sqrt(dull_);
    const uint self_low = ~patch_most(q, kOfSelf), self_high = patch_most(q, kOfSelf + 1u);
    const float shown = kLineShows[line_level()];
    // Its two places of the patch, the second of the sharp lobes' threads with three ways to look (rt_line_fit.hlsli line_corner).
    float3 t, b, place[2], face[4];
    float4 sum[4];
    rt_basis(patch_.n, t, b);
    [unroll] for (uint c = 0u; c < 4u; ++c) {
        const LineCorner corner = line_corner(lobe * 2u + c);
        if (c < 2u) {
            place[c] = corner.place * patch_.room;
        }
        face[c] = normalize(patch_.n + (t * corner.turn.x + b * corner.turn.y) * patch_.turn);
        sum[c] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    uint3 rows = uint3(0u, 0u, 0u);
    uint close_ = 0u, show = 0u, last = kLineNone, from = 0u, until = 0u;
    float bends = 0.0f, r = 0.0f, power = 0.0f, share = 0.0f, least = 0.0f;
    LampLine line_ = (LampLine)0;
    [loop] for (uint k = run.x; k < run.y; ++k) {
        const uint word = s_word[k], n = k - run.x;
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
        const RtSeen whole = rt_segment_seen(word & 0xFFFFu, patch_.at);
        const float off = power * line_faced(whole, line_.r2, patch_.room) * line_fit_off(whole, patch_.n, r, patch_.room, patch_.turn, rise) / laid;
        [branch] if ((line_.slot >= self_low && line_.slot <= self_high) || off > shown) {
            close_ |= 1u << n;
            bends += lobe == 0u ? min(off, 1.0f) : 0.0f;
        } else {
            [unroll] for (uint p = 0u; p < 2u; ++p) {
                const LineAround around = line_around(rt_segment_moved(whole, place[p]), line_.r2, line_.reach2);
                const float way = line_around_way(around, patch_.n, line_.r2);
                const float4 adds = float4(line_.colour * ((g_more.z & 4096u) != 0u ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)), power / way);
                sum[p] += adds * line_around_lays(around, face[p], line_.r2, line_.reach2);
                if (p == 1u && lobe != 0u) {
                    sum[2] += adds * line_around_lays(around, face[2], line_.r2, line_.reach2);
                    sum[3] += adds * line_around_lays(around, face[3], line_.r2, line_.reach2);
                }
            }
        }
        RtStrandWalk walk = rt_strand_walk_from(line_.first, line_.count, word & 0xFFFFu);
        const uint piece = walk.piece, own_row = min(walk.level, walk.top);
        if (!(share > 0.0f) || (same && piece > from && piece < until)) {
            continue;
        }
        [loop] for (walk.level = line_row_from(same && piece == until, piece, walk.top);; --walk.level) {
            walk.piece = piece >> walk.level << walk.level;
            RtSeen seen = rt_segment_seen(rt_strand_at(walk), patch_.at);
            LineShines shines = line_shines(seen, mirror, spread, sharp, dull, patch_.room, r);
            const bool shows = shines.most > shown * least;
            if (!shows || walk.level <= own_row || line_whole(seen, shines, least, line_.reach2)) {
                from = walk.piece;
                until = from + (1u << walk.level);
                [branch] if (shows && from == piece) {
                    uint row = walk.level;
                    bends += min(line_bends(seen, shines, patch_.turn, patch_.room, length(patch_.at)) / least, 1.0f);
                    show |= 1u << n;
                    [loop] while (row != 0u && !line_whole(seen, shines, least, line_.reach2)) {
                        shines.bent *= 0.25f;  // (half as long, a bend strays a quarter as far)
                        seen.half_ *= 0.5f;
                        --row;
                    }
                    rows |= uint3(n < 8u ? row : 0u, n >= 8u && n < 16u ? row : 0u, n >= 16u ? row : 0u) << ((n & 7u) * 3u);
                }
                break;
            }
        }
    }
    s_show[own] = show;
    s_bends[own] = bends;
    if (lobe == 0u) {
        s_close[part * 4u + q] = close_;
    }
    [unroll] for (uint w = 0u; w < 3u; ++w) {
        s_rows[own * 3u + w] = rows[w];
    }
    [unroll] for (uint put = 0u; put < 4u; ++put) {
        if (put < 2u || lobe != 0u) {
            s_far[(part * 4u + q) * kLineCorners + lobe * 2u + put] = line_part(sum[put]);
        }
    }
}
// The rows of segment `k` for the four quarters' wide lobes and their sharp ones, as line_weigh left them: 3 bits each.
uint line_rowed(uint many, uint k) {
    const uint part = (k * kLineParts + kLineParts - 1u) / many, n = k - line_run(many, part, kLineParts).x;
    uint rows = 0u;
    [unroll] for (uint of = 0u; of < 8u; ++of) {
        rows |= (s_rows[(part * 8u + of) * 3u + (n >> 3u)] >> ((n & 7u) * 3u) & 7u) << (of * 3u);
    }
    return rows;
}
// 32 of a quarter's bits, for the segments from `first` on, out of the runs' own: which are near (`kind` 0), which show in its wide lobes (1), in its sharp ones (2).
uint line_bits(uint many, uint kind, uint q, uint first) {
    uint bits = 0u;
    [unroll] for (uint part = 0u; part < kLineParts; ++part) {
        const uint theirs = kind == 0u ? s_close[part * 4u + q] : s_show[part * 8u + (kind - 1u) * 4u + q], start = line_run(many, part, kLineParts).x;
        bits |= start >= first ? (start - first < 32u ? theirs << (start - first) : 0u) : (first - start < 32u ? theirs >> (first - start) : 0u);
    }
    return bits;
}

// Whether a quarter is one item's all over, and as rough in its wide lobes (x) and in its sharp ones (y), those it has.
bool2 line_alike(uint q) {
    const uint item = ~patch_most(q, kOfItem);
    const float2 dull = asfloat(uint2(patch_most(q, kOfDull), patch_most(q, kOfDull + 1u))), sharp = asfloat(~uint2(patch_most(q, kOfSharp), patch_most(q, kOfSharp + 1u)));
    const bool shines = dull.x != 0.0f || dull.y != 0.0f;
    const bool one = item == patch_most(q, kOfItem + 1u) && item != 0u && (dull.x == 0.0f || dull.y == 0.0f || mirror_coated(item)) && !(shines && patch_most(q, kOfPlain) != 0u);
    return bool2(one && (dull.x == 0.0f || sharp.x >= 0.96f * dull.x), one && (dull.y == 0.0f || sharp.y >= 0.96f * dull.y));
}
// How densely a quarter's pixels are worked out (rt_lines.hlsli line_own): bits 0-1 for its light and its wide lobes, 2-3 for its sharp ones. Four pixels stand for
// it where it is one item's, as rough all over, and what the lines show bends little over it; one of each 2 x 2 where it bends more. Where it bends more than
// those can show, each pixel is worked out: at Ultra always, else for the sharp highlights alone, a wide lobe being smooth from pixel to pixel.
uint line_rates(uint q) {
    const bool2 alike = line_alike(q);
    float2 bends = float2(0.0f, 0.0f);
    [unroll] for (uint part = 0u; part < kLineParts; ++part) {
        bends += float2(s_bends[part * 8u + q], s_bends[part * 8u + 4u + q]);
    }
    const uint level = line_level();
    const float smooth_ = kLineSmooth[level], pairs = kLinePairs[level];
    return (alike.x && bends.x <= smooth_ ? 2u : (alike.x && bends.x <= pairs) || level != 0u ? 1u : 0u) |
           (alike.y && bends.y <= smooth_ ? 2u : (alike.y || level != 0u) && bends.y <= pairs ? 1u : 0u) << 2u;
}
// What its pixels are (rt_lines.hlsli line_marked): whether each of them takes from any other (line_four's conditions, by the quarter's bounds), so that none has
// to be looked at for it; whether one has a sharp lobe; whether there is a surface in it.
uint line_marks(uint q) {
    const bool2 alike = line_alike(q);
    const LinePatch patch_ = patch_of(q);
    const bool even = alike.x && alike.y && 2.0f * patch_.turn * patch_.turn < 1.0f - kLineAlike && 2.0f * patch_.room < 0.02f * (length(patch_.at) - patch_.room) + 1.0f;
    return ((even ? 1u << kLineEven : 0u) | (patch_most(q, kOfDull + 1u) != 0u ? 1u << kLineFine : 0u) | (patch_there(q) ? 1u << kLineThere : 0u)) << q;
}

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    [loop] for (uint z = flat; z < 4u * kOfAll; z += kLineThreads) {
        s_most[z] = 0u;
    }
    if (flat < 4u) {
        s_lays[flat] = 0u;
    }
    if (flat <= kLineCuts) {
        s_found[flat] = 0u;
    }
    if (flat == 0u) {
        s_lanes = s_lines = 0u;
    }
    // The lines that reach the tile's part of the view, eight at most for a thread.
    const uint all_lines = min(g_grid.w, kLineThreads * 8u);
    const float2 one_side = rt_eye_ray(g_ray, float2(group.xy * 16u)).xy, other = rt_eye_ray(g_ray, float2(group.xy * 16u + 16u)).xy;
    uint reach = 0u;
    [loop] for (uint n = flat; n < all_lines; n += kLineThreads) {
        reach |= line_in_view(lamp_line(n), min(one_side, other), max(one_side, other)) ? 1u << (n / kLineThreads) : 0u;
    }
    s_wave[flat] = reach;
    GroupMemoryBarrierWithGroupSync();
    // A thread's number in the group: a wave has a row of them, its lanes in their order (no graphics interface promises how a group's threads lie in its waves).
    // So all that a wave's lanes have by their numbers lies side by side.
    const uint lanes = WaveActiveSum(1u), lane = WavePrefixSum(1u);
    uint wave_at = 0u;
    if (WaveIsFirstLane()) {
        InterlockedAdd(s_lanes, lanes, wave_at);
    }
    wave_at = WaveReadLaneFirst(wave_at);
    const uint own = wave_at + lane;
    uint lines_ = 0u;
    [loop] for (uint j = lane; j < kLineThreads; j += lanes) {
        lines_ += countbits(s_wave[j]);
    }
    lines_ = min(WaveActiveSum(lines_), kLineMost);
    {
        const uint before = WavePrefixSum(countbits(reach)), sum = WaveActiveSum(countbits(reach));
        uint slot = 0u;
        if (WaveIsFirstLane() && sum != 0u) {
            InterlockedAdd(s_lines, sum, slot);
        }
        slot = WaveReadLaneFirst(slot) + before;
        [loop] while (reach != 0u && slot < kLineMost) {
            s_line[slot] = flat + firstbitlow(reach) * kLineThreads;
            reach &= reach - 1u;
            ++slot;
        }
    }
    // The thread's four pixels, read once: a quarter's threads side by side.
    const uint quarter = own >> 4u, wave = WaveActiveBitOr(1u << quarter);
    float3 at[4], facing[4];
    bool there[4];
    [branch] if (lines_ != 0u) {
        const uint2 corner = group.xy * 16u + uint2(quarter & 1u, quarter >> 1u) * 8u + uint2(own & 3u, own >> 2u & 3u) * 2u;
        uint2 size;
        g_guide.GetDimensions(size.x, size.y);
        uint most[kOfRoom];
        [unroll] for (uint of = 0u; of < kOfRoom; ++of) {
            most[of] = 0u;
        }
        [unroll] for (uint p = 0u; p < 4u; ++p) {
            there[p] = line_look(corner + uint2(p & 1u, p >> 1u), size, most, at[p], facing[p]);
        }
        [unroll] for (uint four = 0u; four < kOfRoom; four += 4u) {
            patch_put(wave, quarter, four, uint4(most[four], most[four + 1u], most[four + 2u], most[four + 3u]));
        }
    } else {
        [unroll] for (uint p = 0u; p < 4u; ++p) {
            there[p] = false;
            at[p] = facing[p] = float3(0.0f, 0.0f, 0.0f);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const float4 ball = patch_ball();
    const uint jobs = ball.w >= 0.0f ? lines_ * 4u : 0u;
    [branch] if (jobs != 0u) {
        const LinePatch patch_ = patch_of(quarter);
        float3 off = float3(0.0f, 0.0f, 0.0f);
        [unroll] for (uint p = 0u; p < 4u; ++p) {
            if (there[p]) {
                off = max(off, float3(length(at[p] - patch_.at), length(facing[p] - patch_.n), abs(dot(at[p] - patch_.at, patch_.n))));
            }
        }
        patch_put(wave, quarter, kOfRoom, uint4(asuint(off), 0u));
        line_list(own, jobs, ball, 0u);
    }
    GroupMemoryBarrierWithGroupSync();
    // More than the tile's room: again without the trees' lowest rows, as many as it takes.
    uint cut = 0u;
    [loop] while (cut + 1u < kLineCuts && s_found[cut] > kLineMost) {
        ++cut;
    }
    [branch] if (cut != 0u) {
        line_list(own, jobs, ball, cut);
    }
    GroupMemoryBarrierWithGroupSync();
    const uint many = min(s_found[cut != 0u ? kLineCuts : 0u], kLineMost);
    // Each segment's chance to be drawn, in 65536ths of light: what it lays on the quarters, and some of what it would lay on a face that looks at it (none has no
    // chance). They are added up in three steps: over the thread's run, over the wave's threads before it, and over the waves before its own.
    const uint2 run = line_run(many, own, kLineThreads);  // (three at most: kLineMost over 64)
    uint3 chance = uint3(0u, 0u, 0u);
    uint up_to = 0u;
    [branch] if (many != 0u) {
        LinePatch patches[4];
        [unroll] for (uint q = 0u; q < 4u; ++q) {
            patches[q] = patch_of(q);
        }
        uint4 laid = uint4(0u, 0u, 0u, 0u);
        [loop] for (uint k = run.x; k < run.y; ++k) {
            const uint word = s_word[k];
            const LampLine line_ = lamp_line(word >> 16u);
            const RtSeen seen = rt_segment_seen(word & 0xFFFFu, ball.xyz);
            const float power = dot(line_.colour, kLuminance);
            float4 lays = float4(0.0f, 0.0f, 0.0f, 0.0f);
            [unroll] for (uint q = 0u; q < 4u; ++q) {
                lays[q] = patch_there(q) ? line_lays(line_, rt_segment_moved(seen, patches[q].at - ball.xyz), patches[q].n).share * power : 0.0f;
            }
            laid += uint4(min(lays, 256.0f) * 65536.0f);
            const uint each = max(uint(min(0.05f * power * line_faced(seen, line_.r2, ball.w) + lays.x + lays.y + lays.z + lays.w, 256.0f) * 65536.0f), 1u);
            chance += uint3(k == run.x ? each : 0u, k == run.x + 1u ? each : 0u, k == run.x + 2u ? each : 0u);
        }
        const uint mine = chance.x + chance.y + chance.z, waves = WaveActiveSum(mine);
        up_to = WavePrefixSum(mine);
        s_wave[own] = lane == 0u ? waves : 0u;
        laid = WaveActiveSum(laid);
        if (WaveIsFirstLane()) {
            [unroll] for (uint q = 0u; q < 4u; ++q) {
                InterlockedAdd(s_lays[q], laid[q]);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    uint all_ = 0u;
    [branch] if (many != 0u) {
        uint before = 0u;
        [loop] for (uint j = lane; j < kLineThreads; j += lanes) {
            before += j < wave_at ? s_wave[j] : 0u;
            all_ += s_wave[j];
        }
        up_to += WaveActiveSum(before);
        all_ = WaveActiveSum(all_);
        line_weigh(own, many);
    }
    GroupMemoryBarrierWithGroupSync();
    if (own == kLineThreads - 1u) {  // (none of a tile without a segment is worked out, so no pixel beside it takes from one there: four stand for a quarter)
        uint head = 0xAAAAu;
        [branch] if (many != 0u) {
            head = 0u;
            [unroll] for (uint q = 0u; q < 4u; ++q) {
                head |= line_rates(q) << (q * 4u) | line_marks(q);
            }
        }
        g_tiles_out[line_texel(group.xy, kLineHead)] = uint2(many, head);
    }
    [branch] if (many != 0u) {
        [loop] for (uint m = run.x; m < run.y; ++m) {
            up_to += m == run.x ? chance.x : m == run.x + 1u ? chance.y : chance.z;
            const uint rows = line_rowed(many, m), drawn = m + 1u == many ? kLineChances : uint(min(float(up_to) / float(max(all_, 1u)), 1.0f) * float(kLineChances));
            g_tiles_out[line_texel(group.xy, m)] = uint2(s_word[m] | (rows >> 12u) << 25u, (rows & 0xFFFu) << 20u | (rows >> 19u & 31u) << 15u | drawn);
        }
        const uint q = own & 3u, nth = own >> 2u, to = kLinePatches + q * kLinePatch;
        if (nth < kLineCorners) {
            float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
            [unroll] for (uint part = 0u; part < kLineParts; ++part) {
                sum += line_parted(s_far[(part * 4u + q) * kLineCorners + nth]);
            }
            g_tiles_out[line_texel(group.xy, to + 3u + nth)] = line_pack(sum);
        } else if (nth < kLineCorners + 9u) {
            const uint pair = nth - kLineCorners, first = pair % 3u * 64u;
            g_tiles_out[line_texel(group.xy, to + 9u + pair)] = uint2(line_bits(many, pair / 3u, q, first), line_bits(many, pair / 3u, q, first + 32u));
        } else {
            const LinePatch patch_ = patch_of(q);
            g_tiles_out[line_texel(group.xy, to)] = asuint(patch_.at.xy);
            g_tiles_out[line_texel(group.xy, to + 1u)] = asuint(float2(patch_.at.z, patch_.room));
            g_tiles_out[line_texel(group.xy, to + 2u)] = line_pack(float4(rt_oct(patch_.n), patch_.turn, float(s_lays[q]) / 65536.0f));
        }
    }
}
