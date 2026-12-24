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
RT_FORMAT(rgba16f) RWTexture2D<float4> g_shine : register(u1);  // rgb their highlight in the wide lobe, over what the surface mirrors; a how far off
// x the segment to ask, from bit 16 its line; y the line the sharp highlight shows (kLineNone: none); zw that highlight as g_shine has the wide one, in halves
RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_pick : register(u2);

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
    bool wide;  // the body's lobe is a wide one
    float body;
    float3 mirrored;
};
// What one thread sums of a pixel: the threads that share it take every so manieth segment of a word (`mine`: which).
struct LinePart {
    float4 light, shine;  // a: their brightness over how far off they are
    float bright;         // of the highlight, as it shows
    uint shown;           // the line drawn by it
};
// Their light there: the patch's of those far off (`first`: one thread adds it), and each near one's.
float4 lines_light(int2 pixel, LineOn on, bool first, uint mine) {
    const uint patch_ = patch_at(pixel);
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [branch] if (first) {
        const float2 across = asfloat(line_word(pixel, patch_)), far_ = asfloat(line_word(pixel, patch_ + 1u));
        const uint2 face = line_word(pixel, patch_ + 2u);
        const float3 n = rt_unoct(line_unpack(face).xy);
        float3 t, b;
        rt_basis(n, t, b);
        const float3 place = (on.s.at - float3(across, far_.x)) / far_.y;
        const float2 turn = float2(dot(on.s.smooth_, t), dot(on.s.smooth_, b)) / line_unpack(face).z;
        [unroll] for (uint c = 0u; c < kLineCorners; ++c) {
            sum += line_unpack(line_word(pixel, patch_ + 3u + c)) * line_corner_share(c, place, turn);
        }
        sum = max(sum, 0.0f);
    }
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;  // (the list has a line's segments side by side: its record is read once)
    [loop] for (uint w = 0u; w < kLineWords; ++w) {
        const uint2 pair = line_word(pixel, patch_ + 9u + (w >> 1u));
        uint bits = ((w & 1u) != 0u ? pair.y : pair.x) & mine;
        [loop] while (bits != 0u) {
            const uint word = line_word(pixel, w * 32u + firstbitlow(bits)).x;
            bits &= bits - 1u;
            if (line_of(word) != last) {
                last = line_of(word);
                line_ = lamp_line(last);
            }
            sum += line_.slot == on.self ? float4(0.0f, 0.0f, 0.0f, 0.0f) : line_adds(line_, word & 0xFFFFu, on.s.at, on.s.smooth_);
        }
    }
    return sum;
}
// Their highlight in the face's wide lobe, or in its sharp ones (`fine`), and one of the lines drawn by it (`u` a number from 0 to 1).
void lines_shine(int2 pixel, LineOn on, bool fine, uint mine, float u, inout LinePart part) {
    const float laid = line_unpack(line_word(pixel, patch_at(pixel) + 2u)).w;  // what they lay on the patch
    const bool under = (g_more.z & 4096u) != 0u;
    const float3 mirror = on.face.n * (2.0f * dot(on.face.n, on.face.to_eye)) - on.face.to_eye;
    const PbrSurface turned = pbr_lit_on(on.made, 0.0f, on.face.turn.by);
    const float2 alphas = pbr_alphas(turned.roughness, turned.anisotropy);
    const bool body = !fine || !on.wide, over = fine && turned.coat > 0.0f;  // the lobes it sums: the body's, the coat's
    const float coat = turned.coat_roughness * turned.coat_roughness;
    const float sharp = max(min(body ? min(alphas.x, alphas.y) : 1.0f, over ? coat : 1.0f), kPbrAlphaLeast);
    const float dull = max(max(body ? max(alphas.x, alphas.y) : 0.0f, over ? coat : 0.0f), sharp);
    const float gloss = line_gloss(dot(on.mirrored, kLuminance), on.body, abs(dot(on.face.n, on.face.to_eye)));
    const uint quarter = (uint(pixel.x) >> 3u & 1u) + (uint(pixel.y) >> 3u & 1u) * 2u;
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;
    RtStrandFace face = on.face;
    face.lobe = 2.0f * sharp;
    float spread = -1.0f;  // the line's thickness over its way, as face.wide has it: worked out again where it has changed by a tenth
    [loop] for (uint word_ = 0u; word_ < kLineWords; ++word_) {
        const uint2 pair = line_word(pixel, patch_at(pixel) + (fine ? 15u : 12u) + (word_ >> 1u));
        uint bits = ((word_ & 1u) != 0u ? pair.y : pair.x) & mine;
        [loop] while (bits != 0u) {
            const uint2 word = line_word(pixel, word_ * 32u + firstbitlow(bits));
            bits &= bits - 1u;
            if (line_of(word.x) != last) {
                last = line_of(word.x);
                line_ = lamp_line(last);
                face.shares = float2(body ? shade_lamp_share(line_.met, on.made.roughness) : 0.0f, over ? shade_lamp_share(line_.met, on.made.coat_roughness) : 0.0f);
            }
            const float share = max(face.shares.x, face.shares.y);  // (none where the mirror's rays show all of the line's body)
            if (line_.slot == on.self || !(share > 0.0f)) {
                continue;
            }
            const float r = sqrt(line_.r2), least = laid / max(dot(line_.colour, kLuminance) * gloss * share, 1e-20f);
            // (The patch says how finely: every pixel of it takes the same segments, so its threads stay together.)
            RtStrandWalk walk = rt_strand_walk_from(line_.first, line_.count, word.x & 0xFFFFu);
            const uint row = fine ? line_sharp_row(word, quarter) : line_wide_row(word, quarter), until = min(walk.piece + (1u << max(walk.level, row)), line_.count);
            walk.level = row;
            [loop] for (; walk.piece < until; walk.piece += 1u << row) {
                const RtSeen seen = rt_segment_seen(rt_strand_at(walk), on.s.at);
                const LineShines shines = line_shines(seen, mirror, 0.0f, sharp, dull, 0.0f, r);
                if (!(shines.most > kLineShows[line_level()] * least)) {
                    continue;
                }
                const float way = max(length(seen.foot + seen.way * max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f))), 1.0f);
                if (abs(r / way - spread) > 0.1f * spread) {
                    spread = r / way;
                    face.wide = pbr_look_lit(pbr_lit_on(on.made, spread, face.turn.by), on.face.wide);
                }
                const float3 adds = rt_strand_shine_of(seen, face, line_.r2, line_.reach2, line_small(shines, least)) * line_.colour * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)) / on.mirrored;
                const float bright = dot(adds * on.mirrored, kLuminance);
                if (bright > 0.0f) {
                    part.shine += float4(adds, bright / way);
                    part.bright += bright;
                    const float chance = bright / part.bright;
                    if (u < chance) {
                        part.shown = line_of(word.x);
                        u /= chance;
                    } else {
                        u = (u - chance) / max(1.0f - chance, 1e-6f);
                    }
                }
            }
        }
    }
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
        const LampLine line_ = lamp_line(line_of(word.x));
        const float lays = line_.slot == on.self ? 0.0f : line_lays(line_, word.x & 0xFFFFu, on.s.at, on.s.smooth_).share * dot(line_.colour, kLuminance);
        const float weight = chance > 0.0f ? lays / chance : 0.0f;
        sum += weight;
        seed = rt_hash(seed);
        if (rt_unit(seed) * sum < weight) {
            pick = word.x & 0x1FFFFFFu;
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
    const bool stays = all(((pixel - line_turn()) & 1) == 0) || !lamps_left_out(pixel, g_guide, size, material, item);
    const bool fine = line_sharp(material, item) && line_own(pixel, 1u, g_line_tiles, g_guide, g_material, size, guide, material, from, share) &&
                      (line_rate(g_line_tiles, pixel, 1u) == 2u || stays);
    // (One the lamps' pass leaves out this frame asks for none, but for those the others take it from.)
    const bool light = line_own(pixel, 0u, g_line_tiles, g_guide, g_material, size, guide, material, from, share) &&
                       (line_rate(g_line_tiles, pixel, 0u) == 2u || stays);
    return (light ? 1u : 0u) | (fine ? 2u : 0u);
}
LineOn line_on(int2 pixel, float4 material, uint item) {
    const float4 guide = g_guide.Load(int3(pixel, 0));
    LineOn on;
    on.s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), 0.0f);
    on.made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
    const float3 look = rt_safe_normalize(on.s.at, float3(0.0f, 0.0f, -1.0f));
    const PbrLook shown = mirror_look(item, on.made, -dot(dot(on.s.smooth_, look) < 0.0f ? on.s.smooth_ : on.s.normal, look), 0.0f, kRtFlat);
    on.face = rt_strand_face(on.s.smooth_, -look, on.made, shown, mirror_turn(g_guide, g_normals, pixel, guide, on.s.smooth_), float2(1.0f, 1.0f));
    on.self = line_self(item, on.s.slot);
    on.wide = material.r >= kHalfRough;
    on.body = max(dot(shown.diffuse + shown.sheen, kLuminance), 0.02f);
    on.mirrored = max(pbr_mirrors(shown), 1e-3f);
    return on;
}
// A highlight as it is kept: rgb over what the surface mirrors, a how far off.
float4 line_kept(LinePart part, float3 mirrored) {
    return rt_finite(float4(rt_radiance(part.shine.rgb * mirrored, 32.0f) / mirrored, part.shine.a > 0.0f ? min(part.bright / part.shine.a, kNoOccluder) : kNoOccluder));
}

