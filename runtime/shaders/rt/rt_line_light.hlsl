// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the glowing lines lay and show at each pixel, unshadowed, by its tile's segments (rt_lines.hlsli), and the segment its shadow ray goes to.
// Both are this frame's own, all of them, summed in closed form (rt_strand_shine.hlsli): nothing is drawn, held or taken from a frame before. A highlight takes of
// each line its patch lists the joints of its tree that this pixel needs, those its lobe is narrow against as pieces and the rest as few long ones. So a line that moves, pulses or changes its colour shows it at once, and a picture that stands still shows the same highlight in every frame.
// A group is two tiles side by side. Its threads read the tiles' words, list the pixels that are worked out at all (rt_lines.hlsli line_own), and take them from the
// list one after the other, a thread the whole of a pixel: no thread waits for another's part of one, and what a pixel is made of never leaves its thread.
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

uint2 line_word(uint2 tile, uint n) {
    return g_line_tiles.Load(int3(line_texel(tile, n), 0));
}

// ---- What a group shares: its two tiles' words as they lie (rt_lines.hlsli); of each of its eight quarters the pixels to work out, side by side from
// kLineThreads times its number on, a pixel's place in the quarter and from bit 6 what is asked of it; and how many those are, 8 bits a quarter.
static const uint kLineThreads = 64u, kLineQuarters = 8u;
static const uint kLineAskLight = 1u, kLineAskSharp = 2u;
groupshared uint2 s_word[2u * kLineMost], s_patch[kLineQuarters * kLinePatch];
groupshared uint s_asked[kLineQuarters * kLineThreads], s_many[2];
uint2 line_place(uint2 corner, uint quarter, uint n) {
    return corner + uint2((quarter >> 2u) * 16u + (quarter & 1u) * 8u + (n & 7u), (quarter >> 1u & 1u) * 8u + (n >> 3u));
}
uint line_listed(uint quarter) {
    return s_many[quarter >> 2u] >> ((quarter & 3u) * 8u) & 255u;
}

// What of a pixel is worked out this frame: its light and its wide highlight (kLineAskLight), its sharp one (kLineAskSharp). `head` its tile's. The pixels that
// others take from always are; one that has too little about it to take from is, where the lamps' pass has it this frame. Where its quarter is even no picture is
// read to know, but for a pixel whose four lie in another quarter.
uint line_asked(int2 pixel, uint head, int2 size) {
    if (any(pixel >= size)) {
        return 0u;
    }
    const uint quarter = line_quarter_of(pixel), rates = head >> (quarter * 4u) & 15u;
    const uint has = (line_marked(head, kLineThere, quarter) ? kLineAskLight : 0u) | (line_marked(head, kLineFine, quarter) ? kLineAskSharp : 0u);
    const uint fours = ((rates & 3u) == 2u ? kLineAskLight : 0u) | (rates >> 2u == 2u ? kLineAskSharp : 0u), pairs = ((rates & 3u) == 1u ? kLineAskLight : 0u) | (rates >> 2u == 1u ? kLineAskSharp : 0u);
    const LineGrid grid = line_grid(pixel, g_pass.y != 0u);
    const bool given = all(grid.part == 0.0f), even = line_marked(head, kLineEven, quarter);
    uint asked = has & ((line_stands(pixel) ? fours : 0u) | (given ? ~fours : 0u)), alone = given ? 0u : has & ~fours;
    if (even && line_beside(grid, pixel) >= kLineEnough) {
        alone &= ~pairs;
    }
    [branch] if (alone != 0u) {
        const float4 guide = g_guide.Load(int3(pixel, 0));
        [branch] if (guide.a != 0.0f && !lamps_left_out(pixel, g_guide, size, guide)) {
            const float4 material = g_material.Load(int3(pixel, 0));
            const uint item = g_item_map.Load(int3(pixel, 0)).x;
            const LineFour four = line_four(pixel, head, g_line_tiles, g_guide, g_material, size, guide, material);
            int2 from[4];
            float share[4];
            asked |= line_own(four, pixel, 0u, from, share) ? alone & kLineAskLight : 0u;
            asked |= line_own(four, pixel, 1u, from, share) && line_sharp(material, item) ? alone & kLineAskSharp : 0u;
        }
    }
    return asked;
}

