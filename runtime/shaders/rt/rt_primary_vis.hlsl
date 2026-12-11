// SPDX-License-Identifier: GPL-3.0-only
// The visibility buffer the surface pass reads (t6, rt_common.hlsli g_item_map), made by the tracer itself: a camera ray
// a pixel through the frame's scene, its nearest opaque hit (a cutout's alpha asked as a shadow ray asks it) named by its
// item from 1 and its triangle. The raster draws nothing more for it: no prepass, no program form of the game's.
// The scene's depth stays what the pixel shows (the surface pass reads it): a hit is kept only where it lies on the drawn
// depth (the coverage test, counters 30-38), so where the tracer's scene holds another surface than the frame drew (a mesh still
// waiting for its structure, a skinned one) the pixel names no item and keeps the frame's own light. A blended draw
// that writes the depth (a sea drawn over its bed, a pane of glass) is what the depth holds where it lies: where no
// opaque surface lies on the depth, the blended surface on it is the pixel's (second_on_depth). Both rays cull faces as
// their draws do: a one-sided draw seen from behind is not drawn (Beach Bowl's ground, met from behind in front of the
// far sea, named 40000 of its pixels as another surface).
// The clear layer's (g_pass.x 1: core/rt_walk.h "primary-vis-clear"): the nearest water, glass or ice (a blended item of
// class water or glass, not one that only adds light) in front of the drawn depth, or anywhere along the ray where the
// depth holds the sky, its faces culled as drawn; the raster leaves those draws out and rt_clear.hlsl gives their colour.
#include "rt_common.hlsli"

RT_FORMAT(rg32ui) RWTexture2D<uint2> g_vis : register(u0);
// No triangle named (rt_surface.hlsl kItemNoTriangle).
static const uint kItemNoTriangle = 0xFFFFFFFFu;
// A drawn pixel no surface of the tracer's scene meets, past this distance: the sky's dome (the scene's own surfaces
// lie nearer; the audit's coverage leaves these out).
static const float kSkyFar = 60000.0f;
// The clear layer's reach where the depth holds the sky (a sea to the horizon): rt_transmit.hlsl's kSeenReach.
static const float kClearReach = 4000000.0f;
// Sheets of water this near one another, across the water (along the player's up), are one surface drawn as stacked
// sheets (Beach Bowl: its code-drawn sea, the CxSea waves and the GxCup lagoon a few units apart, their waves crossing).
// Beach Bowl's OceanBowl heaves its vertices up to 70 units (OceanBowlPoint.cpp: 40 + 30): by a 30-unit gap a crest
// over its CxSeaMat or GxCupMat split the stacked sheets, a sharp seam moving across the cove.
static const float kClearSheetGap = 85.0f;

// The blended surface (kMaskBlended) the eye ray meets nearest to the drawn depth, within `slack` of it. One that only
// adds light (kItemAdds: a beam, a glow) is the depth's only where no other is: a glow that writes the depth
// (Freezeflame's ice crystals round their coins, 13000 of its pixels) is what it holds there, and shows itself.
bool second_on_depth(float3 direction, float drawn_at, float slack, out uint item, out uint triangle_) {
    item = 0u;
    triangle_ = 0u;
    RayDesc ray;
    ray.Origin = float3(0.0f, 0.0f, 0.0f);
    ray.Direction = direction;
    ray.TMin = max(drawn_at - slack, 0.0f);
    ray.TMax = drawn_at + slack;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, kMaskBlended, ray);
    float nearest = slack, nearest_adds = slack;
    bool found = false, found_adds = false;
    uint adds_item = 0u, adds_triangle = 0u;
    while (query.Proceed()) {
        const uint candidate = rt_hit_item(query.CandidateInstanceID());
        const float off = abs(query.CandidateTriangleRayT() - drawn_at);
        if ((g_items.Load(g_at.x + candidate * kItemBytes + 4u) & kItemAdds) != 0u) {
            if (off <= nearest_adds) {
                nearest_adds = off;
                adds_item = candidate;
                adds_triangle = query.CandidatePrimitiveIndex();
                found_adds = true;
            }
        } else if (off <= nearest) {
            nearest = off;
            item = candidate;
            triangle_ = query.CandidatePrimitiveIndex();
            found = true;
        }
    }
    if (!found && found_adds) {
        item = adds_item;
        triangle_ = adds_triangle;
    }
    return found || found_adds;
}

