// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's water where the stage's traced rings take a body (RtWalk::refit_water, place_water): the eye's ray
// met with the rings, the whole sea's displaced surface (RtWaterScene), in place of the game's own sea draws. The game
// draws its sea as a grid about the player (OceanBowl: 25 by 25 points, 200 units apart) over a sheet of the stage
// model (CxSeaMat), each with waves of its own; named through the raster's clear-layer word, the traced sea was that
// grid near the player and the sheet past it: a square seam about Mario, two layers where they crossed, flat water past
// the grid, and water where the game's sheet runs on past the bowl.
// Only the clear layer (rt_primary_vis.hlsl, g_pass.x 1) asks, and only on a frame with rings placed (g_pass.y 1). The
// ray meets the blended mask alone, and of it the rings and the items marked kItemRinged alone (their own triangles are left to no
// ray: the rings stand under them): every other blended instance is not opaque to it (rt_walk.cpp) and culled. Nothing solid is met: the ray ends where the drawn opaque surface stands
// (water_vis_reach), past which the clear layer's later test (rt_transmit.hlsl, kClearSlack) hides the water anyway. Without an
// end every pixel of a hill, a wall or a character walked the whole sea behind it.
#ifndef NEBULA_RT_WATER_VIS_HLSLI
#define NEBULA_RT_WATER_VIS_HLSLI

static const float kWaterVisReach = 4000000.0f;  // rt_clear.hlsl kMirrorReach: the farthest sea a stage holds

// How far the eye's ray looks for a ring, `drawn_z` what stands on the pixel (its distance along the view, 0 where nothing was
// drawn: a hole in the bed, the sky): the last distance rt_transmit.hlsl shows water at, drawn_z and its slack by 1.001, and as
// much again. Along one ray both are one number: rt_eye_ray's z is -1, so a place's t is its distance along the view.
float water_vis_reach(float drawn_z) {
    return drawn_z > 0.0f ? min(drawn_z + 2.0f * max(kClearSlack * drawn_z, 1.0f), kWaterVisReach) : kWaterVisReach;
}

// The nearest ring, or bubble, along the eye's ray through `centre` (a pixel's centre): its item and its distance in
// units of the ray (rt_eye_ray: the place is the ray times it), or false where the ray meets none within `reach` and
// `items` of the frame's table. An item so marked with no ring under it is an effect's bubbles, which no raster draws as
// spheres, or a water mesh the raster draws with holes: `triangle_` names the one of its own the ray met; kItemNoTriangle for a ring.
// On a frame of halves the look begins at the lens (rt_eye_halves), and `under` says whether it came to the ring from under it.
bool water_rings_seen(float2 centre, float reach, uint items, out uint item, out uint triangle_, out float t, out bool under) {
    item = 0u;
    triangle_ = kItemNoTriangle;
    t = reach;
    under = false;
    const float from = rt_eye_halves() ? kEyeLens : 0.0f;
    if (!(reach > from)) {
        return false;
    }
    RayDesc ray;
    ray.Origin = float3(0.0f, 0.0f, 0.0f);
    ray.Direction = rt_eye_ray(g_ray, centre);
    ray.TMin = from;
    ray.TMax = reach;
    NEBULA_RAY_QUERY(RAY_FLAG_CULL_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_CULL_NON_OPAQUE, kMaskBlended, ray);
    query.Proceed();  // no candidate is left to judge: the walk ends on the nearest
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT || rt_hit_item(query.CommittedInstanceID()) >= items) {
        return false;
    }
    t = query.CommittedRayT();
    item = rt_hit_item(query.CommittedInstanceID());
    // No ring's: a bubble, or a water mesh whose own draw leaves holes in it (rt_walk.h rt_holed_flags).
    const uint ring = rt_item_ring(g_at.x + item * kItemBytes);
    if (ring == 0u) {
        triangle_ = rt_hit_triangle(query.CommittedInstanceIndex(), query.CommittedPrimitiveIndex());
    } else {
        // (A ring is placed with the turn that makes its front the side its corners go round clockwise on: Beach Bowl's, wound down into the
        // water, shows its front from over it.)
        under = query.CommittedTriangleFrontFace() != ring_wound_under(ring);
    }
    return true;
}