// ---- A pixel as its lines see it.
struct LineOn {
    float3 at, n;
    uint self;         // the slot whose lines light nothing there
    uint patch_;       // its patch's words in s_patch
    uint words, many;  // its tile's segments in s_word
};
// The set bits of a patch's mask, one after the other.
struct LineTake {
    uint mask, next, bits, left;
};
LineTake line_take(uint mask) {
    LineTake take;
    take.mask = mask;
    take.next = take.bits = take.left = 0u;
    [unroll] for (uint w = 0u; w < kLineWords / 2u; ++w) {
        take.left += countbits(s_patch[mask + w].x) + countbits(s_patch[mask + w].y);
    }
    return take;
}
uint line_next(inout LineTake take) {  // (while take.left is not 0)
    [loop] while (take.bits == 0u && take.next < kLineWords) {
        const uint2 pair = s_patch[take.mask + (take.next >> 1u)];
        take.bits = (take.next & 1u) != 0u ? pair.y : pair.x;
        ++take.next;
    }
    const uint at = (take.next - 1u) * 32u + firstbitlow(take.bits);
    take.bits &= take.bits - 1u;
    --take.left;
    return min(at, kLineMost - 1u);
}

// Their light there: the patch's of those far off, and each near one's; a its brightness over how far off it is.
float4 lines_light(LineOn on) {
    const float2 across = asfloat(s_patch[on.patch_]), far_ = asfloat(s_patch[on.patch_ + 1u]);
    const float4 face = line_unpack(s_patch[on.patch_ + 2u]);
    float3 t, b;
    rt_basis(rt_unoct(face.xy), t, b);
    const float3 place = (on.at - float3(across, far_.x)) / far_.y;
    const float2 turn = float2(dot(on.n, t), dot(on.n, b)) / face.z;
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll] for (uint c = 0u; c < kLineCorners; ++c) {
        sum += line_unpack(s_patch[on.patch_ + 3u + c]) * line_corner_share(c, place, turn);
    }
    sum = max(sum, 0.0f);
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;  // (the list has a line's segments side by side: its record is read once)
    LineTake take = line_take(on.patch_ + 9u);
    [loop] while (take.left != 0u) {
        const uint word = s_word[on.words + line_next(take)].x;
        if (line_of(word) != last) {
            last = line_of(word);
            line_ = lamp_line(last);
        }
        sum += line_.slot == on.self ? float4(0.0f, 0.0f, 0.0f, 0.0f) : line_adds(line_, rt_segment_seen(word & 0xFFFFu, on.at), on.n);
    }
    return sum;
}
struct LineFace {
    RtStrandFace lobes;
    float3 mirrored, mirror;  // what they mirror; the way they do
    float gloss;              // line_gloss
    bool wide;                // whether its body's lobe is a wide one
};
// Their highlight in the face's wide lobe, or in its sharp ones (`fine`), over what the surface mirrors, its a the brightness over how far off; and one of the lines,
// drawn by what it shows, for the one shadow ray (`u` a number from 0 to 1).
float4 lines_shine(LineOn on, LineFace face, bool fine, float u, out uint shown) {
    const float laid = line_unpack(s_patch[on.patch_ + 2u]).w;  // what they lay on the patch
    const bool under = rt_eye_under();
    const float2 alphas = rt_lobe_alphas(face.lobes.body, face.lobes.body.base), rough = sqrt(float2(face.lobes.body.base, face.lobes.coat.base));
    const bool body = !fine || !face.wide, over = fine && face.lobes.coat.mirror.x > 0.0f;  // the lobes it sums: the body's, the coat's
    const float sharp = max(min(body ? min(alphas.x, alphas.y) : 1.0f, over ? face.lobes.coat.base : 1.0f), kPbrAlphaLeast);
    const float dull = max(max(body ? max(alphas.x, alphas.y) : 0.0f, over ? face.lobes.coat.base : 0.0f), sharp);
    const uint level = line_level();
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float bright = 0.0f, r = 0.0f, whole = 0.0f;
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;
    RtStrandWalk walk = (RtStrandWalk)0;
    shown = kLineNone;
    LineTake take = line_take(on.patch_ + (fine ? 15u : 12u));
    // One loop over the lines and the joints of each, so that a pixel with a few does not wait for one with many at every line.
    // (Each turn runs through to its end, no `continue`: see line_pixel.)
    [loop] while (take.left != 0u || walk.piece < line_.count) {
        if (walk.piece >= line_.count) {
            const uint word = s_word[on.words + line_next(take)].x;
            if (line_of(word) != last) {  // (a line that two threads of the tile's pass looked at stands there twice)
                last = line_of(word);
                line_ = lamp_line(last);
                face.lobes.shares = float2(body ? shade_lamp_share(line_.met, rough.x) : 0.0f, over ? shade_lamp_share(line_.met, rough.y) : 0.0f);
                const float share = max(face.lobes.shares.x, face.lobes.shares.y);  // (none where the mirror's rays show all of the line's body)
                r = sqrt(line_.r2);
                whole = laid / max(dot(line_.colour, kLuminance) * face.gloss * share, 1e-20f);
                walk = rt_strand_walk(line_.first, line_.count, face.mirror, kRtStrandDull, kRtStrandFine);
                line_.count = line_.slot != on.self && share > 0.0f ? line_.count : 0u;
            }
        } else {
            const RtSeen seen = rt_segment_seen(rt_strand_at(walk), on.at);
            const LineShines shines = line_shines(seen, face.mirror, 0.0f, sharp, dull, 0.0f, r);
            const bool shows = shines.most > kShineShows[level] * whole;
            if (shows && walk.level != 0u && !line_whole(seen, shines, whole, line_.reach2, level)) {
                --walk.level;
            } else {
                walk.piece = ((walk.piece >> walk.level) + 1u) << walk.level;
                walk.level = min(uint(firstbitlow(walk.piece)), walk.top);
                if (shows) {
                    const float way = rt_segment_far(seen);
                    const float3 adds = rt_strand_shine_of(seen, face.lobes, r / way, line_.r2, line_.reach2) * line_.colour * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f));
                    const float more = dot(adds, kLuminance);
                    if (more > 0.0f) {
                        sum += float4(adds / face.mirrored, more / way);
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
            }
        }
    }
    return sum;
}
// A segment by what it lays there: a few of the tile's, each by the tile's chance of it, and one of them by what it lays here over that chance. Try `k`.
void line_try(LineOn on, uint seed, uint k, inout uint pick, inout float sum) {
    seed = rt_hash(seed + k * 7919u + 1u);
    const uint at = min(uint((float(k % 3u) + rt_unit(seed)) / 3.0f * float(kLineChances)), kLineChances - 1u);
    uint low = 0u, high = on.many - 1u;
    [loop] while (low < high) {
        const uint middle = (low + high) >> 1u;
        if ((s_word[on.words + middle].y & kLineChances) > at) {
            high = middle;
        } else {
            low = middle + 1u;
        }
    }
    const uint2 word = s_word[on.words + low];
    const float chance = float((word.y & kLineChances) - (low != 0u ? s_word[on.words + low - 1u].y & kLineChances : 0u));
    const LampLine line_ = lamp_line(line_of(word.x));
    const float lays = line_.slot == on.self ? 0.0f : line_lays(line_, rt_segment_seen(word.x & 0xFFFFu, on.at), on.n).share * dot(line_.colour, kLuminance);
    const float weight = chance > 0.0f ? lays / chance : 0.0f;
    sum += weight;
    if (rt_unit(rt_hash(seed)) * sum < weight) {
        pick = word.x & 0x1FFFFFFu;
    }
}
// The segment of line `index` a highlight's shadow ray goes to: one of the tile's by what it lays there, as for its light, so a line has one shadow.
uint line_shaded(LineOn on, uint index, uint seed) {
    const LampLine line_ = lamp_line(index);
    uint pick = kLineNone;
    float sum = 0.0f;
    [loop] for (uint n = 0u; n < on.many; ++n) {
        const uint word = s_word[on.words + n].x;
        if (line_of(word) == index) {
            const float lays = line_lays(line_, rt_segment_seen(word & 0xFFFFu, on.at), on.n).share;
            sum += lays;
            seed = rt_hash(seed);
            if (rt_unit(seed) * sum < lays) {
                pick = word & 0x1FFFFFFu;
            }
        }
    }
    return pick;
}

