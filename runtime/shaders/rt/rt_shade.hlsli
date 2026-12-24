// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Hit shading: what every ray that meets a surface knows of it and what light it sends back.
// One model for the real-time passes (the sky and bounce light, reflections, the light volume), the reference path
// tracer and the enhanced raster picture: the material's cooked 64-byte record (pbr/surface_record.hlsli) through the
// closure (pbr/surface_closure.hlsli), so a surface shows the same on screen, in a mirror, through water and in a
// bounce, and a difference between a pass and the reference is one of sampling, never of model.
//
// Built on rt_common.hlsli (the frame's bindings, b0, the mesh readers, the surface images). A pass that shades hits
// binds the shading frame in t4 (core/rt_walk.cpp RtWalk::frame): sixteen float4 of the stage and the model's tunables,
// then the world light grid; it calls rt_shade_begin() first. Everything is in the scene camera's eye space.
#ifndef NEBULA_RT_SHADE_HLSLI
#define NEBULA_RT_SHADE_HLSLI

#include "rt_bubble.hlsli"
#include "rt_common.hlsli"
#include "shade_core.hlsli"
#include "rt_environment.hlsli"
#include "rt_offset.hlsli"
#include "rt_grid_draw.hlsli"
#include "rt_history.hlsli"  // rt_unperceived: rt_light_lately
#include "rt_denoise_packed.hlsli"  // the short memory: rt_short_light
#include "../pbr/surface_record.hlsli"
#include "rt_material.hlsli"
#include "rt_thick_lava.hlsli"
#include "rt_ice.hlsli"

// The shading frame (core/rt_walk.h RtShadeFrame, field for field), at the head of t4.
struct RtShadeFrame {
    float4 ambient;   // free
    float4 key;       // free
    float4 fill;      // free
    float4 sky;       // free
    float4 gains;     // free
    float4 axis[3];   // the world light grid: cell k along axis i = floor(dot(at, axis[i].xyz) + axis[i].w)
    float4 look;      // z 1 / the dome's mean luminance (0: not known yet); x y w free
    float4 authored;  // free
    uint4 grid;       // x the grid's cells' first byte in t4, y its entries', z 1 when it holds any, w the frame's number
    float4 dome;      // rgb 1 / the dome's mean colour as the bounce rays see it, w 1 when known
    float4 form;      // free
    uint4 spare[3];
};
static RtShadeFrame g_shade;

// `at`: the frame's first byte in t4 (the pass constants carry it); the grid's offsets are from it.
void rt_shade_begin(uint at) {
    g_shade.ambient = asfloat(RT_WIDE(g_tiles, at));
    g_shade.key = asfloat(RT_WIDE(g_tiles, at + 16u));
    g_shade.fill = asfloat(RT_WIDE(g_tiles, at + 32u));
    g_shade.sky = asfloat(RT_WIDE(g_tiles, at + 48u));
    g_shade.gains = asfloat(RT_WIDE(g_tiles, at + 64u));
    g_shade.axis[0] = asfloat(RT_WIDE(g_tiles, at + 80u));
    g_shade.axis[1] = asfloat(RT_WIDE(g_tiles, at + 96u));
    g_shade.axis[2] = asfloat(RT_WIDE(g_tiles, at + 112u));
    g_shade.look = asfloat(RT_WIDE(g_tiles, at + 128u));
    g_shade.authored = asfloat(RT_WIDE(g_tiles, at + 144u));
    g_shade.grid = RT_WIDE(g_tiles, at + 160u);
    g_shade.grid.xy += uint2(at, at);
    g_shade.dome = asfloat(RT_WIDE(g_tiles, at + 176u));
    g_shade.form = asfloat(RT_WIDE(g_tiles, at + 192u));
    for (uint k = 0u; k < 3u; ++k) {
        g_shade.spare[k] = uint4(0u, 0u, 0u, 0u);
    }
}

// nebula_model.h NEBULA_HIT_* (the item table's word 11, low byte) and its flags (the next byte).
static const uint kRtDielectric = 0u, kRtGloss = 1u, kRtMetal = 2u, kRtGlass = 3u, kRtCutoutClass = 4u, kRtRamp = 5u,
                  kRtEmissive = 6u, kRtPainted = 7u, kRtTranslucent = 8u, kRtWater = 9u;
// RT_LOOK_PAINT 1 (a pass that defines it before this file): its sharp mirrors (g_look_shells) show the paint on what they show.
#ifndef RT_LOOK_PAINT
#define RT_LOOK_PAINT 0
#endif
static const float kRtFarAway = 200000.0f;

float rt_lum(float3 c) {
    return dot(c, kLuminance);
}

#include "rt_sampling.hlsli"
#include "rt_strand_shine.hlsli"
#include "rt_strong.hlsli"
#if defined(NEBULA_RT_SHARC)
#include "rt_sharc.hlsli"  // a thin sheet's far side's light (rt_rear_light)
#endif

// ---- Rays.
// The nearest thing of `mask` on the ray (cutouts where their maps say they are; the walk the sun pass takes,
// nearest_on_ray): its item, triangle, the weights of its second and third corners, its distance. False where nothing is.
bool rt_closest(float3 origin, float3 direction, float reach, uint mask, out uint item, out uint triangle_, out float2 where_,
                out float far_) {
    return nearest_on_ray(origin, direction, reach, mask, false, 0xFFFFFFFFu, item, triangle_, where_, far_);
}

// Whether the ray reaches `reach` with nothing solid (or a cutout where it is there) on it, the thing of slot `self`
// aside (a clump's own triangles). 0 or 1 today; translucent tints make it rgb.
// The first hit ends it (a shadow ray wants no nearest); with a `self`, that thing's triangles are passed over and the
// walk goes on past them, so what stands behind it still shadows (shadow_walk).
float3 rt_through_of(float3 origin, float3 direction, float reach, uint self, uint mask) {
    const bool shut = shadow_walk(origin, direction, reach, mask, self, false);
    return shut ? float3(0.0f, 0.0f, 0.0f) : float3(1.0f, 1.0f, 1.0f);
}

// A light's shadow ray, to where it enters the light's sphere (`reach`: rt_short_of_light's; `self`: the light's slot, rt_emitter_light's):
// its own body (the glowing parts of its model) passed over, the model's other parts shadow it (shadow_walk's `body`).
float3 rt_through(float3 origin, float3 direction, float reach, uint self) {
    const bool shut = shadow_walk(origin, direction, reach, kMaskSolid | kMaskCutout, self, true);
    return shut ? float3(0.0f, 0.0f, 0.0f) : float3(1.0f, 1.0f, 1.0f);
}

// What stands in the sun's way of a surface met by a ray: everything solid, a painted surface's as a lit one's (its
// paint's shadows are lifted by the cook's partial debake; every rock, bridge and tree casts the traced sun's shadow).
uint rt_sun_mask(bool lit) {
    return kMaskSolid | kMaskCutout | kMaskGlow;  // a glowing body stands in the sun's way (rt_sun.hlsl)
}

// Where a ray that leaves a surface starts (rt_offset.hlsli offset_ray_toward): off it along the geometric normal, on the
// side the ray travels to, by the floats' own steps. A step of a coordinate is as small as the coordinate, and a place
// near an axis of the eye's is no better known than the rows that put it there and the raster's grid of 1/256 pixel did: so
// first by that much, kStartLeast and the distance's kStartRounding (0.08 units at 100 m, where the skin this takes the
// place of was 30: a sheet, a step or a toe thinner than it let light through).
static const float kStartRounding = 1.0f / 131072.0f, kStartLeast = 1.0f / 128.0f;
float3 rt_start(float3 at, float3 ng, float3 dir) {
    const float3 side = dot(ng, dir) >= 0.0f ? ng : -ng;
    return offset_ray_toward(at + side * (length(at) * kStartRounding + kStartLeast), ng, dir);
}
// Where a ray from a pixel's surface starts: on the lit side from the smooth surface's point (Hanika 2021: the lift
// rt_surface.hlsl measured along the geometric normal), into the far side (through a sheet, a body) from the facet, which
// is the depth's place for the opaque layer and the lift over the guide's for the clear one.
float3 rt_ray_origin(RtSurface s, float3 dir) {
    const bool lifted = dot(dir, s.normal) >= 0.0f || rt_second_layer();
    return rt_start(lifted ? s.at + s.normal * lift_toward(s.lift, dot(dir, s.normal), s.away) : s.at, s.normal, dir);
}

// A ray that gathers light: the nearest solid or cut-out thing within kIndirectReach; past that the sky's
// dome (a ray of its own over the dome alone); 2 a thing, 1 the dome, 0 nothing at all (the stage's ambient itself).
// Blended things (smoke, glows, glass) do not stop it: what light passes them is section 13.4's.
// The dome is drawn around the eye (rt_walk.cpp: its rows as drawn) and stands for what is at no distance: it is read
// along the ray's direction FROM THE EYE (rt_dome_ray), as its mean is measured (rt_count_dome_directions). From the
// ray's own start a dome smaller than the scene, or a start beyond it, would be missed or met at the wrong place.
static const float kIndirectReach = 20000.0f, kDomeReach = 4000000.0f;
bool rt_dome_ray(float3 direction, out uint item, out uint triangle_, out float2 where_, out float far_) {
    return rt_closest(float3(0.0f, 0.0f, 0.0f), direction, kDomeReach, kMaskSky, item, triangle_, where_, far_);
}
// The two rays as two legs of one loop (one ray query in the pass, not two): the thing, then the dome (rt_dome_ray's). Where the sky's
// picture is drawn it tells what lies past everything (3, kGatherSky: rt_sky_light along the ray), as it does a mirror's ray and the
// path-traced reference (rt_look): the dome's ray met the dome only for its place to be turned back into the ray's own direction, and the
// whole of what it met was read, corners and maps, for nothing.
static const uint kGatherSky = 3u;
uint rt_gather(float3 origin, float3 direction, out uint item, out uint triangle_, out float2 where_, out float far_) {
    [loop] for (uint leg = 0u; leg < 2u; ++leg) {
        if (leg != 0u && rt_sky_drawn()) {
            return kGatherSky;
        }
        const bool dome = leg != 0u;
        if (rt_closest(dome ? float3(0.0f, 0.0f, 0.0f) : origin, direction, dome ? kDomeReach : kIndirectReach,
                       dome ? kMaskSky : kMaskSeen, item, triangle_, where_, far_)) {
            return dome ? 1u : 2u;
        }
    }
    return 0u;
}

// Rooms: a place the sun and the sky do not reach, decided by the point. No sun traced
// this frame: every point. Else an enclosed one (not merely something overhead; a crown, an arch, a bridge stay
// today's): three rays from kRoomNear out (what stands nearer, a body, a pot, a chair, is the near hits' and not a
// wall) each meet a solid or a cutout within kIndirectReach: along `n`, along the player's up (where the sky is) and
// toward the sun.
static const float kRoomNear = 100.0f;       // a gathered hit nearer than this stands over the point (a metre; 250 dimmed whole rooms)
static const float kRoomProbe = 250.0f;      // where a sunned frame's room probes start: past a body
bool rt_room_point(RtSurface s, float3 n) {
    if (!rt_sun_traced()) {
        return true;
    }
    const float3 way[3] = {n, dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : n, rt_sun_about(n)};
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        uint met;
        if (!blocked(rt_ray_origin(s, way[k]) + way[k] * kRoomProbe, way[k], kIndirectReach - kRoomProbe, kMaskSolid | kMaskCutout,
                     true, met)) {
            return false;  // the sky that way: not a room
        }
    }
    return true;
}
// The water a gathered ray crosses within `reach` (kMaskWater: it meets nothing else): sheets within kWaterLayer are one layer, the
// medium's extinction over the way under water (shade_core.hlsli shade_water), 1 - F head on once. Two layers or more:
// the ray crosses a body, the way between the outer two; one: it starts under it going up (the player's up: out, the
// way to it) or ends under it going down (from the bank to the bed, the way past it). 1 where it meets no water.
float3 rt_water_way(float3 origin, float3 dir, float reach) {
    if ((g_more.z & kRtHasWater) == 0u) {
        return float3(1.0f, 1.0f, 1.0f);  // no water in the scene
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskWater, ray);
    uint waters = 0u;
    float nearest = 3.0e38f, farthest = 0.0f;
    while (query.Proceed()) {
        const float t = query.CandidateTriangleRayT();
        if (waters == 0u || (abs(t - nearest) > kWaterLayer && abs(t - farthest) > kWaterLayer)) {
            ++waters;
            nearest = min(nearest, t);
            farthest = max(farthest, t);
        }
    }
    if (waters == 0u) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    const float way = waters >= 2u ? farthest - nearest : (dot(dir, g_up.xyz) > 0.0f ? nearest : max(reach - nearest, 0.0f));
    return (1.0f - shade_f0_of_ior(kShadeIorWater)) * shade_beer(shade_extinction(shade_water(rt_water_clear())), way);
}

// The nearest water face on a ray within [from_t, reach] (a body drawn as several sheets: its nearest is its surface):
// its item, triangle (rt_hit_triangle: a traced ring's number for a hit on one), the weights of its second and third
// corners and its distance. Water's instances alone are asked (kMaskWater; the geometry is built opaque: every candidate offered).
// A body of water a look has just left through its own surface (the eye under it, looking out through Snell's window):
// its faces are not met again. The traced sheet and the surface the screen shows stand apart by its waves and its
// facets, so the look out could start under its own sheet: it met it as water entered from the air, and the deep
// water's colour took the whole window, the fortress past Bonefin's ball lost in teal.
// Nor any other water face within kClearSheetGap of the place the look left by (g_water_left_at): a body drawn as stacked
// sheets (Beach Bowl's OceanBowl, CxSeaMat and GxCupMat) is one surface, and by its own sheet alone the look out met
// the next sheet a few units above and went back into the deep water's colour: a thin dark seam curving across the
// sky seen up through Snell's window.
static uint g_water_left = 0xFFFFFFFFu;
static float3 g_water_left_at = float3(0.0f, 0.0f, 0.0f);
// Whether a blended candidate at `at_t` along a ray from `origin` is a water face rt_water_nearest takes.
// Not another sheet of the surface just left (within kClearSheetGap of where the look left it).
bool rt_water_candidate(uint candidate, float3 origin, float3 dir, float at_t) {
    const float3 off = origin + dir * at_t - g_water_left_at;
    return (g_items.Load(g_at.x + candidate * kItemBytes + 44u) & 255u) == kClassWater && candidate != g_water_left &&
           (g_water_left == 0xFFFFFFFFu || dot(off, off) >= kClearSheetGap * kClearSheetGap);
}
// A ray that would start past its end is not traced (a wall nearer than kWaterLayer ends the first leg before the water
// search starts): Direct3D 12 and Vulkan leave such a ray undefined.
bool rt_water_nearest(float3 origin, float3 dir, float from_t, float reach, out uint item, out uint triangle_, out float2 where_,
                      out float t) {
    item = 0u;
    triangle_ = 0u;
    where_ = float2(0.0f, 0.0f);
    t = reach;
    if ((g_more.z & kRtHasWater) == 0u) {
        return false;  // no water in the scene, as rt_water_way
    }
    if (!(reach > from_t)) {
        return false;  // what stands nearer than the search's start ends it: a ray past its own end is undefined
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = from_t;
    ray.TMax = reach;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskWater, ray);
    uint instance = 0u;
    bool found = false;
    while (query.Proceed()) {
        const uint candidate = rt_hit_item(query.CandidateInstanceID());
        const float at_t = query.CandidateTriangleRayT();
        if (!rt_water_candidate(candidate, origin, dir, at_t)) {
            continue;
        }
        if (at_t < t) {
            t = at_t;
            item = candidate;
            instance = query.CandidateInstanceIndex();
            triangle_ = query.CandidatePrimitiveIndex();
            where_ = query.CandidateTriangleBarycentrics();
            found = true;
            // The ray ends here: the walk offers nothing farther (as rt_water_vis.hlsli). Without it every blended face of
            // the stage along the ray was visited, to its reach (audit S3).
            query.CommitNonOpaqueTriangleHit();
        }
    }
    triangle_ = found ? rt_hit_triangle(instance, triangle_) : 0u;
    return found;
}

// ---- What a hit or a pixel reads of its mesh.
// A triangle's three vertices, each with the matrix that places it. The arenas are eight buffers and the rows a ninth:
// the one that holds the mesh is chosen once for the indices and once for the vertices, by halves.
struct RtCorners {
    float3 own[3];      // in the mesh's space
    float3 place[3];    // in the eye's
    float3 normal[3];   // as the matrix turns it, not unit
    float2 uv[3];       // the coordinate its record's pictures lie by: the first, or the one item word 22 names
    uint colour[3];
    uint gain[3];       // a de-lighting gain word (RTGN; 0: 1)
    uint matrix_[3];    // rows past the item's first, in matrices
};
struct RtVertexWords {
    uint matrix_, gain;
    float3 own;
    uint4 head;  // the normal, the colour
    float2 uv;
};
#define RT_OF_ARENA(n, READ)                                                                                                        \
    if (n < 4u) {                                                                                                                   \
        if (n < 2u) {                                                                                                               \
            if (n == 0u) { READ(g_arena0) } else { READ(g_arena1) }                                                                 \
        } else {                                                                                                                    \
            if (n == 2u) { READ(g_arena2) } else { READ(g_arena3) }                                                                 \
        }                                                                                                                           \
    } else if (n < 8u) {                                                                                                            \
        if (n < 6u) {                                                                                                               \
            if (n == 4u) { READ(g_arena4) } else { READ(g_arena5) }                                                                 \
        } else {                                                                                                                    \
            if (n == 6u) { READ(g_arena6) } else { READ(g_arena7) }                                                                 \
        }                                                                                                                           \
    } else { READ(g_rows) }
#define RT_READ_INDICES(b) words = b.Load3(from & ~3u);
#define RT_READ_VERTEX(b) v.matrix_ = b.Load(matrix_at); v.own = asfloat(b.Load3(own_at)); v.head = b.Load4(head_at); \
    v.uv = asfloat(b.Load2(uv_at)); v.gain = b.Load(gain_at);

// The vertices of triangle `triangle_`: `w0`, `w1` the item's words 0 to 7. An index is of 16 or 32 bits; three of
// either lie in three words.
uint3 rt_vertices(uint4 w0, uint4 w1, uint triangle_) {
    const uint arena = w0.z;
    const bool narrow = w1.y == 2u;
    const uint from = mesh_at(arena) + w1.x + triangle_ * (narrow ? 6u : 12u);
    uint3 words = uint3(0u, 0u, 0u);
    RT_OF_ARENA(arena, RT_READ_INDICES)
    const uint3 odd = uint3(words.x >> 16u, words.y & 0xFFFFu, words.y >> 16u);
    const uint3 even = uint3(words.x & 0xFFFFu, words.x >> 16u, words.y & 0xFFFFu);
    return select(narrow.xxx, select(((from & 2u) != 0u).xxx, odd, even), words);
}

