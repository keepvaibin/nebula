// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sun pass: how much of the stage's one shadow sun reaches each pixel's surface. One ray a pixel
// toward a point of the sun's disc, from a place within the pixel (both by rt_sample: another each frame, so the
// average over time holds the share of the disc and of the pixel a hard edge covers). Writes V raw:
//   rgb  1 where the ray reaches the sun, 0 where something solid stands on it, else what the blended things on it
//        let through (let_through: a red crystal's shadow is red);
//   a    how far along the ray the nearest such thing stood, in units (kNoOccluder: nothing): the sun filter's blur
//        follows the penumbra's true width by it (rt_sun_time, rt_sun_blur).
// A surface turned from the sun takes none of its key whatever V is (but where light wanders inside it, whose shade's
// edge takes some: kPbrWrapMost past it, the ray asked as on the lit side): no ray, V = 1 and no occluder, so the filter
// draws no edge there; the light pass puts the facing in (rt_apply.hlsl).
// Pass constants: g_pass.w 1: the walk before's average and guide are this filter's own (t13, t14: sun_before); g_pass.y the clear
// layer's checkerboard (rt_checker.hlsli), 0 on the opaque layer.
#include "rt_common.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_sheets.hlsli"
#include "rt_history.hlsli"
#include "rt_checker.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_average_before : register(t13);  // the walk before's V over time (rt_sun_time.hlsl g_out: a 0 no sample)
Texture2D<float4> g_guide_before : register(t14);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_sun_raw : register(u0);
// The farthest caster's distance written: the largest half float under kNoOccluder (kNoOccluder - 1 rounds up to
// kNoOccluder in this image, and a caster past 65488 units then gave the blur no distance: rt_sun_time).
static const float kFarthestOccluder = 65472.0f;

// A place within the pixel keeps this much of its triangle's least weight (rt_on_triangle): clear of its edges.
static const float kWithinEdge = 0.02f;

// A V's one number, as the filter's (rt_sun_time.hlsl).
float sun_mean(float3 v) { return dot(v, (1.0f / 3.0f).xxx); }
// The pixel's V in the average of the walk before, or under 0 where it has none of its own: the clear layer, a reference, raw signals. The
// place read is rt_sun_time.hlsl was_at's, which counts the rays by the same rule (rt_toss_twice).
float sun_before(int2 px, float4 guide, int2 size) {
    if (g_pass.w == 0u || (g_more.z & 2048u) != 0u || !rt_history()) {
        return -1.0f;
    }
    const float4 motion = g_motion.Load(int3(px, 0));
    const int2 from = int2(floor(float2(px) + motion.xy + 0.5f));
    if (motion.z <= 0.0f || any(from < 0) || any(from >= size) ||
        !rt_same_surface_before(guide, g_guide_before.Load(int3(from, 0)), motion.z)) {
        return -1.0f;
    }
    const float4 was = g_average_before.Load(int3(from, 0));
    return was.a > 0.0f ? sun_mean(was.rgb) : -1.0f;
}

