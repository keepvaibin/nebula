// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's water where the stage's traced rings take a body (RtWalk::refit_water, place_water): the eye's ray
// met with the rings, the whole sea's displaced surface (RtWaterScene), in place of the game's own sea draws. The game
// draws its sea as a grid about the player (OceanBowl: 25 by 25 points, 200 units apart) over a sheet of the stage
// model (CxSeaMat), each with waves of its own; named through the raster's clear-layer word, the traced sea was that
// grid near the player and the sheet past it: a square seam about Mario, two layers where they crossed, flat water past
// the grid, and water where the game's sheet runs on past the bowl.
// Only the clear layer (rt_primary_vis.hlsl, g_pass.x 1) asks, and only on a frame with rings placed (g_pass.y 1). The
// ray meets the blended mask alone, and of it the items marked kItemRinged alone (their own triangles are left to no
// ray: the rings stand under them). Nothing opaque is met: the ray ends where the drawn opaque surface stands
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
bool water_rings_seen(float2 centre, float reach, uint items, out uint item, out uint triangle_, out float t) {
    RayDesc ray;
    ray.Origin = float3(0.0f, 0.0f, 0.0f);
    ray.Direction = rt_eye_ray(g_ray, centre);
    ray.TMin = 0.0f;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    item = 0u;
    triangle_ = kItemNoTriangle;
    t = reach;
    bool met = false;
    while (query.Proceed()) {
        const uint candidate = rt_hit_item(query.CandidateInstanceID());
        if (candidate >= items || (g_items.Load(g_at.x + candidate * kItemBytes + 4u) & kItemRinged) == 0u) {
            continue;
        }
        const float at_t = query.CandidateTriangleRayT();
        if (at_t < t) {
            t = at_t;
            item = candidate;
            met = true;
            // No ring's: a bubble, or a water mesh whose own draw leaves holes in it (rt_walk.h rt_holed_flags).
            const bool own = rt_item_ring(g_at.x + candidate * kItemBytes) == 0u;
            triangle_ = own ? rt_hit_triangle(query.CandidateInstanceIndex(), query.CandidatePrimitiveIndex()) : kItemNoTriangle;
            query.CommitNonOpaqueTriangleHit();  // the walk then offers nothing farther
        }
    }
    return met;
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