// `stream` the item's word 10 (its matrix stream's first byte from 1; 0: one matrix), `gains` its word 19, `later` its word 22 (the mesh's
// later coordinate that its record's pictures lie by, as word 19 names the gains; 0: the first).
RtCorners rt_corners(uint4 w0, uint4 w1, uint stream, uint gains, uint later, uint triangle_) {
    RtCorners c;
    const uint arena = w0.z, base = mesh_at(arena), rows = mesh_at(8u) + w1.w * 16u;
    const uint3 vertex = rt_vertices(w0, w1, triangle_);
    [loop] for (uint k = 0u; k < 3u; ++k) {
        const uint n = k == 0u ? vertex.x : k == 1u ? vertex.y : vertex.z;
        const uint own_at = base + w1.z + n * 12u, head_at = base + w0.w + n * 24u;
        // Where the mesh has no stream or no gains the vertex's own first word is read in their place, and let go.
        const uint matrix_at = stream != 0u ? base + stream - 1u + n * 4u : head_at;
        const uint gain_at = gains != 0u ? base + (gains & 0x0FFFFFFFu) * 4u + n * ((gains >> 28u) * 4u) : head_at;
        const uint uv_at = later != 0u ? base + (later & 0x0FFFFFFFu) * 4u + n * ((later >> 28u) * 4u) : head_at + 16u;
        RtVertexWords v;
        RT_OF_ARENA(arena, RT_READ_VERTEX)
        const uint matrix_ = stream != 0u ? v.matrix_ : 0u;
        const uint row = rows + matrix_ * 96u;
        const float4 p = float4(v.own, 1.0f);
        const float3 nv = asfloat(v.head.xyz);
        c.own[k] = v.own;
        c.place[k] = float3(dot(asfloat(RT_WIDE(g_rows, row)), p), dot(asfloat(RT_WIDE(g_rows, row + 16u)), p), dot(asfloat(RT_WIDE(g_rows, row + 32u)), p));
        c.normal[k] = float3(dot(asfloat(RT_WIDE3(g_rows, row + 48u)), nv), dot(asfloat(RT_WIDE3(g_rows, row + 64u)), nv),
                             dot(asfloat(RT_WIDE3(g_rows, row + 80u)), nv));
        c.uv[k] = v.uv;
        c.colour[k] = v.head.w;
        c.gain[k] = gains != 0u ? v.gain : 0u;
        c.matrix_[k] = matrix_;
    }
    return c;
}

// The radius of the bend a triangle stands for, units: how far its corners lie apart for how far their normals turn (its
// sharpest side). 1e6 (flat) where they do not turn.
float rt_bend(RtCorners c) {
    const float3 n0 = rt_safe_normalize(c.normal[0], float3(0.0f, 0.0f, 0.0f)), n1 = rt_safe_normalize(c.normal[1], float3(0.0f, 0.0f, 0.0f)),
                 n2 = rt_safe_normalize(c.normal[2], float3(0.0f, 0.0f, 0.0f));
    const float3 turn = float3(dot(n1 - n0, n1 - n0), dot(n2 - n1, n2 - n1), dot(n0 - n2, n0 - n2));
    const float3 e0 = c.place[1] - c.place[0], e1 = c.place[2] - c.place[1], e2 = c.place[0] - c.place[2];
    const float3 apart = max(float3(dot(e0, e0), dot(e1, e1), dot(e2, e2)), 1e-6f);
    const float3 sharp = turn / apart;
    const float most = max(sharp.x, max(sharp.y, sharp.z));
    return most > 1.0f / (kRtFlat * kRtFlat) ? rsqrt(most) : kRtFlat;
}

// The triangle's faces by a point's weights among its corners.
struct RtFace {
    float3 ng;          // the geometric normal, toward `back`
    float3 ns;          // the vertices' normal, on ng's side; ng where the vertices' do not go with the surface
    float3 back;        // toward where it is seen from
    float area;         // twice the triangle's (0: none)
    float2 uv;
    float3 vertex;      // the vertices' colour as the art has it (encoded)
    float3 clean;       // what takes the light painted into that colour out again, 1 for none
    float vertex_alpha;
    float3 along_u, along_v;  // the surface's way a unit of the coordinate's
    // The point in the mesh's own space, in the world's units (what lies in a thing moves with it).
    float3 own;
};
// `back`: toward where the surface is seen from. `grey`: what a vertex colour's white is (kVertexGrey for a colour that was
// read against a mid grey, else 1).
RtFace rt_face(RtCorners c, float3 weight, float3 back, float grey) {
    RtFace f;
    const float3 e0 = c.place[1] - c.place[0], e1 = c.place[2] - c.place[0];
    const float3 across = cross(e0, e1);
    f.area = length(across);
    const float3 n = f.area > 1e-9f ? across / max(f.area, 1e-9f) : back;
    f.ng = dot(n, back) < 0.0f ? -n : n;
    const float3 smooth_ = c.normal[0] * weight.x + c.normal[1] * weight.y + c.normal[2] * weight.z;
    const float size = dot(smooth_, smooth_);
    const float3 unit = smooth_ * rsqrt(max(size, 1e-12f));
    const float side = dot(unit, f.ng);
    // Vertex normals that lie off their surface by more than 60 degrees are not its shape.
    f.ns = size > 1e-12f && abs(side) >= 0.5f ? (side < 0.0f ? -unit : unit) : f.ng;
    f.back = back;
    f.uv = c.uv[0] * weight.x + c.uv[1] * weight.y + c.uv[2] * weight.z;
    float3 vertex = float3(0.0f, 0.0f, 0.0f), clean = float3(0.0f, 0.0f, 0.0f);
    float alpha = 0.0f;
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        const float w = k == 0u ? weight.x : k == 1u ? weight.y : weight.z;
        vertex += rt_bytes3(c.colour[k]) * (grey * w);
        clean += rt_gain(c.gain[k]) * w;
        alpha += float(c.colour[k] >> 24u) / 255.0f * w;
    }
    f.vertex = vertex;
    f.clean = clean;
    f.vertex_alpha = alpha;
    const float2 m1 = c.uv[1] - c.uv[0], m2 = c.uv[2] - c.uv[0];
    const float det = m1.x * m2.y - m1.y * m2.x;
    const float over = abs(det) > 1e-12f ? 1.0f / det : 0.0f;
    f.along_u = (e0 * m2.y - e1 * m1.y) * over;
    f.along_v = (e1 * m1.x - e0 * m2.x) * over;
    const float3 o0 = c.own[1] - c.own[0];
    const float grown = sqrt(dot(e0, e0) / max(dot(o0, o0), 1e-12f));
    f.own = (c.own[0] * weight.x + c.own[1] * weight.y + c.own[2] * weight.z) * grown;
    return f;
}

// How far over its facet the round surface stands that a triangle's vertex normals describe, at a point of it (Hanika 2021:
// rt_offset.hlsli terminator_lift), along the facet's normal `ng`: never under it, no farther than half the triangle is
// wide, and nothing by a corner whose normal lies off the facet by more than 60 degrees (rt_face: not its shape).
float rt_lift(RtCorners c, float3 weight, float3 at, float3 ng) {
    float3 normal[3];
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        const float3 unit = rt_safe_normalize(c.normal[k], ng);
        const float side = dot(unit, ng);
        normal[k] = abs(side) < 0.5f ? ng : side < 0.0f ? -unit : unit;
    }
    const float3 e0 = c.place[1] - c.place[0], e1 = c.place[2] - c.place[0];
    const float most = 0.5f * sqrt(max(dot(e0, e0), dot(e1, e1)));
    return clamp(dot(terminator_lift(at, c.place, normal, weight) - at, ng), 0.0f, most);
}

