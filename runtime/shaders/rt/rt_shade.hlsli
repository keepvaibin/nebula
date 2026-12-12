// SPDX-License-Identifier: GPL-3.0-only
// Hit shading: what every ray that meets a surface knows of it and what light it sends back.
// One model for the real-time passes (the sky and bounce light, reflections, the light volume), the reference path
// tracer and the programs on screen: shade_core.hlsli (materials/), so a surface shows the same on screen, in a mirror,
// through water and in a bounce, and a difference between a pass and the reference is one of sampling, never of model.
//
// Built on rt_common.hlsli (the frame's bindings, b0, the mesh readers, the surface images). A pass that shades hits
// binds the shading frame in t4 (core/rt_walk.cpp RtWalk::frame): sixteen float4 of the stage and the model's tunables,
// then the world light grid; it calls rt_shade_begin() first. Everything is in the scene camera's eye space.
#ifndef NEBULA_RT_SHADE_HLSLI
#define NEBULA_RT_SHADE_HLSLI

#include "rt_common.hlsli"
#include "shade_core.hlsli"  // the shading model (materials/)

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
    g_shade.ambient = asfloat(g_tiles.Load4(at));
    g_shade.key = asfloat(g_tiles.Load4(at + 16u));
    g_shade.fill = asfloat(g_tiles.Load4(at + 32u));
    g_shade.sky = asfloat(g_tiles.Load4(at + 48u));
    g_shade.gains = asfloat(g_tiles.Load4(at + 64u));
    g_shade.axis[0] = asfloat(g_tiles.Load4(at + 80u));
    g_shade.axis[1] = asfloat(g_tiles.Load4(at + 96u));
    g_shade.axis[2] = asfloat(g_tiles.Load4(at + 112u));
    g_shade.look = asfloat(g_tiles.Load4(at + 128u));
    g_shade.authored = asfloat(g_tiles.Load4(at + 144u));
    g_shade.grid = g_tiles.Load4(at + 160u);
    g_shade.grid.xy += uint2(at, at);
    g_shade.dome = asfloat(g_tiles.Load4(at + 176u));
    g_shade.form = asfloat(g_tiles.Load4(at + 192u));
    for (uint k = 0u; k < 3u; ++k) {
        g_shade.spare[k] = uint4(0u, 0u, 0u, 0u);
    }
}

// nebula_model.h NEBULA_HIT_* (the item table's word 11, low byte) and its flags (the next byte).
static const uint kRtDielectric = 0u, kRtGloss = 1u, kRtMetal = 2u, kRtGlass = 3u, kRtCutoutClass = 4u, kRtRamp = 5u,
                  kRtEmissive = 6u, kRtPainted = 7u, kRtTranslucent = 8u, kRtWater = 9u;
static const uint kRtHitVertexColour = 8u, kRtHitEnvironment = 16u;
// Item word 1 (rt_glue.cpp): an area light (a glowing part no emitter stands for: wider than one, or with no bound).
static const uint kRtItemArea = 32u;
static const uint kRtItemBeing = 1u << 30u;  // a being's glowing body (a character's, or skinned): lit, its glow over that
static const uint kRtItemHot = 1u << 31u;    // a hot body by its name (lava, a sun): shows its colour whatever light reaches it
// Item word 14 bits 0-23: the record's emission, a channel's square root over this (rt_record.h kRtEmissionMost).
static const float kRtEmissionMost = 4.0f;
static const float kRtPi = 3.14159265f;
static const float kRtFarAway = 200000.0f;

// How many frames a history holds, as a share of what it holds at 60 a second (rt_history_scale, rt_frame.hlsli:
// every history lasts the same time at any frame rate); 1 before that is in the frame's constants.
float fb_history_scale() {
#ifdef NEBULA_RT_HISTORY_SCALE
    return rt_history_scale();
#else
    return 1.0f;
#endif
}

float rt_lum(float3 c) {
    return dot(c, kLuminance);
}

// ---- Numbers: a pixel's own stream of independent ones (path tracing wants white noise: every sample its own).
uint rt_seed(uint2 pixel, uint frame, uint use) {
    return rt_hash(pixel.x * 1973u + pixel.y * 9277u + frame * 26699u + use * 7919u + 1u);
}

float rt_random(inout uint seed) {
    seed = rt_hash(seed + 0x9E3779B9u);
    return float(seed >> 8u) * (1.0f / 16777216.0f);
}

float2 rt_random2(inout uint seed) {
    const float a = rt_random(seed);
    return float2(a, rt_random(seed));
}

// ---- Directions.
// Two directions at right angles to n (Duff et al. 2017, "Building an Orthonormal Basis, Revisited").
void rt_basis(float3 n, out float3 t, out float3 b) {
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float k = n.x * n.y * a;
    t = float3(1.0f + s * n.x * n.x * a, s * k, -s * n.x);
    b = float3(k, s + n.y * n.y * a, -n.y);
}

// Over the half-space n faces, by the cosine (the chance of a direction is cos / pi).
float3 rt_cosine(float3 n, float2 u) {
    float3 t, b;
    rt_basis(n, t, b);
    const float r = sqrt(u.x), phi = 2.0f * kRtPi * u.y;
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + n * sqrt(max(1.0f - u.x, 0.0f)));
}

// Uniformly over the disc within `spread` (a tangent) of `toward`.
float3 rt_within(float3 toward, float spread, float2 u) {
    float3 t, b;
    rt_basis(toward, t, b);
    const float r = sqrt(u.x) * spread, phi = 2.0f * kRtPi * u.y;
    return normalize(toward + (t * cos(phi) + b * sin(phi)) * r);
}

// A normal of the GGX distribution as the view sees it (the distribution of Heitz 2018, "Sampling the GGX
// Distribution of Visible Normals", D_V(m) = G1(v) max(v.m, 0) D(m) / v.n), drawn by Dupuy and Benyoub 2023,
// "Sound and Robust Visible-Normal Sampling" (the visible hemisphere as the half vectors of the view and a point of a
// spherical cap): the same distribution with no basis about the view, about `n`, for the view `v` (toward the eye),
// alpha = roughness squared; the direction it reflects v to. A view under the shading horizon is taken at its horizon.
float3 rt_ggx_reflect(float3 n, float3 v, float alpha, float2 u) {
    float3 t, b;
    rt_basis(n, t, b);
    const float3 vl = float3(dot(v, t), dot(v, b), max(dot(v, n), 1e-4f));
    // Into the hemisphere's configuration (alpha 1), a point of the cap z in (-v.z, 1] there, their sum, and back.
    const float3 vs = normalize(float3(alpha * vl.x, alpha * vl.y, vl.z));
    const float phi = 2.0f * kRtPi * u.x;
    const float z = (1.0f - u.y) * (1.0f + vs.z) - vs.z;
    const float sin_theta = sqrt(saturate(1.0f - z * z));
    const float3 h = float3(sin_theta * cos(phi), sin_theta * sin(phi), z) + vs;
    const float3 m = normalize(float3(alpha * h.x, alpha * h.y, max(h.z, 1e-6f)));
    return reflect(-v, t * m.x + b * m.y + n * m.z);
}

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
// walk goes on past them (blocked_but), so what stands behind it still shadows. Both by one walk (shadow_walk's
// `plain` without a `self`).
float3 rt_through_of(float3 origin, float3 direction, float reach, uint self, uint mask) {
    const bool shut = shadow_walk(origin, direction, reach, mask, self, false, float4(0.0f, 0.0f, 0.0f, 0.0f), self == 0xFFFFFFFFu);
    return shut ? float3(0.0f, 0.0f, 0.0f) : float3(1.0f, 1.0f, 1.0f);
}

// A light's shadow ray (`self`: the light's slot, rt_emitter_light's; `place`: its place, centre and radius): its own
// body (the glowing parts of its model) passed over, the model's other parts shadow it beyond the light's radius
// (blocked_but's `body` and `sphere`); without a `self`, blocked's walk.
float3 rt_through(float3 origin, float3 direction, float reach, uint self, float4 place) {
    const bool shut = shadow_walk(origin, direction, reach, kMaskSolid | kMaskCutout, self, true, place, self == 0xFFFFFFFFu);
    return shut ? float3(0.0f, 0.0f, 0.0f) : float3(1.0f, 1.0f, 1.0f);
}

// What stands in the sun's way of a surface met by a ray: everything solid, a painted surface's as a lit one's (its
// paint's shadows are lifted by the cook's partial debake; every rock, bridge and tree casts the traced sun's shadow).
uint rt_sun_mask(bool lit) {
    return kMaskSolid | kMaskCutout | kMaskShadowOnly | kMaskGlow;  // a glowing body stands in the sun's way (rt_sun.hlsl)
}

bool rt_sun_traced() {
    return (g_more.z & 1u) != 0u;
}

// Where a ray from a pixel's surface starts: on the lit side s.origin, the smooth surface's point
// (Hanika 2021: rt_surface.hlsl's lift along the geometric normal) off it by the skin; into the far side (through a
// sheet, a body) the skin under the geometric surface, as rt_sun where n.s < 0.
float3 rt_ray_origin(RtSurface s, float3 dir) {
    return dot(dir, s.normal) >= 0.0f ? s.origin : s.at - s.normal * s.skin;
}

