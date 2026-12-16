// SPDX-License-Identifier: GPL-3.0-only
// The local lights pass: every emitter (the game's point lights, glowing meshes, each particle of a glowing effect) at
// each pixel's surface, by spatiotemporal reservoir resampling (ReSTIR DI: Bitterli et al. 2020; resampled importance
// sampling: Talbot et al. 2005). A pixel keeps ONE light, chosen in proportion to what each would add here unshadowed,
// out of:
//   this frame's candidates: up to eight of the tile's lights; past eight, the tile's four strongest (the host puts
//   them first in its list) each for certain, and four of the rest, one from each equal run;
//   the reservoirs of the frame before at the pixel's own point (found by its motion) and at two points near it, where
//   the surface there is the pixel's own kind (in its plane, facing its way): each stands for all the candidates it
//   was itself chosen among, so a pixel sees what hundreds of tries would find.
// ONE ray then asks whether the kept light reaches the surface (aimed at a point of its disc where the source is large,
// so a lamp's shadow is as soft as the lamp is wide), and what is written is its light times its weight: the reuse is
// pairwise MIS (Bitterli 2022; Wyman et al. 2023): this frame's candidates the canonical reservoir, each of the frame
// before's paired with it by the balance heuristic over confidence times target, the pairs weighed 1/k, so no light's
// edge darkens and a light that moved in is not counted against. On average the sum of every light with its
// shadow, at a cost that does not grow with the lights. A light found in shadow is kept with no weight, so it is not
// handed on. The filter after the pass (rt_lights_time, rt_lights_space) takes what noise is left. Not on itself.
// The kept light also gives its highlight on every lit surface (the shared model's GGX lobe; widened by the source's
// size as it is seen, Karis 2013), by the same weight: LightsSpec, which the reflection's raw image takes, over the
// pixel's specular albedo, before its filter.
// The second layer (g_pass.x 1: the nearest blended surface a pixel) is done the same way, with its own reservoirs; its
// filter is the lights' time pass and one step over space.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"  // mirror_material: the pixel's material on the shared model

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_reservoirs_before : register(t12);  // the frame before's
Texture2D<float4> g_guide_before : register(t13);       // and its guide: what surface each of those pixels was
Texture2D<float4> g_material : register(t14);           // S.material: r roughness, g metal, b class and flags
Texture2D<float4> g_base : register(t15);               // S.base: a metal's F0 colour
// The opaque layer: red, green, blue in r, b, a (the channels the filter averages); the second layer: rgb as the
// programs read them.
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lights : register(u0);
// The pixel's reservoir: r, g the kept light's number in this frame's list, from 1, in two parts (each whole in a half
// float; 0: none); b its weight (what its unshadowed light is multiplied by; 0 where it was found in shadow); a how
// many candidates stand behind it (no more than 20).
RT_FORMAT(rgba16f) RWTexture2D<float4> g_reservoirs : register(u1);
// The kept light's highlight, rgb.
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lights_spec : register(u2);

// The candidates a reservoir carries at most, at 60 frames a second (times rt_history_scale).
static const float kMostLightM = 20.0f;