// On the checkerboard a group has 16 x 8 pixels: two patches' (rt_lines.hlsl). Its threads look which are asked for, one patch's after the other's, so those
// side by side take the same segments; first those asked for light, then those for a sharp highlight. Where they are few, up to 16 threads share a pixel's
// segments and one sums what they found: with a thread a pixel, four pixels of a patch keep a whole wave as long as all of them do. A tile without a
// segment is left as it lies: the lamps' pass takes nothing from one.
groupshared uint s_asked[256], s_many[4], s_picked[128];
groupshared LinePart s_part[64];
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    const bool half_ = g_pass.y != 0u;
    const int2 corner = int2(group.xy * uint2(half_ ? 16u : 8u, 8u));
    const uint many = min(line_word(corner, kLineHead).x, kLineMost);
    if (flat < 4u) {
        s_many[flat] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (many != 0u) {
        [loop] for (uint k = 0u; k < (half_ ? 2u : 1u); ++k) {
            const uint2 at = uint2(flat & 7u, flat >> 3u) + uint2(k * 8u, 0u);
            const uint asked = line_asked(corner + int2(at));
            [unroll] for (uint fine = 0u; fine < 2u; ++fine) {
                if ((asked >> fine & 1u) != 0u) {
                    uint slot;
                    InterlockedAdd(s_many[fine * 2u + k], 1u, slot);
                    s_asked[fine * 128u + (k == 0u ? slot : 127u - slot)] = at.x | at.y << 4u | asked << 8u;
                }
            }
        }
    }
    [loop] for (uint step_ = 0u; step_ < 4u; ++step_) {
        GroupMemoryBarrierWithGroupSync();
        const uint list = step_ >> 1u, first = s_many[list * 2u], all_ = first + s_many[list * 2u + 1u];
        const uint shared_ = all_ <= 4u ? 4u : all_ <= 8u ? 3u : all_ <= 16u ? 2u : all_ <= 32u ? 1u : 0u;  // the threads a pixel has: 1 << this
        const uint n = (flat + (step_ & 1u) * 64u) >> shared_, own = flat & ((1u << shared_) - 1u);
        const bool works = n < all_;
        const uint at = works ? s_asked[list * 128u + (n < first ? n : 127u - (n - first))] : 0u, asked = at >> 8u;
        const int2 pixel = corner + int2(at & 15u, at >> 4u & 15u);
        const uint seed = uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u;
        LineOn on = (LineOn)0;
        LinePart part;
        part.light = part.shine = float4(0.0f, 0.0f, 0.0f, 0.0f);
        part.bright = 0.0f;
        part.shown = kLineNone;
        [branch] if (works) {
            const float4 material = g_material.Load(int3(pixel, 0));
            on = line_on(pixel, material, g_item_map.Load(int3(pixel, 0)).x);
            const uint every = shared_ == 4u ? 0x00010001u : shared_ == 3u ? 0x01010101u : shared_ == 2u ? 0x11111111u : shared_ == 1u ? 0x55555555u : 0xFFFFFFFFu;
            if (list == 0u) {
                part.light = lines_light(pixel, on, own == 0u, every << own);
            }
            [branch] if (list != 0u || (on.wide && line_mirrors(material))) {
                const float u = list != 0u ? rt_sample(uint2(pixel), g_more.y, kSampleLightDisc | kSampleSecond).x : rt_unit(rt_hash(seed + 4099u));
                lines_shine(pixel, on, list != 0u, every << own, u, part);
            }
        }
        s_part[flat] = part;
        GroupMemoryBarrierWithGroupSync();
        [branch] if (works && own == 0u) {
            uint draw = rt_hash(seed + 8191u);
            [loop] for (uint other = 1u; other < 1u << shared_; ++other) {
                const LinePart theirs = s_part[flat + other];
                part.light += theirs.light;
                part.shine += theirs.shine;
                part.bright += theirs.bright;
                draw = rt_hash(draw);
                part.shown = rt_unit(draw) * part.bright < theirs.bright ? theirs.shown : part.shown;
            }
            const uint slot = (at & 15u) + (at >> 4u & 15u) * 16u;
            const float4 shine = line_kept(part, on.mirrored);
            [branch] if (list != 0u) {
                g_pick[pixel] = uint4((asked & 1u) != 0u ? s_picked[slot] : kLineNone, part.shown, line_pack(shine));
            } else {
                const float laid = dot(part.light.rgb, kLuminance), body = laid * on.body, faces = dot(shine.rgb * on.mirrored, kLuminance);
                uint pick = kLineNone;
                [branch] if (body > 0.0f && (part.shown == kLineNone || rt_unit(rt_hash(seed + 6151u)) * (body + faces) < body)) {
                    pick = line_draw(pixel, many, on, rt_hash(seed + 12289u));
                }
                if (pick == kLineNone && part.shown != kLineNone) {
                    pick = line_shade(part.shown, on.s.at, on.s.smooth_, rt_hash(seed + 24593u));
                }
                g_light[pixel] = rt_finite(float4(part.light.rgb, part.light.a > 0.0f ? min(laid / part.light.a, kNoOccluder) : kNoOccluder));
                g_shine[pixel] = shine;
                s_picked[slot] = pick;
                if ((asked & 2u) == 0u) {
                    g_pick[pixel] = uint4(pick, kLineNone, line_pack(float4(0.0f, 0.0f, 0.0f, kNoOccluder)));
                }
            }
        }
    }
}
