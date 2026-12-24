// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the glowing lines lay and show at each pixel, unshadowed, by its tile's segments (rt_lines.hlsli), and the segment its shadow ray goes to.
// Both are this frame's own, all of them: every segment the patch lists is summed in closed form (rt_strand_shine.hlsli), nothing is drawn, held or taken from a
// frame before. So a line that moves, pulses or changes its colour shows it at once, and a picture that stands still shows the same highlight in every frame.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"
#include "rt_lines.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_material : register(t11);
Texture2D<float4> g_base : register(t12);
Texture2D<uint2> g_line_tiles : register(t13);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_light : register(u0);  // rgb on a white body; a how far off they are, the nearer counting the more
RT_FORMAT(rgba16f) RWTexture2D<float4> g_shine : register(u1);  // rgb their highlight in the wide lobe, over what the surface mirrors; a how far off
// x the segment to ask, from bit 16 its line; y the line the sharp highlight shows (kLineNone: none); zw that highlight as g_shine has the wide one, in halves
RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_pick : register(u2);

uint2 line_word(int2 pixel, uint n) {
    return g_line_tiles.Load(int3(line_texel(uint2(pixel) >> 4u, n), 0));
}

// ---- What a group shares. It covers one patch of 8 x 8, or on the checkerboard two side by side (rt_lines.hlsl). A pixel's surface is made once, by one
// thread, and all that share the pixel's segments take it from here: each of 16 made it again, some fifty readings, for two segments apiece.
static const uint kLineBatch = 32u;  // the pixels worked on at a time
struct LineKept {
    float3 at;
    uint self, pixel;     // the slot whose lines light nothing there; the pixel in the group, 8 bits, and what is asked of it (kLineAskLight and on)
    float2 base;          // its two lobes' (RtStrandLobe)
    uint2 frame, lobe;    // halves: the normal as g_normals has it, the way it turns most; the turn, the stretch, the light its body sends back
    uint2 mirror;            // halves: what the body mirrors, and the coat
    uint3 body, coat;        // halves: how bright either is (RtStrandLobe::shows, wider, widest)
};
struct LinePart {
    uint2 light, shine, sharp;  // rgb what a thread found, the highlights over what the surface mirrors; how far off, in halves (line_part)
    uint shown;                 // the lines drawn by its wide highlight and by its sharp one, 16 bits each
    uint pick;                  // a segment drawn by what it lays there,
    float weight;               // and the sum of what those it was drawn from lay over their chance
};
groupshared uint2 s_word[kLineMost], s_patch[2u * kLinePatch];  // the tile's, as they lie (rt_lines.hlsli)
groupshared uint s_asked[64], s_many[2];                        // the pixels asked for, 16 bits each: one patch's from the front, the other's from the back
groupshared LineKept s_on[kLineBatch];
groupshared LinePart s_part[64];
// What is asked of a pixel: its light, its sharp highlight; and what it is: its body's lobe a wide one, highlights shown at all (line_mirrors).
static const uint kLineAskLight = 1u, kLineAskSharp = 2u, kLineIsWide = 4u, kLineIsShiny = 8u;

struct LineOn {
    float3 at, to_eye;
    RtStrandFace face;
    uint self, patch_, quarter, asks;
    int2 pixel;
    float body;       // the light its body sends back
    float3 mirrored;  // what its faces mirror
};

// The set bits of a patch's mask that a thread takes: as many as each other of the pixel's threads, side by side, as a line's segments are.
struct LineTake {
    uint mask, next, bits, skip, left;
};
LineTake line_take(uint mask, uint own, uint shared_) {
    uint all_ = 0u;
    [unroll] for (uint w = 0u; w < kLineWords / 2u; ++w) {
        all_ += countbits(s_patch[mask + w].x) + countbits(s_patch[mask + w].y);
    }
    LineTake take;
    take.mask = mask;
    take.next = take.bits = 0u;
    take.skip = all_ * own >> shared_;
    take.left = (all_ * (own + 1u) >> shared_) - take.skip;
    return take;
}
// The next of them (while take.left is not 0).
uint line_next(inout LineTake take) {
    [loop] while (take.bits == 0u && take.next < kLineWords) {
        const uint2 pair = s_patch[take.mask + (take.next >> 1u)];
        const uint bits = (take.next & 1u) != 0u ? pair.y : pair.x, many = countbits(bits);
        ++take.next;
        take.bits = take.skip < many ? bits : 0u;
        [loop] for (uint k = 0u; k < min(take.skip, 31u) && take.bits != 0u; ++k) {
            take.bits &= take.bits - 1u;
        }
        take.skip -= min(take.skip, many);
    }
    const uint at = (take.next - 1u) * 32u + firstbitlow(take.bits);
    take.bits &= take.bits - 1u;
    --take.left;
    return min(at, kLineMost - 1u);
}