// One pixel's lamps (main).
void lights_at(uint3 id) {
    uint width, height;
    g_lights.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const bool second = rt_second_layer();
    if (second && g_item_map.Load(int3(pixel, 0)).x == 0u) {
        return;
    }
    g_reservoirs[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);  // none, until the lights say otherwise
    g_lights_spec[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const uint level = rt_part(kPartLights);  // off: none; low: four candidates, the frame before's alone
    if (level == 0u) {
        g_lights[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    // Low (R-2): a checkerboard of rays on the opaque layer, the other half each frame. A pixel left out carries the frame
    // before's reservoir at its point, its light renumbered into this frame's list, and marks its share (g -1): the
    // lights' time pass takes its left or right neighbour's, whichever lies nearer its depth.
    if (level == 1u && !second && ((id.x + id.y + g_more.y) & 1u) != 0u) {
        if (rt_history()) {
            const float4 motion = g_motion.Load(int3(pixel, 0));
            uint wide, high;
            g_reservoirs_before.GetDimensions(wide, high);
            const int2 from = int2(floor(float2(id.xy) + 0.5f + motion.xy));
            if (motion.z > 1.0f && from.x >= 0 && from.y >= 0 && from.x < int(wide) && from.y < int(high)) {
                const float4 theirs = g_reservoirs_before.Load(int3(from, 0));
                const uint was_index = uint(theirs.r) + uint(theirs.g) * 1024u;
                if (was_index != 0u && was_index <= g_kept.y) {
                    const uint index = g_drops.Load(g_kept.x + (was_index - 1u) * 4u);
                    if (index < g_glow.w) {
                        g_reservoirs[id.xy] = rt_finite(float4(float((index + 1u) & 1023u), float((index + 1u) >> 10u), theirs.b, theirs.a));
                    }
                }
            }
        }
        g_lights[id.xy] = float4(0.0f, -1.0f, 0.0f, 0.0f);
        return;
    }
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const uint2 tile = id.xy / max(g_grid.z, 1u);
    float3 added = float3(0.0f, 0.0f, 0.0f);
    // A tile no light reaches (the host bins each light into every tile its reach covers) keeps no reservoir: nothing
    // the frame before kept could light it, and a reservoir with candidates but no light would only stand in Z below.
    const uint2 run = guide.a != 0.0f && g_glow.w != 0u && tile.x < g_grid.x && tile.y < g_grid.y
                          ? g_tiles.Load2(g_glow.y + (tile.y * g_grid.x + tile.x) * 8u)
                          : uint2(0u, 0u);
    if (run.y != 0u) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), motion.w);
        const uint lights = run.y;
        // Not on itself: a light adds nothing to its own body, the parts of its model that glow this frame (item word 14
        // bit 25); the model's other parts take its light. A pixel whose item is not known keeps its slot's rule.
        const uint here = g_item_map.Load(int3(pixel, 0)).x;
        // Its other parts are lit by those lamps but one inside its body (a being's own glow: kSelfOnlyOwnBody).
        const uint self = here == 0u || (g_items.Load(g_at.x + (here - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? s.slot
                                                                                                                   : s.slot | kSelfOnlyOwnBody;
        float4 place;
        uint slot;
        {
            uint seed = rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 4099u);
            float sum = 0.0f;      // of the weights: what each would add here, over its chance of being tried
            float counted = 0.0f;  // the candidates behind what is combined
            uint kept = 0xFFFFFFFFu, kept_slot = 0u;
            float3 kept_light = float3(0.0f, 0.0f, 0.0f);
            float kept_target = 0.0f;
            float4 kept_at = float4(0.0f, 0.0f, 0.0f, 0.0f);
            // This frame's candidates.
            const uint tries = min(lights, level >= 2u ? (rt_part_ultra(kPartLights) ? 16u : 8u) : 4u);
            const uint strong = lights > tries ? tries / 2u : 0u;  // the list's first, the tile's strongest: each for certain
            const float each = float(lights - strong) / float(max(tries - strong, 1u));  // what one of the others stands for
            const float tried = rt_sample(id.xy, g_more.y, kSampleLightTry).x;  // where in its run each candidate is
            for (uint k = 0u; k < tries; ++k) {
                seed = rt_hash(seed + k * 7919u + 1u);
                uint in_list = k;
                float stands = 1.0f;
                if (k >= strong) {
                    const float inside = lights <= tries ? 0.0f : frac(tried + float(k) * 0.618034f);
                    in_list = strong + min(uint((float(k - strong) + inside) * each), lights - strong - 1u);
                    stands = each;
                }
                const uint index = g_tiles.Load(g_glow.z + (run.x + in_list) * 4u);
                const float3 light = emitter_light(g_glow.x + index * 48u, s.at, s.smooth_, self, place, slot);
                const float mine = dot(light, kLuminance);
                if (!(mine > 0.0f)) {
                    continue;
                }
                // Its weight: what it adds here by how many of the list it stands for, as a share of the candidates.
                const float w = mine * stands * float(tries);
                sum += w;
                seed = rt_hash(seed);
                if (rt_unit(seed) * sum < w) {
                    kept = index;
                    kept_light = light;
                    kept_target = mine;
                    kept_at = place;
                    kept_slot = slot;
                }
            }
            counted = float(tries);
            // The canonical reservoir: this frame's candidates (RIS: its contribution weight W_c, the sum of the
            // candidates' weights over their count and its light's target here).
            const float canon_m = float(tries);
            const uint canon = kept;
            const float3 canon_light = kept_light;
            const float canon_target = kept_target;
            const float4 canon_at = kept_at;
            const uint canon_slot = kept_slot;
            const float canon_w = canon != 0xFFFFFFFFu && kept_target > 0.0f ? sum / (canon_m * kept_target) : 0.0f;
            // The frame before's reservoirs at the pixel's point and near it, where the surface there is the pixel's own
            // kind: each its light (this frame's number; none where it kept none, its light is gone, or it found it in
            // shadow: visibility reuse), its contribution weight, its confidence (the candidates behind it) and its
            // surface, taken into this frame's eye space (the frame before's from this one's is the camera's move:
            // its inverse is its rotation's transpose).
            uint other[3] = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
            float other_w[3] = {0.0f, 0.0f, 0.0f};
            float other_m[3] = {0.0f, 0.0f, 0.0f};
            float3 other_at[3] = {float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f)};
            float3 other_n[3] = {float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 0.0f)};
            uint others = 0u;
            if (rt_history() && motion.z > 1.0f) {
                uint wide, high;
                g_reservoirs_before.GetDimensions(wide, high);
                const float away_before = motion.z;
                const float2 was = float2(id.xy) + 0.5f + motion.xy;
                const float3 before = rt_eye_ray(g_ray_before, was) * away_before;
                const float3 facing_before = float3(dot(g_before[0].xyz, s.smooth_), dot(g_before[1].xyz, s.smooth_), dot(g_before[2].xyz, s.smooth_));
                const float3 move = float3(g_before[0].w, g_before[1].w, g_before[2].w);
                for (uint j = 0u; j < (level >= 2u ? 3u : 1u); ++j) {
                    float2 from_at = was;
                    if (j != 0u) {
                        seed = rt_hash(seed + 977u);
                        const float2 near_ = rt_sample(id.xy, g_more.y, kSampleLightNear + (j == 2u ? kSampleSecond : 0u));
                        const float turn = near_.x * 6.2831853f;
                        from_at += float2(cos(turn), sin(turn)) * (sqrt(near_.y) * 12.0f);
                    }
                    const int2 from = int2(floor(from_at));
                    if (from.x < 0 || from.y < 0 || from.x >= int(wide) || from.y >= int(high)) {
                        continue;
                    }
                    const float4 there = g_guide_before.Load(int3(from, 0));
                    if (there.a == 0.0f) {
                        continue;
                    }
                    const float3 place_before = rt_eye_ray(g_ray_before, float2(from) + 0.5f) * there.r;
                    const float3 normal_before = rt_unpack_normal(there.a);
                    if (abs(dot(facing_before, place_before - before)) > 0.02f * away_before + 2.0f ||
                        dot(facing_before, normal_before) < 0.85f) {
                        continue;
                    }
                    const float4 theirs = g_reservoirs_before.Load(int3(from, 0));
                    const float behind = min(theirs.a, kMostLightM * rt_history_scale());
                    if (!(behind > 0.0f)) {
                        continue;
                    }
                    const float3 b = place_before - move;
                    other_at[others] = g_before[0].xyz * b.x + g_before[1].xyz * b.y + g_before[2].xyz * b.z;
                    other_n[others] = normalize(g_before[0].xyz * normal_before.x + g_before[1].xyz * normal_before.y +
                                                g_before[2].xyz * normal_before.z);
                    other_m[others] = behind;
                    counted += behind;
                    const uint was_index = uint(theirs.r) + uint(theirs.g) * 1024u;
                    if (was_index != 0u && was_index <= g_kept.y && theirs.b > 0.0f) {
                        const uint index = g_drops.Load(g_kept.x + (was_index - 1u) * 4u);
                        if (index < g_glow.w) {
                            other[others] = index;
                            other_w[others] = theirs.b;
                        }
                    }
                    ++others;
                }
            }
            float weight = 0.0f;
            if (others != 0u) {
                // Pairwise MIS: the canonical reservoir and each other one weighed by the balance heuristic over
                // confidence times target (the other's target at its own surface, the light as it stood the frame
                // before: a light new this frame was none of its tries, target 0), each pair 1/k.
                const float pair = 1.0f / float(others);
                sum = 0.0f;
                kept = 0xFFFFFFFFu;
                if (canon != 0xFFFFFFFFu && canon_w > 0.0f) {
                    float m = 0.0f;
                    const float mine = canon_m * canon_target;
                    const float4 was_light = asfloat(g_drops.Load4(g_kept.x + max(g_kept.y, 1u) * 4u + canon * 16u));
                    for (uint j = 0u; j < others; ++j) {
                        float4 p_;
                        uint q_;
                        const float theirs_t = was_light.w > 0.0f
                            ? dot(emitter_light(g_glow.x + canon * 48u, other_at[j], other_n[j], self, p_, q_), kLuminance) : 0.0f;
                        m += mine / max(mine + other_m[j] * theirs_t, 1e-20f);
                    }
                    const float w = pair * m * canon_target * canon_w;
                    sum += w;
                    kept = canon;
                    kept_light = canon_light;
                    kept_target = canon_target;
                    kept_at = canon_at;
                    kept_slot = canon_slot;
                }
                for (uint j = 0u; j < others; ++j) {
                    if (other[j] == 0xFFFFFFFFu) {
                        continue;
                    }
                    const uint index = other[j];
                    const float3 light = emitter_light(g_glow.x + index * 48u, s.at, s.smooth_, self, place, slot);
                    const float mine_t = dot(light, kLuminance);
                    if (!(mine_t > 0.0f)) {
                        continue;
                    }
                    float4 p_;
                    uint q_;
                    const float theirs_t = dot(emitter_light(g_glow.x + index * 48u, other_at[j], other_n[j], self, p_, q_), kLuminance);
                    const float theirs = other_m[j] * theirs_t;
                    const float m = theirs / max(theirs + canon_m * mine_t, 1e-20f);
                    const float w = pair * m * mine_t * other_w[j];
                    if (!(w > 0.0f)) {
                        continue;
                    }
                    sum += w;
                    seed = rt_hash(seed);
                    if (rt_unit(seed) * sum < w) {
                        kept = index;
                        kept_light = light;
                        kept_target = mine_t;
                        kept_at = place;
                        kept_slot = slot;
                    }
                }
            }
            if (kept != 0xFFFFFFFFu) {
                weight = others != 0u ? min(sum / max(kept_target, 1e-20f), 60000.0f) : min(canon_w, 60000.0f);
                // Its shadow: one ray, stopping short of the source's own body. A source over 50 units across is aimed
                // at a point of its disc as the surface sees it, so its shadow is as soft as it is wide.
                float3 aim = kept_at.xyz;
                const float3 off = s.at - kept_at.xyz;
                if (kept_at.w > 50.0f && dot(off, off) > 1.0f) {  // (a surface at the centre: no disc to turn)
                    const float3 axis = off * rsqrt(dot(off, off));
                    const float3 side = normalize(abs(axis.y) < 0.9f ? cross(axis, float3(0.0f, 1.0f, 0.0f)) : cross(axis, float3(1.0f, 0.0f, 0.0f)));
                    const float3 up_ = cross(axis, side);
                    const float2 u = rt_sample(id.xy, g_more.y, kSampleLightDisc);
                    const float turn = u.y * 6.2831853f;
                    aim += (side * cos(turn) + up_ * sin(turn)) * (sqrt(u.x) * kept_at.w);
                }
                const float3 to = aim - s.at;
                const float far_ = length(to);
                const float short_of = rt_short_of_light(s.origin, to / max(far_, 1e-3f), far_, kept_at);
                // Cutouts too: a railing, a card, leaves cast the lamp's shadow, their holes not.
                // The light's own body (its model's glowing parts) is passed over, the model's other parts shadow beyond
                // the light's radius (inside it they are the source itself).
                if (short_of > 1.0f &&
                    blocked_but(s.origin, to / max(far_, 1e-3f), short_of, kMaskSolid | kMaskCutout | kMaskShadowOnly, kept_slot, true,
                                kept_at)) {
                    weight = 0.0f;
                }
                // The camera under water (g_more.z bit 12): what it sees lies in the water, and a lamp's light reaches it
                // through as much water as the way from the lamp (rt_water_absorb, as the sun's rays under water take).
                if ((g_more.z & 4096u) != 0u) {
                    kept_light *= rt_water_absorb(far_);
                }
                // Far over what a picture shows is cut: the filter's moments stay finite.
                added = min(kept_light * weight, float3(32.0f, 32.0f, 32.0f));
                // Its highlight: the kept light's GGX lobe on the pixel's material (rt_mirror.hlsli mirror_material, the
                // shared model's shade_highlight: every lit class has its lobe at its roughness, F0 0.04 for a plain
                // dielectric), by the same weight; the lobe widened by the source's size as it is seen (Karis 2013).
                // The light on a face square to it is kept_light over its facing. A glowing mesh (RtEmitter kind 1: a
                // rail, a fence) a mirror's ray meets and shows sharp on a smooth surface; on a rough one that ray seldom
                // finds a thin lamp, so the light's sample carries it, from none at roughness 0.05 to all at 0.2.
                const float4 material = g_material.Load(int3(pixel, 0));
                const uint bits = uint(material.b * 255.0f + 0.5f);
                const bool mesh_lamp = kept < g_glow.w && g_drops.Load(g_glow.x + kept * 48u + 36u) == 1u;
                const float lamp_share = mesh_lamp ? smoothstep(0.05f, 0.2f, material.r) : 1.0f;
                const float3 l = (kept_at.xyz - s.at) / max(length(kept_at.xyz - s.at), 1e-3f);
                const float facing_l = dot(s.smooth_, l);
                // From Medium up: by High alone a Medium picture's lamps lit the floor but left no highlight on it.
                if (weight > 0.0f && level >= 2u && lamp_share > 0.0f && mirror_lit(bits) && facing_l > 1e-3f) {
                    const uint item_ = g_item_map.Load(int3(pixel, 0)).x;
                    const uint word = item_ != 0u ? g_items.Load(g_at.x + (item_ - 1u) * kItemBytes + 60u) : 0u;
                    const ShadeMaterial m = mirror_material(bits, material.r, material.g, g_base.Load(int3(pixel, 0)).rgb, word);
                    const float3 v = -normalize(s.at);
                    const ShadeLobes lobes = shade_lobes(m, max(dot(s.smooth_, v), kShadeNvLeast));
                    const float3 spec = shade_highlight(m, lobes, s.smooth_, v, l, kept_at.w / max(far_, 1e-3f)) *
                                        (kept_light / facing_l) * (weight * lamp_share);
                    g_lights_spec[id.xy] = rt_finite(float4(min(spec, float3(32.0f, 32.0f, 32.0f)), 0.0f));
                }
            }
            g_reservoirs[id.xy] = rt_finite(float4(float((kept + 1u) & 1023u), float((kept + 1u) >> 10u), weight, min(counted, kMostLightM * rt_history_scale())));
        }
    }
    g_lights[id.xy] = rt_finite(float4(added.r, 0.0f, added.g, added.b));
}

// Low's checkerboard (R-2, lights_at) on the opaque layer: a thread a pair of pixels side by side in a row, the board's
// two colours (one traced, one that carries its reservoir from the frame before), on a grid half the width (the walk's
// dispatch), so every wave traces whole; a thread a pixel left half of each wave's lanes waiting on the others' rays.
// Every other level, and the second layer, a thread a pixel. (One call of lights_at either way: the pass's code once.)
[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID) {
    const bool pairs = rt_part(kPartLights) == 1u && !rt_second_layer();
    [loop] for (uint k = 0u; k < (pairs ? 2u : 1u); ++k) {
        lights_at(pairs ? uint3(thread.x * 2u + k, thread.y, thread.z) : thread);
    }
}
