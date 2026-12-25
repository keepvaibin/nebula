// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the glowing lines show at each pixel, unshadowed: their highlight in its wide lobe and in its sharp one (rt_strand_shine.hlsli), each this frame's own, all of
// it, summed in closed form. A highlight takes of each line its patch lists the joints of its tree that this pixel needs, those its lobe is narrow against as
// pieces and the rest as few long ones. And the segment its one shadow ray goes to: the one the light asked for (rt_line_light.hlsl), or a highlight's.
// The two are passes of their own: as one, NVIDIA's Direct3D 12 driver (621.47) never came back from it at some pictures of Dreadnought.
#include "rt_line_group.hlsli"

Texture2D<float4> g_base : register(t12);
Texture2D<uint2> g_try : register(t14);  // rt_line_light.hlsl's
RT_FORMAT(rgba16f) RWTexture2D<float4> g_shine : register(u0);  // rgb their highlight in the wide lobe, over what the surface mirrors; a how far off
// x the segment to ask, from bit 16 its line; y the line the sharp highlight shows (kLineNone: none); zw that highlight as g_shine has the wide one, in halves
RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_pick : register(u1);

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
// All that is asked of a pixel. `quarter` of the group.
void line_pixel(int2 pixel, float4 guide, float4 material, uint quarter, uint asked, uint2 many) {
    line_eye(material);
    const uint item = g_item_map.Load(int3(pixel, 0)).x, seed = line_seed(pixel);
    const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), 0.0f);
    const LineOn on = line_on(s, item, quarter, many);
    const PbrSurface made = mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb);
    const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
    const PbrLook shown = mirror_look(item, made, -dot(dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal, look), 0.0f, kRtFlat);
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
        const uint2 tried = g_try.Load(int3(pixel, 0));
        pick = tried.x;
        // By what the lines lay and show there.
        const float bodies = asfloat(tried.y) * body, faces = dot(shine.rgb * mirrored, kLuminance);
        [branch] if (wide_line != kLineNone && faces > 0.0f && (pick == kLineNone || rt_unit(rt_hash(seed + 6151u)) * (bodies + faces) >= bodies)) {
            const uint named = line_shaded(on, wide_line, rt_hash(seed + 24593u));
            pick = named != kLineNone ? named : pick;
        }
        g_shine[pixel] = line_kept(shine, mirrored);
    }
    g_pick[pixel] = uint4(pick, sharp_line, line_pack(line_kept(sharp, mirrored)));
}

// A tile without a segment is left as it lies: the lamps' pass takes nothing from one.
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    uint2 corner, many;
    const uint all_ = line_gather(group.xy, flat, kLineAskLight | kLineAskSharp, corner, many);
    LineTurn turn = line_turn();
    [loop] for (uint k = flat; k < all_; k += kLineThreads) {
        const uint at = line_nth(turn, k);
        const int2 pixel = int2(line_place(corner, turn.quarter, at & 63u));
        const float4 guide = g_guide.Load(int3(pixel, 0)), material = g_material.Load(int3(pixel, 0));
        [branch] if (guide.a != 0.0f && !rt_takes_none(material.b)) {  // (nothing takes from the sky, nor from what shows itself: rt_lines.hlsl leaves both out of a patch)
            line_pixel(pixel, guide, material, turn.quarter, at >> 6u, many);
        }
    }
}