// The way a cone's footprint on a face is longest: the look laid on it; any way of the face where the look is straight down on it.
float3 rt_footprint_along(float3 ng, float3 look, float facing) {
    const float3 slant = look - ng * facing;
    const float3 any_way = abs(ng.y) < 0.9f ? cross(ng, float3(0.0f, 1.0f, 0.0f)) : cross(ng, float3(1.0f, 0.0f, 0.0f));
    return normalize(dot(slant, slant) > 1e-10f ? slant : any_way);
}
// The footprint of a cone `width` wide on the face, as two steps of the coordinate (xy across the look, zw along it, the
// cone's width over its slant): F = a u + b v solved over the plane by its Gram matrix. 0 where the face has no map.
float4 rt_footprint(RtFace f, float3 look, float width) {
    const float g00 = dot(f.along_u, f.along_u), g01 = dot(f.along_u, f.along_v), g11 = dot(f.along_v, f.along_v);
    const float gram = g00 * g11 - g01 * g01;
    const float facing = dot(look, f.ng);
    const float3 along = rt_footprint_along(f.ng, look, facing);
    const float3 side = cross(f.ng, along);
    const float2 s = float2(dot(f.along_u, side), dot(f.along_v, side)) * width;
    const float2 a = float2(dot(f.along_u, along), dot(f.along_v, along)) * (width / max(abs(facing), 0.05f));
    const float4 steps = float4(g11 * s.x - g01 * s.y, g00 * s.y - g01 * s.x, g11 * a.x - g01 * a.y, g00 * a.y - g01 * a.x);
    return gram > 1e-24f * max(g00 * g11, 1e-30f) ? steps / max(gram, 1e-38f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// The share of the sun a surface passes to its far side: its cooked record's, where the record is a thin sheet's (its
// transport: rt_offset.hlsli rt_record_thin) whether its draw culls or not; a draw with no record is thin as a leaf card is
// (rt_item_leaf).
bool rt_item_thin(uint at, uint item_flags) {
    const uint named = g_items.Load(at + 72u);
    return (named & kRtRecordFlag) != 0u ? rt_record_thin(g_items.Load((named & ~kRtRecordFlag) * 64u)) : rt_item_leaf(item_flags);
}
// How far light wanders inside an item's surface (its record's scatter, units); 0 for one with no record.
float3 rt_item_scatter(uint at) {
    const uint named = g_items.Load(at + 72u);
    return (named & kRtRecordFlag) != 0u ? pbr_shared_exponent(g_items.Load((named & ~kRtRecordFlag) * 64u + kRtRecordScatter)) : float3(0.0f, 0.0f, 0.0f);
}
// The bend of the triangle a pixel shows, units (rt_bend); flat where the tracer cannot read its mesh.
float rt_item_bend(uint at, uint triangle_) {
    const uint4 w0 = RT_WIDE(g_items, at);
    [branch] if (w0.z >= kMeshNone || triangle_ == 0xFFFFFFFFu) {
        return kRtFlat;
    }
    return rt_bend(rt_corners(w0, RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), 0u, 0u, triangle_));
}
float rt_item_through(uint at, uint item_flags) {
    const uint named = g_items.Load(at + 72u);
    float share = rt_item_leaf(item_flags) ? kCardThrough : 0.0f;
    if ((named & kRtRecordFlag) != 0u) {
        const uint record = (named & ~kRtRecordFlag) * 64u;
        share = rt_record_thin(g_items.Load(record)) ? pbr_luminance(pbr_colour10(g_items.Load(record + 28u))) : 0.0f;
    }
    return share;
}

// ---- What its maps give at a point.
// The coordinate its draw moves the maps by (item word 21's block: a scroll, a turn, a scale).
float2 rt_moved(uint at, float2 uv, inout float4 steps) {
    const uint block = g_items.Load(at + 84u);
    float2 to = uv;
    if (block != 0u && (g_items.Load(block + 12u) & kCoordBase) != 0u) {
        const float4 s = asfloat(RT_WIDE(g_items, block + 64u)), t = asfloat(RT_WIDE(g_items, block + 80u));
        const float4 c = float4(uv, 1.0f, 1.0f);
        to = float2(dot(c, s), dot(c, t));
        steps = float4(dot(steps.xy, s.xy), dot(steps.xy, t.xy), dot(steps.zw, s.xy), dot(steps.zw, t.xy));
    }
    return to;
}
// A record's map (pbr_texture_index) at `uv`, its edges as the record says: 0 held at the edge, 1 repeated, 2 mirrored.
// `none` where it names no map. The footprint is the ellipse of `steps`' two steps: up to `taps` reads along its longer
// axis, each at the level of the shorter one (the axis over `taps` where it is longer than that).
float4 rt_map(uint word, float2 uv, float4 steps, float bias, float4 none, uint taps) {
    const uint index = pbr_texture_index(word);
    float4 read = none;
    [branch] if (index != kPbrNoTexture) {
        // A made picture over several tiles of the coordinate (art=still: bricks and the arrows over them) says wrap 3
        // that way, and the coordinate's bits the tiles less one: read over that many, repeated.
        uint2 wraps = pbr_texture_wraps(word);
        const float tiled = float(pbr_texture_coordinate(word) + 1u);
        const float2 per = select(wraps == 3u, float2(tiled, tiled), float2(1.0f, 1.0f));
        uv /= per;
        steps /= per.xyxy;
        wraps = select(wraps == 3u, uint2(1u, 1u), wraps);
        uint width, height;
        g_textures[NonUniformResourceIndex(index)].GetDimensions(width, height);
        const float2 size = float2(width, height);
        const float2 a = steps.xy * size, b = steps.zw * size;
        const float a2 = dot(a, a), b2 = dot(b, b);
        const float longer = sqrt(max(max(a2, b2), 1e-12f));
        const float shorter = abs(a.x * b.y - a.y * b.x) / longer;
        const float ratio = clamp(longer / max(shorter, 1e-6f), 1.0f, float(taps));
        // g_fall.z: under an upscaler the picture is shown larger than traced, so the level is the shown pixel's (its
        // makers' guides; the raster's programs take the same step, draw_walker.cpp).
        const float level = max(log2(longer / ratio) + bias + g_fall.z, 0.0f);
        const float2 axis = a2 >= b2 ? steps.xy : steps.zw;
        // A footprint within a texel is one read, however long it is.
        const uint reads = longer > 1.0f ? uint(ceil(ratio - 1e-3f)) : 1u;
        float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
        [loop] for (uint k = 0u; k < min(reads, taps); ++k) {
            const float2 here = uv + axis * ((float(k) + 0.5f) / float(reads) - 0.5f);
            const float2 held = clamp(here, 0.5f / size, 1.0f - 0.5f / size);
            const float2 mirrored = 1.0f - abs(frac(here * 0.5f) * 2.0f - 1.0f);
            const float2 at_map = select(wraps == 0u, held, select(wraps == 2u, mirrored, here));
            sum += g_textures[NonUniformResourceIndex(index)].SampleLevel(g_wrap, at_map, level);
        }
        read = sum / float(reads);
    }
    return read;
}

struct RtPaint {
    float3 colour;    // linear: a dielectric's albedo, a metal's reflectance straight on
    float alpha;
    float rough, metal;
    float3 emission;  // the scene's light
    float3 ns;        // the shading normal, its normal map's relief in it
    float cavity;     // what its own creases leave of the light about it, 1 all (the enhanced raster's: a ray finds them)
};
// An item's object-space relief (item word 16 with kRtObjectRelief, rt_walk.h rt_normal_map_maps): NormalMapBase's normal
// map (normal_map.hlsl texture 0), each texel a normal of the object's own frame, its bytes less 128 in x, y and z. Read
// at the mesh's own coordinate (`own`, `own_steps`: the game moves no matrix over it) and turned into the world by the
// item's normal rows (a code-drawn mesh's one matrix: rt_corners' row for matrix 0), on the side of `toward` (the face's
// shading normal, which faces the eye's side).
static const uint kRtObjectRelief = 1u << 31u;
float3 rt_object_relief(uint at, uint word, float2 own, float4 own_steps, uint taps, float3 toward) {
    const uint map = (word & kPbrNoTexture) | 1u << 23u | 1u << 25u;  // repeated both ways, as the raster's sampler
    const float3 bytes = rt_map(map, own, own_steps, 0.0f, float4(128.0f, 128.0f, 255.0f, 255.0f) / 255.0f, taps).rgb;
    const float3 normal = bytes * 255.0f - 128.0f;
    const uint row = mesh_at(8u) + g_items.Load(at + 28u) * 16u;
    const float3 world = float3(dot(asfloat(RT_WIDE3(g_rows, row + 48u)), normal), dot(asfloat(RT_WIDE3(g_rows, row + 64u)), normal),
                                dot(asfloat(RT_WIDE3(g_rows, row + 80u)), normal));
    const float3 n = rt_safe_normalize(world, toward);
    return dot(n, toward) < 0.0f ? -n : n;
}
// Light the game lays over a surface by its place in the world and by no coordinate of its mesh: the heat of the lava about the foot of
// Melty Molten's rocks, floors and stones, a ramp of colour by the height over it. Such a record's emission map says kMapByPlace where
// the others say the mesh's coordinate (pbr_pack.rs, place_light.rs), and the draw's rows for it are its coordinate block's words
// 48-55 (rt_glue.cpp rt_coordinates): as the draw has them now, so it stays by the lava as the stone sinks, or sweeps up a step.
static const uint kMapByPlace = 7u, kCoordPlace = 64u;
static const float kPlaceStone = 0.22f, kPlaceShown = 0.75f;  // a dark stone's value in the game's picture, and the share that shows as there
bool rt_lit_by_place(RtMaterial m) {
    return m.maps.w != m.maps.x && pbr_texture_index(m.maps.w) != kPbrNoTexture && pbr_texture_coordinate(m.maps.w) == kMapByPlace &&
           pbr_texture_wraps(m.maps.w).x != 3u;
}
// That light at `place` (the eye's space) of a face `ng` met along `look` by a cone `width` wide there; none where the draw gave no rows.
float3 rt_place_light(uint at, RtMaterial m, float3 place, float3 ng, float3 look, float width, uint taps) {
    float3 light = float3(0.0f, 0.0f, 0.0f);
    const uint block = g_items.Load(at + 84u);
    [branch] if (block != 0u && (g_items.Load(block + 12u) & kCoordPlace) != 0u) {
        const float4 s = asfloat(RT_WIDE(g_items, block + 192u)), t = asfloat(RT_WIDE(g_items, block + 208u));
        const float4 there = float4(rt_wave_world(place), 1.0f);
        const float facing = dot(look, ng);
        const float3 along = rt_footprint_along(ng, look, facing);
        const float3 side_step = rt_world_dir(cross(ng, along)) * width, along_step = rt_world_dir(along) * (width / max(abs(facing), 0.05f));
        const float4 steps = float4(dot(s.xyz, side_step), dot(t.xyz, side_step), dot(s.xyz, along_step), dot(t.xyz, along_step));
        const float4 ramp = rt_map(m.maps.w, float2(dot(s, there), dot(t, there)), steps, 0.0f, float4(0.0f, 0.0f, 0.0f, 0.0f), taps);
        // The game adds the ramp to its picture's values, over the stone's: as light alone its orange and yellow end was a dull red.
        const float3 stone = float3(kPlaceStone, kPlaceStone, 0.4f * kPlaceStone);
        light = kPlaceShown * m.s.emission * (pbr_srgb_decode(ramp.rgb + stone) - pbr_srgb_decode(stone));
    }
    return light;
}
float3 rt_worn_normal(uint at, RtMaterial m, RtFace face, float2 uv, float4 steps, out float light, out float open_);
float3 rt_studio(float3 dir, float3 n, float fill);
static const float kWornStudio = 1.0f;  // the studio's share in worn stone's coat (rt_worn_normal), 0 none
// `face` at the point, `uv` and `steps` the place and the footprint on its maps (rt_moved), `own_steps` the footprint on
// the mesh's own coordinate (face.uv, before the draw moves it), `taps` rt_map's.
RtPaint rt_paint_at(uint at, RtMaterial m, RtFace face, float2 uv, float4 steps, float4 own_steps, uint taps) {
    RtPaint p;
    const float4 one = float4(1.0f, 1.0f, 1.0f, 1.0f);
    const bool worn = rt_is_worn(m);
    float4 art = rt_map(m.maps.x, uv, steps, rt_map_bias(at), one, taps);
    const float4 mask = rt_map(m.maps.y, uv, steps, 0.0f, one, taps);
    const float4 relief = rt_map(m.maps.z, uv, steps, 0.0f, float4(0.5f, 0.5f, 1.0f, 1.0f), taps);
    float worn_light = 0.0f, worn_open = 1.0f;
    float3 worn_ns = face.ns;
    [branch] if (worn) {
        worn_ns = rt_worn_normal(at, m, face, uv, steps, worn_light, worn_open);
        art.rgb = float3(worn_light, worn_light, worn_light);
    }
    const bool placed = rt_lit_by_place(m);
    const float4 glow = rt_map(placed ? kPbrNoTexture : m.maps.w, uv, steps, 0.0f, one, taps);
    // The corners' gains stand only where the record holds the paint they take out (pbr_pack.rs held_stops): paint in a
    // map comes out of a surface that reads no vertex colour too.
    const float3 look = pbr_srgb_decode(pbr_art(m.art, pbr_art_texel(m.detail, art.rgb), face.vertex)) * face.clean;
    const float wetness = m.wet && !worn ? mask.g : 0.0f;
    p.alpha = art.a;
    p.rough = lerp(saturate(m.s.roughness * (worn ? 1.0f : mask.r)), 0.08f, wetness);  // a film of water over it
    p.metal = saturate(m.s.metalness * (m.wet ? 1.0f : mask.g));
    p.cavity = lerp(1.0f, mask.b, m.cavity);
    // Held whole, not by channel (pbr_within): the gain that takes painted shade out may lift a colour past what a surface
    // sends back, and a channel at a time that made Mario's face grey and a coin silver.
    const float3 albedo = pbr_within(look * (worn_open * (1.0f - 0.35f * wetness)), kShadeBaseMost);
    const float3 f0 = pbr_within(rt_metal_f0(m, m.art_f0 ? look : m.s.f0), 1.0f);
    p.colour = lerp(albedo, f0, p.metal);
    const float3 clean_light = max(m.light.vertex_on_map, m.light.vertex_on_base) > 0.0f ? face.clean : one.rgb;
    p.emission = m.s.emission * pbr_srgb_decode(pbr_art_light(m.light, pbr_art_texel(m.detail, glow.rgb), face.vertex)) * clean_light;
    p.emission = placed ? float3(0.0f, 0.0f, 0.0f) : p.emission;  // rt_place_light's, over the lit surface
    // The relief along the map's two directions; the third channel from the two.
    const float2 slope = relief.rg * 2.0f - 1.0f;
    const float3 t = rt_safe_normalize(face.along_u - face.ns * dot(face.along_u, face.ns), float3(0.0f, 0.0f, 0.0f));
    const float3 b = rt_safe_normalize(face.along_v - face.ns * dot(face.along_v, face.ns), float3(0.0f, 0.0f, 0.0f));
    const float rise = sqrt(max(1.0f - dot(slope, slope), 0.01f));
    const bool flat_ = pbr_texture_index(m.maps.z) == kPbrNoTexture;
    p.ns = flat_ ? face.ns : normalize(t * slope.x + b * slope.y + face.ns * rise);
    [branch] if (worn) {
        p.ns = worn_ns;
        const float turned = 1.0f - saturate(dot(p.ns, face.back));
        const float share = pbr_f0_of(kWornIor);
        p.emission += kWornStudio * (share + (1.0f - share) * turned * turned * turned * turned * turned) * rt_studio(reflect(-face.back, p.ns), p.ns, 1.0f);
    }
    const uint object_relief = g_items.Load(at + 64u);
    [branch] if ((object_relief & kRtObjectRelief) != 0u) {
        p.ns = rt_object_relief(at, object_relief, face.uv, own_steps, taps, face.ns);
    }
    return p;
}
// A ray's hit: `steps` the cone's footprint on the mesh's coordinate (rt_footprint over rt_cone_width), up to
// kRtHitTaps reads a map along its longer axis. With one read a map, a grazing floor seen in a mirror or by an
// indirect ray read every map at the level of its longer side or aliased along it (E2E P1-7).
static const uint kRtHitTaps = 4u;
RtPaint rt_paint(uint at, RtMaterial m, RtFace face, float4 steps) {
    const float4 own_steps = steps;
    const float2 uv = rt_moved(at, face.uv, steps);
    return rt_paint_at(at, m, face, uv, steps, own_steps, kRtHitTaps);
}

// ---- Paint a surface wears (runtime/src/render/core/rt_paint.h): the game's markings, each a blended mesh laid a few units over a surface
// (Dreadnought's landing rings and stripes, the grass over a planet's stone, the cracks in ice). They have no light of their own: what they
// make of the surface's colour, roughness and metalness is laid on it before any light, as each one's blend lays it over the picture, in
// the display's encoding as the raster does.
static const uint kPaintOver = 1u, kPaintTimes = 2u, kPaintPlus = 3u;  // RtPaintBlend
static const uint kPaintMost = 3u;  // layers at one point: the nearest
static const uint kPaintTaps = 4u;
// Together: the surface's colour x keep + add, its roughness and metalness x keep_shine + shine.
struct RtPainted {
    float3 keep, add;
    float2 shine;
    float keep_shine;
};
RtPainted rt_unpainted() {
    RtPainted p;
    p.keep = float3(1.0f, 1.0f, 1.0f);
    p.add = float3(0.0f, 0.0f, 0.0f);
    p.shine = float2(0.0f, 0.0f);
    p.keep_shine = 1.0f;
    return p;
}
// One more layer, over those laid: `base` its colour (encoded), `shine` its roughness and metalness.
void rt_painted_lay(inout RtPainted p, uint blend, float cover, float3 base, float2 shine) {
    if (blend == kPaintTimes) {
        const float3 by = lerp(float3(1.0f, 1.0f, 1.0f), base, cover);
        p.keep *= by;
        p.add *= by;
    } else if (blend == kPaintPlus) {
        p.add += base * cover;
    } else {
        p.keep *= 1.0f - cover;
        p.add = lerp(p.add, base, cover);
        p.shine = lerp(p.shine, shine, cover);
        p.keep_shine *= 1.0f - cover;
    }
}
// A surface with it on: `base` its colour, encoded; no more sent back than a surface does.
void rt_painted_on(RtPainted p, inout float3 base, inout float rough, inout float metal) {
    const float3 all_ = base * p.keep + p.add;
    base = all_ / max(1.0f, max(all_.r, max(all_.g, all_.b)));
    rough = rough * p.keep_shine + p.shine.x;
    metal = metal * p.keep_shine + p.shine.y;
}
// How much of what is under it a layer covers: by its picture's alpha at `uv` (`steps` the footprint there) and its corners', between
// the four values its item holds.
float rt_paint_cover(uint at, uint word, float2 uv, float4 steps, float corner_alpha) {
    const uint four = g_items.Load(at + kItemPaintCover);
    const float4 c = float4(uint4(four, four >> 8u, four >> 16u, four >> 24u) & 255u) / 255.0f;
    const uint map = (word >> 8u & kPbrNoTexture) | (word >> 2u & 15u) << 23u;
    const float t = rt_map(map, uv, steps, 0.0f, float4(1.0f, 1.0f, 1.0f, 1.0f), kPaintTaps).a;
    return lerp(lerp(c.x, c.y, t), lerp(c.z, c.w, t), saturate(corner_alpha));
}
// The paint on the surface that a ray meets at `reach`: every layer before it, as the raster laid them there (the eye's ray: a one-sided
// layer from its front alone). `cone` the ray's spread. Nothing in a frame that holds none.
RtPainted rt_paint_layers(float3 origin, float3 dir, float reach, float cone) {
    RtPainted p = rt_unpainted();
    uint n = 0u;
    uint item_[kPaintMost], triangle_[kPaintMost];
    float2 where_[kPaintMost];
    float t_[kPaintMost];
    [unroll] for (uint z = 0u; z < kPaintMost; ++z) {
        item_[z] = 0u;
        triangle_[z] = 0u;
        where_[z] = float2(0.0f, 0.0f);
        t_[z] = 0.0f;
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.0f;
    ray.TMax = reach + reach * (1.0f / 32768.0f);  // one laid on the surface itself is on it, by the floats' steps
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE | RAY_FLAG_CULL_BACK_FACING_TRIANGLES, kMaskBlended, ray);
    while (query.Proceed()) {
        const uint item = rt_hit_item(query.CandidateInstanceID());
        if (g_items.Load(g_at.x + item * kItemBytes + kItemPaint) == 0u) {
            continue;
        }
        // Kept nearest first; past the last place the farthest is let go.
        uint c_item = item, c_triangle = query.CandidatePrimitiveIndex();
        float2 c_where = query.CandidateTriangleBarycentrics();
        float c_t = query.CandidateTriangleRayT();
        [unroll] for (uint k = 0u; k < kPaintMost; ++k) {
            if (k >= n || c_t < t_[k]) {
                const uint o_item = item_[k], o_triangle = triangle_[k];
                const float2 o_where = where_[k];
                const float o_t = t_[k];
                item_[k] = c_item;
                triangle_[k] = c_triangle;
                where_[k] = c_where;
                t_[k] = c_t;
                c_item = o_item;
                c_triangle = o_triangle;
                c_where = o_where;
                c_t = k < n ? o_t : 3.0e38f;
            }
        }
        n = min(n + 1u, kPaintMost);
    }
    // The farthest first, each over those before it.
    [loop] for (uint left = n; left != 0u; --left) {
        const uint k = left - 1u;
        const uint at = g_at.x + item_[k] * kItemBytes;
        const uint4 w0 = RT_WIDE(g_items, at), w1 = RT_WIDE(g_items, at + 16u), w2 = RT_WIDE(g_items, at + 32u), w3 = RT_WIDE(g_items, at + 48u);
        if (w0.z >= kMeshNone) {
            continue;
        }
        const uint word = g_items.Load(at + kItemPaint);
        const RtMaterial m = rt_material(at, w0, w2, w3);
        const RtCorners c = rt_corners(w0, w1, w2.z, g_items.Load(at + 76u), g_items.Load(at + 88u), triangle_[k]);
        const RtFace f = rt_face(c, float3(1.0f - where_[k].x - where_[k].y, where_[k]), -dir, m.grey);
        float4 steps = rt_footprint(f, dir, rt_cone_width(origin, t_[k], cone));
        const float4 own_steps = steps;
        const float2 uv = rt_moved(at, f.uv, steps);
        const RtPaint look = rt_paint_at(at, m, f, uv, steps, own_steps, kPaintTaps);
        rt_painted_lay(p, word & 3u, rt_paint_cover(at, word, uv, steps, f.vertex_alpha), rt_enc(look.colour), float2(look.rough, look.metal));
    }
    return p;
}

// ---- Thick liquids (rt_thick.hlsli): swamp, goo, mud, lava.
// The record's colour map as their relief's field: its light by its own wraps.
struct RtThickField {
    uint map;
    bool alpha;  // lava's: the height the cook gave its picture, not the picture's light
    float of(float4 texel) {
        return alpha ? texel.a : dot(texel.rgb, kLuminance);
    }
    float2 size(uint level) {
        uint width, height, count;
        g_textures[NonUniformResourceIndex(pbr_texture_index(map))].GetDimensions(level, width, height, count);
        return float2(max(width, 1u), max(height, 1u));
    }
    uint levels() {
        uint width, height, count;
        g_textures[NonUniformResourceIndex(pbr_texture_index(map))].GetDimensions(0u, width, height, count);
        return max(count, 1u);
    }
    int wrapped(int at, int count, uint wrap) {
        const int turn = wrap == 2u ? 2 * count : count;
        const int in_ = ((at % turn) + turn) % turn;
        return wrap == 0u ? clamp(at, 0, count - 1) : in_ < count ? in_ : 2 * count - 1 - in_;
    }
    float texel(int x, int y, uint level) {
        const int2 across = int2(size(level));
        const uint2 wraps = pbr_texture_wraps(map);
        const int3 at = int3(wrapped(x, across.x, wraps.x), wrapped(y, across.y, wraps.y), int(level));
        return of(g_textures[NonUniformResourceIndex(pbr_texture_index(map))].Load(at));
    }
    float light(float2 uv, float lod) {
        const float2 held = clamp(uv, 0.002f, 0.998f);
        const float2 mirrored = 1.0f - abs(frac(uv * 0.5f) * 2.0f - 1.0f);
        const uint2 wraps = pbr_texture_wraps(map);
        const float2 at = select(wraps == 0u, held, select(wraps == 2u, mirrored, uv));
        return of(g_textures[NonUniformResourceIndex(pbr_texture_index(map))].SampleLevel(g_wrap, at, lod));
    }
};
// Worn stone (rt_is_worn: Melty Molten's rock): a thin polished coat over a rough dark ground. The game bends the look into a
// soft picture of light by a map laid on the mesh: even places stay calm, and rims, holes and steep sides break into curls. So
// that map is the stone's relief, read as a thick liquid's (round ridges, no specks), still and slight, and the coat mirrors at
// least the studio's light (rt_studio): a lava stage has nothing bright and even to mirror. How high the map stands from black
// to white, in its repeats; how many of its texels a repeat are read, as a power of two; and what a ridge's foot loses of its
// light.
static const float kWornRise = 0.45f, kWornTexels = 5.25f, kWornFoot = 0.35f;
// The normal on the relief, how light the map is there, and what the ridges about the place leave of the light.
float3 rt_worn_normal(uint at, RtMaterial m, RtFace face, float2 uv, float4 steps, out float light, out float open_) {
    const float g00 = dot(face.along_u, face.along_u), g01 = dot(face.along_u, face.along_v), g11 = dot(face.along_v, face.along_v);
    const float gram = g00 * g11 - g01 * g01;
    const float over = gram > 1e-24f * max(g00 * g11, 1e-30f) ? 1.0f / max(gram, 1e-38f) : 0.0f;
    const float3 up_u = (face.along_u * g11 - face.along_v * g01) * over, up_v = (face.along_v * g00 - face.along_u * g01) * over;
    float4 xy = float4(up_u.x, up_v.x, up_u.y, up_v.y), z = float4(up_u.z, up_v.z, 0.0f, 0.0f);
    rt_moved(at, face.uv, xy);
    rt_moved(at, face.uv, z);
    const float3 over_u = float3(xy.x, xy.z, z.x), over_v = float3(xy.y, xy.w, z.y);
    const float a_unit = sqrt(max(0.5f * (dot(over_u, over_u) + dot(over_v, over_v)), 1e-20f));  // repeats
    RtThickField field;
    field.map = m.maps.y;
    field.alpha = false;
    const float2 size = field.size(0u), a = steps.xy * size, b = steps.zw * size;
    const float lod = max(0.5f * log2(max(max(dot(a, a), dot(b, b)), 1e-12f)), log2(size.x) - kWornTexels);
    const ThickRelief r = thick_relief(field, 31u << 25u, uv, lod);  // from black to white
    light = r.height;
    open_ = 1.0f - kWornFoot * saturate((field.light(uv, lod + kThickWide) - r.height) * 20.0f);
    const float3 rise = (over_u * r.slope.x + over_v * r.slope.y) * (kWornRise / a_unit);
    return thick_faced(normalize(face.ns - (rise - face.ns * dot(rise, face.ns))), face.back, face.ns);
}
// The whole of a thick liquid's look for the hit being read (thick_seen), as the surface pass has it: rt_apply.hlsl own_light.
static bool g_thick_whole = false;
// Which map that is: the colour's, or the one in the emission's place where the lines lie on another layer of the model
// (materials.tsv thick=KIND:HOLLOW:RIDGE:PICTURE).
uint rt_thick_map(RtMaterial m) {
    return pbr_texture_index(m.maps.x) != kPbrNoTexture ? m.maps.x : m.maps.w;
}
bool rt_is_thick(RtMaterial m) {
    return thick_kind(m.height) != kThickNone && ice_kind(m.height) == 0u && pbr_texture_index(rt_thick_map(m)) != kPbrNoTexture;
}
bool rt_is_lava(RtMaterial m) {
    return rt_is_thick(m) && thick_is_lava(m.height);
}
// The game lays most of its lavas' picture on them twice (rt_thick.hlsli kThickTwice): one that repeats both ways can be.
bool rt_lava_twice(RtMaterial m) {
    return thick_kind(m.height) == kThickLava && all(pbr_texture_wraps(rt_thick_map(m)) == 1u);
}
// How such a surface looks at `place` (the eye's space) from `view`: `uv` and `steps` the place and the footprint on its maps
// (rt_moved), `width` a pixel's or the cone's width there. `whole`: a pixel's, else a hit's.
// The normal comes back in the eye's space.
ThickLook rt_thick_seen(uint at, RtMaterial m, RtFace face, float2 uv, float4 steps, float3 place, float3 view, float width, bool whole) {
    // The coordinate's gradient over the face, dual to its two ways along it, then as the draw moves the coordinate.
    const float g00 = dot(face.along_u, face.along_u), g01 = dot(face.along_u, face.along_v), g11 = dot(face.along_v, face.along_v);
    const float gram = g00 * g11 - g01 * g01;
    const float over = gram > 1e-24f * max(g00 * g11, 1e-30f) ? 1.0f / max(gram, 1e-38f) : 0.0f;
    const float3 up_u = rt_world_dir((face.along_u * g11 - face.along_v * g01) * over);
    const float3 up_v = rt_world_dir((face.along_v * g00 - face.along_u * g01) * over);
    float4 xy = float4(up_u.x, up_v.x, up_u.y, up_v.y), z = float4(up_u.z, up_v.z, 0.0f, 0.0f);
    rt_moved(at, face.uv, xy);
    rt_moved(at, face.uv, z);
    ThickPlace p;
    p.word = m.height | (whole && rt_lava_twice(m) ? kThickTwice : 0u);
    p.uv = uv;
    p.steps = steps;
    p.over_u = float3(xy.x, xy.z, z.x);
    p.over_v = float3(xy.y, xy.w, z.y);
    p.place = rt_wave_world(place);
    p.facet = rt_world_dir(face.ng);
    p.smooth_ = rt_world_dir(face.ns);
    p.view = rt_world_dir(view);
    p.sun = rt_world_dir(rt_sun_about(face.ns));
    p.width = width;
    p.seconds = g_stage.z;
    p.rim = thick_kind(m.height) == kThickHoney ? 1.0f - saturate((dot(face.vertex, kLuminance) / max(m.grey, 0.01f) - 0.4f) * 2.0f) : 0.0f;
    RtThickField field;
    field.map = rt_thick_map(m);
    field.alpha = thick_is_lava(m.height);
    ThickLook l = thick_seen(field, p, whole);
    l.normal = rt_eye_dir(l.normal);
    return l;
}
// A surface's roughness with the slopes its footprint no longer shows (as the water's: rt_ring_face).
float rt_rough_with(float rough, float slope_lost) {
    const float own = rough * rough;
    return sqrt(sqrt(saturate(own * own + slope_lost)));
}
// ---- Ice (rt_ice.hlsli). Its picture (the one the game bends its painted sky by: frost, scratches, facets) says where it is
// frosted; its colour is the ice's own.
bool rt_is_ice(RtMaterial m) {
    return ice_kind(m.height) != 0u;
}
// The game's own picture of the ice, read as the game reads it, lit by our light under a clear skin (rt_ice.hlsli).
struct RtIce {
    float3 u, v;            // the ways of the mesh's coordinate over the face, unit
    float3 over_u, over_v;  // and its gradient there: how fast each of the two grows, a unit
    bool given;             // the row names a picture
};
RtIce rt_ice_face(RtMaterial m, RtFace face) {
    const float g00 = dot(face.along_u, face.along_u), g01 = dot(face.along_u, face.along_v), g11 = dot(face.along_v, face.along_v);
    const float gram = g00 * g11 - g01 * g01;
    const float over = gram > 1e-24f * max(g00 * g11, 1e-30f) ? 1.0f / max(gram, 1e-38f) : 0.0f;
    RtIce i;
    i.over_u = (face.along_u * g11 - face.along_v * g01) * over;
    i.over_v = (face.along_v * g00 - face.along_u * g01) * over;
    i.u = rt_safe_normalize(face.along_u - face.ns * dot(face.along_u, face.ns), float3(0.0f, 0.0f, 0.0f));
    i.v = rt_safe_normalize(face.along_v - face.ns * dot(face.along_v, face.ns), float3(0.0f, 0.0f, 0.0f));
    i.given = pbr_texture_index(rt_thick_map(m)) != kPbrNoTexture && (m.height >> 20u & 31u) != (m.height >> 25u & 31u);
    return i;
}
float rt_ice_light(RtMaterial m, float2 uv, float4 steps, uint taps) {
    return dot(rt_map(rt_thick_map(m), uv, steps, 0.0f, float4(1.0f, 1.0f, 1.0f, 1.0f), taps).rgb, kLuminance);
}
float rt_ice_level(RtMaterial m, float2 uv, float4 steps, uint taps) {
    return thick_level_of(m.height, dot(rt_map(rt_thick_map(m), uv, steps, 0.0f, float4(1.0f, 1.0f, 1.0f, 1.0f), taps).rgb, kLuminance));
}
// How far the bent look goes over the mesh's coordinate until it is `deep` units under the skin.
float2 rt_ice_under(uint at, RtFace face, RtIce i, float3 view, float3 normal, float deep) {
    const IceWay w = ice_way(view, normal);
    const float3 way = w.dir * (deep / max(w.down, 0.3f));
    float4 moved = float4(dot(way, i.over_u), dot(way, i.over_v), 0.0f, 0.0f);
    rt_moved(at, face.uv, moved);
    return moved.xy;
}
// The facets at a point of clear ice: their lean, and the light in them at the skin and deeper in, along the bent look.
struct RtIceFacets {
    float3 ns;
    float3 glow;     // linear, to be lit
    float picture;   // the skin's alone
};
RtIceFacets rt_ice_facets(uint at, RtMaterial m, RtFace face, RtIce i, float3 own, float2 uv, float4 steps, float3 view, uint taps) {
    RtIceFacets f;
    const float4 skin_steps = steps * kIceFacetSkin;
    const float texels = max(length(skin_steps.xy), length(skin_steps.zw)) * kIceFacetPicture;
    const float told = ice_told(texels);
    const float level = rt_ice_light(m, uv * kIceFacetSkin, skin_steps, taps);
    float3 lean = ice_lean(i.u, i.v, level);
    [branch] if (texels < 1.0f) {
        // Close by, a point between two facets lies between their two leans. By the level between their levels the lean went round through
        // every way there: each facet had a curled line about it, and the sun drew a white scribble along the lines.
        const float2 at_texel = uv * kIceFacetSkin * kIceFacetPicture - 0.5f, first = floor(at_texel), part = at_texel - first;
        lean = float3(0.0f, 0.0f, 0.0f);
        [loop] for (uint k = 0u; k < 4u; ++k) {
            const float2 step_ = float2(k & 1u, k >> 1u);
            const float2 share = lerp(1.0f - part, part, step_);
            lean += ice_lean(i.u, i.v, rt_ice_light(m, (first + step_ + 0.5f) / kIceFacetPicture, float4(0.0f, 0.0f, 0.0f, 0.0f), 1u)) * (share.x * share.y);
        }
    }
    f.ns = ice_leaned(face.ns, lean, told);
    const float bend = ice_bend(m.height, level);
    const float3 about = rt_world_dir(face.ng);
    const float2 there = 0.5f * about.xz + 0.5f + float2(0.0f, bend);
    f.picture = ice_ring(lerp(kIceMean, rt_ice_light(m, there, skin_steps * 2.0f, taps), told));
    const float2 under = rt_ice_under(at, face, i, view, face.ns, kIceDeep);  // by the even face: by each facet's lean its edges curled
    const float deep = ice_ring(rt_ice_light(m, (uv + under) * kIceFacetDeep, steps * kIceFacetDeep, taps));
    f.glow = ice_glow(own, f.picture + kIceDeepShare * deep, ice_even(m.height));
    return f;
}
void rt_paint_ice(uint at, RtMaterial m, RtFace face, float2 uv, float4 steps, float3 view, uint taps, inout RtPaint p) {
    const RtIce i = rt_ice_face(m, face);
    float level = 0.0f, mirrored = 0.0f;
    float3 ns = face.ns;
    [branch] if (i.given && ice_kind(m.height) == kIceClear) {
        // A wall in the ice: the facets' mean light. The skin over it holds the facets: laid on both, the two stood as a crackle.
        p.colour = ice_glow(rt_enc(p.colour), ice_ring(kIceMean), 0.0f);
    } else if (i.given) {
        // The streaks lie a little under the skin; the skin rises over them. How fast: by a step of the footprint, two texels at least.
        const float step_ = max(max(length(steps.xy), length(steps.zw)), 1.0f / 256.0f);
        level = rt_ice_level(m, uv, steps, taps);
        const float to_u = rt_ice_level(m, uv + float2(step_, 0.0f), steps, taps) - level, to_v = rt_ice_level(m, uv + float2(0.0f, step_), steps, taps) - level;
        ns = ice_streaked(face.ns, (i.over_u * to_u + i.over_v * to_v) / step_);
        const float2 under = rt_ice_under(at, face, i, view, face.ns, kIceUnder);
        p.colour = ice_frost(rt_enc(p.colour), rt_ice_level(m, uv + under, steps, taps));
        mirrored = kIceFrostMirror;
    }
    p.ns = thick_faced(ns, view, face.ns);
    p.rough = rt_rough_with(ice_skin_rough(level), 0.0f);
    p.metal = mirrored;
    p.alpha = 1.0f;
}
// The skin of ice that is looked through (a clear layer's): each facet its own lean, for its mirror and for the look that goes in,
// and the light in the facets. What a facet turns back beyond its Fresnel's is returned over kIceFaceted (rt_clear.hlsl). A being of ice
// (kIcePainted) has no facets: its paint shows, and it returns nothing.
bool rt_is_ice_skin(uint at) {
    return ice_by_index(rt_clear_ior(at));
}
float rt_paint_ice_skin(uint at, RtMaterial m, RtFace face, float2 uv, float4 steps, float3 view, uint taps, inout RtPaint p) {
    const RtIce i = rt_ice_face(m, face);
    float3 ns = face.ns;
    float level = 0.0f, word = 0.0f;
    [branch] if (rt_is_ice(m) && i.given) {
        const RtIceFacets f = rt_ice_facets(at, m, face, i, rt_enc(p.colour), uv, steps, view, taps);
        level = f.picture;
        ns = f.ns;
        word = kIceFaceted + ice_crack(f.picture);
        p.colour = f.glow;
    } else if (rt_is_ice(m)) {
        word = kIceFaceted;  // a plate of ice: its own picture is the light in it
    }
    p.ns = thick_faced(ns, view, face.ns);
    p.rough = rt_rough_with(ice_skin_rough(level), 0.0f);
    return word;
}
// Lava's paint for what its picture holds: light and height, no colour (rt_thick_lava.hlsli).
void rt_paint_lava(RtMaterial m, ThickLook l, float4 steps, uint taps, inout RtPaint p) {
    if (rt_lava_twice(m)) {
        const float4 second = rt_map(m.maps.w, thick_second(l.uv), thick_second_steps(steps), 0.0f, float4(1.0f, 1.0f, 1.0f, 1.0f), taps);
        p.emission = 0.5f * (p.emission + m.s.emission * pbr_srgb_decode(second.rgb));
    }
    const LavaLook s = lava_look(l, m.s.emission, p.emission);
    p.colour = s.colour;
    p.emission = s.emission;
    p.rough = s.rough;
    p.metal = 0.0f;
    p.alpha = 1.0f;
}

// ---- What a hit knows.
struct RtHit {
    float3 at, ng, ns;     // place, geometric normal, shading normal (facing the ray)
    float2 uv;             // its first coordinate
    float3 vertex;         // its vertex colour, linear (1 if none)
    uint item, slot;       // the frame's item, its object's slot
    uint klass, flags;     // NEBULA_HIT_* class and flags: how a walk goes on past it, never how it is lit
    uint item_flags;       // the item table's word 1
    float3 base;           // its albedo, or a metal's reflectance, in the display's encoding as the surface images hold it
    float alpha;           // its first map's alpha
    float paint_alpha;     // the alpha the game blends it by (of paint, its cover, where the pass lays it: RT_LOOK_PAINT); -1 where nothing blends it
    float3 emission;       // its own light, linear
    float roughness, metal, share, ior, thickness;
    float far;             // the ray's length to it
    float3 view;           // toward where the ray came from
    bool glows;            // it sends back nothing but its own light
    bool listed;           // that light is one of the lamps' list: a ray that lights something takes it there
    bool glow_body;        // a lit body that glows (word 14 bit 25)
    bool gold;             // a gold with a light of its own (rt_material.hlsli): seen, and lights nothing
    float through;         // the sun's share on its far side (a crown, a cloud, a thin sheet); its sun ray passes its own item
    float lift;            // how far over its facet its round surface stands (rt_lift): a ray toward a light leaves from there
    float bend;            // the radius of its surface's bend, units (rt_bend), where light wanders inside it; else kRtFlat
};

// What the item's words alone say of a hit: its place, its class and what a walk does with it.
RtHit rt_hit_record(uint item, uint at, uint4 w0, uint4 w2, uint4 w3, float far_, float3 origin, float3 direction) {
    RtHit h;
    h.at = origin + direction * far_;
    h.view = -direction;
    h.ng = -direction;
    h.ns = -direction;
    h.uv = float2(0.0f, 0.0f);
    h.vertex = float3(1.0f, 1.0f, 1.0f);
    h.item = item;
    h.slot = w0.x;
    h.item_flags = w0.y;
    h.klass = w2.w & 255u;
    h.flags = w2.w >> 8u & 255u;
    h.roughness = float(w2.w >> 16u & 255u) / 255.0f;
    h.metal = float(w2.w >> 24u) / 255.0f;
    h.base = rt_bytes3(w3.x);
    h.share = 0.0f;
    h.bend = kRtFlat;
    h.alpha = 1.0f;
    h.paint_alpha = -1.0f;
    h.gold = false;
    h.emission = float3(0.0f, 0.0f, 0.0f);
    // A clear thing's index (word 15 bits 12-19, (n - 1) x 100; 0 its class's own) and thickness (word 17, units).
    const uint ior_bits = h.klass == kRtMetal ? 0u : w3.w >> 12u & 255u;
    h.ior = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : h.klass == kRtWater ? kShadeIorWater : kShadeIorDefault;
    h.thickness = asfloat(g_items.Load(at + 68u));
    h.far = far_;
    const bool area = (w0.y & kRtItemArea) != 0u;
    h.listed = (w3.z >> 24u & 1u) != 0u && !area;
    h.glow_body = (w3.z >> 25u & 1u) != 0u;
    h.glows = h.klass == kRtEmissive || (w0.y & kRtItemHot) != 0u;
    const float cooked_through = float(w3.z >> 26u) / 63.0f;
    h.through = cooked_through > 0.0f ? cooked_through : rt_item_through(at, w0.y);
    h.lift = 0.0f;
    return h;
}

// The face a ray met: its normals, its place and its vertices' colour into `h`. The place is the corners' by the hit's
// weights: origin + direction x far is as far off the face as a float's step of `far` is long.
RtFace rt_hit_face(uint at, uint4 w0, uint4 w1, uint4 w2, uint triangle_, float2 where_, float grey, inout RtHit h) {
    const RtCorners c = rt_corners(w0, w1, w2.z, g_items.Load(at + 76u), g_items.Load(at + 88u), triangle_);
    const float3 weight = float3(1.0f - where_.x - where_.y, where_.x, where_.y);
    const RtFace f = rt_face(c, weight, h.view, grey);
    h.at = c.place[0] * weight.x + c.place[1] * weight.y + c.place[2] * weight.z;
    h.lift = rt_lift(c, weight, h.at, f.ng);
    h.ng = f.ng;
    h.ns = f.ns;
    h.uv = f.uv;
    h.bend = rt_bend(c);
    return f;
}

// The face of a hit on a traced ring of water (rt_hit_triangle): its body's still surface where the ray met the ring,
// which is the place the hit's record holds, tilted as the sea stands there (rt_sea.hlsli): its swell the side it shows, the
// waves and ripples a footprint `width` units across still sees its normal, those it does not its roughness. A ring has no
// coordinates and no vertex colour.
void rt_ring_face(uint triangle_, uint word15, float width, inout RtHit h) {
    const float3 still = rt_ring_normal(triangle_, h.at);
    const float3 at_world = rt_wave_world(h.at), n_world = rt_world_dir(still);
    const SeaWater water = sea_water(triangle_, word15, kDeepDepth);
    const float3 swell = sea_swell(water, triangle_, at_world);
    const float3 look = rt_world_dir(-h.view);
    const float stretch = 1.0f / max(abs(dot(n_world, look)), 0.1f);
    float variance;
    const float3 rise = sea_rise(water, at_world, n_world, look - n_world * dot(look, n_world), width, stretch, variance);
    const float3 body_ = water_tilted(still, swell);
    const float side = dot(body_, h.view) < 0.0f ? -1.0f : 1.0f;
    const float3 waved = side * water_tilted(still, swell + rise);
    h.ng = side * body_;
    h.ns = dot(waved, h.view) > 0.0f ? waved : h.ng;
    const float own = h.roughness * h.roughness;
    h.roughness = sqrt(sqrt(saturate(own * own + variance)));
}

// Everything a hit knows: its record (rt_material), its face and its maps at the ray cone's footprint (Akenine-Moller et
// al. 2021, "Improved Shader and Texture Level of Detail Using Ray Cones"): `cone` is the ray's spread, radians a unit.
void rt_hit_read(uint item, uint triangle_, float2 where_, float far_, float3 origin, float3 direction, float cone, out RtHit h) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 w0 = RT_WIDE(g_items, at), w1 = RT_WIDE(g_items, at + 16u), w2 = RT_WIDE(g_items, at + 32u), w3 = RT_WIDE(g_items, at + 48u);
    h = rt_hit_record(item, at, w0, w2, w3, far_, origin, direction);
    const RtMaterial m = rt_material(at, w0, w2, w3);
    h.roughness = m.s.roughness;
    h.metal = m.s.metalness;
    h.base = rt_enc(saturate(m.s.albedo));
    h.emission = m.s.emission * pbr_srgb_decode(saturate(m.light.gain + m.light.base));
    if (rt_ring_hit(triangle_)) {
        rt_ring_face(triangle_, w3.w, rt_cone_width(origin, far_, cone), h);
    } else if (w0.z < kMeshNone) {
        const RtFace f = rt_hit_face(at, w0, w1, w2, triangle_, where_, m.grey, h);
        h.bend = any(m.s.scatter > 0.0f) ? h.bend : kRtFlat;
        float4 steps = rt_footprint(f, direction, rt_cone_width(origin, far_, cone));
        RtPaint p;
        [branch] if (rt_is_thick(m)) {
            const float4 own_steps = steps;
            const float2 uv = rt_moved(at, f.uv, steps);
            const ThickLook thick = rt_thick_seen(at, m, f, uv, steps, h.at, h.view, rt_cone_width(origin, far_, cone), g_thick_whole);
            RtFace raised = f;
            raised.ns = thick.normal;
            p = rt_paint_at(at, m, raised, thick.uv, steps, own_steps, kRtHitTaps);
            if (rt_is_lava(m)) {
                rt_paint_lava(m, thick, steps, kRtHitTaps, p);
                h.glow_body = true;  // its crust takes light, its melt gives it
            } else {
                const ThickPaint own = thick_paint(m.height, thick, p.colour, p.rough);
                p.colour = own.colour;
                p.rough = rt_rough_with(own.rough, thick.slope_lost);
                p.metal = max(p.metal, own.gold);
            }
        } else {
            p = rt_paint(at, m, f, steps);
            [branch] if (rt_is_ice(m)) {
                float4 moved = steps;
                const float2 there = rt_moved(at, f.uv, moved);
                rt_paint_ice(at, m, f, there, moved, h.view, kRtHitTaps, p);
            }
        }
        h.vertex = m.art.vertex_on_map > 0.0f ? rt_lin(f.vertex) * f.clean : h.vertex;
        h.ns = dot(p.ns, h.view) > 0.0f ? p.ns : f.ns;
        const RtCoinLook coin = rt_coin_look(m, h.ns, h.view, f.vertex);
        h.base = rt_enc(m.gold ? coin.takes : p.colour);
        h.alpha = p.alpha;
        h.paint_alpha = (w0.y & kItemSurface) != 0u && h.klass == kClassWaterFoam ? saturate(p.alpha * f.vertex_alpha) : -1.0f;
        h.roughness = p.rough;
        h.metal = p.metal;
        h.gold = m.gold;
        h.emission = m.gold ? (rt_coin_plain(m) ? m.s.emission : p.emission) * coin.gives : p.emission;
        [branch] if (rt_lit_by_place(m)) {
            h.emission += rt_place_light(at, m, h.at, f.ng, direction, rt_cone_width(origin, far_, cone), kRtHitTaps);
        }
#if RT_LOOK_PAINT
        const uint painted = (g_more.z & kRtHasPaint) != 0u ? g_items.Load(at + kItemPaint) : 0u;
        [branch] if (painted != 0u) {
            float4 moved = rt_footprint(f, direction, rt_cone_width(origin, far_, cone));
            const float2 there = rt_moved(at, f.uv, moved);
            h.paint_alpha = rt_paint_cover(at, painted, there, moved, f.vertex_alpha);
        }
#endif
    }
    h.emission *= m.lit;  // a part that is switched off gives no light of its own
}
// A hit's record and its face's shape, no map read (`base` the record's colour, no emission): what a walk that steers by
// what it meets reads at each leg (RT_LOOK_SHAPE), the one hit it shades being read whole at its end.
void rt_hit_read_shape(uint item, uint triangle_, float2 where_, float far_, float3 origin, float3 direction, out RtHit h) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 w0 = RT_WIDE(g_items, at), w1 = RT_WIDE(g_items, at + 16u), w2 = RT_WIDE(g_items, at + 32u), w3 = RT_WIDE(g_items, at + 48u);
    h = rt_hit_record(item, at, w0, w2, w3, far_, origin, direction);
    if (rt_ring_hit(triangle_)) {
        rt_ring_face(triangle_, w3.w, rt_cone_width(origin, far_, 0.0f), h);
    } else if (w0.z < kMeshNone) {
        const bool coloured = (h.flags & kRtHitVertexColour) != 0u;
        const RtFace f = rt_hit_face(at, w0, w1, w2, triangle_, where_, kVertexGrey, h);
        h.vertex = coloured ? rt_lin(f.vertex) * f.clean : h.vertex;
    }
}