// The near field's reach (COMPLETENESS 1): 1 % of the eye distance, 20 to 60 units. rt_near.hlsl sees 0..r at
// full size, the half-size gather (High) from r on.
float rt_near_reach(float away) {
    return clamp(0.01f * away, 20.0f, 60.0f);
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
// The two rays as two legs of one loop (one ray query in the pass, not two): the thing, then the dome (rt_dome_ray's).
uint rt_gather(float3 origin, float3 direction, out uint item, out uint triangle_, out float2 where_, out float far_) {
    [loop] for (uint leg = 0u; leg < 2u; ++leg) {
        const bool dome = leg != 0u;
        if (rt_closest(dome ? float3(0.0f, 0.0f, 0.0f) : origin, direction, dome ? kDomeReach : kIndirectReach,
                       dome ? kMaskSky : kMaskSolid | kMaskCutout | kMaskGlow, item, triangle_, where_, far_)) {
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
    const float3 way[3] = {n, dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : n, g_sun.xyz};
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        uint met;
        if (!blocked(rt_ray_origin(s, way[k]) + way[k] * kRoomProbe, way[k], kIndirectReach - kRoomProbe, kMaskSolid | kMaskCutout,
                     true, met)) {
            return false;  // the sky that way: not a room
        }
    }
    return true;
}
// The water a gathered ray crosses within `reach`: sheets within kWaterLayer are one layer, the
// medium's extinction over the way under water (shade_core.hlsli shade_water), 1 - F head on once. Two layers or more:
// the ray crosses a body, the way between the outer two; one: it starts under it going up (the player's up: out, the
// way to it) or ends under it going down (from the bank to the bed, the way past it). 1 where it meets no water.
float3 rt_water_way(float3 origin, float3 dir, float reach) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    uint waters = 0u;
    float nearest = 3.0e38f, farthest = 0.0f;
    while (query.Proceed()) {
        if ((g_items.Load(g_at.x + rt_hit_item(query.CandidateInstanceID()) * kItemBytes + 44u) & 255u) != kClassWater) {
            continue;
        }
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
// its item, triangle, the weights of its second and third corners and its distance. Water is blended (kMaskBlended, the
// geometry built opaque: every candidate offered), its class item word 11's.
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
bool rt_water_nearest(float3 origin, float3 dir, float from_t, float reach, out uint item, out uint triangle_, out float2 where_,
                      out float t) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = from_t;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    item = 0u;
    triangle_ = 0u;
    where_ = float2(0.0f, 0.0f);
    t = reach;
    bool found = false;
    while (query.Proceed()) {
        const uint candidate = rt_hit_item(query.CandidateInstanceID());
        if ((g_items.Load(g_at.x + candidate * kItemBytes + 44u) & 255u) != kClassWater || candidate == g_water_left) {
            continue;
        }
        const float at_t = query.CandidateTriangleRayT();
        if (g_water_left != 0xFFFFFFFFu) {
            const float3 off = origin + dir * at_t - g_water_left_at;
            if (dot(off, off) < kClearSheetGap * kClearSheetGap) {
                continue;  // another sheet of the surface just left
            }
        }
        if (at_t < t) {
            t = at_t;
            item = candidate;
            triangle_ = query.CandidatePrimitiveIndex();
            where_ = query.CandidateTriangleBarycentrics();
            found = true;
        }
    }
    return found;
}

// ---- What a hit knows.
struct RtHit {
    float3 at, ng, ns;     // place, geometric normal, smooth normal (facing the ray)
    float2 uv;             // its first coordinate
    float3 vertex;         // its vertex colour (1 if none)
    uint item, slot;       // the frame's item, its object's slot
    uint klass, flags;     // NEBULA_HIT_* class and flags
    uint item_flags;       // the item table's word 1 (lit, thin, sky, area ...)
    float3 base;           // albedo estimate: record base * first map * vertex colour where flagged
    float alpha;           // first map's alpha
    float paint_alpha;     // the alpha its program gives its colour (the game blends it by); -1 where it has none
    float3 emission;       // what it shows with no light
    float roughness, metal, share, ior, thickness;
    uint metal_kind;       // a metal's kind (item word 15 bits 12-19: shade_metal_f0's 1-7), 0 none or not a metal
    float far;             // the ray's length to it
    float3 view;           // toward where the ray came from
    bool glows;            // it shows itself and takes no light: an emissive-class surface, or a hot body (item word 1
                           // bit 31), not a being (a ray sees what the screen shows)
    bool listed;           // its light is one of the frame's emitter list: a ray that lights something shades it instead
    bool glow_body;        // a glowing mesh that is a light this frame (word 14 bit 25): never duller than
                           // its emission to a ray that only looks
    bool being;            // a glowing body that is a being (item word 1 bit 30): lit as its material, its glow over that
    float through;         // the sun's share on its far side (a crown, a cloud: word 14 bits 26-31; a card's
                           // kCardThrough); its sun ray passes its own item
};

float3 rt_bytes3(uint w) {
    return float3(float(w & 255u), float(w >> 8u & 255u), float(w >> 16u & 255u)) / 255.0f;
}

// Everything a hit knows, from its item's words (kItemBytes) and its triangle; the first map at a level of detail by the
// ray cone (Akenine-Moller et al. 2021, "Improved Shader and Texture Level of Detail Using Ray Cones"): `cone` is the
// spread of the ray (radians a unit of way), so its width at the hit is far * cone.
// A vertex colour de-lit by its cooked gain (program.hlsli traced_vertex_gain): r g b signed bytes of log2 x 42,
// bounded by its largest channel as the raster's vertex stage.
float3 rt_vertex_gain(float3 c, uint gain) {
    if (gain == 0u) {
        return c;
    }
    return rt_gained(c, rt_gain(gain));
}

// The same gain as a multiplier, for a mesh painted by its map alone (no vertex colour; programs.rs
// map_gained): 1 without it.
float3 rt_map_gain(uint gain) {
    if (gain == 0u) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    return rt_gain(gain);
}

// What a hit's record says (kItemBytes, words w0 w2 w3 of it at `at`), its face not yet read: its place along the ray,
// facing the ray, its record's colour, roughness, metal, index and thickness (rt_hit_read, rt_hit_read_shape).
void rt_hit_record(uint item, uint at, uint4 w0, uint4 w2, uint4 w3, float far_, float3 origin, float3 direction, out RtHit h) {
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
    h.share = float(w3.x >> 24u) / 255.0f;
    h.alpha = 1.0f;
    h.paint_alpha = -1.0f;
    h.emission = float3(0.0f, 0.0f, 0.0f);
    // Its index (item word 15 bits 12-19, (ior - 1) x 100; 0: the class's own) and thickness (word 17, units).
    const uint ior_bits = w3.w >> 12u & 255u;
    // A metal's bits are its kind, not an index (rt_record.h).
    h.metal_kind = h.klass == kRtMetal ? ior_bits : 0u;
    h.ior = ior_bits != 0u && h.klass != kRtMetal ? 1.0f + float(ior_bits) / 100.0f : (h.klass == kRtWater ? kShadeIorWater : kShadeIorDefault);
    h.thickness = asfloat(g_items.Load(at + 68u));
    h.far = far_;
    h.listed = false;
    h.glow_body = false;
    h.being = false;
    h.glows = false;
    h.through = 0.0f;
}
// What a hit's record says it is: a light of the frame's list, a glowing body, a being, a surface that shows itself, the
// sun's share on its far side (rt_hit_read's, its colour aside).
void rt_hit_kinds(inout RtHit h, uint4 w0, uint4 w3) {
    // A ray sees what the screen shows: an emissive-class surface its emission (a ray that lights something
    // shades it where it is a light of the list: word 14 bit 24), any other class its material, shaded, whatever glow
    // row it has. One light, one way: a listed glow lights the others through the list alone; an area glow (word 1: 32,
    // never listed) by the rays that light something and meet it (rt_hit_area_glow).
    const bool area = (w0.y & kRtItemArea) != 0u;
    h.listed = (w3.z >> 24u & 1u) != 0u && !area;
    h.glow_body = (w3.z >> 25u & 1u) != 0u;
    h.being = (h.glow_body || area) && (w0.y & kRtItemBeing) != 0u;
    // A painted material whose light is painted into its art (kLookShowsItself) shows its colour as an emissive does.
    h.glows = (h.klass == kRtEmissive || (w0.y & kRtItemHot) != 0u || (w3.w & kLookShowsItself) != 0u) && !h.being;
    const float cooked_through = float(w3.z >> 26u) / 63.0f;
    h.through = cooked_through > 0.0f ? cooked_through
                                      : (w0.y & kItemThin) != 0u && (w0.y & kItemAlphaTested) != 0u ? kCardThrough : 0.0f;
}
void rt_hit_read(uint item, uint triangle_, float2 where_, float far_, float3 origin, float3 direction, float cone, out RtHit h) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 w0 = g_items.Load4(at), w1 = g_items.Load4(at + 16u), w2 = g_items.Load4(at + 32u), w3 = g_items.Load4(at + 48u);
    rt_hit_record(item, at, w0, w2, w3, far_, origin, direction, h);
    float3 map = float3(1.0f, 1.0f, 1.0f);
    const uint arena = w0.z;
    bool programmed = false;  // its colour from its material's program (rt_program_colour)
    float3 programmed_colour = float3(0.0f, 0.0f, 0.0f);
    if (arena < kMeshNone) {
        const uint base = mesh_at(arena);
        const uint3 corner = triangle_corners(w0, w1, triangle_);
        float3 place[3], normal[3];
        float2 coordinate[3];
        uint colour[3], gain[3];
        const uint gains = g_items.Load(at + 76u);  // item word 19: the vertices' de-light gains
        for (uint c = 0u; c < 3u; ++c) {
            const uint row = vertex_rows(arena, base, w1.w, w2.z, corner[c]);
            const float4 r0 = asfloat(g_rows.Load4(row)), r1 = asfloat(g_rows.Load4(row + 16u)), r2 = asfloat(g_rows.Load4(row + 32u));
            const float3 n0 = asfloat(g_rows.Load3(row + 48u)), n1 = asfloat(g_rows.Load3(row + 64u)), n2 = asfloat(g_rows.Load3(row + 80u));
            const float4 p = float4(asfloat(arena_words(arena, base + w1.z + corner[c] * 12u)), 1.0f);
            place[c] = float3(dot(r0, p), dot(r1, p), dot(r2, p));
            // A vertex's attributes, 24 bytes: its normal (three floats), its colour (four bytes), its first coordinate.
            const float3 n = asfloat(arena_words(arena, base + w0.w + corner[c] * 24u));
            normal[c] = float3(dot(n0, n), dot(n1, n), dot(n2, n));
            const uint3 b = arena_words(arena, base + w0.w + corner[c] * 24u + 12u);
            colour[c] = b.x;
            gain[c] = gains != 0u ? arena_word(arena, base + (gains & 0x0FFFFFFFu) * 4u + corner[c] * ((gains >> 28u) * 4u)) : 0u;
            coordinate[c] = asfloat(b.yz);
        }
        const float u = 1.0f - where_.x - where_.y, v = where_.x, w = where_.y;
        const float3 across = cross(place[1] - place[0], place[2] - place[0]);
        const float area = length(across);
        if (area > 1e-9f) {
            const float3 n = across / area;
            h.ng = dot(n, direction) < 0.0f ? n : -n;
            h.ns = h.ng;
            float3 smooth_ = normal[0] * u + normal[1] * v + normal[2] * w;
            const float size = dot(smooth_, smooth_);
            if (size > 1e-12f) {
                smooth_ *= rsqrt(size);
                // Vertex normals that do not go with the surface they are on are not its shape (as the surface pass).
                if (abs(dot(smooth_, h.ng)) >= 0.5f) {
                    h.ns = dot(smooth_, h.ng) < 0.0f ? -smooth_ : smooth_;
                }
            }
        }
        float stretch;  // the map's area per area of the mesh's coordinate
        const float2 own_uv = coordinate[0] * u + coordinate[1] * v + coordinate[2] * w;  // the mesh's first coordinate
        h.uv = rt_base_coordinate(at, own_uv, stretch);
        if ((h.flags & kRtHitVertexColour) != 0u) {
            float3 vc = float3(0.0f, 0.0f, 0.0f);
            for (uint k = 0u; k < 3u; ++k) {
                vc += rt_vertex_gain(float3(float(colour[k] & 255u), float(colour[k] >> 8u & 255u), float(colour[k] >> 16u & 255u)) / 255.0f,
                                     gain[k]) *
                      (k == 0u ? u : k == 1u ? v : w);
            }
            h.vertex = vc * kVertexGrey;
        }
        // Its colour from the map whose colour it shows (item word 20), its alpha from its first map (word 8), one
        // map where they are the same.
        // A marker in word 20 (none is written: any word past the maps' range) reads its first map, as rt_surface does.
        const uint colour_word = g_items.Load(at + 80u);
        const uint colour_map = colour_word >= 0xFFFFFFF0u ? w2.x : colour_word;
        float2 lod = float2(0.0f, 0.0f);  // the colour map's footprint (rt_program_colour)
        float3 other = float3(0.0f, 0.0f, 0.0f);  // the program's other coordinate, z its area the ray's cone covers
        bool painted_map = false;          // the colour map read through the normal's coordinate (rt_map_painted)
        if (w2.x != 0xFFFFFFFFu && area > 1e-9f) {
            const float2 e1 = coordinate[1] - coordinate[0], e2 = coordinate[2] - coordinate[0];
            const float wide = rt_cone_width(origin, far_, cone) / max(abs(dot(h.ng, direction)), 0.05f);
            lod = float2(abs(e1.x * e2.y - e1.y * e2.x) * stretch / area, log2(wide));
            // The program's other coordinate at the mesh's first (rt_other_coordinate), as the surface pass reads it:
            // by its maps' means a ray met a program whose second map paints the colour in that map's average
            // (Rosalina's dress pale pink-white in the Observatory's floor where the screen shows it teal: RTQA-024).
            other = rt_other_coordinate(at, own_uv);
            other.z *= abs(e1.x * e2.y - e1.y * e2.x) / area * wide * wide;
            uint map_width, map_height;
            g_textures[NonUniformResourceIndex(w2.x)].GetDimensions(map_width, map_height);
            // Moved by its warp (rt_warp_coordinate), as the surface pass moves it.
            h.uv = rt_warp_coordinate(at, g_items.Load(at + 72u), own_uv, h.uv, float2(map_width, map_height),
                                      abs(e1.x * e2.y - e1.y * e2.x) / area * wide * wide, float4(0.0f, 0.0f, 0.0f, 0.0f));
            const float level = max(0.5f * log2(max(abs(e1.x * e2.y - e1.y * e2.x) * stretch * float(map_width) * float(map_height) / area, 1e-12f)) +
                                        log2(wide) + rt_map_bias(at),
                                    0.0f);
            const float4 m = g_textures[NonUniformResourceIndex(w2.x)].SampleLevel(g_wrap, h.uv, level);
            // Read through the normal's coordinate (rt_map_painted): black under the program, the record's colour
            // whole.
            painted_map = (colour_map == w2.x || colour_map == 0xFFFFFFFFu) && rt_map_painted(at, w2.x);
            map = painted_map ? float3(1.0f, 1.0f, 1.0f) : m.rgb;
            h.alpha = m.a;
            if (colour_map != w2.x && colour_map != 0xFFFFFFFFu) {
                g_textures[NonUniformResourceIndex(colour_map)].GetDimensions(map_width, map_height);
                const float colour_level =
                    max(0.5f * log2(max(abs(e1.x * e2.y - e1.y * e2.x) * stretch * float(map_width) * float(map_height) / area, 1e-12f)) +
                            log2(wide),
                        0.0f);
                map = g_textures[NonUniformResourceIndex(colour_map)].SampleLevel(g_wrap, h.uv, colour_level).rgb;
            }
        }
        // A mesh painted by its map alone (gains, no vertex colour): its map de-lit as the raster's traced form,
        // bounded by its largest channel (traced_map_shown).
        if ((h.flags & kRtHitVertexColour) == 0u && gains != 0u && !painted_map) {
            map = rt_gained(map, rt_map_gain(gain[0]) * u + rt_map_gain(gain[1]) * v + rt_map_gain(gain[2]) * w);
        }
        // Its material's program (item word 18) on the map's sample and the vertex's colour, de-lit as above.
        const uint program = g_items.Load(at + 72u);
        if ((program & kRtProgramFlag) != 0u) {
            float4 vertex = float4(0.0f, 0.0f, 0.0f, 0.0f);
            for (uint k = 0u; k < 3u; ++k) {
                const float3 rgb = float3(float(colour[k] & 255u), float(colour[k] >> 8u & 255u), float(colour[k] >> 16u & 255u)) / 255.0f;
                vertex += float4((h.flags & kRtHitVertexColour) != 0u ? rt_vertex_gain(rgb, gain[k]) : rgb, float(colour[k] >> 24u) / 255.0f) *
                          (k == 0u ? u : k == 1u ? v : w);
            }
            const uint program_arena = program >> 24u & 15u;  // its material's arena (rt_glue.cpp: another model's for a face)
            float program_over;
            // A metal's painted reflection: the map's mean (rt_metal_painted_mean), as the surface pass reads it.
            uint metal_map;
            float4 metal_mean;
            const bool metal_painted = rt_metal_painted_mean(at, metal_map, metal_mean);
            programmed_colour = rt_program_colour_over(program_arena, mesh_at(program_arena) + (program & 0x00FFFFFFu) * 4u,
                                                       float4(painted_map ? (metal_painted ? metal_mean.rgb : float3(0.0f, 0.0f, 0.0f)) : map, h.alpha), vertex,
                                                       g_items.Load(at + 64u), rt_lit_corners(at, place, normal, float3(u, v, w)), g_items.Load(at + 100u),
                                                       h.uv, lod, other, rt_env_added_out(at, metal_map),
                                                       rt_env_added_mean(at, h.ns, rt_env_added_out(at, metal_map), metal_mean),
                                                       h.paint_alpha, program_over);
            programmed = true;
        }
    }
    // A colour that is the record's alone (kHitBaseAlone): its map and vertex give it none.
    h.base = programmed ? programmed_colour : (h.flags & kHitBaseAlone) != 0u ? h.base : h.base * map * h.vertex;
    rt_hit_kinds(h, w0, w3);
    const bool area = (w0.y & kRtItemArea) != 0u;
    if (h.glows || area || h.glow_body) {
        // The record's emission (item word 14 bits 0-23) is in the base's convention (hit_record.rs read(): its colour
        // map's grey undone at the cook, the vertex's grey kept): what it shows is it by the map and by the vertex's
        // colour (h.vertex: kVertexGrey x the colour where flagged), as h.base. A surface that shows itself with no
        // emission cooked (an emissive by its class or a hot body whose colour is its light) shows its colour; a
        // being's emissive body with none, less of it over its shading; another lit glowing part with none (a coin)
        // nothing over its shading.
        // In linear light: the cooked emission is a colour in the display's encoding times a strength up to
        // kRtEmissionMost (hit_record.rs: an added glow's unlit colour x 2). Its colour by the map and the vertex is
        // decoded at most 1 and the strength over 1 multiplies the decoded light; decoding the whole raised the
        // strength to the 2.4th power (4 x became 25 x): glowing bodies a flat white in glass and mirrors. A being (a
        // character: kRtItemBeing) shows its art's colour at most, its strength as a light the emitter list's alone: at
        // its light's strength Rosalina's reflection clipped white (RTQA-024).
        const float3 root = rt_bytes3(w3.z);
        const float3 own = root * root * kRtEmissionMost;
        const float own_most = max(own.r, max(own.g, own.b));
        const float strength = max(own_most, 1.0f);
        h.emission = own_most > 0.002f                       ? rt_lin(saturate(own / strength * map * h.vertex)) * (h.being ? 1.0f : strength)
                     : h.glows                              ? rt_lin(h.base)
                     : h.being && h.klass == kRtEmissive    ? 0.5f * rt_lin(h.base)
                                                            : float3(0.0f, 0.0f, 0.0f);
    }
    // Rock with lava in it (kLookHotHue): lit as any surface, and where its art is hot it shows its colour as well, by
    // the cooked strength where there is one; the rock between the veins shows nothing of itself.
    if ((w3.w & kLookHotHue) != 0u && !h.glows) {
        const float3 root = rt_bytes3(w3.z);
        const float3 own = root * root * kRtEmissionMost;
        const float strength = max(max(own.r, max(own.g, own.b)), 1.0f);
        h.emission += rt_lin(saturate(h.base)) * (strength * rt_hot_hue(h.base));
    }
}

// Whether the sky picture is drawn this frame (rt_walk.cpp rt_sky_capture).
bool rt_sky_drawn() {
    return g_sky_faces.x > 0.0f;
}
// The sky as the screen draws it along `dir` (rt_sky.hlsli), by the passes' linear sampler.
float3 rt_sky_picture(float3 dir) {
    return rt_sky_picture_by(g_wrap, dir);
}

// The sky's dome where a ray meets it, in linear light, the gain on the light: the sky picture along the dome's point
// from the eye (the dome is drawn about the eye: the screen shows that point there), every program and map of the
// sky's as drawn; with no picture, the dome's first map alone.
float3 rt_sky_light(float3 dir) {
    return rt_lin(rt_sky_picture(dir));
}
float3 rt_dome_light(RtHit h) {
    if (rt_sky_drawn() && dot(h.at, h.at) > 0.0f) {
        return rt_sky_light(normalize(h.at));
    }
    return rt_lin(h.base);
}

// A hit's record and its face's shape, its colour not read (no map, no program: h.base the record's, no emission):
// where it is, its normals by rt_hit_read's law, its vertex colour, what its record says it is. A walk that steers by
// what it meets reads this at each leg and the one hit it shades whole there (RT_LOOK_SHAPE, rt_look_read): each
// textual rt_hit_read is another copy of the material program's evaluator, and inside a walk's loops the copies a cold
// driver cache compiles are what held the clear layer's start past 10 s (RTQA-051).
void rt_hit_read_shape(uint item, uint triangle_, float2 where_, float far_, float3 origin, float3 direction, out RtHit h) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 w0 = g_items.Load4(at), w1 = g_items.Load4(at + 16u), w2 = g_items.Load4(at + 32u), w3 = g_items.Load4(at + 48u);
    rt_hit_record(item, at, w0, w2, w3, far_, origin, direction, h);
    rt_hit_kinds(h, w0, w3);
    const uint arena = w0.z;
    if (arena >= kMeshNone) {
        return;
    }
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(w0, w1, triangle_);
    const uint gains = g_items.Load(at + 76u);
    float3 place[3], normal[3];
    uint colour[3], gain[3];
    for (uint c = 0u; c < 3u; ++c) {
        const uint row = vertex_rows(arena, base, w1.w, w2.z, corner[c]);
        const float4 r0 = asfloat(g_rows.Load4(row)), r1 = asfloat(g_rows.Load4(row + 16u)), r2 = asfloat(g_rows.Load4(row + 32u));
        const float3 n0 = asfloat(g_rows.Load3(row + 48u)), n1 = asfloat(g_rows.Load3(row + 64u)), n2 = asfloat(g_rows.Load3(row + 80u));
        const float4 p = float4(asfloat(arena_words(arena, base + w1.z + corner[c] * 12u)), 1.0f);
        place[c] = float3(dot(r0, p), dot(r1, p), dot(r2, p));
        const float3 n = asfloat(arena_words(arena, base + w0.w + corner[c] * 24u));
        normal[c] = float3(dot(n0, n), dot(n1, n), dot(n2, n));
        colour[c] = arena_word(arena, base + w0.w + corner[c] * 24u + 12u);
        gain[c] = gains != 0u ? arena_word(arena, base + (gains & 0x0FFFFFFFu) * 4u + corner[c] * ((gains >> 28u) * 4u)) : 0u;
    }
    const float u = 1.0f - where_.x - where_.y, v = where_.x, w = where_.y;
    const float3 across = cross(place[1] - place[0], place[2] - place[0]);
    const float area = length(across);
    if (area > 1e-9f) {
        const float3 n = across / area;
        h.ng = dot(n, direction) < 0.0f ? n : -n;
        h.ns = h.ng;
        float3 smooth_ = normal[0] * u + normal[1] * v + normal[2] * w;
        const float size = dot(smooth_, smooth_);
        if (size > 1e-12f) {
            smooth_ *= rsqrt(size);
            if (abs(dot(smooth_, h.ng)) >= 0.5f) {
                h.ns = dot(smooth_, h.ng) < 0.0f ? -smooth_ : smooth_;
            }
        }
    }
    if ((h.flags & kRtHitVertexColour) != 0u) {
        float3 vc = float3(0.0f, 0.0f, 0.0f);
        for (uint k = 0u; k < 3u; ++k) {
            vc += rt_vertex_gain(float3(float(colour[k] & 255u), float(colour[k] >> 8u & 255u), float(colour[k] >> 16u & 255u)) / 255.0f,
                                 gain[k]) *
                  (k == 0u ? u : k == 1u ? v : w);
        }
        h.vertex = vc * kVertexGrey;
    }
}