// What the sun is asked of a pixel's surface, and the way to it.
struct SunAsk {
    bool asked;     // a ray is worth it: lit, or the edge of the shade on a body light wanders in
    bool edge;      // that edge
    float wander;   // how far light wanders in it there, units
    bool thin;      // a sheet drawn from both sides
    bool on_water;  // water's surface on the second layer
    uint item;
    float3 way;     // toward the sun's middle (a wide body's: rt_sun_about)
    float3 face;    // the normal it is asked by
    float turned;   // its cosine to the surface the light falls on
    float through;  // a crown of leaves, a cloud: lit from its far side too
};
SunAsk sun_ask(int2 pixel, float4 guide, RtSurface s) {
    SunAsk a;
    const uint flags = uint(g_material.Load(int3(pixel, 0)).b * 255.0f + 0.5f);
    a.thin = (flags & kSurfaceTwoSided) != 0u;
    // A crown of leaves or a cloud (item word 14 bits 26-31) is lit from its far side too.
    a.item = g_item_map.Load(int3(pixel, 0)).x;
    const uint own_item = a.item;
    // Water's surface on the second layer: the light its body takes in, by the surface itself, not by a ripple's tilt
    // (the waves' slopes are the mirror's; by them the body's light went dark and bright pixel by pixel).
    const uint own_class = rt_second_layer() && own_item != 0u ? g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 44u) & 255u : 0u;
    a.on_water = own_class == kClassWater;
    // A fall's sheet the same, by its smooth shape (the guide's vertex normal), not its coarse facets: by its ribs' tilt
    // the sun went in and out pixel by pixel down the sheet, and by its facets each lip facet lit or dark on its own.
    const bool on_fall = own_class == kClassWaterFoam;
    // A sheet drawn from both sides (a leaf) is lit from either; its ray leaves from the side the sun is on. So is
    // water: its body takes the sun in whichever way its surface faces (the far side of a sphere of water lets it in).
    const float3 body_n = on_fall ? rt_unpack_normal(guide.a) : a.on_water ? s.normal : s.smooth_;
    a.face = body_n;
    a.way = rt_sun_about(body_n);
    a.turned = dot(body_n, a.way);
    a.through = own_item != 0u ? float(g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 56u) >> 26u) / 63.0f : 0.0f;
    const float facing = a.thin || a.through > 0.0f || a.on_water || on_fall ? abs(a.turned) : a.turned;
    a.edge = false;
    a.wander = 0.0f;
    [branch] if (facing <= 0.0f && facing > -kPbrWrapMost && own_item != 0u) {
        const uint named = g_items.Load(g_at.x + (own_item - 1u) * kItemBytes + 72u);
        const uint scatter = (named & kRtRecordFlag) != 0u ? g_items.Load((named & ~kRtRecordFlag) * 64u + kRtRecordScatter) : 0u;
        a.edge = rt_record_scatters(scatter);
        a.wander = rt_record_wander(scatter);
    }
    a.asked = facing > 0.0f || a.edge;
    return a;
}