// Their light there: the patch's of those far off (one thread adds it), and each near one's.
float4 lines_light(LineOn on, uint own, uint shared_) {
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [branch] if (own == 0u) {
        const float2 across = asfloat(s_patch[on.patch_]), far_ = asfloat(s_patch[on.patch_ + 1u]);
        const float4 face = line_unpack(s_patch[on.patch_ + 2u]);
        float3 t, b;
        rt_basis(rt_unoct(face.xy), t, b);
        const float3 place = (on.at - float3(across, far_.x)) / far_.y;
        const float2 turn = float2(dot(on.face.n, t), dot(on.face.n, b)) / face.z;
        [unroll] for (uint c = 0u; c < kLineCorners; ++c) {
            sum += line_unpack(s_patch[on.patch_ + 3u + c]) * line_corner_share(c, place, turn);
        }
        sum = max(sum, 0.0f);
    }
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;  // (the list has a line's segments side by side: its record is read once)
    LineTake take = line_take(on.patch_ + 9u, own, shared_);
    [loop] while (take.left != 0u) {
        const uint word = s_word[line_next(take)].x;
        if (line_of(word) != last) {
            last = line_of(word);
            line_ = lamp_line(last);
        }
        sum += line_.slot == on.self ? float4(0.0f, 0.0f, 0.0f, 0.0f) : line_adds(line_, rt_segment_seen(word & 0xFFFFu, on.at), on.face.n);
    }
    return sum;
}
// Their highlight in the face's wide lobe, or in its sharp ones (`fine`), over what the surface mirrors, its a the brightness over how far off; and one of the
// lines, drawn by what it shows, for the one shadow ray (`u` a number from 0 to 1).
float4 lines_shine(LineOn on, bool fine, uint own, uint shared_, float u, out uint shown) {
    const float laid = line_unpack(s_patch[on.patch_ + 2u]).w;  // what they lay on the patch
    const bool under = (g_more.z & 4096u) != 0u, wide = (on.asks & kLineIsWide) != 0u;
    const float3 mirror = on.face.n * (2.0f * dot(on.face.n, on.to_eye)) - on.to_eye;
    const float2 alphas = rt_lobe_alphas(on.face.body, on.face.body.base), rough = sqrt(float2(on.face.body.base, on.face.coat.base));
    const bool body = !fine || !wide, over = fine && on.face.coat.mirror.x > 0.0f;  // the lobes it sums: the body's, the coat's
    const float sharp = max(min(body ? min(alphas.x, alphas.y) : 1.0f, over ? on.face.coat.base : 1.0f), kPbrAlphaLeast);
    const float dull = max(max(body ? max(alphas.x, alphas.y) : 0.0f, over ? on.face.coat.base : 0.0f), sharp);
    const float gloss = line_gloss(dot(on.mirrored, kLuminance), on.body, abs(dot(on.face.n, on.to_eye)));
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float bright = 0.0f, r = 0.0f, least = 0.0f;
    uint last = kLineNone, until = 0u, row = 0u;
    bool lit = false;
    LampLine line_ = (LampLine)0;
    RtStrandWalk walk = (RtStrandWalk)0;
    shown = kLineNone;
    LineTake take = line_take(on.patch_ + (fine ? 15u : 12u), own, shared_);
    [loop] while (take.left != 0u || walk.piece < until) {
        if (walk.piece >= until) {
            const uint at = line_next(take);
            const uint2 word = s_word[at];
            if (line_of(word.x) != last) {
                last = line_of(word.x);
                line_ = lamp_line(last);
                on.face.shares = float2(body ? shade_lamp_share(line_.met, rough.x) : 0.0f, over ? shade_lamp_share(line_.met, rough.y) : 0.0f);
                const float share = max(on.face.shares.x, on.face.shares.y);  // (none where the mirror's rays show all of the line's body)
                lit = line_.slot != on.self && share > 0.0f;
                r = sqrt(line_.r2);
                least = laid / max(dot(line_.colour, kLuminance) * gloss * share, 1e-20f);
            }
            // (The patch says how finely: every pixel of it takes the same segments, so its threads stay together.)
            walk = rt_strand_walk_from(line_.first, line_.count, word.x & 0xFFFFu);
            row = fine ? line_sharp_row(word, on.quarter) : line_wide_row(word, on.quarter);
            walk.level = max(walk.level, row);
            until = lit ? min(walk.piece + (1u << walk.level), line_.count) : 0u;
            if (walk.piece >= until) {
                continue;
            }
            walk.level = row;
        }
        const RtSeen seen = rt_segment_seen(rt_strand_at(walk), on.at);
        walk.piece += 1u << row;
        const LineShines shines = line_shines(seen, mirror, 0.0f, sharp, dull, 0.0f, r);
        if (!(shines.most > kLineShows[line_level()] * least)) {
            continue;
        }
        const float way = rt_segment_far(seen);
        const float3 adds = rt_strand_shine_of(seen, on.face, r / way, line_.r2, line_.reach2) * line_.colour * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f));
        const float more = dot(adds, kLuminance);
        if (more > 0.0f) {
            sum += float4(adds / on.mirrored, more / way);
            bright += more;
            const float chance = more / bright;
            if (u < chance) {
                shown = last;
                u /= chance;
            } else {
                u = (u - chance) / max(1.0f - chance, 1e-6f);
            }
        }
    }
    return sum;
}
// A segment by what it lays there: a few of the tile's, each by the tile's chance of it, and one of them by what it lays here over that chance. Try `k`.
void line_try(LineOn on, uint many, uint seed, uint k, inout uint pick, inout float sum) {
    seed = rt_hash(seed + k * 7919u + 1u);
    const uint at = min(uint((float(k % 3u) + rt_unit(seed)) / 3.0f * float(kLineChances)), kLineChances - 1u);
    uint low = 0u, high = many - 1u;
    [loop] while (low < high) {
        const uint middle = (low + high) >> 1u;
        if ((s_word[middle].y & kLineChances) > at) {
            high = middle;
        } else {
            low = middle + 1u;
        }
    }
    const uint2 word = s_word[low];
    const float chance = float((word.y & kLineChances) - (low != 0u ? s_word[low - 1u].y & kLineChances : 0u));
    const LampLine line_ = lamp_line(line_of(word.x));
    const float lays = line_.slot == on.self ? 0.0f : line_lays(line_, rt_segment_seen(word.x & 0xFFFFu, on.at), on.face.n).share * dot(line_.colour, kLuminance);
    const float weight = chance > 0.0f ? lays / chance : 0.0f;
    sum += weight;
    if (rt_unit(rt_hash(seed)) * sum < weight) {
        pick = word.x & 0x1FFFFFFu;
    }
}
// The segment of line `index` a highlight's shadow ray goes to: one of the tile's by what it lays there, as for its light, so a line has one shadow.
uint line_shaded(LineOn on, uint many, uint index, uint seed) {
    const LampLine line_ = lamp_line(index);
    uint pick = kLineNone;
    float sum = 0.0f;
    [loop] for (uint n = 0u; n < many; ++n) {
        const uint word = s_word[n].x;
        if (line_of(word) == index) {
            const float lays = line_lays(line_, rt_segment_seen(word & 0xFFFFu, on.at), on.face.n).share;
            sum += lays;
            seed = rt_hash(seed);
            if (rt_unit(seed) * sum < lays) {
                pick = word & 0x1FFFFFFu;
            }
        }
    }
    return pick;
}