// The nearest ring of the sea from `origin` along `way`, no farther than `to`: how far, and whether the look came to it from under it. The two short
// looks of a frame of halves, below.
bool water_ring_near(float3 origin, float3 way, float to, uint items, out float t, out bool under) {
    t = to;
    under = false;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = way;
    ray.TMin = 0.0f;
    ray.TMax = to;
    NEBULA_RAY_QUERY(RAY_FLAG_CULL_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_CULL_NON_OPAQUE, kMaskBlended, ray);
    query.Proceed();
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT || rt_hit_item(query.CommittedInstanceID()) >= items) {
        return false;
    }
    const uint ring = rt_item_ring(g_at.x + rt_hit_item(query.CommittedInstanceID()) * kItemBytes);
    t = query.CommittedRayT();
    under = query.CommittedTriangleFrontFace() != ring_wound_under(ring);
    return ring != 0u;
}
// Whether the eye is under the sea as it is drawn, on a frame of halves: by a look straight up through it, from kEyeLook under the eye to as far over it.
// rt_glue.cpp's own figure (g_eye_sea.w) has the swell and not the wind's waves, which stand some units off it; it stands where the look meets none.
static const float kEyeLook = 40.0f;  // rt_walk.h kRtEyeLens and kRtEyeWaves
bool water_eye_under(uint items) {
    float t;
    bool under;
    return water_ring_near(-kEyeLook * g_eye_sea.xyz, g_eye_sea.xyz, 2.0f * kEyeLook, items, t, under) ? t > kEyeLook : g_eye_sea.w < 0.0f;
}
// The side the look through `centre` begins on, on a frame of halves, where it meets no water from the lens on: the eye's (`eye_under`), or the other
// where it goes through the sea on its way to the lens. By no plane laid through the sea at the eye: a wave's face is tilted, a ball of water (Bonefin)
// is round and a channel ends at its bank, and between the plane and the water the sky or a cave's wall stood in a flat strip of the wrong side.
bool water_begins_under(float2 centre, uint items, bool eye_under) {
    float t;
    bool under;
    return water_ring_near(float3(0.0f, 0.0f, 0.0f), rt_eye_ray(g_ray, centre), kEyeLens, items, t, under) ? !under : eye_under;
}

// The same for water drawn as a level sheet (rt_eye_sheet): how far the eye stands over it, under 0 beneath it, by that look; kNoSheet: none is met.
// Not by the game's height of the water: Deep Dark's sheet lies 2 units under that, and in between the sky and the walls were drawn as under water,
// turquoise from edge to edge.
static const float kNoSheet = 3.0e38f;
float water_sheet_over(uint items) {
    RayDesc ray;
    ray.Origin = -kEyeLook * g_eye_sea.xyz;
    ray.Direction = g_eye_sea.xyz;
    ray.TMin = 0.0f;
    ray.TMax = 2.0f * kEyeLook;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskWater, ray);
    float over = kNoSheet;
    while (query.Proceed()) {
        const float here = kEyeLook - query.CandidateTriangleRayT();
        over = rt_hit_item(query.CandidateInstanceID()) < items && abs(here) < abs(over) ? here : over;
    }
    return over;
}
// Which side of it the look through `centre` begins on: the lens's; with none met the eye's, by the game's height.
bool water_sheet_begins_under(float2 centre, float sheet_over) {
    return (sheet_over < kNoSheet ? sheet_over + kEyeLens * dot(g_eye_sea.xyz, rt_eye_ray(g_ray, centre)) : g_eye_sea.w) < 0.0f;
}

// How far along the eye's ray through `centre` the plane of item `item`'s triangle `triangle_` lies (rt_eye_ray's units),
// or the reach where the triangle cannot be read: which of a drawn clear surface and the rings is nearer.
float water_vis_drawn_t(float2 centre, uint item, uint triangle_) {
    const uint at = g_at.x + item * kItemBytes;
    float3 place[3];
    if (!triangle_corners_eye(RT_WIDE(g_items, at), RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), triangle_, place)) {
        return kWaterVisReach;
    }
    const float3 across = cross(place[1] - place[0], place[2] - place[0]);
    const float3 ray = rt_eye_ray(g_ray, centre);
    const float facing = dot(ray, across);
    const float t = abs(facing) > 1e-20f ? dot(place[0], across) / facing : -1.0f;
    return t > 0.0f ? t : kWaterVisReach;
}

#endif