// One ray of the pixel's to a point of the sun's disc: V's colour, and the way to the nearest thing on it (kNoOccluder: none). Ultra's
// second goes to another point of the disc, its blended things' tint and its distance its own.
float4 sun_ray(int2 pixel, bool second) {
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), g_motion.Load(int3(pixel, 0)).w);
    const SunAsk a = sun_ask(pixel, guide, s);
    const float2 centre = float2(pixel) + 0.5f;
    float4 v = float4(1.0f, 1.0f, 1.0f, kNoOccluder);
    const float2 u = rt_sample(uint2(pixel), g_more.y, kSampleSun | (second ? kSampleSecond : 0u));
    const float3 toward = rt_body_wide(g_sun.w) ? rt_sun_ray_about(a.face, u) : within(a.way, g_sun.w, u);
    // From a place within the pixel: where the eye's ray through that place meets the surface's own plane, no
    // farther than the pixel's width at this distance, and on the pixel's own triangle (rt_on_triangle): half as far
    // where the whole way leaves it, none where that does too. Off a strip narrower than a pixel the ray started in
    // the air beside it and met the strip's own edge, or the ground under it: dots of shadow along the strip.
    float3 within_pixel = float3(0.0f, 0.0f, 0.0f);
    {
        const float3 seen_by = rt_eye_ray(g_ray, centre + rt_sample(uint2(pixel), g_more.y, kSampleSunPixel) - 0.5f);
        const float slant = dot(s.normal, seen_by);
        if (abs(slant) > 1e-4f && a.item != 0u) {
            const float3 moved = seen_by * (dot(s.normal, s.at) / slant) - s.at;
            const float most = abs(g_ray.x) * s.away;
            const float size = length(moved);
            const float3 step_ = size > most ? moved * (most / size) : moved;
            const uint own_triangle = g_item_map.Load(int3(pixel, 0)).y;
            within_pixel = rt_step_on_triangle(a.item - 1u, own_triangle, s.at, step_, kWithinEdge) * step_;
        }
    }
    // Past the edge of the shade (`edge`) from outside the body, over its round (rt_wander_lift), and by a lit place's rule from there.
    // From inside it, past every inner wall, the ray of a leg under an open shell went out through the shell and answered lit beside
    // places whose own rays meet that shell: a brown mottle the filter laid on them (the walking Koopa's).
    const float3 from_surface = (a.edge ? s.origin + rt_wander_lift(s.smooth_, a.way, -a.turned, a.wander)
                                 : a.turned >= 0.0f ? rt_origin_toward(s, a.way) : s.at - s.normal * s.skin) + within_pixel;
    // A two-sided cutout's ray starts kCardClear out; distances stay counted from the surface.
    const uint card_item = a.thin ? a.item : 0u;
    const float clear = card_item != 0u && (g_items.Load(g_at.x + (card_item - 1u) * kItemBytes + 4u) & kItemAlphaTested) != 0u
                            ? kCardClear : 0.0f;
    const float3 from = from_surface + toward * clear;
    // Every surface, lit or painted, is shadowed by everything solid, a glowing body too: its own lamp's rays pass
    // it, never the sun's (the Launch Star's shadow on Skull Shark's pod, RTAAA-013).
    // A billboard's own sun card is no shadow on it; a card's or a crown's own clump none either.
    // The nearest caster, not the first the walk meets: the blur's width is 2 tan x its distance, and a first hit
    // is any layer of a crown, often the farthest (no ACCEPT_FIRST_HIT for the distance: the nearest caster sets the penumbra; B3).
    const bool clump = a.through > 0.0f || clear > 0.0f;
    // A character's ray passes over its own body at its start (rt_common.hlsli g_ray_own_slot).
    const uint own_at = g_at.x + (a.item - 1u) * kItemBytes;
    g_ray_own_slot = a.item != 0u && (g_items.Load(own_at + 4u) & kItemSetCharacter) != 0u ? g_items.Load(own_at) : 0xFFFFFFFFu;
    g_ray_own_reach = kCharacterSkin;
    uint met;
    const float occluder = occluder_at_but(from, toward, 200000.0f,
                                           kMaskSolid | kMaskCutout | kMaskShadowOnly | kMaskGlow, false,
                                           a.item != 0u ? (a.item - 1u) | (clump ? kOwnWhole : 0u) : 0xFFFFFFFFu, met);
    const float share = occluder >= 0.0f && a.thin && a.item != 0u
                            ? through_sheets(from, toward, occluder, met, (a.item - 1u) | (clump ? kOwnWhole : 0u)) : 0.0f;
    g_ray_own_slot = 0xFFFFFFFFu;
    if (occluder >= 0.0f) {
        v = float4(share, share, share, min(occluder + clear, kFarthestOccluder));
        if (!second) {
            InterlockedAdd(g_counters[18], 1u);
            rt_count_occluder(a.on_water, met);
        }
    } else {
        float first;
        float3 tint = float3(1.0f, 1.0f, 1.0f);  // below high, blended things cast no shadow
        first = -1.0f;
        // Ultra, or the eye under water at any level: its beds take the sun through the waves overhead, their
        // caustics (caustic_there) with it (RTAAA-029: Beach Bowl's sand under water with none on High).
        if (rt_part(kPartSun) >= 3u || (g_more.z & 4096u) != 0u) {
            g_sun_even = true;  // the lines of the waves are laid on after the filters (rt_apply.hlsl sun_lines)
            tint = let_through_from(from, toward, 200000.0f, a.on_water, first);
        }
        const bool dimmed = first >= 0.0f && dot(tint, float3(0.2126f, 0.7152f, 0.0722f)) < 0.05f;
        if (first >= 0.0f) {
            v = float4(tint, min(first + clear, kFarthestOccluder));
        }
        if (!second) {
            rt_count_occluder(a.on_water, dimmed ? kOccluderBlended : kOccluderReached);
        }
    }
    return v;
}