// What of a pixel is worked out this frame (rt_lines.hlsli line_own): bit 0 its light and its wide highlight, bit 1 its sharp one.
uint line_asked(int2 pixel) {
    uint width, height;
    g_light.GetDimensions(width, height);
    const int2 size = int2(width, height);
    const float4 guide = all(pixel < size) ? g_guide.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (guide.a == 0.0f) {
        return 0u;
    }
    const float4 material = g_material.Load(int3(pixel, 0));
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    int2 from[4];
    float share[4];
    const bool stays = all(line_grid(pixel, g_pass.y != 0u).part == 0.0f) || !lamps_left_out(pixel, g_guide, size, material, item);
    const bool fine = line_sharp(material, item) && line_own(pixel, 1u, g_line_tiles, g_guide, g_material, size, guide, material, from, share) &&
                      (line_rate(g_line_tiles, pixel, 1u) == 2u || stays);
    // (One the lamps' pass leaves out this frame asks for none, but for those the others take it from.)
    const bool light = line_own(pixel, 0u, g_line_tiles, g_guide, g_material, size, guide, material, from, share) &&
                       (line_rate(g_line_tiles, pixel, 0u) == 2u || stays);
    return (light ? 1u : 0u) | (fine ? 2u : 0u);
}
uint3 line_bright(RtStrandLobe lobe) {
    return uint3(f32tof16(lobe.shows.x) | f32tof16(lobe.shows.y) << 16u, f32tof16(lobe.wider.x) | f32tof16(lobe.wider.y) << 16u, f32tof16(lobe.widest.x) | f32tof16(lobe.widest.y) << 16u);
}
RtStrandLobe line_lobe(float3 mirror, float base, float2 stretch, float2 turn, uint3 bright) {
    RtStrandLobe lobe;
    lobe.mirror = mirror;
    lobe.base = base;
    lobe.stretch = stretch;
    lobe.turn = turn;
    rt_lobe_narrow(lobe);
    lobe.shows = float2(f16tof32(bright.x & 0xFFFFu), f16tof32(bright.x >> 16u));
    lobe.wider = float2(f16tof32(bright.y & 0xFFFFu), f16tof32(bright.y >> 16u));
    lobe.widest = float2(f16tof32(bright.z & 0xFFFFu), f16tof32(bright.z >> 16u));
    return lobe;
}
LineKept line_keep(int2 pixel, uint asked) {
    const float4 guide = g_guide.Load(int3(pixel, 0)), normals = g_normals.Load(int3(pixel, 0)), material = g_material.Load(int3(pixel, 0));
    const uint item = g_item_map.Load(int3(pixel, 0)).x;
    const RtSurface s = rt_surface(pixel, guide, normals, 0.0f);
    const PbrSurface made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
    const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
    const PbrLook shown = mirror_look(item, made, -dot(dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal, look), 0.0f, kRtFlat);
    const PbrTurn turn = mirror_turn(g_guide, g_normals, pixel, guide, s.smooth_);
    const RtStrandFace face = rt_strand_face(s.smooth_, -look, made, shown, turn, float2(1.0f, 1.0f));
    LineKept kept;
    kept.at = s.at;
    kept.self = line_self(item, s.slot);
    kept.pixel = asked | (material.r >= kHalfRough ? kLineIsWide << 8u : 0u) | (line_mirrors(material) ? kLineIsShiny << 8u : 0u);
    kept.base = float2(face.body.base, face.coat.base);
    kept.frame = line_pack(float4(normals.rg, turn.way));
    kept.lobe = line_pack(float4(face.body.turn, face.body.stretch.x, max(dot(shown.diffuse + shown.sheen, kLuminance), 0.02f)));
    kept.mirror = line_pack(float4(face.body.mirror, face.coat.mirror.x));
    kept.body = line_bright(face.body);
    kept.coat = line_bright(face.coat);
    return kept;
}
LineOn line_on(LineKept kept, int2 corner) {
    LineOn on;
    on.at = kept.at;
    on.self = kept.self;
    on.pixel = corner + int2(kept.pixel & 15u, kept.pixel >> 4u & 15u);
    on.asks = kept.pixel >> 8u;
    on.patch_ = (kept.pixel >> 3u & 1u) * kLinePatch;
    on.quarter = (uint(on.pixel.x) >> 3u & 1u) + (uint(on.pixel.y) >> 3u & 1u) * 2u;
    const float4 frame = line_unpack(kept.frame), lobe = line_unpack(kept.lobe), mirror = line_unpack(kept.mirror);
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    on.to_eye = -rt_safe_normalize(kept.at, float3(0.0f, 0.0f, -1.0f));
    rt_strand_frame(on.face, rt_unoct(frame.xy), on.to_eye, normalize(frame.zw));
    on.face.shares = float2(1.0f, 1.0f);
    on.face.body = line_lobe(mirror.rgb, kept.base.x, float2(lobe.z, 1.0f / lobe.z), lobe.xy, kept.body);
    on.face.coat = line_lobe(one * mirror.a, kept.base.y, float2(1.0f, 1.0f), float2(0.0f, 0.0f), kept.coat);
    on.body = lobe.w;
    on.mirrored = max(mirror.rgb + one * mirror.a, 1e-3f);
    return on;
}
// A highlight as it is kept: rgb over what the surface mirrors, a how far off.
float4 line_kept(float4 shine, float3 mirrored) {
    return rt_finite(float4(rt_radiance(shine.rgb * mirrored, 32.0f) / mirrored, shine.a > 0.0f ? min(dot(shine.rgb * mirrored, kLuminance) / shine.a, kNoOccluder) : kNoOccluder));
}

