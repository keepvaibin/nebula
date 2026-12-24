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
// Their light there: the patch's of those far off, and each near one's.
float4 lines_light(int2 pixel, LineOn on) {
    const uint patch_ = patch_at(pixel);
    const float2 across = asfloat(line_word(pixel, patch_)), far_ = asfloat(line_word(pixel, patch_ + 1u));
    const uint2 face = line_word(pixel, patch_ + 2u);
    const float3 n = rt_unoct(line_unpack(face).xy);
    float3 t, b;
    rt_basis(n, t, b);
    const float3 place = (on.s.at - float3(across, far_.x)) / far_.y;
    const float2 turn = float2(dot(on.s.smooth_, t), dot(on.s.smooth_, b)) / line_unpack(face).z;
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll] for (uint c = 0u; c < kLineCorners; ++c) {
        sum += line_unpack(line_word(pixel, patch_ + 3u + c)) * line_corner_share(c, place, turn);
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
            if (line_of(word) != last) {
                last = line_of(word);
                line_ = lamp_line(last);
            }
            sum += line_.slot == on.self ? float4(0.0f, 0.0f, 0.0f, 0.0f) : line_adds(line_, word & 0xFFFFu, on.s.at, on.s.smooth_);
        }
    }
    return float4(sum.rgb, sum.a > 0.0f ? min(dot(sum.rgb, kLuminance) / sum.a, kNoOccluder) : kNoOccluder);
}
// Their highlight in the face's wide lobe, or in its sharp ones (`fine`), and one of the lines drawn by it (`u` a number from 0 to 1, what is left of it
// after). `laid`: what they lay there.
float4 lines_shine(int2 pixel, LineOn on, bool fine, float laid, inout float u, out uint shown_) {
    const bool under = (g_more.z & 4096u) != 0u;
    float3 shine = float3(0.0f, 0.0f, 0.0f);
    float all = 0.0f, near_ = 0.0f;
    shown_ = kLineNone;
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
        uint bits = (word_ & 1u) != 0u ? pair.y : pair.x;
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
                if (!(shines.most > kLineShows * least)) {
                    continue;
                }
                const float way = max(length(seen.foot + seen.way * max(seen.s - seen.half_, min(seen.s + seen.half_, 0.0f))), 1.0f);
                if (abs(r / way - spread) > 0.1f * spread) {
                    spread = r / way;
                    face.wide = pbr_look_lit(pbr_lit_on(on.made, spread, face.turn.by), on.face.wide);
                }
                const float3 mine = rt_strand_shine_of(seen, face, line_.r2, line_.reach2, line_small(shines, least)) * line_.colour * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f)) / on.mirrored;
                const float bright = dot(mine * on.mirrored, kLuminance);
                if (bright > 0.0f) {
                    shine += mine;
                    all += bright;
                    near_ += bright / way;
                    const float chance = bright / all;
                    if (u < chance) {
                        shown_ = line_of(word.x);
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

// What of a pixel is worked out this frame: bit 0 its light and its wide highlight (rt_lines.hlsli line_own), bit 1 its sharp ones.
uint line_asked(int2 pixel) {
    uint width, height;
    g_light.GetDimensions(width, height);
    if (pixel.x >= int(width) || pixel.y >= int(height)) {
        return 0u;
    }
    const float4 guide = g_guide.Load(int3(pixel, 0));
    if (guide.a == 0.0f || g_pass.y == 0u) {
        return 3u;
    }
    const float4 material = g_material.Load(int3(pixel, 0));
    const uint item = g_item_map.Load(int3(pixel, 0)).x, fine = line_sharp(material, item) ? 2u : 0u;
    int2 from[4];
    float share[4];
    if (!line_own(pixel, g_guide, g_material, int2(width, height), guide, material, from, share)) {
        return fine;
    }
    return fine | (all(((pixel - line_turn()) & 1) == 0) || !lamps_left_out(pixel, g_guide, int2(width, height), material, item) ? 1u : 0u);
}
void line_light_at(uint2 id, uint asked, uint many) {
    const int2 pixel = int2(id);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    float4 light = float4(0.0f, 0.0f, 0.0f, kNoOccluder), shine = light, fine = light;
    uint2 pick = uint2(kLineNone, kLineNone);
    [branch] if (guide.a != 0.0f) {
        const float4 material = g_material.Load(int3(pixel, 0));
        const uint item = g_item_map.Load(int3(pixel, 0)).x;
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
        const uint seed = id.x + id.y * 8192u + g_more.y * 9781u;
        [branch] if ((asked & 1u) != 0u) {
            light = lines_light(pixel, on);
            uint shown_ = kLineNone;
            [branch] if (on.wide && line_mirrors(material)) {
                float u = rt_unit(rt_hash(seed + 4099u));
                shine = lines_shine(pixel, on, false, dot(light.rgb, kLuminance), u, shown_);
                shine.rgb = rt_radiance(shine.rgb * on.mirrored, 32.0f) / on.mirrored;
            }
            const float body = dot(light.rgb, kLuminance) * on.body, faces = dot(shine.rgb * on.mirrored, kLuminance);
            [branch] if (body > 0.0f && (shown_ == kLineNone || rt_unit(rt_hash(seed + 6151u)) * (body + faces) < body)) {
                pick.x = line_draw(pixel, many, on, rt_hash(seed + 12289u));
            }
            if (pick.x == kLineNone && shown_ != kLineNone) {
                pick.x = line_shade(shown_, on.s.at, on.s.smooth_, rt_hash(seed + 24593u));
            }
        }
        // (By what the lines lay on its patch: the pixel's own may be another frame's to work out.)
        [branch] if ((asked & 2u) != 0u && line_sharp(material, item)) {
            float u = rt_sample(id, g_more.y, kSampleLightDisc | kSampleSecond).x;
            fine = lines_shine(pixel, on, true, line_unpack(line_word(pixel, patch_at(pixel) + 2u)).w, u, pick.y);
            fine.rgb = rt_radiance(fine.rgb * on.mirrored, 32.0f) / on.mirrored;
        }
    }
    if ((asked & 1u) != 0u) {
        g_light[id] = rt_finite(light);
        g_shine[id] = rt_finite(shine);
    }
    g_pick[id] = uint4(pick, line_pack(rt_finite(fine)));
}

// A tile without a segment is left as it lies: the lamps' pass takes nothing from one.
// On the checkerboard a group has 16 x 8 pixels: two patches' (rt_lines.hlsl). Its threads look which are asked for and share those out, one patch's after the
// other's, so none waits on a pixel that has nothing to do and those side by side take the same segments.
groupshared uint s_asked[128], s_many[2];
[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID, uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    const bool half_ = g_pass.y != 0u;
    const uint2 corner = group.xy * uint2(half_ ? 16u : 8u, 8u);
    const uint many = line_word(int2(corner), kLineHead).x;
    if (flat < 2u) {
        s_many[flat] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    [branch] if (many != 0u) {
        [loop] for (uint k = 0u; k < (half_ ? 2u : 1u); ++k) {
            const uint2 at = uint2(flat & 7u, flat >> 3u) + uint2(k * 8u, 0u);
            const uint asked = line_asked(int2(corner + at));
            if (asked != 0u) {
                uint n;
                InterlockedAdd(s_many[k], 1u, n);
                s_asked[k == 0u ? n : 127u - n] = at.x | at.y << 4u | asked << 8u;
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    [loop] for (uint n = flat; n < s_many[0] + s_many[1]; n += 64u) {
        const uint at = s_asked[n < s_many[0] ? n : 127u - (n - s_many[0])];
        line_light_at(corner + uint2(at & 15u, at >> 4u & 15u), at >> 8u, many);
    }
}