// The pixels of a group in a list of rays (as rt_reflect.hlsl's): each of 16 x 16 threads names the rays its pixel takes, then the
// threads trace the list, so a wave's lanes do not wait on one pixel's second ray, nor on the sky and the faces turned away.
// Two turns of it. First every second pixel (the opaque layer's by the frame, the clear layer's those its passes show this frame:
// rt_checker.hlsli), and each one whose history finds rays that part, at once with both of Ultra's. Then the others: one whose pixels
// left, right, over and under it lie on its surface and all found the same, which is what its own history holds, takes their answer;
// any other traces its own. A penumbra, an edge and a thing thinner than a pixel differ by themselves, there or in the history.
static const uint kGroupSide = 16u, kGroupThreads = kGroupSide * kGroupSide;
static const uint kRaySecond = kGroupThreads;     // a ray: its pixel's place in the group (4 bits across, 4 down)
static const float kSunAlike = 0.02f, kSunHeld = 0.1f;  // answers that are one; and how near that one the history's lies
groupshared uint s_count;
groupshared uint s_rays[2u * kGroupThreads];
groupshared uint2 s_seen[2u * kGroupThreads];  // by ray: its V (three halves), its distance
groupshared uint s_first[kGroupThreads];       // by place: the item (from 1) of a pixel traced in the first turn; 0 none
groupshared uint s_least, s_most;              // of the first turn's V: the group's

float4 sun_unpacked(uint2 packed) {
    return f16tof32(uint4(packed.x, packed.x >> 16u, packed.y, packed.y >> 16u));
}