// ---- The sky past everything.
// The sky along `dir`, what a ray that meets nothing shows (rt_sky.hlsli). The stage's sun is not in it.
float3 rt_sky_picture(float3 dir) {
    return rt_sky_picture_by(g_wrap, dir);
}
// The lighting sky along `dir` (rt_sky.hlsli rt_sky_lit): what lights a wall is what a metal mirrors.
float3 rt_sky_light(float3 dir) {
    return rt_sky_lit(rt_sky_picture(dir), dir);
}
// The sky's own mesh where a ray meets it: the picture along that point from the eye, about which it is drawn; its first
// map where no picture is drawn. As drawn (the eye's), and as the lighting sky (every other ray's).
float3 rt_dome_drawn(RtHit h) {
    const bool drawn = rt_sky_drawn() && dot(h.at, h.at) > 0.0f;
    return drawn ? rt_sky_picture(rt_safe_normalize(h.at, float3(0.0f, 0.0f, -1.0f))) : rt_lin(h.base) + h.emission;
}
float3 rt_dome_light(RtHit h) {
    return rt_sky_lit(rt_dome_drawn(h), rt_safe_normalize(h.at, float3(0.0f, 0.0f, -1.0f)));
}

// The dome's mean luminance as the bounce rays see it (0 until the host has measured it).
float rt_dome_mean_lum() {
    if (g_shade.dome.w > 0.0f) {
        return max(rt_lum(1.0f / max(g_shade.dome.rgb, 1e-6f)), 1e-4f);
    }
    return g_shade.look.z > 0.0f ? 1.0f / g_shade.look.z : 0.0f;
}
// The lighting sky's light a gathered ray takes where it shows `sky`: at most kSkyPatchMost times its mean (a dark
// sky's painted sun is the traced sun's light, and a patch a hundred times the mean is a sample the reservoirs spread as
// discs).
static const float kSkyPatchMost = 8.0f;
float3 rt_sky_patch(float3 sky) {
    const float most = kSkyPatchMost * rt_lum(rt_sky_mean()), lum = rt_lum(sky);
    return lum > most && most > 0.0f ? sky * (most / lum) : sky;
}
// The same as it lights a body: less the colour the stage's sky light has given up (g_sky_up.w, core::rt_sky_held),
// as the mean already is (rt_sky_mean).
float3 rt_sky_lighting(float3 sky) {
    const float3 patch = rt_sky_patch(sky);
    float3 lit = lerp(patch, rt_lum(patch).xxx, saturate(g_sky_up.w));
    if (g_sun_light.w >= 1.0f) {  // by day (core::rt_day_word): never green or warm, no more than the sun lays
        lit.b = max(lit.b, max(lit.r, lit.g));
        lit *= 1.0f - saturate(g_sun_light.w - 1.0f);
    }
    return lit;
}