// The two skies. What a ray that looks sees where it meets nothing is the dome as the screen draws it
// (rt_sky_light, rt_dome_light). What lights a surface is the lighting sky: the dome itself as light (its measured
// cosine mean in linear light, by the stage's sky gain, at least open space's starlight: the host's g_sky_light), by
// the drawn dome's luminance along the direction over that mean, so a brighter part of the dome lights more, a night
// sky lights a little and blue, a day sky much (a 360-degree image light, RT-ZERO-CIRCLE-SPEC 3.2).
// The lighting sky's mean radiance: what a white surface open to the whole sky shows.
float3 rt_sky_mean() {
    return g_sky_light.rgb;  // lin(A), the host's (rt_frame.hlsli)
}
// The open sky's light about a hit that faces `n` where nothing better is known of it (the radiance cache holds no cell
// there: a character, a moving thing, a place no update ray met): the sky's mean over the share of its cosine-weighted
// half of the world that lies above the horizon, (1 + n.up) / 2 by the player's up (g_up: where the sky is). The whole
// mean took a hit facing down as one bathed in open sky: the Gearmo's belly over the grass, in its tower's shade, sent
// that sky down as a bright green disc under it that the path-traced reference does not have (rt_near.hlsl).
float3 rt_sky_about(float3 n) {
    const float share = dot(g_up.xyz, g_up.xyz) > 0.25f ? saturate(0.5f + 0.5f * dot(n, normalize(g_up.xyz))) : 1.0f;
    return rt_sky_mean() * share;
}
// A bare conductor (metal at least kRtBareMetal) whose mirror ray meets nothing sees at least this: the dome
// prefiltered whole (the lighting sky's mean, at least open space's starlight) or the art's fill in the frame's
// ambient hue. One floor for the real time (rt_reflect.hlsl) and the reference (rt_reference.hlsl), so the two
// agree on gold, brass and chrome in open space (RTAAA-035); both take it only where the art paints no reflection of
// its own, which is the floor there (RTAAA-037: Battlerock's saucers).
static const float kRtBareMetal = 0.7f;
float3 rt_bare_metal_floor() {
    const float3 sky = rt_sky_mean();
    const float fill = max(g_sun_curve[1].w, 0.0f);
    return max(sky, rt_ambient_hue(sky) * fill);
}
// The floor of a bare conductor whose art paints its surroundings into a map it gives no share of its look (the item at
// `at`; `painted` that map along the ray as environment_seen reads it, tint and all): the floor's light, laid out as the
// map lays it out. The map's mean carries the floor's luminance, so the plate is no brighter than the floor alone
// (RTAAA-035, RTAAA-037), and it keeps the map's grain and hue. Battlerock's chrome saucers (MetalMat: metal 1, no
// share): by the floor alone they were a flat pink-grey putty with none of the brushed rings the game paints; by the
// dome alone (no floor) a dark olive mirror (RTAAA-054). The real time (rt_reflect.hlsl) and the reference
// (rt_reference.hlsl) take it alike. The floor alone where the item has no such map or its mean is black.
float3 rt_bare_metal_floor_painted(uint at, float3 painted) {
    const float3 floor_ = rt_bare_metal_floor();
    uint map;
    float4 mean;
    if (!rt_metal_painted_mean(at, map, mean)) {
        return floor_;
    }
    const float mean_lum = rt_lum(rt_lin(mean.rgb) * rt_env_tint(at));
    return mean_lum > 1e-4f ? painted * (rt_lum(floor_) / mean_lum) : floor_;
}
// The dome's mean luminance as the bounce rays see it (0 until the host has measured it).
float rt_dome_mean_lum() {
    if (g_shade.dome.w > 0.0f) {
        return max(rt_lum(1.0f / max(g_shade.dome.rgb, 1e-6f)), 1e-4f);
    }
    return g_shade.look.z > 0.0f ? 1.0f / g_shade.look.z : 0.0f;
}
// The lighting sky along a direction where the dome there shows `dome` (linear, as drawn): at most kSkyPatchMost
// times its mean (a dark dome's painted sun is the traced sun's light, and a patch a hundred times the mean is a
// sample the reservoirs spread as discs).
static const float kSkyPatchMost = 8.0f;
float3 rt_sky_lighting(float3 dome) {
    const float mean = rt_dome_mean_lum();
    return mean > 0.0f ? rt_sky_mean() * min(rt_lum(dome) / mean, kSkyPatchMost) : rt_sky_mean();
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

// The dome's mean as a property of the stage's sky: kDomeDirections fixed directions, cosine-weighted
// about the player's up, traced from the eye against the sky alone; the indirect pass and the reference each count
// the same set (threads 0 to 63 by 0 to 63), so both divide by the same number and open ground at the player reads 1.
// A direction that meets no dome is not counted.
static const uint kDomeDirections = 4096u;
static const float kSunOverMean = 4.0f, kSunWeightMost = 64.0f, kSunUnit = 256.0f;  // the dome's brightest part
void rt_count_dome_directions(uint2 id) {
    if (any(id >= uint2(64u, 64u)) || !(dot(g_up.xyz, g_up.xyz) > 0.25f)) {
        return;
    }
    const uint k = id.y * 64u + id.x;
    const float2 u = float2((float(k) + 0.5f) / float(kDomeDirections), frac(float(k) * 0.6180339887f));
    const float3 dir = rt_cosine(normalize(g_up.xyz), u);
    uint item, triangle_;
    float2 where_;
    float far_;
    if (!rt_dome_ray(dir, item, triangle_, where_, far_)) {
        return;
    }
    RtHit h;
    rt_hit_read(item, triangle_, where_, far_, float3(0.0f, 0.0f, 0.0f), dir, 0.05f, h);
    const float3 dome = rt_dome_light(h);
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

// Where a light's shadow ray goes: to a point of its disc facing the surface (8.5 R-3), stopping short of its body.
float3 rt_toward_light(float4 place, float3 from, float2 u, out float reach) {
    const float3 to = place.xyz - from;
    const float far_ = length(to);
    const float3 dir = to / max(far_, 1e-3f);
    const float3 aim = place.w > 50.0f ? rt_within(dir, place.w / max(far_, place.w), u) : dir;
    reach = rt_short_of_light(from, aim, far_, place);
    return aim;
}

// ---- The stage's light, in light units (what a white Lambert surface shows).
// The sun's light on a face square to it: what the game's lit programs show of a white surface square to their key
// over what they show in shade, in linear light, lin(sat(A + K)) - lin(A); so a face square to the sun under open sky
// shows the game's own full light, and no exposure factor is needed.
float3 rt_sun_light() {
    return g_sun_light.rgb;  // the host's (rt_frame.hlsli)
}
// The air's light (rt_volume.hlsl, rt_scatter.hlsl): the sun's light a unit of V gives, and the whole with the sky's
// open share s.
float3 rt_air_sun() {
    return rt_sun_light();
}
float3 rt_air_share(float s, float3 v) {
    return rt_sky_mean() * s + rt_sun_light() * v;
}

// What a hit is. Its linear colour, at most kShadeBaseMost; its roughness, metalness and index from its
// record; what lies behind it by its class. What it shows of itself: an emissive-class surface its emission, a painted
// one (its colours are its light) its colour; a glowing body its emitted radiance (rt_hit_emission). A ray that lights
// something takes a listed glow's light through the emitter list alone, never again by meeting it.
float3 rt_hit_emission(RtHit h, bool lighting) {
    if (lighting && h.listed) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    if (h.glows || h.glow_body || (h.item_flags & kRtItemArea) != 0u) {
        return h.emission;  // linear already (rt_hit_read)
    }
    return float3(0.0f, 0.0f, 0.0f);
}
ShadeMaterial rt_hit_material(RtHit h, bool lighting) {
    const uint behind = h.klass == kRtWater ? kShadeBehindWater : h.klass == kRtGlass ? kShadeBehindSheet : kShadeBehindOpaque;
    // A surface that shows itself takes no light (the emissive class): black under its emission. A painted surface is
    // a diffuse one (its colour the art's, partly debaked by the cook): a bounce and a mirror light it as they light the
    // rest, sun, lamps and bounce, so a cave or a planet's underside takes the light around it.
    // A glowing solid body (word 14 bit 25: a Star Bit, a coin, a lit emissive model) is a surface too: its art takes
    // the light and its glow is added over it (RTAAA-026). A surface that only shows itself (lava, painted light) none.
    const bool own = h.glows && !h.glow_body;
    // A metal's F0 by its kind as the screen takes it (rt_mirror.hlsli mirror_material): rays, bounces and the reference
    // see the same conductor the eye does.
    const float3 colour = own ? float3(0.0f, 0.0f, 0.0f) : h.klass == kRtMetal ? shade_metal_colour(h.metal_kind, rt_lin(h.base)) : rt_lin(h.base);
    return shade_material(colour, h.roughness, h.metal, h.ior, rt_hit_emission(h, lighting), behind);
}

// From just off a surface: along its geometric normal, more the farther from the eye (depth's steps grow).
float3 rt_off(float3 at, float3 ng) {
    return at + ng * max(0.003f * length(at), 0.5f);
}

// A hit's sun shadow ray: where it leaves and the item it passes. h.ng faces the ray that met it: a solid sheet's ray
// leaves from the side seen; a crown's, a cloud's, a card's from the sun's side (the far side lit through it,
// rt_hit_facing), its ray passing its own item (`self`; none else).
void rt_hit_sun_way(RtHit h, out float3 from, out uint self) {
    const bool clump = h.through > 0.0f;
    const float3 n = clump && dot(h.ng, g_sun.xyz) < 0.0f ? -h.ng : h.ng;
    from = rt_off(h.at, n);
    self = clump ? h.slot : 0xFFFFFFFFu;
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
float3 rt_hit_sun(RtHit h, bool disc, float2 u) {
    if (!rt_sun_traced()) {
        return float3(1.0f, 1.0f, 1.0f);  // no sun traced: the key is the authored light
    }
    const float3 toward = disc ? rt_within(g_sun.xyz, g_sun.w, u) : g_sun.xyz;
    float3 from;
    uint self;
    rt_hit_sun_way(h, from, self);
    return rt_hit_sun_blended(from, toward, rt_through_of(from, toward, kRtFarAway, self, rt_sun_mask((h.item_flags & kItemLit) != 0u)));
}

float rt_hit_facing(RtHit h) {
    const float turned = dot(h.ns, g_sun.xyz);
    if (turned < 0.0f && h.through > 0.0f) {
        return -h.through * turned;  // the far side of a crown, a cloud, a card by its share
    }
    // h.ns faces the ray: a solid sheet drawn from both sides (Mario's sleeves) is lit from the side seen alone.
    return max(turned, 0.0f);
}

// ---- The world light grid: for hits off the screen, the lights whose reach touches the hit's cell.
// Two of the cell's lights by resampled importance sampling; one shadow ray when `shadowed`. Lights outside the grid
// (over 60 m away) are not seen by bounce rays.
// A lamp's light through the water on its way (`to`: from the surface to the lamp), where the eye is under water (the
// lamps and what they light stand in the sea): Beer-Lambert by the water's own absorption (rt_water_absorb), red
// taken first, so a lava vent's warm light reaches the stone and the swimmer some metres off and fades to amber.
float3 rt_lamp_water(float3 to) {
    return rt_eye_under() ? rt_water_absorb(length(to)) : float3(1.0f, 1.0f, 1.0f);
}
float3 rt_grid_light(float3 at, float3 n, uint self, bool shadowed, inout uint seed) {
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
    float sum = 0.0f, kept_target = 0.0f;
    float3 kept = float3(0.0f, 0.0f, 0.0f);
    float4 kept_place = float4(0.0f, 0.0f, 0.0f, 0.0f);
    uint kept_slot = 0u;
    for (uint k = 0u; k < 2u; ++k) {
        const uint entry = g_tiles.Load(g_shade.grid.y + (run.x + min(uint(rt_random(seed) * float(run.y)), run.y - 1u)) * 4u);
        float4 place;
        uint slot;
        float3 light = rt_emitter_light(entry & 0xFFFFu, at, n, self, place, slot) * float(max(entry >> 16u, 1u));
        light *= rt_lamp_water(place.xyz - at);
        const float target = rt_lum(light);
        if (!(target > 0.0f)) {
            continue;
        }
        const float weight = target * float(run.y);
        sum += weight;
        if (rt_random(seed) * sum < weight) {
            kept = light;
            kept_target = target;
            kept_place = place;
            kept_slot = slot;
        }
    }
    if (!(kept_target > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float3 estimate = kept * (sum / (2.0f * kept_target));
    if (shadowed) {
        const float3 from = rt_off(at, n);
        float reach;
        const float3 toward = rt_toward_light(kept_place, from, rt_random2(seed), reach);
        if (reach > 1.0f) {
            estimate *= rt_through(from, toward, reach, kept_slot, kept_place);
        }
    }
    return estimate;
}

// ---- What a hit shows, for the real-time passes. Options:
static const uint kRtShadeSunRay = 1u;      // trace the sun from the hit (Medium, High); else Vh = 1 where it faces it
static const uint kRtShadeLightRay = 2u;    // the grid's light shadowed (every pass that lights a hit)
static const uint kRtShadeSkyOnly = 8u;     // Low: a hit is kHitDark, nothing read
static const uint kRtShadeLighting = 16u;   // a ray that lights something: a listed glow lights through the list, not by its hit
static const uint kRtShadeLightWhole = 32u; // the grid's every light, each by one ray to its middle (the clear layer: no filter after it)
// The grid's light as a look the clear layer shows takes it (kRtShadeLightWhole): every light of the cell up to
// kGridWhole, each shadowed by one ray to its middle, in place of rt_grid_light's two drawn by chance and one shadow ray
// to a random point of one. The clear layer has no filter after it (no history, no blur), and through a fall or a sea the
// one pick in two drew a sparkle of lit and unlit pixels wherever a lamp's reach lay behind (Honeyhive's fall). A cell
// with more lights takes every one of them unshadowed; the first kGridWhole that light the point are traced, and the
// rest take the share of light those rays found (a ratio estimate: no noise, as the layer needs). The first kGridWhole
// scaled to the whole count made a cell's first lights (it lists them by emitter, not by strength) stand for all of
// them, in their colour and at their distance: a cell of Star Bits beside one lamp lit as twelve Star Bits. The frame's
// count of cells past kGridWhole is logged ("the lamp grid", rt_glue.cpp): Gearmo's Buoy Base 0 to 44 of them.
static const uint kGridWhole = 8u;  // rt_emitters.h kRtGridWholeRays
// The walk over the cell's lights in pieces, so a caller can trace their shadow rays with its own in one textual
// shadow walk (rt_transmit.hlsl's walk end: the lights and the sun; RTQA-051, each textual ray query is another copy of
// the walk in the pass): rt_grid_whole_begin, then for each k < `count` rt_grid_whole_light (true: trace its ray, then
// rt_grid_whole_took with what it let through), then rt_grid_whole_end. rt_grid_light_whole is the same walk with
// rt_through.
struct RtGridWhole {
    uint2 run;       // the cell's entries: the first, how many (0: none)
    float3 at, n, from;
    float3 sum, rest;
    float open_, lit;  // the traced lights' luminance unshadowed and as their rays found it
    uint traced;
    bool shadowed;
};
RtGridWhole rt_grid_whole_begin(float3 at, float3 n, bool shadowed) {
    RtGridWhole g;
    g.run = uint2(0u, 0u);
    g.at = at;
    g.n = n;
    g.from = rt_off(at, n);
    g.sum = float3(0.0f, 0.0f, 0.0f);
    g.rest = g.sum;
    g.open_ = 0.0f;
    g.lit = 0.0f;
    g.traced = 0u;
    g.shadowed = shadowed;
    if (g_shade.grid.z == 0u) {
        return g;
    }
    const int3 cell = int3(floor(float3(dot(at, g_shade.axis[0].xyz) + g_shade.axis[0].w, dot(at, g_shade.axis[1].xyz) + g_shade.axis[1].w,
                                        dot(at, g_shade.axis[2].xyz) + g_shade.axis[2].w)));
    if (any(cell < int3(0, 0, 0)) || any(cell >= int3(32, 16, 32))) {
        return g;
    }
    g.run = g_tiles.Load2(g_shade.grid.x + uint((cell.z * 16 + cell.y) * 32 + cell.x) * 8u);
    return g;
}
// Light k (< g.run.y): true where its shadow ray is to be traced, from g.from along `dir` to `reach` (rt_through's:
// `slot`, `place`); `light` then what reaches unshadowed. Lights that take no ray are summed here.
bool rt_grid_whole_light(inout RtGridWhole g, uint k, uint self, out float3 light, out float3 dir, out float reach, out uint slot,
                         out float4 place) {
    dir = float3(0.0f, 0.0f, 1.0f);
    reach = 0.0f;
    const uint entry = g_tiles.Load(g_shade.grid.y + (g.run.x + k) * 4u);
    light = rt_emitter_light(entry & 0xFFFFu, g.at, g.n, self, place, slot) * float(max(entry >> 16u, 1u));
    if (!(rt_lum(light) > 0.0f)) {
        return false;
    }
    light *= rt_lamp_water(place.xyz - g.at);
    if (!g.shadowed) {
        g.sum += light;
        return false;
    }
    if (g.traced >= kGridWhole) {
        g.rest += light;
        return false;
    }
    ++g.traced;
    g.open_ += rt_lum(light);
    const float3 to = place.xyz - g.from;
    const float far_ = length(to);
    dir = to / max(far_, 1e-3f);
    reach = rt_short_of_light(g.from, dir, far_, place);
    return true;
}
// A traced light's answer: `through` what its ray let through (1 where its reach is 1 or less: rt_grid_whole_light's).
void rt_grid_whole_took(inout RtGridWhole g, float3 light, float3 through) {
    light *= through;
    g.lit += rt_lum(light);
    g.sum += light;
}
float3 rt_grid_whole_end(RtGridWhole g) {
    return g.sum + g.rest * (g.open_ > 0.0f ? g.lit / g.open_ : 0.0f);
}
float3 rt_grid_light_whole(float3 at, float3 n, uint self, bool shadowed) {
    RtGridWhole g = rt_grid_whole_begin(at, n, shadowed);
    [loop] for (uint k = 0u; k < g.run.y; ++k) {
        float3 light, dir;
        float reach;
        uint slot;
        float4 place;
        if (rt_grid_whole_light(g, k, self, light, dir, reach, slot, place)) {
            rt_grid_whole_took(g, light, reach > 1.0f ? rt_through(g.from, dir, reach, slot, place) : float3(1.0f, 1.0f, 1.0f));
        }
    }
    return rt_grid_whole_end(g);
}
// The lights' highlights on a smooth clear face (water, a bubble, glass) at `at` (n toward the eye, v to it): each of
// its grid cell's lights (at most kGridWhole) as a sphere of its own size by shade_highlight, its light square to it,
// one shadow ray to it, through the water on the way where the eye is under it (rt_lamp_water). By the sun's glint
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
    float3 sum = float3(0.0f, 0.0f, 0.0f), rest = sum;
    float open_ = 0.0f, lit = 0.0f;  // as rt_grid_light_whole: the traced glints unshadowed and as found
    uint traced = 0u;
    [loop] for (uint k = 0u; k < run.y; ++k) {
        const uint entry = g_tiles.Load(g_shade.grid.y + (run.x + k) * 4u);
        const uint index = entry & 0xFFFFu;
        const float4 centre = asfloat(g_drops.Load4(g_glow.x + index * 48u));
        const float3 to = centre.xyz - at;
        const float far_ = length(to);
        if (!(far_ > 1e-3f)) {
            continue;
        }
        const float3 l = to / far_;
        float4 place;
        uint slot;
        float3 light = rt_emitter_light(index, at, l, 0xFFFFFFFFu, place, slot) * float(max(entry >> 16u, 1u));
        const float3 glint = shade_highlight(m, lobes, n, v, l, place.w / far_);
        if (!(rt_lum(light * glint) > 0.0f)) {
            continue;
        }
        const float3 open_glint = glint * light * rt_lamp_water(to);
        if (traced >= kGridWhole) {
            rest += open_glint;
            continue;
        }
        ++traced;
        open_ += rt_lum(open_glint);
        const float reach = rt_short_of_light(from, l, far_, place);
        float3 seen = open_glint;
        if (reach > 1.0f) {
            seen *= rt_through(from, l, reach, slot, place);
        }
        lit += rt_lum(seen);
        sum += seen;
    }
    return sum + rest * (open_ > 0.0f ? lit / open_ : 0.0f);
}
float3 rt_grid_light_as(uint options, float3 at, float3 n, uint self, inout uint seed) {
    const bool shadowed = (options & kRtShadeLightRay) != 0u;
    return (options & kRtShadeLightWhole) != 0u ? rt_grid_light_whole(at, n, self, shadowed) : rt_grid_light(at, n, self, shadowed, seed);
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

// Last frame's indirect ratio where the hit is on the screen and the screen shows that very surface (more than one
// bounce over time, 10.2 item 5): `guide` this frame's surface guide, `sky` last frame's I out.
bool rt_screen_cache(Texture2D<float4> guide, Texture2D<float4> sky, float3 at, out float3 o) {
    o = float3(1.0f, 1.0f, 1.0f);
    int3 p;
    if (!rt_screen_pixel(guide, at, p)) {
        return false;
    }
    o = sky.Load(p).rgb;
    return true;
}
// The same for a hit, matched by its thing and side as well (rt_screen_pixel with the slot): the form to call.
bool rt_screen_cache(Texture2D<float4> guide, Texture2D<float4> sky, RtHit h, out float3 o) {
    o = float3(1.0f, 1.0f, 1.0f);
    int3 p;
    if (!rt_screen_pixel(guide, h.at, h.slot, h.ns, p)) {
        return false;
    }
    o = sky.Load(p).rgb;
    return true;
}

// The local lights' share at a hit the screen shows: the walk before's D out there (`added`,
// RtImage::Added: every light, shadowed, through the lights' filters), unless the walk before's blended layer put its
// own light at that pixel (`blended`, its guide: a surface there; read only when `blended_bound`, the pass's bit that the
// walk before ran that layer and its guide is bound: without it Added holds the opaque layer's lights alone). False:
// the world light grid stands in.
bool rt_screen_lights(Texture2D<float4> guide, Texture2D<float4> added, Texture2D<float4> blended, bool blended_bound, float3 at,
                      out float3 d) {
    d = float3(0.0f, 0.0f, 0.0f);
    int3 p;
    if (!rt_screen_pixel(guide, at, p) || (blended_bound && blended.Load(p).a != 0.0f)) {
        return false;
    }
    d = added.Load(p).rgb;
    return true;
}
bool rt_screen_lights(Texture2D<float4> guide, Texture2D<float4> added, Texture2D<float4> blended, bool blended_bound, RtHit h,
                      out float3 d) {
    d = float3(0.0f, 0.0f, 0.0f);
    int3 p;
    if (!rt_screen_pixel(guide, h.at, h.slot, h.ns, p) || (blended_bound && blended.Load(p).a != 0.0f)) {
        return false;
    }
    d = added.Load(p).rgb;
    return true;
}

// How open a hit is to the sky and bounce: what it takes (`o`) over the lighting sky's mean, 0 to 1. The draw's extra
// ambient (rt_item_sky) is that share of the art's fill, as rt_apply's `open_` gives a pixel's: by the whole a crevice
// met by a mirror ray took the art's full fill (RTQA-026).
float rt_hit_open(float3 o) {
    const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
    return saturate(dot(max(o, 0.0f), luma) / max(dot(rt_sky_mean(), luma), 1e-6f));
}

// What a hit sends back toward the ray, radiance: shade_surface with its material, the sun by its
// visibility (one ray from the hit, kRtShadeSunRay; else unshadowed where it faces the sun) and the sun's highlight, the
// local lights (the screen's filtered light where the screen shows the hit, `d_known`: `d_seen`; else the world grid),
// and `o`: the sky's and the bounce's light at the hit (the screen's I where it shows the hit, else the open sky,
// rt_sky_mean). A hit does not trace again for its mirror: what it mirrors is taken as `o`, the mean radiance over its
// half of the world, the limit of a rough mirror (the radiance cache refines both). Sky-only (Low): no hit is shaded,
// the gather is occlusion in the sky's light.
float3 rt_hit_radiance_with(RtHit h, uint options, float3 o, bool d_known, float3 d_seen, inout uint seed);
// What a hit's mirror brings where no ray is traced for it (a hit the walk shades: through glass and water, in a mirror,
// the bounce): the local lights' `d` and the light about it `o` (the sky and bounce light over its half of the world, the
// limit of a rough lobe, as rt_reflect_out.hlsl takes I for a lobe it does not trace, by the draw's own ambient); a surface with a painted
// reflection (kRtHitEnvironment) at least its own map of it along its normal as the game draws it, over its mirror albedo
// (rt_reflect.hlsl painted_light). With `o` alone a metal met by a ray mirrored nothing: Bowser's first arena's coins and
// tower panels behind their glass panes a dark teal where the game shows them gold, blue and yellow.
// A hit that lights (`lighting`: the gather's bounce, kRtShadeLighting) takes `d` and `o` alone, as the reference's
// lighting path takes no painted reflection at any surface it meets (rt_reference_paths.hlsli ref_path_painted): the
// painted map is the game's picture for an eye, not light that leaves the surface. Laid over a lighting hit, it made
// Gearmo's shaded underside (CaretakerKankyo, env 0.38 and 1.00, its o near 0 under the body) a lamp that lit the
// grass under it green where the reference leaves it in shade (RTAAA-048).
float3 rt_hit_mirrored(RtHit h, ShadeMaterial m, ShadeLobes lobes, float3 d, float3 o, bool lighting) {
    float3 mirrored = d + o;
    const uint at = g_at.x + h.item * kItemBytes;
    float4 painted;
    if (!lighting && (h.flags & kRtHitEnvironment) != 0u && rt_environment_sample(at, h.ns, h.roughness, painted)) {
        const float3 painted_light = rt_painted_light(at, h.share, m.metal, lobes.mirror);
        mirrored = max(mirrored, rt_lin(painted.rgb) * rt_env_tint_art(at, h.vertex) * painted_light);
    }
    return mirrored;
}
float3 rt_hit_radiance(RtHit h, uint options, float3 o, inout uint seed) {
    return rt_hit_radiance_with(h, options, o, false, float3(0.0f, 0.0f, 0.0f), seed);
}
float3 rt_hit_radiance_with(RtHit h, uint options, float3 o, bool d_known, float3 d_seen, inout uint seed) {
    if ((h.item_flags & kItemSky) != 0u) {
        return rt_dome_light(h);
    }
    if ((options & kRtShadeSkyOnly) != 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const bool lighting = (options & kRtShadeLighting) != 0u;
    const ShadeMaterial m = rt_hit_material(h, lighting);
    // A surface that only shows itself: its emission. A glowing solid body is shaded whole, its glow added
    // (shade_surface's m.emit): a Star Bit in a crystal takes the sun's form and highlight, not one flat colour.
    if (h.glows && !h.glow_body) {
        return m.emit;
    }
    const float facing = rt_hit_facing(h);
    float3 v = float3(1.0f, 1.0f, 1.0f);
    if (facing > 0.0f && (options & kRtShadeSunRay) != 0u) {
        v = rt_hit_sun(h, false, float2(0.0f, 0.0f));
    }
    const RtItemLight own = rt_item_light(g_at.x + h.item * kItemBytes);
    const float3 sun = rt_sun_light() * own.sun * v;
    // The local lights as they are (`d`), and the sky and bounce light `o` by the draw's own ambient (rt_item_sky, as
    // rt_apply takes I): by the ambient's ratio the lamps were dimmed on a dark-ambient draw and the art's fill floor
    // added to them, while the sky and bounce went in unscaled.
    const float3 d = d_known ? d_seen : rt_grid_light_as(options, h.at, h.ns, h.glow_body ? h.slot : 0xFFFFFFFFu, seed);
    float3 sky_o = rt_item_sky(own, o, rt_sky_mean(), rt_hit_open(o));
    if (!lighting) {
        // A hit the eye sees (through glass and water, in a mirror) takes the floors it takes seen first (rt_apply.hlsl).
        sky_o = rt_ambient_floor(own, sky_o, rt_sky_mean(), rt_hit_open(o), dot(h.ns, g_sun.xyz), rt_sun_traced());
    }
    const ShadeLobes lobes = shade_lobes(m, dot(h.ns, h.view));
    const float3 highlight = facing > 0.0f ? shade_highlight(m, lobes, h.ns, h.view, g_sun.xyz, g_sun.w) * sun : float3(0.0f, 0.0f, 0.0f);
    return shade_surface(m, lobes, rt_sun_facing(facing) * own.sun * v + d + sky_o, rt_hit_mirrored(h, m, lobes, d, sky_o, lighting), highlight);
}

// As rt_hit_radiance, the sun's light arriving along `toward` (unit) with visibility `v` given: a bed under water,
// which the sun reaches along its way refracted into the water (rt_transmit.hlsl bed_sun), not along its way in air.
// `d` the local lights at the hit (rt_grid_light_as's), given: a caller that traced their shadow rays with its own.
float3 rt_hit_radiance_sun_d(RtHit h, uint options, float3 o, float3 toward, float3 v, float3 d, inout uint seed);
float3 rt_hit_radiance_sun(RtHit h, uint options, float3 o, float3 toward, float3 v, inout uint seed) {
    return rt_hit_radiance_sun_d(h, options, o, toward, v, rt_grid_light_as(options, h.at, h.ns, h.glow_body ? h.slot : 0xFFFFFFFFu, seed),
                                 seed);
}
float3 rt_hit_radiance_sun_d(RtHit h, uint options, float3 o, float3 toward, float3 v, float3 d, inout uint seed) {
    if ((h.item_flags & kItemSky) != 0u) {
        return rt_dome_light(h);
    }
    const bool lighting = (options & kRtShadeLighting) != 0u;
    const ShadeMaterial m = rt_hit_material(h, lighting);
    if (h.glows && !h.glow_body) {  // a glowing solid body is shaded whole (rt_hit_radiance_with)
        return m.emit;
    }
    const float turned = dot(h.ns, toward);
    const float facing = turned < 0.0f && h.through > 0.0f ? -h.through * turned : max(turned, 0.0f);  // as rt_hit_facing
    const RtItemLight own = rt_item_light(g_at.x + h.item * kItemBytes);
    const float3 sun = rt_sun_light() * own.sun * v;
    float3 sky_o = rt_item_sky(own, o, rt_sky_mean(), rt_hit_open(o));  // the sky and bounce
    if (!lighting) {
        sky_o = rt_ambient_floor(own, sky_o, rt_sky_mean(), rt_hit_open(o), turned, rt_sun_traced());  // as rt_hit_radiance_with
    }
    const ShadeLobes lobes = shade_lobes(m, dot(h.ns, h.view));
    const float3 highlight = facing > 0.0f ? shade_highlight(m, lobes, h.ns, h.view, toward, g_sun.w) * sun : float3(0.0f, 0.0f, 0.0f);
    return shade_surface(m, lobes, rt_sun_facing(facing) * own.sun * v + d + sky_o, rt_hit_mirrored(h, m, lobes, d, sky_o, lighting), highlight);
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
// The item a shell look leaves from (rt_clear.hlsl: a glass dome's own mirror ray), never met as a shell on its way.
static uint g_look_shells_own = 0xFFFFFFFFu;
static const uint kLookShellsMost = 4u;
// The shells on [from_t, to_t) of a ray (water and a fall's veil left to the walk's own water): `added` the light they
// lay over what lies past them, `passes` what they let through. A shell that adds (kItemAdds: a bubble's sheen, a
// barrier's glow) adds its art as the raster blends it, its colour by its cover, at most its art (never its strength
// as a light: RTQA-024); glass its Fresnel share of the sky, held to its painted sheen as the screen holds it
// (rt_sheen_held: by the sky alone Rosalina's arrival bubble showed no rim in the Observatory's floor under the night
// sky, where the screen shows it bright), and its face's through-colour; a translucent thing (a
// cloud, a ghost) its lit art by its cover, half its cover kept from what lies past it, as let_through_from weighs it.
// Unordered (the candidates come in any order): each lays its light by the walk's tint as it stood, at most
// kLookShellsMost of them.
// rt_look_shells_met gathers the candidates (in the order the walk meets them) and rt_look reads each with its one
// rt_hit_read, a shell a turn of its loop, laid by rt_look_shell_lay. A read inside the walk's candidate loop was a
// second inlined hit read: with it the reflect pass took 6.5 s and the clear pass 9 s to compile on Vulkan with no
// cache, 4.6 s and 6.2 s without it (RTQA-051).
struct RtShellsMet {
    uint n;
    uint item[kLookShellsMost];
    uint triangle_[kLookShellsMost];
    float2 where_[kLookShellsMost];
    float t[kLookShellsMost];
};
RtShellsMet rt_look_shells_met(float3 origin, float3 dir, float from_t, float to_t) {
    RtShellsMet s;
    s.n = 0u;
    [unroll] for (uint k = 0u; k < kLookShellsMost; ++k) {
        s.item[k] = 0u;
        s.triangle_[k] = 0u;
        s.where_[k] = float2(0.0f, 0.0f);
        s.t[k] = 0.0f;
    }
    if (!(to_t > from_t)) {
        return s;
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = dir;
    ray.TMin = from_t;
    ray.TMax = to_t;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    while (query.Proceed()) {
        const uint item = rt_hit_item(query.CandidateInstanceID());
        if (item == g_look_shells_own) {
            continue;
        }
        const uint at = g_at.x + item * kItemBytes;
        const uint class_ = g_items.Load(at + 44u) & 255u;
        const bool adds = (g_items.Load(at + 4u) & kItemAdds) != 0u;
        if (!adds && class_ != kClassGlass && class_ != kClassTranslucent) {
            continue;
        }
        s.item[s.n] = item;
        s.triangle_[s.n] = query.CandidatePrimitiveIndex();
        s.where_[s.n] = query.CandidateTriangleBarycentrics();
        s.t[s.n] = query.CandidateTriangleRayT();
        if (++s.n == kLookShellsMost) {
            query.Abort();
        }
    }
    return s;
}
// One shell met along `dir`, read as `h`: its light over what lies past it into `added`, by what the shells before it let
// through (`passes`), and what it lets through into `passes` (rt_look_shells' rules).
void rt_look_shell_lay(RtHit h, uint item, float3 dir, inout float3 added, inout float3 passes) {
    const uint at = g_at.x + item * kItemBytes;
    const uint class_ = g_items.Load(at + 44u) & 255u;
    if ((g_items.Load(at + 4u) & kItemAdds) != 0u) {
        added += saturate(h.base) * saturate(h.alpha);
    } else if (class_ == kClassGlass) {
        const float f = shade_fresnel_exact(abs(dot(h.ns, dir)), rt_clear_ior(at));
        float4 painted;
        const float sheen_share = float(g_items.Load(at + 48u) >> 24u) / 255.0f;
        const float3 sheen = rt_environment_sample(at, h.ns, 0.0f, painted) ? sheen_share * rt_lin(painted.rgb) * rt_env_tint(at)
                                                                          : float3(0.0f, 0.0f, 0.0f);
        added += passes * rt_sheen_held(f * rt_sky_light(reflect(dir, h.ns)), sheen);
        passes *= rt_clear_face(at) * (1.0f - f);
    } else {
        const float cover = smoothstep(0.4f, 0.6f, saturate(h.alpha));
        added += passes * (0.5f * cover) * saturate(h.base) * rt_sky_mean();
        passes *= 1.0f - 0.5f * cover;
    }
}
struct RtLook {
    float3 added;  // the stand-in mirrors of the clear faces passed, each by the tint before it
    float3 tint;   // what the clear faces passed let through
    float3 shown;  // where it ended on the sky (a dome item met, the dome along it, or g_sky): that light
    bool hit;      // it ended on `h`, to be shaded
    bool met;      // the solid walk met something (a dome item, a face, the hit)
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
    uint shell = 0u;
    float3 shell_light = float3(0.0f, 0.0f, 0.0f), shell_passes = float3(1.0f, 1.0f, 1.0f);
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
            met = rt_closest(origin, dir, leg_reach, dome ? kMaskSky : kMaskSolid | kMaskCutout | kMaskGlow, item, triangle_, where_, t);
        }
        const bool in_water = g_look_under && !watered && !dome;
        if (!resumed && g_look_shells && !dome && !in_water) {
            shells = rt_look_shells_met(origin, dir, 0.0f, met ? t : leg_reach);
            shell = 0u;
            shell_light = float3(0.0f, 0.0f, 0.0f);
            shell_passes = float3(1.0f, 1.0f, 1.0f);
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
        uint w_item = 0u, w_triangle = 0u;
        float2 w_where = float2(0.0f, 0.0f);
        float w_t = 0.0f;
        const bool water_ = !reading_shell && !dome && !watered && (in_water || (clear_faces != 0u && l.faces < clear_faces)) &&
                            rt_water_nearest(origin, dir, leg == 0u ? kWaterLayer : 0.0f, met ? t : leg_reach, w_item, w_triangle, w_where, w_t);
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
                    // the eye, and what is drawn about it), with no ray of its own.
                    l.shown = rt_sky_light(dir);
                    break;
                }
                dome = true;
                continue;
            }
            if (!met) {
                l.shown = rt_lin(g_sky.rgb);  // no dome on that line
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
            rt_look_shell_lay(h, shells.item[shell], dir, shell_light, shell_passes);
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
            l.shown = rt_dome_light(h);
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
            l.shown = rt_dome_light(h);
#endif
            break;
        }
        if (h.klass != kRtGlass || h.glows || h.glow_body || leg == clear_faces || g_look_no_glass) {
            l.hit = true;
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
            l.shown = rt_dome_light(h);
        } else {
            l.h = h;
        }
        l.pending = false;
    }
#endif
}
// What a looking ray shows at the end of its walk, `o` the hit's sky and bounce light.
float3 rt_look_shaded(RtLook l, uint options, float3 o, inout uint seed) {
    rt_look_read(l);
    float3 end = l.shown;
    if (l.hit) {
        end = rt_hit_radiance(l.h, options, o, seed);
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

// A clear body's index against the medium the light reaches it through: water's (kRtWaterIor) where the eye is under
// water (g_more.z bit 12) or where the body is air (an index under kRtAirMost: an air bubble, only ever met in water),
// air's else. Under 1 (air in water) light from outside turns back whole past the critical angle (asin of it, 48.6
// degrees for an air bubble): its rim a bright mirror, its middle clear.
static const float kRtWaterIor = 1.333f, kRtAirMost = 1.05f;
float rt_ior_seen(float ior) {
    return (g_more.z & 4096u) != 0u || ior < kRtAirMost ? ior / kRtWaterIor : ior;
}

// Fresnel's share reflected at a face of relative index `eta` met at cosine `c` (Schlick's, at the wider of the two
// angles): 1 past the critical angle where eta is under 1.
float rt_fresnel_seen(float eta, float c) {
    c = saturate(c);
    if (eta < 1.0f) {
        const float s2 = (1.0f - c * c) / (eta * eta);
        if (s2 >= 1.0f) {
            return 1.0f;
        }
        c = sqrt(1.0f - s2);
    }
    const float r = (eta - 1.0f) / (eta + 1.0f);
    const float g = 1.0f - c;
    return r * r + (1.0f - r * r) * g * g * g * g * g;
}