// What the pixels beside `place` found, where they agree (kSunAlike) and lie on `item`: their mean; else false.
bool sun_beside(uint place, uint item, out float4 v) {
    static const int2 kBeside[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    const int2 at = int2(place & 15u, place >> 4u);
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f), least = float4(1.0f, 1.0f, 1.0f, kNoOccluder), most = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float count = 0.0f;
    bool alike = true;
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const int2 q = at + kBeside[k];
        if (all(q >= 0) && all(q < int(kGroupSide))) {
            const uint other = uint(q.y) << 4u | uint(q.x);
            const float4 seen = sun_unpacked(s_seen[other]);
            alike = alike && s_first[other] == item;
            sum += seen;
            least = min(least, seen);
            most = max(most, seen);
            count += 1.0f;
        }
    }
    v = sum / count;  // (a group's corner has two of them)
    v.w = most.w >= kNoOccluder ? kNoOccluder : v.w;
    return alike && all(most.rgb - least.rgb <= kSunAlike);
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_sun_raw.GetDimensions(width, height);
    if (flat == 0u) {
        s_count = 0u;
        s_least = 255u;
        s_most = 0u;
    }
    s_first[flat] = 0u;
    GroupMemoryBarrierWithGroupSync();
    const int2 pixel = int2(id.xy);
    const bool layer_two = rt_second_layer();
    const uint item = id.x < width && id.y < height ? g_item_map.Load(int3(pixel, 0)).x : 0u;
    bool asked = false, first = false, second = false;
    float was = -1.0f;  // its V in the walk before's average
    if (id.x < width && id.y < height && (!layer_two || item != 0u)) {
        const float4 guide = g_guide.Load(int3(pixel, 0));
        const bool none = guide.a == 0.0f || (g_more.z & 1u) == 0u || rt_part(kPartSun) == 0u;
        if (layer_two) {
            const bool layer_water = (g_items.Load(g_at.x + (item - 1u) * kItemBytes + 44u) & 255u) == kClassWater;
            rt_count_occluder(layer_water, guide.a == 0.0f || (g_more.z & 1u) == 0u ? kOccluderNoSurface : kOccluderLayerTwo);
            rt_count_layer_item(layer_water, item - 1u);
        }
        float4 v = float4(1.0f, 1.0f, 1.0f, kNoOccluder);
        // (The sun's part off, where only the clear layer's pass runs: the sun unshadowed, no ray.)
        if (!none) {
            const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), g_motion.Load(int3(pixel, 0)).w);
            const SunAsk a = sun_ask(pixel, guide, s);
            InterlockedAdd(g_counters[16], 1u);
            asked = a.asked;
            if (!asked) {
                // Its V is no sample of the light beside it: told apart (kSunUnasked), or a turning body's shaded side took the 1 of the faces
                // that turned from the sun a moment before, a brown mottle down a walking Koopa's leg where the reference is black.
                if (!layer_two) {
                    v.w = kSunUnasked;
                }
                rt_count_occluder(a.on_water, kOccluderTurned);
            }
        }
        if (asked) {
            was = sun_before(pixel, guide, int2(width, height));
            // Ultra: a second ray to another point of the sun's disc where the pixel's history finds rays that part, the two averaged (half
            // the noise in a penumbra before the filters), its blended things' tint its own; the distance the nearer of the two's, a solid's
            // or a blended thing's, whichever ray met it (kNoOccluder, past every distance, where neither met a thing): by the first ray's
            // own wherever it had one, a penumbra's width depended on which of the two rays was drawn first. The clear layer keeps no
            // history: its second waits for what the group's first ones find.
            second = !layer_two && rt_part_ultra(kPartSun) && rt_toss_twice(was);
            first = layer_two ? !rt_checker_skipped(id.xy) : ((id.x + id.y + g_more.y) & 1u) == 0u || rt_toss_twice(was);
        } else {
            g_sun_raw[id.xy] = rt_finite(v);
        }
    }
    const int2 corner = int2(group.xy * kGroupSide);
    float4 taken = float4(0.0f, 0.0f, 0.0f, 0.0f);
    bool own = first;  // it traces a ray of its own; else it has `taken`
    uint begun = 0u;
    bool asks_first = first, asks_second = second;
    [loop] for (uint turn = 0u; turn < 2u; ++turn) {
        if (asks_first || asks_second) {
            uint at;
            InterlockedAdd(s_count, (asks_first ? 1u : 0u) + (asks_second ? 1u : 0u), at);
            s_rays[at] = flat | (asks_first ? 0u : kRaySecond);
            if (asks_first && asks_second) {
                s_rays[at + 1u] = flat | kRaySecond;
            }
        }
        GroupMemoryBarrierWithGroupSync();
        const uint rays = s_count;
        [loop] for (uint e = begun + flat; e < rays; e += kGroupThreads) {
            const uint ray = s_rays[e];
            const float4 seen = sun_ray(corner + int2(ray & 15u, ray >> 4u & 15u), (ray & kRaySecond) != 0u);
            s_seen[ray] = uint2(f32tof16(seen.r) | f32tof16(seen.g) << 16u, f32tof16(seen.b) | f32tof16(seen.a) << 16u);
            const uint shade = uint(255.0f * saturate(sun_mean(seen.rgb)));
            InterlockedMin(s_least, shade);
            InterlockedMax(s_most, shade);
        }
        begun = rays;
        if (first) {
            s_first[flat] = item + 1u;
        }
        GroupMemoryBarrierWithGroupSync();
        asks_first = false;
        asks_second = false;
        if (turn == 0u && asked) {
            if (!first) {
                own = !sun_beside(flat, item + 1u, taken) || (!layer_two && abs(sun_mean(taken.rgb) - was) > kSunHeld);
                asks_first = own;
            }
            if (layer_two && own && rt_part_ultra(kPartSun) && float(s_most - min(s_least, s_most)) > 255.0f * kSunAlike) {
                second = true;
                asks_second = true;
            }
        }
    }
    if (asked) {
        float4 v = own ? sun_unpacked(s_seen[flat]) : taken;
        if (second) {
            const float4 other = sun_unpacked(s_seen[flat | kRaySecond]);
            v = float4(0.5f * (v.rgb + other.rgb), min(v.w, other.w));
        }
        g_sun_raw[id.xy] = rt_finite(v);
    }
}