// The dome's luminance into the counters (fixed point, kDomeUnit a unit, each direction held to 8: the 4096 directions
// of rt_count_dome_directions sum inside 32 bits) for the host's running mean (11.1; core/rt_walk.cpp).
static const float kDomeUnit = 65536.0f;  // a dark dome (linear 0.01) to 1/655
void rt_count_dome(float3 dome) {
    // Rounded: a dark dome's linear values are small.
    rt_count_sum(44u, uint(clamp(rt_lum(dome), 0.0f, 8.0f) * kDomeUnit + 0.5f));
    rt_count(45u);
    // Its colour, a channel at a time (rt_sky_ratio).
    const uint3 c = uint3(clamp(dome, 0.0f, 8.0f) * kDomeUnit + 0.5f);
    rt_count_sum(48u, c.r);
    rt_count_sum(49u, c.g);
    rt_count_sum(50u, c.b);
}

// The dome's mean as a property of the stage's sky: kDomeDirections fixed directions of the world, cosine-weighted about the stage's
// one axis (g_sky_axis: the ground's up where the stage began), traced from the eye against the sky alone; the indirect pass and the
// reference each count the same set (threads 0 to 63 by 0 to 63), so both light by the same number. A direction that meets no dome is
// not counted. Never about the player's up: it turns as he runs round a small planet, and by this mean the whole stage's sky gives its
// light (rt_records.h rt_stage_light); every body changed its brightness with his way, and its histories brought that late.
static const uint kDomeDirections = 4096u;
static const float kSunOverMean = 4.0f, kSunWeightMost = 64.0f, kSunUnit = 256.0f;  // the dome's brightest part
void rt_count_dome_directions(uint2 id) {
    if (any(id >= uint2(64u, 64u)) || !(dot(g_sky_axis.xyz, g_sky_axis.xyz) > 0.25f)) {
        return;
    }
    const uint k = id.y * 64u + id.x;
    const float2 u = float2((float(k) + 0.5f) / float(kDomeDirections), frac(float(k) * 0.6180339887f));
    const float3 dir = rt_eye_dir(rt_cosine(normalize(g_sky_axis.xyz), u));
    uint item, triangle_;
    float2 where_;
    float far_;
    if (!rt_dome_ray(dir, item, triangle_, where_, far_)) {
        return;
    }
    RtHit h;
    rt_hit_read(item, triangle_, where_, far_, float3(0.0f, 0.0f, 0.0f), dir, 0.05f, h);
    const float3 dome = rt_dome_drawn(h);
    rt_count_dome(dome);  // the mean in linear light, as every ratio to it
    // The dome's brightest part, where its painted sun is (counters 53 to 56): each direction by how far its light
    // stands over kSunOverMean times the dome's mean, in the world (fixed point, kSunUnit a unit, a weight held to
    // kSunWeightMost: 4096 directions sum inside 31 bits), for the host's traced sun where the stage's key follows
    // the camera (rt_glue.cpp rt_sun).
    const float mean = rt_dome_mean_lum();
    if (mean > 1e-4f) {
        const float weight = clamp(rt_lum(dome) / mean - kSunOverMean, 0.0f, kSunWeightMost);
        const float3 world = rt_world_dir(dir) * (weight * kSunUnit);
        rt_count_sum(53u, asuint(int(round(world.x))));
        rt_count_sum(54u, asuint(int(round(world.y))));
        rt_count_sum(55u, asuint(int(round(world.z))));
        rt_count_sum(56u, uint(weight * kSunUnit + 0.5f));
    }
}


// ---- Light.
// Emitter `index` of the frame's list at a surface, unshadowed, as a share of the surface's own colour
// (rt_common.hlsli emitter_light: its facing, n.l, no wrap).
float3 rt_emitter_light(uint index, float3 at, float3 n, uint self, out float4 place, out uint slot) {
    return emitter_light(g_glow.x + index * 48u, at, n, self, place, slot);
}
// The slot whose lamps a hit takes none of (emitter_light's `self`), as the eye's pixel has it (rt_lights.hlsl): its own where
// it glows; a being's other parts take its lamps but the one inside its body.
uint rt_hit_self(RtHit h) {
    return h.glow_body ? h.slot : h.slot | kSelfOnlyOwnBody;
}

// Where a light's shadow ray goes: to a point of its disc facing the surface (8.5 R-3), stopping short of its body.
float3 rt_toward_light(float4 place, float3 from, float2 u, out float reach) {
    const float3 to = place.xyz - from;
    const float far_ = length(to);
    const float3 dir = to / max(far_, 1e-3f);
    const float3 aim = rt_within(dir, place.w / max(far_, max(place.w, 1e-3f)), u);
    reach = rt_short_of_light(from, aim, far_, place);
    return aim;
}
// The air's light (rt_volume.hlsl, rt_scatter.hlsl): the sun's a unit of its visibility gives, and the whole with the
// sky's open share `s`.
float3 rt_air_sun() {
    return rt_sun_light();
}
float3 rt_air_share(float s, float3 v) {
    return rt_sky_mean() * s + rt_sun_light() * v;
}