// A highlight as it is kept: rgb over what the surface mirrors, a how far off.
float4 line_kept(float4 shine, float3 mirrored) {
    return rt_finite(float4(rt_radiance(shine.rgb * mirrored, 32.0f) / mirrored, shine.a > 0.0f ? min(dot(shine.rgb * mirrored, kLuminance) / shine.a, kNoOccluder) : kNoOccluder));
}
// All that is asked of a pixel. `quarter` of the group. No thread leaves this or a turn of lines_shine's walk half-way: with a `return` for the sky here and a
// `continue` there, NVIDIA's Direct3D 12 driver (621.47) never came back from this pass at some pictures of Dreadnought, though every loop has an end; Vulkan did.
void line_pixel(int2 pixel, float4 guide, uint quarter, uint asked, uint many) {
    const float4 normals = g_normals.Load(int3(pixel, 0)), material = g_material.Load(int3(pixel, 0));
    [branch] if (rt_eye_halves()) {
        rt_eye_side((uint(material.b * 255.0f + 0.5f) & kSurfaceUnder) != 0u);
    }
    const uint item = g_item_map.Load(int3(pixel, 0)).x, seed = uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u;
    const RtSurface s = rt_surface(pixel, guide, normals, 0.0f);
    const PbrSurface made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
    const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
    const PbrLook shown = mirror_look(item, made, -dot(dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal, look), 0.0f, kRtFlat);
    LineOn on;
    on.at = s.at;
    on.n = s.smooth_;
    on.self = line_self(item, s.slot);
    on.patch_ = quarter * kLinePatch;
    on.words = (quarter >> 2u) * kLineMost;
    on.many = many;
    const bool lit = (asked & kLineAskLight) != 0u, wide = line_mirrors(material) && material.r >= kHalfRough, fine = (asked & kLineAskSharp) != 0u && line_sharp(material, item);
    const float body = max(dot(shown.diffuse + shown.sheen, kLuminance), 0.02f);
    const float3 mirrored = max(pbr_mirrors(shown), 1e-3f);
    float4 shine = float4(0.0f, 0.0f, 0.0f, 0.0f), sharp = shine;
    uint wide_line = kLineNone, sharp_line = kLineNone;
    [branch] if ((lit && wide) || fine) {
        LineFace face;
        face.lobes = rt_strand_face(s.smooth_, -look, made, shown, mirror_turn(g_guide, g_normals, pixel, guide, s.smooth_), float2(1.0f, 1.0f));
        face.mirrored = mirrored;
        face.mirror = look - s.smooth_ * (2.0f * dot(s.smooth_, look));
        face.gloss = line_gloss(dot(mirrored, kLuminance), body, abs(dot(s.smooth_, look)));
        face.wide = wide;
        // (One loop over the two, so that a pixel that has the sharp one alone does not wait for those with a wide one.)
        [loop] for (uint lobe = lit && wide ? 0u : 1u; lobe < (fine ? 2u : 1u); ++lobe) {
            const float u = lobe == 0u ? rt_unit(rt_hash(seed + 4099u)) : rt_sample(uint2(pixel), g_more.y, kSampleLightDisc | kSampleSecond).x;
            uint named;
            const float4 found = lines_shine(on, face, lobe != 0u, u, named);
            if (lobe == 0u) {
                shine = found;
                wide_line = named;
            } else {
                sharp = found;
                sharp_line = named;
            }
        }
    }
    uint pick = kLineNone;
    [branch] if (lit) {
        const float4 light = lines_light(on);
        const float laid = dot(light.rgb, kLuminance), bodies = laid * body, faces = dot(shine.rgb * mirrored, kLuminance);
        // The segment its one shadow ray asks for: by what the lines lay and show there.
        float weight = 0.0f;
        [loop] for (uint k = 0u; k < 3u || (k < 12u && pick == kLineNone && bodies > 0.0f); ++k) {
            line_try(on, seed + 12289u, k, pick, weight);
        }
        [branch] if (faces > 0.0f && (pick == kLineNone || rt_unit(rt_hash(seed + 6151u)) * (bodies + faces) >= bodies)) {
            const uint named = line_shaded(on, wide_line, rt_hash(seed + 24593u));
            pick = named != kLineNone ? named : pick;
        }
        g_light[pixel] = rt_finite(float4(light.rgb, light.a > 0.0f ? min(laid / light.a, kNoOccluder) : kNoOccluder));
        g_shine[pixel] = line_kept(shine, mirrored);
    }
    g_pick[pixel] = uint4(pick, sharp_line, line_pack(line_kept(sharp, mirrored)));
}