// The clear layer's surface on the eye ray before `reach`: the nearest face of a water or glass item. `drawn`: the
// drawn depth's distance along the ray (kClearReach where it holds the sky).
bool clear_on_ray(float3 direction, float reach, float drawn, out uint item, out uint triangle_) {
    item = 0u;
    triangle_ = 0u;
    RayDesc ray;
    ray.Origin = float3(0.0f, 0.0f, 0.0f);
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, kMaskBlended, ray);
    while (query.Proceed()) {
        const uint at = g_at.x + rt_hit_item(query.CandidateInstanceID()) * kItemBytes;
        const uint klass = g_items.Load(at + 44u) & 255u;
        if ((klass == kClassWater || klass == kClassGlass || klass == kClassWaterFoam) && (g_items.Load(at + 4u) & kItemAdds) == 0u) {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return false;
    }
    item = rt_hit_item(query.CommittedInstanceID());
    triangle_ = query.CommittedPrimitiveIndex();
    // Stacked sheets of one surface (kClearSheetGap): one of them shown wherever they stand together, always the same
    // one, the first the frame draws (the frame's items are in draw order), the others laid under its paint
    // (rt_transmit.hlsl sheets_under). By the nearest alone the sheets took the pixel in turns where their waves
    // crossed: Beach Bowl's shallows read as a grid of cells, each its own sheet's composite. The gap is measured across
    // the water, so a grazing look, whose ray runs far between two sheets a few units apart, holds them together too;
    // only sheets in front of the reach (the drawn surface and its slack) are taken, and none behind the drawn surface
    // where the nearest stands in front of it: there the drawn ground lies between them (a shelf's lip between the
    // shallows' sheet and the pool's under it), and the sheet under the ground is hidden (rt_transmit.hlsl's share
    // leaves it to the ground). Taken by its draw's order, Beach Bowl's pool sheet under the shelf's edge was the
    // pixel's, and the shelf showed dry along its edge under the water, a brown band (RTAAA-036 with kClearSheetGap 85).
    if ((g_items.Load(g_at.x + item * kItemBytes + 44u) & 255u) == kClassWater) {
        const float nearest = query.CommittedRayT();
        const float length_ = length(direction);
        const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : float3(0.0f, 1.0f, 0.0f);
        const float across = max(abs(dot(direction / length_, up)), 0.05f) * length_;  // the gap across a unit of t
        RayDesc sheets;
        sheets.Origin = ray.Origin;
        sheets.Direction = direction;
        sheets.TMin = nearest;
        const float hidden = drawn + kShoreEdge * max(kClearSlack * drawn, 1.0f);  // past it the ground hides a sheet
        sheets.TMax = max(min(nearest + kClearSheetGap / across, nearest <= drawn ? min(reach, hidden) : reach), nearest);
        RayQuery<RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES> stacked;
        stacked.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, kMaskBlended, sheets);
        float shown_at = nearest;
        while (stacked.Proceed()) {
            const uint candidate = rt_hit_item(stacked.CandidateInstanceID());
            const uint at = g_at.x + candidate * kItemBytes;
            const float t = stacked.CandidateTriangleRayT();
            if ((g_items.Load(at + 44u) & 255u) == kClassWater && (g_items.Load(at + 4u) & kItemAdds) == 0u &&
                (candidate < item || (candidate == item && t < shown_at))) {
                item = candidate;
                triangle_ = stacked.CandidatePrimitiveIndex();
                shown_at = t;
            }
        }
    }
    return true;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_vis.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const float2 centre = float2(id.xy) + 0.5f;
    const float depth = g_depth_map.Load(int3(id.xy, 0));
    if (g_pass.x != 0u) {
        // The clear layer: in front of the opaque surface the depth holds (a blended surface on the depth itself, a sea
        // that writes it, within the slack), or anywhere where the depth holds the sky.
        uint clear_item, clear_triangle;
        const bool far_ = rt_far(g_depth, depth);
        const float drawn = far_ ? 0.0f : -rt_eye_z(g_depth, depth);
        const float drawn_reach = far_ ? kClearReach : drawn + max(kClearSlack * drawn, 1.0f);
        // An opaque surface of the scene the eye meets first hides what lies behind it, glass or water too, though the
        // depth held a farther one (a face the game draws without writing the depth, FloaterOtaKing's lava over a cage
        // sphere's glass inside it, RTQA-045): the reach ends past the nearest opaque hit by its slack.
        const float3 eye_way = rt_eye_ray(g_ray, centre);
        uint solid_item, solid_triangle;
        float2 solid_where;
        float solid_at;
        const bool solid = nearest_on_ray(float3(0.0f, 0.0f, 0.0f), eye_way, drawn_reach, kMaskOpaque | kMaskCutout, false, 0xFFFFFFFFu,
                                          solid_item, solid_triangle, solid_where, solid_at, RAY_FLAG_CULL_BACK_FACING_TRIANGLES);
        const float reach = solid ? min(drawn_reach, solid_at + max(kClearSlack * solid_at, 1.0f)) : drawn_reach;
        const bool met = in_viewport(centre) && clear_on_ray(eye_way, reach, far_ ? kClearReach : drawn, clear_item, clear_triangle);
        g_vis[id.xy] = met ? uint2(clear_item + 1u, clear_triangle) : uint2(0u, kItemNoTriangle);
        return;
    }
    if (!in_viewport(centre) || rt_far(g_depth, depth)) {
        g_vis[id.xy] = uint2(0u, kItemNoTriangle);
        return;
    }
    const float drawn_at = -rt_eye_z(g_depth, depth);
    // The ray's direction has z = -1: its length along the ray is the distance in front of the eye.
    const float3 direction = rt_eye_ray(g_ray, centre);
    uint item, triangle_;
    float2 where_;
    float met_at;
    bool met = nearest_on_ray(float3(0.0f, 0.0f, 0.0f), direction, drawn_at * 1.05f + 4.0f, kMaskOpaque | kMaskCutout, false,
                                    0xFFFFFFFFu, item, triangle_, where_, met_at, RAY_FLAG_CULL_BACK_FACING_TRIANGLES);
    const float slack = max(0.005f * drawn_at, 1.0f);
    // A planet's drawn face stands in front of the traced one by up to kPlanetBulge of the depth: the raster draws its
    // curved form, the tracer holds its plain triangles, and the gap between them grows and shrinks across each
    // triangle. Held to the slack, the pixels where it passed it read as no surface in rings over a far planet:
    // dotted contour lines. The nearest hit, on a planet (item word 1 kItemSetPlanet), up to that far behind is it.
    const bool planet_behind = met && met_at > drawn_at && met_at - drawn_at <= kPlanetBulge * drawn_at &&
                               (g_items.Load(g_at.x + item * kItemBytes + 4u) & kItemSetPlanet) != 0u;
    if (planet_behind) {
        met_at = drawn_at;
    }
    if ((!met || abs(met_at - drawn_at) > slack) && second_on_depth(direction, drawn_at, slack, item, triangle_)) {
        met = true;
        met_at = drawn_at;
    }
    if (!met || abs(met_at - drawn_at) > slack) {
        rt_count(31u);  // a drawn pixel whose surface the tracer's scene does not hold
        // Of those: none met and far (the sky's dome, most likely), none met and near (a draw the scene leaves out),
        // another surface met (the scene's and the draw's shapes differ).
        rt_count(!met ? (drawn_at > kSkyFar ? 36u : 37u) : 38u);
        g_vis[id.xy] = uint2(0u, kItemNoTriangle);
        return;
    }
    rt_count(30u);  // a drawn pixel the tracer names
    g_vis[id.xy] = uint2(item + 1u, triangle_);
}