// ---- What a hit sends back.
// Its own light, for a ray that looks; a ray that lights something takes a listed glow's through the lamps alone, never
// again by meeting it, and none at all where the glows light nothing (kRtNoGlowLight: rt-no-glow's matched captures).
// What a sea of lava or a sun gives to other things (a hot area light) is bounded, however bright it is seen: at most
// kRtSeaGives of the stage's white in luminance, and in the orange a black body near 1500 K shows on a camera (kRtSeaHue,
// of luminance 1). Its own radiance (2.75 of white at Freezeflame) flooded the cave's stone and Mario salmon pink.
static const float kRtSeaGives = 0.25f;
static const float3 kRtSeaHue = float3(2.63f, 0.60f, 0.16f);
float3 rt_sea_given(float3 emission, float far_) {
    return kRtSeaHue * (min(dot(emission, float3(0.2126f, 0.7152f, 0.0722f)), kRtSeaGives) * lava_shore(far_));
}
// What a looking ray sees of a hot body whose glow lies under white (a sun of 12 cd/m2, so that it does not flood its stage): the art
// whole, as the eye sees the game's picture of it. By its glow alone Bowser's sun was a dark ball in a mirror. Lava with a picture of
// its own shows that one (lava_look), whatever its glow.
float rt_hot_seen(RtHit h) {
    float seen = 1.0f;
    [branch] if ((h.item_flags & kRtItemHot) != 0u) {
        const uint at = g_at.x + h.item * kItemBytes, named = g_items.Load(at + 72u);
        const uint height = (named & kRtRecordFlag) != 0u ? g_items.Load((named & ~kRtRecordFlag) * 64u + 60u) : 0u;
        if ((height & kPbrNoHeight) != kPbrNoHeight || !thick_is_lava(height)) {
            const float3 root = rt_bytes3(g_items.Load(at + 56u));
            const float most = max(root.r, max(root.g, root.b));
            seen = most > 0.0f ? max(1.0f / (most * most * kRtEmissionMost), 1.0f) : 1.0f;
        }
    }
    return seen;
}
float3 rt_hit_emission(RtHit h, bool lighting) {
    if (!lighting) {
        return h.emission * rt_hot_seen(h);
    }
    if (h.listed || h.gold || (g_more.z & kRtNoGlowLight) != 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const bool sea = (h.item_flags & (kRtItemArea | kRtItemHot)) == (kRtItemArea | kRtItemHot);
    return sea ? rt_sea_given(h.emission, h.far) : h.emission;
}
// Its whole form: the record again by its four loads, with what its maps gave at the point.
PbrSurface rt_hit_surface(RtHit h, bool lighting) {
    const uint at = g_at.x + h.item * kItemBytes;
    const RtMaterial m = rt_material(at, uint4(h.slot, h.item_flags, 0u, 0u), RT_WIDE(g_items, at + 32u), RT_WIDE(g_items, at + 48u));
    return rt_surface_at(m, rt_lin(h.base), h.roughness, h.metal, rt_hit_emission(h, lighting));
}

// From just off a surface, on the side its geometric normal points to (rt_start).
float3 rt_off(float3 at, float3 ng) {
    return rt_start(at, ng, ng);
}

// A hit's sun shadow ray: where it leaves and the item it passes. It leaves from the side the sun is on: where that is the
// side seen, from the round surface the facet stands for (RtHit::lift); a crown's, a cloud's, a sheet's passes its own item
// (`self`; none else), the far side lit through it (rt_hit_facing).
void rt_hit_sun_way(RtHit h, out float3 from, out uint self) {
    const float3 sun = rt_sun_about(h.ns);
    const bool front = dot(h.ng, sun) >= 0.0f;
    from = rt_start(front ? h.at + h.ng * lift_toward(h.lift, dot(h.ng, sun), length(h.at)) : h.at, h.ng, sun);
    self = h.through > 0.0f ? h.slot : 0xFFFFFFFFu;
}
// What the blended things let through of a sun ray from `from` that the solid ones let through by `v`, at High as the
// sun pass (a hit under water takes the sun through it).
float3 rt_hit_sun_blended(float3 from, float3 toward, float3 v) {
    if (rt_part(kPartSun) >= 3u && any(v > 0.0f)) {
        float first;
        v *= let_through(from, toward, kRtFarAway, first);
    }
    return v;
}
// One sun shadow ray from a hit: toward the sun itself, or a point of its disc (`u`, the reference).
// `solid`: by the solid things alone, what is blended on its way not asked (kRtShadeSunSolid).
float3 rt_hit_sun_by(RtHit h, bool disc, float2 u, bool solid) {
    if (!rt_sun_traced()) {
        return float3(1.0f, 1.0f, 1.0f);  // no sun traced: the key is the authored light
    }
    // A wide body's ray always goes to one of its parts: by its middle a wall under it is lit or dark whole.
    const float3 toward = rt_body_wide(g_sun.w) ? rt_sun_ray_about(h.ns, u) : disc ? rt_within(rt_sun_about(h.ns), g_sun.w, u) : rt_sun_about(h.ns);
    float3 from;
    uint self;
    rt_hit_sun_way(h, from, self);
    const float3 v = rt_through_of(from, toward, kRtFarAway, self, rt_sun_mask((h.item_flags & kItemLit) != 0u));
    if (solid) {
        return v;
    }
    return rt_hit_sun_blended(from, toward, v);
}
float3 rt_hit_sun(RtHit h, bool disc, float2 u) {
    return rt_hit_sun_by(h, disc, u, false);
}

float rt_hit_facing(RtHit h) {
    const float turned = dot(h.ns, rt_sun_about(h.ns));
    if (turned < 0.0f && h.through > 0.0f) {
        return -h.through * turned;  // the far side of a crown, a cloud, a card by its share
    }
    // h.ns faces the ray: a solid sheet drawn from both sides (Mario's sleeves) is lit from the side seen alone.
    return max(turned, 0.0f);
}

// ---- The world light grid: for hits off the screen, the lights whose reach touches the hit's cell.
// kGridDrawn of the cell's lights by resampled importance sampling, by what each lays at the point (its light, its distance, the
// face's turn: rt_emitter_light), one kept; one shadow ray to it when `shadowed`. Each of them from its own stretch of the cell's
// list (rt_grid_draw.hlsli: the strongest first), so a cell of no more lights than that has every one looked at once: with two drawn
// anywhere in it, a lamp mirrored off the screen was found on some frames and not on others. Lights outside the grid (over 60 m away)
// are not seen by bounce rays.
// The glowing lines among them (the list's first g_grid.w) are looked at by their topmost joint alone, and half as many paths as lights looked at
// (rt_strand_path) stand for them all, spread evenly over about what each line lays: a walk over every piece of every line took as long as the longest
// of the hits beside it.
// For a hit that only lights something (kRtShadeLighting): its light is one of many rays' the filters average, never seen by itself.
// (Another hit looks at kGridDrawn: rt_grid_draw.hlsli.)
static const uint kGridDrawnBounce = 4u;
// A lamp's light through the water on its way (`to`: from the surface to the lamp), where the eye is under water (the
// lamps and what they light stand in the sea): Beer-Lambert by the water's own absorption (rt_water_absorb), red
// taken first, so a lava vent's warm light reaches the stone and the swimmer some metres off and fades to amber.
float3 rt_lamp_water(float3 to) {
    return rt_eye_under() ? rt_water_absorb(length(to)) : float3(1.0f, 1.0f, 1.0f);
}
// The one light kept of all that were looked at, each as often as it lays light there.
struct RtGridKept {
    float3 light;
    float4 place;
    uint slot;
    float target, sum;
};
void rt_grid_keep(inout RtGridKept kept, float3 light, float4 place, uint slot, inout uint seed) {
    const float target = rt_lum(light);
    if (!(target > 0.0f)) {
        return;
    }
    kept.sum += target;
    if (rt_random(seed) * kept.sum < target) {
        kept.light = light;
        kept.target = target;
        kept.place = place;
        kept.slot = slot;
    }
}
// A cell's glowing line, as emitter_light reads it.
RtLine rt_grid_line(uint emitter, uint self, out float4 place, out float3 colour, out uint slot) {
    place = asfloat(RT_WIDE(g_drops, emitter));
    const float4 lit = asfloat(RT_WIDE(g_drops, emitter + 16u));
    colour = lit.rgb;
    slot = g_drops.Load(emitter + 32u);
    return emitter_line(emitter, g_drops.Load(emitter + 36u), place.w, lit.w, slot, self);
}
float3 rt_grid_light_of(uint most, float3 at, float3 n, uint self, bool shadowed, inout uint seed) {
    if (g_shade.grid.z == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const int3 cell = int3(floor(float3(dot(at, g_shade.axis[0].xyz) + g_shade.axis[0].w, dot(at, g_shade.axis[1].xyz) + g_shade.axis[1].w,
                                        dot(at, g_shade.axis[2].xyz) + g_shade.axis[2].w)));
    if (any(cell < int3(0, 0, 0)) || any(cell >= int3(32, 16, 32))) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const uint2 run = g_tiles.Load2(g_shade.grid.x + uint((cell.z * 16 + cell.y) * 32 + cell.x) * 8u);
    if (run.y == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    RtGridKept kept;
    kept.light = float3(0.0f, 0.0f, 0.0f);
    kept.place = float4(0.0f, 0.0f, 0.0f, 0.0f);
    kept.slot = 0u;
    kept.target = kept.sum = 0.0f;
    // Of each line looked at: about what it lays, how many entries it stands for, where the list holds it.
    float about[kGridDrawn], stood[kGridDrawn], lines = 0.0f;
    uint its[kGridDrawn];
    const uint drawn = min(run.y, min(most, kGridDrawn));
    [loop] for (uint k = 0u; k < drawn; ++k) {
        const uint from = rt_grid_first(k, drawn, run.y), stretch = rt_grid_first(k + 1u, drawn, run.y) - from;
        const uint nth = stretch > 1u ? min(uint(rt_random(seed) * float(stretch)), stretch - 1u) : 0u;
        const uint entry = g_tiles.Load(g_shade.grid.y + (run.x + from + nth) * 4u);
        const float stands = float(max(entry >> 16u, 1u) * stretch);
        float4 place;
        uint slot;
        about[k] = 0.0f;
        stood[k] = stands;
        its[k] = g_glow.x + (entry & 0xFFFFu) * 48u;
        [branch] if ((entry & 0xFFFFu) < g_grid.w) {
            float3 colour;
            const RtLine line_ = rt_grid_line(its[k], self, place, colour, slot);
            if (!line_.own && line_.count != 0u) {
                const RtSeen whole = rt_segment_seen(rt_strand_top(line_.first, line_.count), at);
                about[k] = max(stands * rt_lum(colour) * rt_strand_about(whole, n, line_.r2, line_.reach2), 0.0f);
                lines += about[k];
            }
        } else {
            const float3 light = rt_emitter_light(entry & 0xFFFFu, at, n, self, place, slot) * stands;
            rt_grid_keep(kept, light * rt_lamp_water(place.xyz - at), place, slot, seed);
        }
    }
    [branch] if (lines > 0.0f) {
        const uint paths = max(most / 2u, 1u);
        const float u = rt_random(seed);
        [loop] for (uint p = 0u; p < paths; ++p) {
            float inside;
            const uint of = rt_grid_path_of(about, drawn, (float(p) + u) / float(paths) * lines, inside);
            float4 place;
            float3 colour;
            uint slot;
            const RtLine line_ = rt_grid_line(its[of], self, place, colour, slot);
            const RtStrandLight strand = rt_strand_path(line_.first, line_.count, at, n, line_.r2, line_.reach2, inside / about[of]);
            const float3 light = colour * (strand.share * stood[of] * lines / (about[of] * float(paths)));
            rt_grid_keep(kept, light * rt_lamp_water(strand.to), float4(at + strand.to, rt_strand_thick(strand.to, n, place.w)), slot, seed);
        }
    }
    if (!(kept.target > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float3 estimate = kept.light * (kept.sum / kept.target);
    if (shadowed) {
        const float3 from = rt_off(at, n);
        float reach;
        const float3 toward = rt_toward_light(kept.place, from, rt_random2(seed), reach);
        if (reach > 1.0f) {
            estimate *= rt_through(from, toward, reach, kept.slot);
        }
    }
    return estimate;
}
float3 rt_grid_light(float3 at, float3 n, uint self, bool shadowed, inout uint seed) {
    return rt_grid_light_of(kGridDrawn, at, n, self, shadowed, seed);
}

// ---- What a hit shows, for the real-time passes. Options:
static const uint kRtShadeSunRay = 1u;      // trace the sun from the hit (Medium, High); else Vh = 1 where it faces it
static const uint kRtShadeLightRay = 2u;    // the grid's light shadowed (every pass that lights a hit)
static const uint kRtShadeSkyOnly = 8u;     // Low: a hit is kHitDark, nothing read
static const uint kRtShadeLighting = 16u;   // a ray that lights something: a listed glow lights through the list, not by its hit
static const uint kRtShadeMirrorGiven = 64u;  // `o` is the light the hit's own mirror way brings, traced (rt_reflect.hlsl's metal bounce)
static const uint kRtShadeLampsShown = 128u; // with kRtShadeLighting: a listed glow met is seen all the same (the light a mirror's own ray brings: no lamp's highlight is added there)
static const uint kRtShadeSunSolid = 256u;    // the hit's sun by the solid things on its way alone: no glass's tint, no water's caustic (rt_reflect, rt_near)
// Only where the scene holds no water: under Buoy Base's sea a metal mirrored one lit yellow, not green (films of 12-19).
uint rt_sun_solid() {
    return (g_more.z & kRtHasWater) == 0u ? kRtShadeSunSolid : 0u;
}
static const uint kRtShadeLightOne = 512u;    // of the grid's lights one drawn by what each lays there, by one ray, standing for all (the clear layer)
static const uint kRtShadeLightWhole = 32u; // the grid's every light, shadowed by rays to the strongest two (rt_strong.hlsli; the clear layer: no filter after it)
// Whether a look of the clear layer asks rays of the lamps about what it met, by WATER, GLASS AND CRYSTALS: everywhere on High and Ultra; on Medium
// in water and its falls alone (in glass the radiance cache's cell stands for the lamps and the sun, rt_clear_from_cell, and where it holds none the
// lamps shine without shadows); nowhere on Low. The reference's paths always ask.
bool rt_clear_lamp_rays(bool glass) {
#if RT_TRANSMIT_REFERENCE
    return true;
#else
    return rt_part(kPartTransmit) >= (glass ? 3u : 2u);
#endif
}
bool rt_clear_from_cell(bool glass) {
    return glass && rt_part(kPartTransmit) == 2u;
}
// The grid's light as a look the clear layer shows takes it (kRtShadeLightWhole): what every light of the cell lays, and rays to the middles of the
// two that lay the most (rt_strong.hlsli), in place of rt_grid_light's one kept by chance and one ray to a random point of it. The clear layer has
// no filter after it (no history, no blur), and through a fall or a sea the one pick drew a sparkle of lit and unlit pixels wherever a
// lamp's reach lay behind (Honeyhive's fall).
// The walk over the cell's lights in pieces, so a caller can trace their shadow rays with its own in one textual
// shadow walk (rt_transmit.hlsl's walk end: the lights and the sun; RTQA-051, each textual ray query is another copy of
// the walk in the pass): rt_grid_whole_begin, then for each k < `turns` rt_grid_whole_light (true: trace its ray, then
// rt_grid_whole_took with what it let through), then rt_grid_whole_end. rt_grid_light_whole is the same walk with
// rt_through. Its first turns see each light, its last ask the strongest: one textual reading of a light for both.
struct RtGridWhole {
    uint2 run;       // the cell's entries: the first, how many (0: none)
    uint turns;      // the walk's: each entry, and where `shadowed` the rays
    float3 at, n, from;
    RtStrong strong;
};
RtGridWhole rt_grid_whole_begin(float3 at, float3 n, uint self, bool shadowed) {
    RtGridWhole g;
    g.run = uint2(0u, 0u);
    g.turns = 0u;
    g.at = at;
    g.n = n;
    g.from = rt_off(at, n);
    g.strong = rt_strong_none();
    if (g_shade.grid.z == 0u) {
        return g;
    }
    const int3 cell = int3(floor(float3(dot(at, g_shade.axis[0].xyz) + g_shade.axis[0].w, dot(at, g_shade.axis[1].xyz) + g_shade.axis[1].w,
                                        dot(at, g_shade.axis[2].xyz) + g_shade.axis[2].w)));
    if (any(cell < int3(0, 0, 0)) || any(cell >= int3(32, 16, 32))) {
        return g;
    }
    g.run = g_tiles.Load2(g_shade.grid.x + uint((cell.z * 16 + cell.y) * 32 + cell.x) * 8u);
    g.turns = g.run.y + (shadowed ? min(g.run.y, kStrongRays) : 0u);
    return g;
}
// Turn k (< g.turns): true where a shadow ray is to be traced, from g.from along `dir` to `reach` (rt_through's:
// `slot`, `place`); `light` then what reaches unshadowed.
bool rt_grid_whole_light(inout RtGridWhole g, uint k, uint self, out float3 light, out float3 dir, out float reach, out uint slot,
                         out float4 place) {
    dir = float3(0.0f, 0.0f, 1.0f);
    reach = 0.0f;
    light = float3(0.0f, 0.0f, 0.0f);
    slot = 0xFFFFFFFFu;
    place = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const bool asks = k >= g.run.y;
    uint which = k;
    if (asks && !rt_strong_asks(g.strong, k - g.run.y, which)) {
        return false;
    }
    const uint entry = g_tiles.Load(g_shade.grid.y + (g.run.x + which) * 4u);
    light = rt_emitter_light(entry & 0xFFFFu, g.at, g.n, self, place, slot) * float(max(entry >> 16u, 1u));
    if (!(rt_lum(light) > 0.0f)) {
        return false;
    }
    light *= rt_lamp_water(place.xyz - g.at);
    if (!asks) {
        rt_strong_see(g.strong, k, light, rt_lum(light));
        return false;
    }
    const float3 to = place.xyz - g.from;
    const float far_ = length(to);
    dir = to / max(far_, 1e-3f);
    reach = rt_short_of_light(g.from, dir, far_, place);
    return true;
}
// An asked light's answer: `through` what its ray let through (1 where its reach is 1 or less: rt_grid_whole_light's).
void rt_grid_whole_took(inout RtGridWhole g, float3 light, float3 through) {
    rt_strong_took(g.strong, light, rt_lum(light), through, rt_lum(light * through));
}
float3 rt_grid_whole_end(RtGridWhole g) {
    return rt_strong_light(g.strong);
}
// One of the cell's lights, drawn as often as it lays light at the point (every one looked at: rt_grid_whole_begin's cell), with the light of
// all: in full light, what they all lay. By one ray where every light had its own. False: none lights it; else its ray as
// rt_grid_whole_light's (from `from`; a reach of 1 or less asks none).
bool rt_grid_one(float3 at, float3 n, uint self, inout uint seed, out float3 light, out float3 from, out float3 dir, out float reach, out uint slot,
                 out float4 place) {
    const RtGridWhole g = rt_grid_whole_begin(at, n, self, false);  // (its cell alone: the one drawn has its ray whatever it lays)
    light = float3(0.0f, 0.0f, 0.0f);
    from = g.from;
    dir = float3(0.0f, 0.0f, 1.0f);
    reach = 0.0f;
    slot = 0xFFFFFFFFu;
    place = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float sum = 0.0f;
    [loop] for (uint k = 0u; k < g.run.y; ++k) {
        const uint entry = g_tiles.Load(g_shade.grid.y + (g.run.x + k) * 4u);
        float4 its_place;
        uint its_slot;
        const float3 lays = rt_emitter_light(entry & 0xFFFFu, at, n, self, its_place, its_slot) * float(max(entry >> 16u, 1u));
        const float w = rt_lum(lays);
        if (!(w > 0.0f)) {
            continue;
        }
        sum += w;
        if (rt_random(seed) * sum < w) {
            light = lays;
            place = its_place;
            slot = its_slot;
        }
    }
    if (!(sum > 0.0f)) {
        return false;
    }
    light *= sum / rt_lum(light) * rt_lamp_water(place.xyz - at);
    const float3 to = place.xyz - from;
    const float far_ = length(to);
    dir = to / max(far_, 1e-3f);
    reach = rt_short_of_light(from, dir, far_, place);
    return true;
}
float3 rt_grid_light_one(float3 at, float3 n, uint self, inout uint seed) {
    float3 light, from, dir;
    float reach;
    uint slot;
    float4 place;
    if (!rt_grid_one(at, n, self, seed, light, from, dir, reach, slot, place)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return reach > 1.0f ? light * rt_through(from, dir, reach, slot) : light;
}
float3 rt_grid_light_whole(float3 at, float3 n, uint self, bool shadowed) {
    RtGridWhole g = rt_grid_whole_begin(at, n, self, shadowed);
    [loop] for (uint k = 0u; k < g.turns; ++k) {
        float3 light, dir;
        float reach;
        uint slot;
        float4 place;
        if (rt_grid_whole_light(g, k, self, light, dir, reach, slot, place)) {
            rt_grid_whole_took(g, light, reach > 1.0f ? rt_through(g.from, dir, reach, slot) : float3(1.0f, 1.0f, 1.0f));
        }
    }
    return rt_grid_whole_end(g);
}
// A glowing line's highlight on a smooth clear face, over its colour (rt_strand_shine.hlsli, by shade_highlight's lobe).
float3 rt_strand_glint(uint first, uint count, float3 at, float3 n, float3 v, ShadeMaterial m, ShadeLobes lobes, float r2, float reach2) {
    float3 sum = float3(0.0f, 0.0f, 0.0f), eye, foot, way;
    rt_in_frame(n, v, n, eye, foot);
    const float3 up = float3(0.0f, 0.0f, 1.0f);
    const float r = sqrt(r2);
    RtStrandWalk walk = rt_strand_walk(first, count, n * (2.0f * dot(n, v)) - v, 2.0f * m.rough * m.rough, kRtStrandFine);
    [loop] while (walk.piece < count) {
        const RtSeen seen = rt_strand_next(walk, at, r2, reach2);
        const RtSegmentLight lit = rt_segment_light(dot(seen.foot, seen.foot), dot(n, seen.foot), dot(n, seen.way), seen.s, seen.half_, r2, reach2);
        if (!(lit.share > 0.0f)) {
            continue;
        }
        [loop] for (uint cut = 0u; cut < 2u; ++cut) {
            const RtSeen part = rt_segment_piece(seen, n, r, cut);
            if (!(part.half_ > 0.0f)) {
                continue;
            }
            rt_in_frame(n, v, part.foot, eye, foot);
            rt_in_frame(n, v, part.way, eye, way);
            const float p = max(length(foot), 0.03f * r), x0 = atan2(part.s - part.half_, p), across = atan2(part.s + part.half_, p) - x0;
            const uint pieces = rt_arc_pieces(across);
            [loop] for (uint j = 0u; j < pieces; ++j) {
                const float wide = across / float(pieces), low = x0 + wide * float(j), spread = r * cos(low + 0.5f * wide) / p;
                const float rough = pbr_widened(m.rough, spread), alpha = rough * rough;
                const RtPiece piece = rt_arc_piece(foot / p, way, p, eye, float2(alpha, alpha), low, wide, r2, reach2);
                sum += shade_highlight(m, lobes, up, eye, piece.l, spread) * (piece.weight * r2 * seen.share / (2.0f * seen.half_));
            }
        }
    }
    return sum;
}
// The lights' highlights on a smooth clear face (water, a bubble, glass) at `at` (n toward the eye, v to it): each of
// its grid cell's lights as a sphere of its own size by shade_highlight, its light square to it, through the water on the way
// where the eye is under it (rt_lamp_water), shadowed by a ray to each of the two brightest there (rt_strong.hlsli). By the sun's glint
// alone a sea or a bubble under a lava vent, a lamp or a star showed no light of theirs on it at all.
float3 rt_grid_glints(float3 at, float3 n, float3 v, ShadeMaterial m, ShadeLobes lobes) {
    if (g_shade.grid.z == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const int3 cell = int3(floor(float3(dot(at, g_shade.axis[0].xyz) + g_shade.axis[0].w, dot(at, g_shade.axis[1].xyz) + g_shade.axis[1].w,
                                        dot(at, g_shade.axis[2].xyz) + g_shade.axis[2].w)));
    if (any(cell < int3(0, 0, 0)) || any(cell >= int3(32, 16, 32))) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const uint2 run = g_tiles.Load2(g_shade.grid.x + uint((cell.z * 16 + cell.y) * 32 + cell.x) * 8u);
    if (run.y == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 from = rt_off(at, n);
    RtStrong strong = rt_strong_none();
    const uint turns = run.y + min(run.y, kStrongRays);
    [loop] for (uint k = 0u; k < turns; ++k) {
        const bool asks = k >= run.y;
        uint which = k;
        if (asks && !rt_strong_asks(strong, k - run.y, which)) {
            continue;
        }
        const uint entry = g_tiles.Load(g_shade.grid.y + (run.x + which) * 4u);
        const uint index = entry & 0xFFFFu;
        float4 place = asfloat(RT_WIDE(g_drops, g_glow.x + index * 48u));
        const uint kind_word = g_drops.Load(g_glow.x + index * 48u + 36u);
        const bool line_ = (kind_word & 0xFFFFu) == kRtEmitterStrand;
        float3 to = place.xyz - at, light, glint;
        uint slot;
        [branch] if (line_) {  // a glowing line: its own highlight, its shadow asked at its brightest place
            const float thick = place.w;
            light = rt_emitter_light(index, at, n, 0xFFFFFFFFu, place, slot);
            to = place.xyz - at;
            if (!(rt_lum(light) > 0.0f)) {
                continue;
            }
            const float4 colour = asfloat(RT_WIDE(g_drops, g_glow.x + index * 48u + 16u));
            const uint shape = g_drops.Load(g_glow.x + index * 48u + 40u);
            const float line_reach = max(colour.w - float(shape >> 16u) * kRtStrandBoundStep, 0.0f);
            light = colour.rgb;
            glint = rt_strand_glint(shape & 0xFFFFu, rt_strand_count(kind_word), at, n, v, m, lobes, thick * thick, line_reach * line_reach);
        }
        const float far_ = length(to);
        if (!(far_ > 1e-3f)) {
            continue;
        }
        const float3 l = to / far_;
        [branch] if (!line_) {
            light = rt_emitter_light(index, at, l, 0xFFFFFFFFu, place, slot) * float(max(entry >> 16u, 1u));
            glint = shade_highlight(m, lobes, n, v, l, place.w / far_);
        }
        if (!(rt_lum(light * glint) > 0.0f)) {
            continue;
        }
        const float3 open_glint = glint * light * rt_lamp_water(to);
        if (!asks) {
            rt_strong_see(strong, k, open_glint, rt_lum(open_glint));
            continue;
        }
        const float reach = rt_short_of_light(from, l, far_, place);
        const float3 through = reach > 1.0f ? rt_through(from, l, reach, slot) : float3(1.0f, 1.0f, 1.0f);
        rt_strong_took(strong, open_glint, rt_lum(open_glint), through, rt_lum(open_glint * through));
    }
    return rt_strong_light(strong);
}
float3 rt_grid_light_as(uint options, float3 at, float3 n, uint self, inout uint seed) {
    const bool shadowed = (options & kRtShadeLightRay) != 0u;
    if ((options & kRtShadeLightOne) != 0u) {
        return rt_grid_light_one(at, n, self, seed);
    }
    if ((options & kRtShadeLightWhole) != 0u) {
        return rt_grid_light_whole(at, n, self, shadowed);
    }
    return rt_grid_light_of((options & kRtShadeLighting) != 0u ? kGridDrawnBounce : kGridDrawn, at, n, self, shadowed, seed);
}


// Where the hit is on the screen and the screen shows that very surface: its place projects inside the
// picture at the depth `guide` (this frame's surface guide) holds there, within 2 % + 2 units. `p` its pixel.
bool rt_screen_pixel(Texture2D<float4> guide, float3 at, out int3 p) {
    p = int3(0, 0, 0);
    const float away = -at.z;
    if (!(away > 1.0f)) {
        return false;
    }
    const float2 pixel = float2((at.x / away - g_ray.y) / g_ray.x, (at.y / away - g_ray.w) / g_ray.z);
    if (!in_viewport(pixel)) {
        return false;
    }
    p = int3(int2(pixel), 0);
    const float4 seen = guide.Load(p);
    return seen.a != 0.0f && abs(seen.r - away) <= 0.02f * away + 2.0f;
}
// The same, and the pixel shows the hit's own thing on the hit's side: the guide's slot is the hit's
// (rt_surface.hlsl: slot & 1023, slot >> 10) and its smooth normal within 25 degrees of the hit's (`n`: h.ns, which
// faces the ray; the guide's faces the eye: for a surface both see, the same side). Depth alone took another object's,
// or a sheet's other side's, light at the same depth.
static const float kScreenSameFacing = 0.906f;  // cos 25 degrees
bool rt_screen_pixel(Texture2D<float4> guide, float3 at, uint slot, float3 n, out int3 p) {
    if (!rt_screen_pixel(guide, at, p)) {
        return false;
    }
    const float4 seen = guide.Load(p);
    return uint(seen.g) + uint(seen.b) * 1024u == slot && dot(rt_unpack_normal(seen.a), n) >= kScreenSameFacing;
}

// A surface's light as the denoiser shows it (`shown`, a mean of up to half a second) held to its short memory of a twelfth (`lately`: rgb, a how far
// that light strays from frame to frame, perceived; rt_denoise_temporal.hlsl): a light that has changed stands in the short one long before the
// shown one has it, and read back by the rays of the next frame the old light went round for longer still. The two agree within what the light
// strays by wherever nothing changes, and there the shown one stays as it is, without the short one's grain. (ReBLUR's history clamp, at the reader.)
float3 rt_light_lately(float3 shown, float4 lately) {
    const float room = rt_unperceived(max(lately.a, 0.0f), rt_ycocg_luma(max(lately.rgb, 0.0f)));
    return clamp(shown, lately.rgb - room, lately.rgb + room);
}

// What a pixel's short memory of its light holds (`memory`: the denoiser's DiffuseFast, or LightSeen where another takes the signals raw, one form:
// rt_denoise_packed.hlsli), as rt_light_lately takes it. False: none is there, and the caller asks the light cache.
bool rt_short_light(Texture2D<uint2> memory, int3 p, out float4 lately) {
    const uint2 kept = memory.Load(p);
    lately = float4(denoise_light(kept.x), short_spread(kept));
    return kept.x != kNoLight;
}
// The light the screen shows this frame where the hit is on it and it shows that very thing and side: the lamps' and the bounce's in one
// (rt_transmit.hlsl). `memory` that light's short memory, `shown` the light as the denoiser shows it, held to the memory (rt_light_lately), where it
// is there (`held`). False: the screen has none. A picture of the frame before is rt_screen_cache_before's.
bool rt_screen_cache(Texture2D<float4> guide, Texture2D<uint2> memory, Texture2D<float4> shown, bool held, RtHit h, out float3 lit) {
    lit = float3(0.0f, 0.0f, 0.0f);
    int3 p;
    float4 lately;
    if (!rt_screen_pixel(guide, h.at, h.slot, h.ns, p) || !rt_short_light(memory, p, lately)) {
        return false;
    }
    lit = held ? rt_light_lately(max(shown.Load(p).rgb, 0.0f), lately) : lately.rgb;
    return true;
}

// The same from the frame before's pictures (more than one bounce over time, 10.2 item 5): the hit taken to where it stood in that
// frame's eye space (g_before), to that frame's pixel (g_ray_before), and held to that frame's guide by its distance, its thing and
// the way it faced. Read at this frame's pixel, the light of whatever the camera had there before was taken: every camera move
// smeared the bounce and the mirrors. A thing that moves by itself is looked for where the camera's move alone puts it: found
// within the limits, or not at all (the radiance cache then). `guide_before`, `lit_before`: the frame before's surface guide and
// its light, whole: where that picture holds the lamps' light with the sky's and the bounce's (D + I), no lamp is added to the hit. False with no frame before (g_kept.z 0), and where that picture holds no light (a under 0).
bool rt_screen_pixel_before(Texture2D<float4> guide_before, float3 at, uint slot, float3 n, out int3 p) {
    p = int3(0, 0, 0);
    const float4 here = float4(at, 1.0f);
    const float3 then = float3(dot(g_before[0], here), dot(g_before[1], here), dot(g_before[2], here));
    const float away = -then.z;
    if (g_kept.z == 0u || !(away > 1.0f)) {
        return false;
    }
    const float2 pixel = float2((then.x / away - g_ray_before.y) / g_ray_before.x, (then.y / away - g_ray_before.w) / g_ray_before.z);
    if (!in_viewport(pixel)) {
        return false;
    }
    p = int3(int2(pixel), 0);
    const float4 seen = guide_before.Load(p);
    const float3 facing = float3(dot(g_before[0].xyz, n), dot(g_before[1].xyz, n), dot(g_before[2].xyz, n));
    return seen.a != 0.0f && abs(seen.r - away) <= 0.02f * away + 2.0f && uint(seen.g) + uint(seen.b) * 1024u == slot &&
           dot(rt_unpack_normal(seen.a), facing) >= kScreenSameFacing;
}
// `p` that frame's pixel, for the caller that holds another picture of it to this one (rt_light_lately).
bool rt_screen_cache_before(Texture2D<float4> guide_before, Texture2D<uint2> lit_before, RtHit h, out int3 p, out float4 lit) {
    lit = float4(0.0f, 0.0f, 0.0f, -1.0f);
    if (!rt_screen_pixel_before(guide_before, h.at, h.slot, h.ns, p)) {
        return false;
    }
    return rt_short_light(lit_before, p, lit);
}

// Where the round normal still faces the sun and the facet no longer does, the light fades out as the facet turns
// (rt_offset.hlsli chiang_factor), not at the shadow's straight edge.
float rt_hit_sun_soft(RtHit h, float3 toward) {
    return dot(h.ns, toward) > 0.0f ? chiang_factor(h.ng, h.ns, toward) : 1.0f;
}

// The sky's and the bounce's light on a thin sheet's far side (a leaf, a petal, a wing: its `behind` and `straight`
// shares), `n` its normal toward the eye: the radiance cache's cell for the far side's normal (rt_sharc.hlsli keeps the
// two sides of a thin wall apart), else `front`, the near side's, where the cache holds no cell for it or the pass reads
// no cache. By the near side's light the sheet passed its own face's light through to itself, the face lit twice:
// leaves and wings washed toward white (W5 thin-sheet o.behind).
float3 rt_rear_light(float3 at, float3 n, float3 front, inout uint seed) {
    float3 rear = front;
#if defined(NEBULA_RT_SHARC)
    float3 found;
    if (rt_sharc_find(at, -n, seed, found)) {
        rear = found;
    }
#endif
    return rear;
}
bool rt_has_rear(PbrLook look) {
    return any(look.behind + look.straight > 0.0f);
}

// What a hit sends back toward the ray, radiance: its record through the closure (pbr_look, pbr_light, pbr_gather), with
//   toward, sun  the sun: the way to it and its light there on a face square to it, its visibility in it;
//   d            the lamps' light at the hit;
//   o            the sky's and the bounce's light at the hit.
// No ray is traced for what it mirrors: the lamps, and the sky along its mirror's way as far as the hit is open to it. A
// ray that lights something takes `o` there, the mean over its half of the world. Given: a ray went along its mirror's way and `o`
// is what it brought, taken as it is: what it met stands in front of the sky, and the lamps it met are in it (kRtShadeMirrorGiven).
// To a ray that lights something the sun in a hit's mirror is a light from every side too, as the lamps are there and as the radiance cache takes it
// (rt_sharc.hlsl sharc_vertex). By its highlight a chrome pipe or a brass ring gave one ray in thousands a light a hundred times the wall's; the
// reservoirs kept that ray and handed it on as if its light went every way alike (Ouyang et al. 2021 take what a ray meets for matt): a white or yellow
// speck stood on the dark wall beside for as long as it was kept, under both denoisers. As much light in all, none of it in one place.
// A ray of a wide lobe (brushed metal, lacquer: rt_reflect.hlsl) sees the highlight drawn out over what that lobe spans, `s_rt_lobe_wide` radians (path
// space regularization: Kaplanyan and Dachsbacher 2013): one ray in hundreds met it whole, and a soft yellow dot stood on the metal.
static float s_rt_lobe_wide = 0.0f;
float3 rt_hit_lit(RtHit h, uint options, float3 toward, float3 sun, float3 d, float3 o) {
    const bool lighting = (options & kRtShadeLighting) != 0u, given = (options & kRtShadeMirrorGiven) != 0u;
    const PbrSurface s = rt_hit_surface(h, lighting && (options & kRtShadeLampsShown) == 0u);
    const PbrLook look = rt_item_look(g_at.x + h.item * kItemBytes, s, dot(h.ns, h.view), h.thickness, h.bend);
    float3 v, l;
    rt_in_frame(h.ns, h.view, toward, v, l);
    const PbrSurface lit = pbr_lit_by(s, rt_sun_spread() + s_rt_lobe_wide);
    const PbrLook wide = pbr_look_lit(lit, look);
    const float3 square = kPbrPi * rt_hit_sun_soft(h, toward) * sun;  // its irradiance on a face square to it
    float3 lights = pbr_light_body(lit, look, l) * square;
    [branch] if (lighting && (options & kRtShadeLampsShown) == 0u) {
        lights += pbr_mirrors(look) * square * (max(l.z, 0.0f) / kPbrPi);
    } else {
        lights += (pbr_light_coat(lit, wide, v, l) + pbr_light_mirror(lit, wide, v, l)) * square;
    }
    const float3 seen = given ? o : d + (lighting ? o : rt_environment_sky(g_wrap, reflect(-h.view, h.ns), s.roughness) * rt_open_share(o));
    const float3 light = d + o;
    float3 rear = o;
    [branch] if (rt_has_rear(look)) {
        uint rear_seed = rt_hash(asuint(h.at.x) ^ rt_hash(asuint(h.at.y) ^ rt_hash(asuint(h.at.z))));
        rear = rt_rear_light(h.at, h.ns, o, rear_seed);
    }
    return pbr_gather(s, look, light, rear, seen, seen, rear, lights);
}

// The sun at a hit the screen shows this very frame: what the sun's own pass found there (`sun_v`, as traced), so no ray asks again. Only where
// that pixel's surface faces the sun by kSunSeenTurn: turned away it holds 1, no ray having been cast (rt_sun.hlsl). rgb V, a 1: known.
static float4 s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 0.0f);
static const float kSunSeenTurn = 0.05f;
float4 rt_sun_on_screen(Texture2D<float4> guide, Texture2D<float4> sun_v, RtHit h) {
    int3 p;
    if (!rt_sun_traced() || !rt_screen_pixel(guide, h.at, h.slot, h.ns, p)) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float3 n = rt_unpack_normal(guide.Load(p).a);
    return dot(n, rt_sun_about(n)) > kSunSeenTurn ? float4(saturate(sun_v.Load(p).rgb), 1.0f) : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

#if defined(NEBULA_RT_SHARC)
// Whether a hit takes the sun and the lamps from its cell of the light cache (rt_sharc_direct): a still surface that lets no light through. A thing that
// moves carries its own shade along, and a leaf's far side is lit by a sun its cell knows nothing of. True: `d` is all of it, and no ray is cast for it.
bool rt_hit_direct_known(RtHit h, out float3 d) {
    d = float3(0.0f, 0.0f, 0.0f);
    if (h.through > 0.0f || (h.item_flags & kItemDynamic) != 0u || h.glows || !rt_sharc_direct(d)) {
        return false;
    }
    s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 1.0f);  // (it is within `d`)
    return true;
}
#endif

float3 rt_hit_radiance_with(RtHit h, uint options, float3 o, bool d_known, float3 d_seen, inout uint seed) {
    float3 sent = float3(0.0f, 0.0f, 0.0f);
    const bool lighting = (options & kRtShadeLighting) != 0u;
    if ((h.item_flags & kItemSky) != 0u) {
        sent = rt_dome_light(h);
    } else if ((options & kRtShadeSkyOnly) != 0u) {
        sent = float3(0.0f, 0.0f, 0.0f);  // Low: the gather is occlusion in the sky's light
    } else if (h.glows && !h.glow_body) {
        sent = rt_hit_emission(h, lighting && (options & kRtShadeLampsShown) == 0u);
    } else {
        float3 v = float3(1.0f, 1.0f, 1.0f);
        // Where light wanders inside, the edge of the shade takes some too (pbr_wrapped), so its ray is asked as well.
        const bool edge = h.bend < kRtFlat && dot(h.ns, rt_sun_about(h.ns)) > -kPbrWrapMost;
        if ((rt_hit_facing(h) > 0.0f || edge) && (options & kRtShadeSunRay) != 0u) {
            v = s_rt_sun_seen.rgb;
            [branch] if (!(s_rt_sun_seen.a > 0.0f)) {
                v = rt_hit_sun_by(h, false, rt_body_wide(g_sun.w) ? rt_random2(seed) : float2(0.0f, 0.0f), (options & kRtShadeSunSolid) != 0u);
            }
        }
        const float3 d = d_known ? d_seen : rt_grid_light_as(options, h.at, h.ns, rt_hit_self(h), seed);
        sent = rt_hit_lit(h, options, rt_sun_about(h.ns), rt_sun_light() * v, d, o);
    }
    return sent;
}
float3 rt_hit_radiance(RtHit h, uint options, float3 o, inout uint seed) {
    return rt_hit_radiance_with(h, options, o, false, float3(0.0f, 0.0f, 0.0f), seed);
}

// As rt_hit_radiance, the sun's light arriving along `toward` (unit) with visibility `v` given: a bed under water, which
// the sun reaches along its way refracted into the water (rt_transmit.hlsl bed_sun), not along its way in air. `d` the
// local lights at the hit (rt_grid_light_as's), given: a caller that traced their shadow rays with its own.
float3 rt_hit_radiance_sun_d(RtHit h, uint options, float3 o, float3 toward, float3 v, float3 d, inout uint seed) {
    const bool lighting = (options & kRtShadeLighting) != 0u;
    float3 sent;
    if ((h.item_flags & kItemSky) != 0u) {
        sent = rt_dome_light(h);
    } else if (h.glows && !h.glow_body) {
        sent = rt_hit_emission(h, lighting);
    } else {
        sent = rt_hit_lit(h, options, toward, rt_sun_light() * v, d, o);
    }
    return sent;
}
float3 rt_hit_radiance_sun(RtHit h, uint options, float3 o, float3 toward, float3 v, inout uint seed) {
    return rt_hit_radiance_sun_d(h, options, o, toward, v, rt_grid_light_as(options, h.at, h.ns, rt_hit_self(h), seed),
                                 seed);
}

// ---- What a mirrored ray sees: one function for every mirror the passes trace.
// The sun's own disc is never added by a ray that meets it: the sun's mirror image is its highlight (shade_highlight,
// GGX widened by the disc), so it is counted once whatever the roughness, and a mirror ray never makes a firefly of it.
// The miss rule (rt_look's last leg): what a ray shows where it meets nothing within its reach is the sky's dome along
// its direction, read from the eye (rt_dome_ray) as the screen draws it and decoded once; where no dome stands on that
// line, the stage's ambient (g_sky). Never the dome as met from the ray's own start (it is drawn around the eye: a
// mirror far from the eye, or one past the dome's shell, met it nowhere and showed g_sky, black on a space stage).
// Along a mirrored ray from `from`: the solid thing met by the shared hit shading (`options`: kRtShade*), else what a
// miss shows (the miss rule).
// What a ray that only looks meets, a clear thing seen THROUGH: a glass-class hit that does not
// glow passes the ray on (a shell is one face, a body two; at most kClearFaces), each face mirroring the dome as seen
// along its mirror direction by its exact Fresnel (the walk traces no further mirror) and taking the square root of
// its body's through-colour (rt_clear_face; half a body a face, as let_through) times 1 - F.
// `far_`: the way to the first thing met (`reach` where none).
// Water (blended, as glass: no solid mask holds it) is met too, once a walk, where it stands before the solid thing:
// its surface mirrors the sky along its mirror direction by water's exact Fresnel (1.33), and what lies under it is
// seen through the way to it, by the water's absorption, with the light its body scatters over that way
// (rt_water_absorb, rt_water_scattered: the second layer's water alike). Without it a mirror showed no sea and no
// water slide at all, only the bed under them. The first leg's water search starts kWaterLayer out, so a mirror ray
// that leaves a water surface does not meet the sheet it leaves (a sea is drawn as more than one).
static const uint kClearFaces = 3u;
// A look that starts in water (g_look_under: a ray off a bubble or a glass under the sea, the eye under it): the way to
// what it meets is water (rt_water_view, rt_under_scattered), and the water's surface met from inside is the way out:
// refracted into the air inside Snell's window (water to air: the sky and what stands over the sea, as the clear
// faces leave them), its Fresnel share (all of it past the critical angle, total internal reflection) the deep water's
// own colour, as the water about it sends back. Read as a look from the air, a bubble's view out went through the
// sea's surface as if into it: the deep water's colour whole, a flat mint disc in every air bubble under Bonefin's sea.
static bool g_look_under = false;
// A look that passes water's surfaces but no glass (a fall's look through its sheet, rt_transmit.hlsl: its own and its
// other sheets are laid by sheets_under): the first glass face met is its end.
static bool g_look_no_glass = false;
// A look that sees the second layer's shells on its way (rt_reflect.hlsl's mirror rays): a bubble, a barrier, a glass
// dome drawn blended, which the solid walk never meets (kMaskBlended). Without them the floor under Rosalina's bubble
// and the Kamek barriers mirrored the one inside and no shell (the owner, 12-09).
static bool g_look_shells = false;
// The look is the eye's own, through glass, water or a lens: the sky at its end is the drawn one, not the lighting sky.
static bool g_look_eye = false;
// The item a shell look leaves from (rt_clear.hlsl: a glass dome's own mirror ray), never met as a shell on its way.
static uint g_look_shells_own = 0xFFFFFFFFu;
// Paint over a surface or a stain on it, met on a mirror ray's way (RT_LOOK_PAINT): no shell with light of its own but part of what the leg
// ends on. (Paint that is added stays a shell that adds.)
bool rt_shell_paints(uint at) {
#if RT_LOOK_PAINT
    const uint blend = (g_more.z & kRtHasPaint) != 0u ? g_items.Load(at + kItemPaint) & 3u : 0u;
    return blend == kPaintOver || blend == kPaintTimes;
#else
    return false;
#endif
}
static const uint kLookShellsMost = 4u;
// The shells on [from_t, to_t) of a ray (water and a fall's veil left to the walk's own water): `added` the light they
// lay over what lies past them, `passes` what they let through. A shell that adds (kItemAdds: a bubble's sheen, a
// barrier's glow) adds its art as the raster blends it, its colour by its cover, at most its art (never its strength
// as a light: RTQA-024); glass its Fresnel share of the sky and its face's through-colour; a translucent thing (a
// cloud, a ghost) its lit art by its cover, half its cover kept from what lies past it, as let_through_from weighs it.
// Unordered (the candidates come in any order): each lays its light by the walk's tint as it stood, the nearest
// kLookShellsMost of them.
// rt_look_shells_met gathers the candidates (in the order the walk meets them) and rt_look reads each with its one
// rt_hit_read, a shell a turn of its loop, laid by rt_look_shell_lay. A read inside the walk's candidate loop was a
// second inlined hit read: with it the reflect pass took 6.5 s and the clear pass 9 s to compile on Vulkan with no
// cache, 4.6 s and 6.2 s without it (RTQA-051).
// The same walk of the blended instances finds the leg's nearest water face where `water_wanted` (rt_water_nearest's,
// from `water_from`: the leg's water, read once its shells are), so a leg walks them once: walked once for the shells
// and again for the water, Freezeflame's clear pass took 48 ms a frame on Apple's M6 at 2560x1440, 42 in one walk. Where the scene holds
// no shell at all (kRtHasShells) the walk is of its water alone, and none is made where no water is wanted either.
// The nearest bubble along a ray that only looks (a ray bent into water, or out of a glass), between `from_t` and `to_t`: a sphere drawn
// anew from an effect's particle, or a body of air's mesh, blended, which the solid walk never meets. A bubble is glass no raster word
// names, or glass of air's index (rt_walk.h rt_items_hold_bubbles); a frame with none (kRtHasBubbles) sends no ray.
bool rt_item_is_bubble(uint at) {
    const uint over_one = g_items.Load(at + 60u) >> 12u & 255u;
    const uint look = g_items.Load(at + 44u);
    const bool film = over_one == 33u && (look >> 16u & 255u) < 8u;  // a soap film's (itembubble): smoother than a fall (rt_clear_fall)
    return (look & 255u) == kClassGlass && ((g_items.Load(at + 4u) & kItemRinged) != 0u || (over_one >= 1u && over_one <= 5u) || film);
}
bool rt_nearest_bubble(float3 origin, float3 dir, float from_t, float to_t, out uint item, out uint triangle_, out float2 where_, out float t) {
    item = 0u;
    triangle_ = 0u;
    where_ = float2(0.0f, 0.0f);
    t = to_t;
    if ((g_more.z & kRtHasBubbles) == 0u) {
        return false;
    }
    if (!(to_t > from_t)) {
        return false;
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = from_t;
    ray.TMax = to_t;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    bool met = false;
    while (query.Proceed()) {
        const uint candidate = rt_hit_item(query.CandidateInstanceID());
        if (query.CandidateTriangleRayT() < t && rt_item_is_bubble(g_at.x + candidate * kItemBytes)) {
            t = query.CandidateTriangleRayT();
            item = candidate;
            triangle_ = query.CandidatePrimitiveIndex();
            where_ = query.CandidateTriangleBarycentrics();
            met = true;
            query.CommitNonOpaqueTriangleHit();
        }
    }
    triangle_ &= ~kRingHit;  // glass, no ring's: a reader's compiler leaves the ring's face out
    return met;
}
struct RtShellsMet {
    uint n;
    uint item[kLookShellsMost];
    uint triangle_[kLookShellsMost];
    float2 where_[kLookShellsMost];
    float t[kLookShellsMost];
    bool water;
    uint w_item, w_triangle;
    float2 w_where;
    float w_t;
};
RtShellsMet rt_look_shells_met(float3 origin, float3 dir, float to_t, bool water_wanted, float water_from) {
    RtShellsMet s;
    s.n = 0u;
    [unroll] for (uint k = 0u; k < kLookShellsMost; ++k) {
        s.item[k] = 0u;
        s.triangle_[k] = 0u;
        s.where_[k] = float2(0.0f, 0.0f);
        s.t[k] = 0.0f;
    }
    s.water = false;
    s.w_item = 0u;
    s.w_triangle = 0u;
    s.w_where = float2(0.0f, 0.0f);
    s.w_t = to_t;
    const bool shells = (g_more.z & kRtHasShells) != 0u;
    if (!(to_t > 0.0f) || !(shells || (water_wanted && (g_more.z & kRtHasWater) != 0u))) {
        return s;
    }
    uint w_instance = 0u;
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.0f;
    ray.TMax = to_t;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, shells ? kMaskBlended : kMaskWater, ray);
    while (query.Proceed()) {
        const uint item = rt_hit_item(query.CandidateInstanceID());
        const float at_t = query.CandidateTriangleRayT();
        if (water_wanted && at_t >= water_from && at_t < s.w_t && rt_water_candidate(item, origin, dir, at_t)) {
            s.water = true;
            s.w_item = item;
            w_instance = query.CandidateInstanceIndex();
            s.w_triangle = query.CandidatePrimitiveIndex();
            s.w_where = query.CandidateTriangleBarycentrics();
            s.w_t = at_t;
        }
        if (item == g_look_shells_own) {
            continue;
        }
        const uint at = g_at.x + item * kItemBytes;
        const uint class_ = g_items.Load(at + 44u) & 255u;
        const bool adds = (g_items.Load(at + 4u) & kItemAdds) != 0u;
        if ((!adds && class_ != kClassGlass && class_ != kClassTranslucent && !rt_shell_paints(at)) || rt_gem_solid(at)) {
            continue;
        }
        // The nearest of them: the walk offers them in no fixed order (audit D4).
        uint slot = s.n;
        if (slot == kLookShellsMost) {
            slot = 0u;
            [unroll] for (uint k = 1u; k < kLookShellsMost; ++k) {
                slot = s.t[k] > s.t[slot] ? k : slot;
            }
            if (!(at_t < s.t[slot])) {
                if (!water_wanted || s.w_t <= at_t) {
                    query.CommitNonOpaqueTriangleHit();  // four nearer ones are held, and the water: nothing past this face counts, so the ray ends at it
                }
                continue;
            }
        } else {
            ++s.n;
        }
        s.item[slot] = item;
        s.triangle_[slot] = query.CandidatePrimitiveIndex();
        s.where_[slot] = query.CandidateTriangleBarycentrics();
        s.t[slot] = at_t;
    }
    if (s.water) {
        s.w_triangle = rt_hit_triangle(w_instance, s.w_triangle);  // a ring of water names itself, as rt_water_nearest's does
    }
    return s;
}
// One shell met along `dir`, read as `h`: its light over what lies past it into `added`, by what the shells before it let
// through (`passes`), and what it lets through into `passes` (rt_look_shells' rules).
void rt_look_shell_lay(RtHit h, uint item, float3 dir, inout float3 added, inout float3 passes) {
    const uint at = g_at.x + item * kItemBytes;
    const uint class_ = g_items.Load(at + 44u) & 255u;
    if ((g_items.Load(at + 4u) & kItemAdds) != 0u) {
        added += rt_lin(saturate(h.base)) * saturate(h.alpha);
    } else if (class_ == kClassGlass) {
        const float f = shade_fresnel_exact(abs(dot(h.ns, dir)), rt_clear_ior(at));
        added += passes * f * rt_sky_light(reflect(dir, h.ns));
        passes *= rt_clear_face(at) * (1.0f - f);
    } else {
        const float cover = smoothstep(0.4f, 0.6f, saturate(h.alpha));
        added += passes * (0.5f * cover) * rt_lin(saturate(h.base)) * rt_sky_mean();
        passes *= 1.0f - 0.5f * cover;
    }
}
struct RtLook {
    float3 added;  // the stand-in mirrors of the clear faces passed, each by the tint before it
    float3 tint;   // what the clear faces passed let through
    float3 shown;  // where it ended on the sky (a dome item met, the dome along it, or g_sky): that light
    bool hit;      // it ended on `h`, to be shaded
    bool met;      // the solid walk met something (a dome item, a face, the hit)
    bool eye;      // the eye's look through glass or water (g_look_eye): its sky the drawn one
    uint faces;    // clear faces passed
    float far_;    // the way to the first thing met (`reach` where none)
    RtHit h;
#if RT_LOOK_SHAPE
    // Where its shape alone was read (rt_hit_read_shape): the hit it ended on to be read whole (rt_look_read), as the
    // hit it shades (`hit`) or the dome it shows (`pending_dome`: l.shown from it).
    bool pending, pending_dome;
    uint read_item, read_triangle;
    float2 read_where;
    float read_t, read_cone;
    float3 read_origin, read_dir;
#endif
};
// RT_LOOK_SHAPE 1 (a pass that defines it before this file): rt_look reads the shape of what it meets and the caller reads
// the hit it ends on whole once, where it shades it (rt_look_read; rt_look_shaded does). 0: each leg's hit read whole.
// RT_LOOK_GIVEN 1 (likewise): what the look's first way meets was found by another pass and stands in g_look_first (rt_hit_record.hlsli).
#ifndef RT_LOOK_GIVEN
#define RT_LOOK_GIVEN 0
#endif
#if RT_LOOK_GIVEN
#include "rt_hit_record.hlsli"
static RtRayHit g_look_first;
#endif
#ifndef RT_LOOK_SHAPE
#define RT_LOOK_SHAPE 0
#endif
#if RT_LOOK_SHAPE
void rt_look_keep(inout RtLook l, uint item, uint triangle_, float2 where_, float t, float3 origin, float3 dir, float cone, bool dome) {
    l.pending = true;
    l.pending_dome = dome;
    l.read_item = item;
    l.read_triangle = triangle_;
    l.read_where = where_;
    l.read_t = t;
    l.read_origin = origin;
    l.read_dir = dir;
    l.read_cone = cone;
}
#endif
RtLook rt_look(float3 from, float3 dir, float reach, float cone, uint clear_faces, bool sky) {
    RtLook l;
    l.added = float3(0.0f, 0.0f, 0.0f);
    l.tint = float3(1.0f, 1.0f, 1.0f);
    l.shown = float3(0.0f, 0.0f, 0.0f);
    l.hit = false;
    l.met = false;
    l.eye = g_look_eye;
    l.faces = 0u;
    l.far_ = -1.0f;
#if RT_LOOK_SHAPE
    l.pending = false;
    l.pending_dome = false;
    l.read_item = 0u;
    l.read_triangle = 0u;
    l.read_where = float2(0.0f, 0.0f);
    l.read_t = 0.0f;
    l.read_cone = 0.0f;
    l.read_origin = float3(0.0f, 0.0f, 0.0f);
    l.read_dir = float3(0.0f, 0.0f, 1.0f);
#endif
    float3 at_ = from;
    float run = 0.0f;
    bool dome = false;
    bool watered = false;  // the walk crossed water's surface (once a walk)
    // One read of a hit a leg (each textual rt_hit_read is another copy of the material program in every pass that walks:
    // a cold driver cache's compile, RTQA-051): a water face met in air is read, then its leg resumed for the solid hit
    // behind it (`resume`: that leg's own trace, kept), which is read at the same place.
    uint legs = 0u;
    bool resume = false;
    float3 kept_origin = float3(0.0f, 0.0f, 0.0f);
    bool kept_met = false;
    uint kept_item = 0u, kept_triangle = 0u;
    float2 kept_where = float2(0.0f, 0.0f);
    float kept_t = 0.0f;
    // The shells on the leg being walked (g_look_shells): `shells` its candidates, `shell` the next to read; their light
    // and what they let through summed as rt_look_shells summed them, laid on the walk once the last is read, before
    // the leg's water or hit (the leg resumed as for water).
    RtShellsMet shells = (RtShellsMet)0;
    bool water_known = false;  // `shells` holds the leg's water too (its walk asked for it)
    uint shell = 0u;
    float3 shell_light = float3(0.0f, 0.0f, 0.0f), shell_passes = float3(1.0f, 1.0f, 1.0f);
#if RT_LOOK_PAINT
    RtPainted painted = rt_unpainted();  // the paint on the leg being walked
#endif
    [loop] for (uint step = 0u; step < clear_faces + 3u + (clear_faces + 2u) * (kLookShellsMost + 1u); ++step) {
        const bool reading_shell = shell < shells.n;
        const bool resumed = resume || reading_shell;
        resume = false;
        if (!resumed && legs == clear_faces + 2u) {
            break;
        }
        const uint leg = resumed ? legs - 1u : legs;
        legs = resumed ? legs : legs + 1u;
        const float3 origin = resumed ? kept_origin : dome ? float3(0.0f, 0.0f, 0.0f) : at_;
        // The first leg's reach as given (a wall's distance may be under 1); a later face's what is left of it.
        const float leg_reach = dome ? kDomeReach : leg == 0u ? reach : max(reach - run, 1.0f);
        uint item = kept_item, triangle_ = kept_triangle;
        float2 where_ = kept_where;
        float t = kept_t;
        bool met = kept_met;
        if (!resumed) {
#if RT_LOOK_GIVEN
            [branch] if (leg == 0u) {
                met = g_look_first.kind == kRayThing;
                item = g_look_first.item;
                triangle_ = g_look_first.triangle_;
                where_ = g_look_first.where_;
                t = g_look_first.far_;
            } else {
                met = rt_closest(origin, dir, leg_reach, dome ? kMaskSky : kMaskSeen, item, triangle_, where_, t);
            }
#else
            met = rt_closest(origin, dir, leg_reach, dome ? kMaskSky : kMaskSeen, item, triangle_, where_, t);
#endif
        }
        const bool in_water = g_look_under && !watered && !dome;
        const bool water_wanted = !dome && !watered && (in_water || (clear_faces != 0u && l.faces < clear_faces));
        if (!resumed && g_look_shells && !dome && !in_water) {
            shells = rt_look_shells_met(origin, dir, met ? t : leg_reach, water_wanted, leg == 0u ? kWaterLayer : 0.0f);
            water_known = true;
            shell = 0u;
            shell_light = float3(0.0f, 0.0f, 0.0f);
            shell_passes = float3(1.0f, 1.0f, 1.0f);
#if RT_LOOK_PAINT
            painted = rt_unpainted();
#endif
            if (shells.n != 0u) {
                kept_origin = origin;  // the leg resumed once its shells are read
                kept_met = met;
                kept_item = item;
                kept_triangle = triangle_;
                kept_where = where_;
                kept_t = t;
                continue;
            }
        }
        uint w_item = shells.w_item, w_triangle = shells.w_triangle;
        float2 w_where = shells.w_where;
        float w_t = shells.w_t;
        bool water_ = false;
        if (!reading_shell && water_wanted) {
            water_ = water_known ? shells.water
                                 : rt_water_nearest(origin, dir, leg == 0u ? kWaterLayer : 0.0f, met ? t : leg_reach, w_item, w_triangle, w_where, w_t);
        }
        if (!reading_shell) {
            water_known = false;
        }
        if (!water_ && !reading_shell) {
            if (!met && !dome) {
                l.far_ = l.far_ < 0.0f ? reach : l.far_;
                if (in_water) {
                    // In water to the end of its reach: the deep water's own colour, no sky.
                    l.added += l.tint * rt_under_scattered(1.0e30f, float3(1.0f, 1.0f, 1.0f));
                    l.tint = float3(0.0f, 0.0f, 0.0f);
                    break;
                }
                if (!sky) {
                    break;
                }
                if (rt_sky_drawn()) {
                    // The sky picture along the ray: what the screen shows that way past the scene (the dome as met from
                    // the eye, and what is drawn about it), with no ray of its own; for a ray not the eye's, lit.
                    l.shown = l.eye ? rt_sky_picture(dir) : rt_sky_light(dir);
                    break;
                }
                dome = true;
                continue;
            }
            if (!met) {
                l.shown = rt_sky_mean();  // no sky on that line
                break;
            }
        }
        RtHit h;
        const uint read_item = reading_shell ? shells.item[shell] : water_ ? w_item : item;
        const uint read_triangle = reading_shell ? shells.triangle_[shell] : water_ ? w_triangle : triangle_;
        const float2 read_where = reading_shell ? shells.where_[shell] : water_ ? w_where : where_;
        const float read_t = reading_shell ? shells.t[shell] : water_ ? w_t : t;
#if RT_LOOK_SHAPE
        rt_hit_read_shape(read_item, read_triangle, read_where, read_t, origin, dir, h);
#else
        rt_hit_read(read_item, read_triangle, read_where, read_t, origin, dir, cone, h);
#endif
        if (reading_shell) {
#if RT_LOOK_PAINT
            const uint shell_at = g_at.x + shells.item[shell] * kItemBytes;
            if (rt_shell_paints(shell_at)) {
                rt_painted_lay(painted, g_items.Load(shell_at + kItemPaint) & 3u, max(h.paint_alpha, 0.0f), h.base, float2(h.roughness, h.metal));
            } else {
                rt_look_shell_lay(h, shells.item[shell], dir, shell_light, shell_passes);
            }
#else
            rt_look_shell_lay(h, shells.item[shell], dir, shell_light, shell_passes);
#endif
            if (++shell == shells.n) {
                l.added += l.tint * shell_light;
                l.tint *= shell_passes;
                shells.n = 0u;
                shell = 0u;
                resume = true;  // the leg's own water or hit, from its kept trace
            }
            continue;
        }
        if (water_) {
            {
                const RtHit w = h;
                if (in_water) {
                    // Out of the water: its way to the surface, then the surface from inside.
                    l.added += l.tint * rt_under_scattered(w_t, float3(1.0f, 1.0f, 1.0f));
                    l.tint *= rt_water_view(w_t);
                    const float3 wn = dot(w.ns, dir) < 0.0f ? w.ns : -w.ns;
                    const float f = shade_fresnel_exact(abs(dot(wn, dir)), 1.0f / kShadeIorWater);
                    l.added += l.tint * f * rt_under_scattered(1.0e30f, float3(1.0f, 1.0f, 1.0f));
                    l.tint *= 1.0f - f;
                    l.met = true;
                    l.far_ = l.far_ < 0.0f ? run + w_t : l.far_;
                    watered = true;
                    const float3 out_dir = refract(dir, wn, kShadeIorWater);
                    if (f >= 1.0f || dot(out_dir, out_dir) < 0.5f) {
                        break;  // turned back whole: the deep water's colour
                    }
                    const float skin = max(0.003f * (run + w_t), 0.5f);
                    at_ = w.at + out_dir * skin;
                    run += w_t + skin;
                    dir = normalize(out_dir);
                    continue;  // on in the air past the surface
                }
                const float f = shade_fresnel_exact(abs(dot(w.ns, dir)), kShadeIorWater);
                l.added += l.tint * f * rt_sky_light(reflect(dir, w.ns));
                l.tint *= 1.0f - f;
                // Under it to the thing met (no bed within reach: deep water, its body alone).
                const float way = met ? max(t - w_t, 0.0f) : 1.0e6f;
                l.added += l.tint * rt_water_scattered(way, float3(1.0f, 1.0f, 1.0f));
                l.tint *= rt_water_view(way);
                l.met = true;
                l.far_ = l.far_ < 0.0f ? run + w_t : l.far_;
                watered = true;
                ++l.faces;
            }
            // On to what stands under it: this leg again, its trace kept, the solid hit (or its miss) at the one read.
            resume = true;
            kept_origin = origin;
            kept_met = met;
            kept_item = item;
            kept_triangle = triangle_;
            kept_where = where_;
            kept_t = t;
            continue;
        }
        if (dome) {
#if RT_LOOK_SHAPE
            rt_look_keep(l, item, triangle_, where_, t, origin, dir, cone, true);
#else
            l.shown = l.eye ? rt_dome_drawn(h) : rt_dome_light(h);
#endif
            break;
        }
        if (in_water) {
            l.added += l.tint * rt_under_scattered(t, float3(1.0f, 1.0f, 1.0f));  // the water on the way to it
            l.tint *= rt_water_view(t);
        }
        l.met = true;
        l.far_ = l.far_ < 0.0f ? run + t : l.far_;
        if ((h.item_flags & kItemSky) != 0u) {
#if RT_LOOK_SHAPE
            rt_look_keep(l, item, triangle_, where_, t, origin, dir, cone, true);
#else
            l.shown = l.eye ? rt_dome_drawn(h) : rt_dome_light(h);
#endif
            break;
        }
        if (h.klass != kRtGlass || h.glows || h.glow_body || leg == clear_faces || g_look_no_glass) {
            l.hit = true;
#if RT_LOOK_PAINT
            rt_painted_on(painted, h.base, h.roughness, h.metal);
#endif
            l.h = h;
#if RT_LOOK_SHAPE
            rt_look_keep(l, item, triangle_, where_, t, origin, dir, cone, false);
#endif
            break;
        }
        const float f = shade_fresnel_exact(abs(dot(h.ns, dir)), h.ior);
        l.added += l.tint * f * rt_sky_light(reflect(dir, h.ns));
        l.tint *= rt_clear_face(g_at.x + item * kItemBytes) * (1.0f - f);
        const float skin = max(0.003f * (run + t), 0.5f);
        at_ = h.at + dir * skin;
        run += t + skin;
        ++l.faces;
    }
    return l;
}
// The hit a look ended on, read whole where its shape alone was read on the way (RT_LOOK_SHAPE): the hit it shades, or
// the dome it shows. Nothing where each leg's hit was read whole.
void rt_look_read(inout RtLook l) {
#if RT_LOOK_SHAPE
    if (l.pending) {
        RtHit h;
        rt_hit_read(l.read_item, l.read_triangle, l.read_where, l.read_t, l.read_origin, l.read_dir, l.read_cone, h);
        if (l.pending_dome) {
            l.shown = l.eye ? rt_dome_drawn(h) : rt_dome_light(h);
        } else {
            l.h = h;
        }
        l.pending = false;
    }
#endif
}
// What a looking ray shows at the end of its walk, `o` the hit's sky and bounce light.
// `cell`: `o` is the light of a cell of the radiance cache, whose sun and lamps are the thing's too where they are known (rt_hit_direct_known).
float3 rt_look_shaded(RtLook l, uint options, float3 o, inout uint seed, bool cell = false) {
    rt_look_read(l);
    float3 end = l.shown;
    if (l.hit) {
        float3 direct = float3(0.0f, 0.0f, 0.0f);
        bool known = false;
#if defined(NEBULA_RT_SHARC)
        known = cell && rt_hit_direct_known(l.h, direct);
#endif
        end = rt_hit_radiance_with(l.h, options, o, known, direct, seed);
        s_rt_sun_seen = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    return l.added + l.tint * end;
}
float3 rt_seen_past_clear(float3 from, float3 dir, float reach, float cone, uint options, inout uint seed, out float far_) {
    const RtLook l = rt_look(from, dir, reach, cone, kClearFaces, true);
    far_ = l.far_;
    return rt_look_shaded(l, options, rt_sky_mean(), seed);
}

float3 rt_mirror_seen(float3 from, float3 dir, float cone, uint options, inout uint seed) {
    float far_;
    return rt_seen_past_clear(from, dir, kRtFarAway, cone, options, seed, far_);
}

#endif

// The light a polished stone or glass is shown in: the sun's key as a bright soft box (kStudioKey of its light), a fill brighter from
// above (kStudioFill) and one crisp strip just over the horizon (kStudioStrip), all laid by the face's Fresnel share, so they grow toward
// the rim. On a floor the fill and the strip would show as one white plate over the whole pane: it takes the soft box alone.
static const float kStudioKey = 8.0f, kStudioKeySharp = 24.0f, kStudioFill = 0.7f, kStudioStrip = 2.0f;
float3 rt_studio(float3 dir, float3 n, float fill = 1.0f) {
    const float3 sun_way = rt_sun_about(n);
    const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : sun_way;
    const float high = dot(dir, up);
    const float floor_ = smoothstep(0.995f, 0.999f, dot(n, up));
    return max(g_sun_light.rgb, 0.0f) * (kStudioKey * pow(saturate(dot(dir, sun_way)), kStudioKeySharp) +
                                         (1.0f - floor_) * (kStudioFill * smoothstep(-0.4f, 0.9f, high) + kStudioStrip * saturate(1.0f - abs(high - 0.2f) * 16.0f)) * fill);
}
// The studio a gold coat and a polished metal in glass are shown in: two soft boxes and a broad light above, brighter toward the sun, nothing
// below, and an edge between them: by its light and dark shapes one knows the metal. `above`: 1 over the edge.
static const float kCoatAbove = 1.6f, kCoatBox = 6.0f;
float rt_soft_box(float along, float high, float4 box) {  // from, to along; from, to in height
    return smoothstep(box.x - 0.08f, box.x + 0.08f, along) * (1.0f - smoothstep(box.y - 0.08f, box.y + 0.08f, along)) *
           smoothstep(box.z - 0.08f, box.z + 0.08f, high) * (1.0f - smoothstep(box.w - 0.08f, box.w + 0.08f, high));
}
float3 rt_coat_studio(float3 dir, float3 n, out float above) {
    const float3 sun_way = rt_sun_about(n);
    const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : sun_way;
    const float high = dot(dir, up);
    const float3 eye = normalize(-n + 1e-3f * up);  // the boxes stand to the sides of the eye, whichever way the sun is
    const float3 side = normalize(cross(up, float3(0.0f, 0.0f, 1.0f)) + 1e-3f * eye);
    const float along = dot(dir, side);
    above = smoothstep(-0.05f, 0.1f, high);
    return max(g_sun_light.rgb, 0.0f) * (kCoatAbove * above * (0.15f + 0.85f * smoothstep(0.0f, 0.9f, dot(dir, sun_way))) +
                                         kCoatBox * (rt_soft_box(along, high, float4(0.3f, 0.75f, 0.3f, 0.7f)) + 0.5f * rt_soft_box(along, high, float4(-0.8f, -0.5f, 0.1f, 0.5f))));
}

// A clear body's index against the medium the light reaches it through: water's (kRtWaterIor) where the eye is under
// water (g_more.z bit 12) or where the body is air (an index under kRtAirMost: an air bubble, only ever met in water),
// air's else. Under 1 (air in water) light from outside turns back whole past the critical angle (asin of it, 48.6
// degrees for an air bubble): its rim a bright mirror, its middle clear.
float rt_ior_seen(float ior) {
    return rt_eye_under() || ior < kRtAirMost ? rt_ior_in_water(ior) : ior;
}