// A tile without a segment is left as it lies: the lamps' pass takes nothing from one.
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    const uint2 tile = group.xy * uint2(2u, 1u), corner = group.xy * uint2(32u, 16u);
    uint2 size;
    g_light.GetDimensions(size.x, size.y);
    const uint2 one = line_word(tile, kLineHead), other = corner.x + 16u < size.x ? line_word(tile + uint2(1u, 0u), kLineHead) : uint2(0u, 0u);
    const uint2 many = min(uint2(one.x, other.x), kLineMost);
    if (flat < 2u) {
        s_many[flat] = 0u;
    }
    [unroll] for (uint t = 0u; t < 2u; ++t) {
        [loop] for (uint n = flat; n < many[t]; n += kLineThreads) {
            s_word[t * kLineMost + n] = line_word(tile + uint2(t, 0u), n);
        }
        [loop] for (uint w = flat; w < (many[t] != 0u ? 4u * kLinePatch : 0u); w += kLineThreads) {
            s_patch[t * 4u * kLinePatch + w] = line_word(tile + uint2(t, 0u), kLinePatches + w);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    // Which pixels: a thread looks at one of each quarter. A wave asks for its places in the lists at once.
    uint asked = 0u;
    uint2 mine = uint2(0u, 0u);
    [loop] for (uint q = 0u; q < kLineQuarters; ++q) {
        const bool first_tile = q < 4u;
        [branch] if ((first_tile ? many.x : many.y) != 0u) {
            const uint here = line_asked(int2(line_place(corner, q, flat)), first_tile ? one.y : other.y, int2(size)), counts = here != 0u ? 1u << ((q & 3u) * 8u) : 0u;
            asked |= here << (q * 2u);
            mine += uint2(first_tile ? counts : 0u, first_tile ? 0u : counts);
        }
    }
    const uint2 ahead = WavePrefixSum(mine), sum = WaveActiveSum(mine);
    uint2 slots = uint2(0u, 0u);
    if (WaveIsFirstLane() && (sum.x | sum.y) != 0u) {
        InterlockedAdd(s_many[0], sum.x, slots.x);
        InterlockedAdd(s_many[1], sum.y, slots.y);
    }
    slots = WaveReadLaneFirst(slots) + ahead;
    [loop] while (asked != 0u) {
        const uint q = firstbitlow(asked) >> 1u, slot = (q < 4u ? slots.x : slots.y) >> ((q & 3u) * 8u) & 255u;
        s_asked[q * kLineThreads + min(slot, kLineThreads - 1u)] = flat | (asked >> (q * 2u) & 3u) << 6u;
        asked &= ~(3u << (q * 2u));
    }
    GroupMemoryBarrierWithGroupSync();
    // Those of a quarter one after the other, so that threads side by side take the same segments.
    uint quarter = 0u, first = 0u, here = line_listed(0u), all_ = 0u;
    [unroll] for (uint a = 0u; a < kLineQuarters; ++a) {
        all_ += line_listed(a);
    }
    [loop] for (uint k = flat; k < all_; k += kLineThreads) {
        [loop] while (quarter + 1u < kLineQuarters && k - first >= here) {
            first += here;
            ++quarter;
            here = line_listed(quarter);
        }
        const uint at = s_asked[quarter * kLineThreads + min(k - first, kLineThreads - 1u)];
        const int2 pixel = int2(line_place(corner, quarter, at & 63u));
        const float4 guide = g_guide.Load(int3(pixel, 0));
        [branch] if (guide.a != 0.0f) {  // (nothing takes from the sky)
            line_pixel(pixel, guide, quarter, at >> 6u, quarter < 4u ? many.x : many.y);
        }
    }
}