// Its threads read the tile's words and look which pixels are asked for, one patch's after the other's, so those side by side take the same segments. Then up to
// kLineBatch at a time: a thread a pixel makes its surface; up to 16 threads share its segments, for its light and its highlights in one go; and one sums what
// they found. A tile without a segment is left as it lies: the lamps' pass takes nothing from one.
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    const uint patches = g_pass.y != 0u ? 2u : 1u;
    const int2 corner = int2(group.xy * uint2(8u * patches, 8u));
    const uint many = min(line_word(corner, kLineHead).x, kLineMost);
    s_asked[flat] = 0u;
    if (flat < 2u) {
        s_many[flat] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (many != 0u) {
        [loop] for (uint n = flat; n < many; n += 64u) {
            s_word[n] = line_word(corner, n);
        }
        if (flat < patches * kLinePatch) {
            const uint quarter = (uint(corner.x) >> 3u & 1u) + flat / kLinePatch + (uint(corner.y) >> 3u & 1u) * 2u;
            s_patch[flat] = line_word(corner, kLinePatches + quarter * kLinePatch + flat % kLinePatch);
        }
        [loop] for (uint k = 0u; k < patches; ++k) {
            const uint2 at = uint2(flat & 7u, flat >> 3u) + uint2(k * 8u, 0u);
            const uint asked = line_asked(corner + int2(at));
            if (asked != 0u) {
                uint slot;
                InterlockedAdd(s_many[k], 1u, slot);
                slot = k == 0u ? slot : 127u - slot;
                InterlockedOr(s_asked[slot >> 1u], (at.x | at.y << 4u | asked << 8u) << ((slot & 1u) * 16u));
            }
        }
    }
    [loop] for (uint batch = 0u; batch < 128u / kLineBatch; ++batch) {
        GroupMemoryBarrierWithGroupSync();
        const uint first = s_many[0], all_ = first + s_many[1], from = batch * kLineBatch, here = min(all_ - min(all_, from), kLineBatch);
        [branch] if (flat < here) {
            const uint n = from + flat, slot = n < first ? n : 127u - (n - first), asked = s_asked[slot >> 1u] >> ((slot & 1u) * 16u) & 0xFFFFu;
            s_on[flat] = line_keep(corner + int2(asked & 15u, asked >> 4u & 15u), asked);
        }
        GroupMemoryBarrierWithGroupSync();
        const uint shared_ = here <= 4u ? 4u : here <= 8u ? 3u : here <= 16u ? 2u : 1u;  // the threads a pixel has: 1 << this
        const uint own = flat & ((1u << shared_) - 1u);
        const bool works = flat >> shared_ < here;
        LineOn on = (LineOn)0;
        uint seed = 0u;
        [branch] if (works) {
            on = line_on(s_on[flat >> shared_], corner);
            seed = uint(on.pixel.x) + uint(on.pixel.y) * 8192u + g_more.y * 9781u;
            const float4 none = float4(0.0f, 0.0f, 0.0f, 0.0f);
            float4 light = none, shine = none, sharp = none;
            uint wide_line = kLineNone, sharp_line = kLineNone;
            LinePart part;
            part.pick = kLineNone;
            part.weight = 0.0f;
            [branch] if ((on.asks & kLineAskLight) != 0u) {
                light = lines_light(on, own, shared_);
                [loop] for (uint k = own; k < 3u; k += 1u << shared_) {
                    line_try(on, many, seed + 12289u, k, part.pick, part.weight);
                }
                [branch] if ((on.asks & (kLineIsWide | kLineIsShiny)) == (kLineIsWide | kLineIsShiny)) {
                    shine = lines_shine(on, false, own, shared_, rt_unit(rt_hash(seed + 4099u)), wide_line);
                }
            }
            [branch] if ((on.asks & kLineAskSharp) != 0u) {
                sharp = lines_shine(on, true, own, shared_, rt_sample(uint2(on.pixel), g_more.y, kSampleLightDisc | kSampleSecond).x, sharp_line);
            }
            part.light = line_part(light, float3(1.0f, 1.0f, 1.0f));
            part.shine = line_part(shine, on.mirrored);
            part.sharp = line_part(sharp, on.mirrored);
            part.shown = (wide_line & 0xFFFFu) | sharp_line << 16u;
            s_part[flat] = part;
        }
        GroupMemoryBarrierWithGroupSync();
        [branch] if (works && own == 0u) {
            float4 light = float4(0.0f, 0.0f, 0.0f, 0.0f), shine = light, sharp = light;
            float2 so_far = float2(0.0f, 0.0f);
            uint pick = kLineNone, wide_line = kLineNone, sharp_line = kLineNone, draw = rt_hash(seed + 8191u);
            float weight = 0.0f;
            [loop] for (uint k = 0u; k < 1u << shared_; ++k) {
                const LinePart part = s_part[flat + k];
                const float4 wide = line_parted(part.shine, on.mirrored), fine = line_parted(part.sharp, on.mirrored);
                light += line_parted(part.light, float3(1.0f, 1.0f, 1.0f));
                shine += wide;
                sharp += fine;
                weight += part.weight;
                draw = rt_hash(draw);
                pick = rt_unit(draw) * weight < part.weight ? part.pick : pick;
                const float2 shows = float2(dot(wide.rgb * on.mirrored, kLuminance), dot(fine.rgb * on.mirrored, kLuminance));  // (a line by what its thread found)
                so_far += shows;
                draw = rt_hash(draw);
                wide_line = (wide_line & 0xFFFFu) == 0xFFFFu || rt_unit(draw) * so_far.x < shows.x ? part.shown & 0xFFFFu : wide_line;
                draw = rt_hash(draw);
                sharp_line = (sharp_line & 0xFFFFu) == 0xFFFFu || rt_unit(draw) * so_far.y < shows.y ? part.shown >> 16u : sharp_line;
            }
            const float laid = dot(light.rgb, kLuminance);
            const bool asks_light = (on.asks & kLineAskLight) != 0u;
            [branch] if (asks_light) {
                const float body = laid * on.body, faces = dot(shine.rgb * on.mirrored, kLuminance);
                [loop] for (uint more = 3u; more < 12u && pick == kLineNone && body > 0.0f; ++more) {
                    line_try(on, many, seed + 12289u, more, pick, weight);
                }
                if (faces > 0.0f && (pick == kLineNone || rt_unit(rt_hash(seed + 6151u)) * (body + faces) >= body)) {
                    const uint named = line_shaded(on, many, wide_line, rt_hash(seed + 24593u));
                    pick = named != kLineNone ? named : pick;
                }
                g_light[on.pixel] = rt_finite(float4(light.rgb, light.a > 0.0f ? min(laid / light.a, kNoOccluder) : kNoOccluder));
                g_shine[on.pixel] = line_kept(shine, on.mirrored);
            }
            const float4 fine_ = (on.asks & kLineAskSharp) != 0u ? line_kept(sharp, on.mirrored) : float4(0.0f, 0.0f, 0.0f, kNoOccluder);
            g_pick[on.pixel] = uint4(pick, sharp_line == 0xFFFFu ? kLineNone : sharp_line, line_pack(fine_));
        }
    }
}
