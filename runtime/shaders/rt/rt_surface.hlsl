// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The surface pass: what every later pass of the frame needs to know of a pixel's surface, worked out once from the
// visibility buffer and written to the surface images (rt_common.hlsli): its distance and object, its smooth and geometric
// normals, where its point was in the frame before, how far the smooth surface lies over the facets, its material and its
// colour. Run once for the opaque surfaces and once (g_pass.x 1) for the nearest blended surface a pixel.
//
// The visibility buffer names the triangle the raster drew, and the pixel's place on it is worked out, not found again:
// the eye's ray met with that triangle's plane (pbr/exact_hit.hlsli, vis_resolve.hlsl's hit), with the weights, the distance and the coordinates' change
// a pixel right and down all in closed form. No neighbour's depth is read, no ray is traced for it, and no slack is given.
//
// A material is its cooked 64-byte record (rt_shade.hlsli rt_material, four loads) and its maps at the pixel
// (rt_paint_at, over the pixel's own ellipse on the map), the same reader a ray's hit goes through, at the place its
// height map puts the look where it has one (pbr/surface_height.hlsli). Nothing here runs a program of the game's, and
// nothing branches on which material it is. The opaque layer's surfaces take the frame's decals (the game's footprints:
// pbr/surface_decal_core.hlsli, g_stage.xy) here, before any pass lights them.
//
// Two builds. NEBULA_RT_SURFACE_CLEAR 0 is the opaque layer's, with no wave in it: water is the clear layer's however the game draws
// it. 1 (rt_surface_clear.hlsl) is the clear layer's, and the opaque layer's too where the clear layer is off.
#ifndef NEBULA_RT_SURFACE_CLEAR
#define NEBULA_RT_SURFACE_CLEAR 0
#endif
#define NEBULA_RT_FALLS 1  // the stage's falls at t8 (rt_waves.hlsli fall_place)
#include "rt_shade.hlsli"
#include "rt_clear_tiles.hlsli"
#include "../pbr/exact_hit.hlsli"
#include "../pbr/surface_height.hlsli"
#include "../pbr/surface_decal_core.hlsli"

RT_FORMAT(rgba16f) RWTexture2D<float4> g_guide : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_normals : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_motion : register(u2);
RT_FORMAT(rgba8) RWTexture2D<float4> g_material : register(u3);
RT_FORMAT(rgba8) RWTexture2D<float4> g_base : register(u4);
// The second layer's item at the pixel, from 1 (0: none), as its low ten bits and the rest, each exact in a half: the
// blended draws own this layer's light where it is theirs (program.hlsli traced_mirror_own). Bound on that layer only.
RT_FORMAT(rg16f) RWTexture2D<float2> g_layer_item : register(u5);
// The second layer's smooth normal whole (octahedral: rt_walk.h Shape2), which the guide carries packed to 1.5 degree
// steps. Bound on that layer only.
RT_FORMAT(rg16f) RWTexture2D<float2> g_shape : register(u6);
// The opaque layer's groups of 8 x 8 pixels that show a surface, this frame's number each (rt_surface_groups.hlsli). Bound on that layer only.
RT_FORMAT(r32ui) RWTexture2D<uint> g_surface_groups : register(u7);

// The most reads along a pixel's footprint on a map (rt_shade.hlsli rt_map): a floor seen at a grazing look keeps its detail.
static const uint kSurfaceTaps = 8u;

// The clear layer's guide and material, bound to the opaque layer's pass where that layer is drawn this frame and nothing else asks for
// the surface under it (g_pass.y 1: rt_walk.cpp).
Texture2D<float4> g_clear_guide : register(t9);
Texture2D<float4> g_clear_material : register(t10);
// Ground this far under water (units along the water's normal, and this many of the shore's slacks along the look) is hidden by the
// water's own picture whole: rt_transmit.hlsl sees the bed through the surface and lights it there, its share 1 (kShoreEdge of one
// slack about the meeting alone is less). So the opaque layer names no surface on such a pixel, and no pass lights the bed a second
// time for a picture the water then covers. The margin keeps a band of lit ground along every shore: where the sheet rises and
// falls, a pixel it uncovers has been lit for frames.
static const float kHiddenUnder = 40.0f, kHiddenSlacks = 4.0f;
bool hidden_by_water(int2 pixel) {
    const float4 over = g_clear_guide.Load(int3(pixel, 0));
    const uint class_ = uint(g_clear_material.Load(int3(pixel, 0)).b * 255.0f + 0.5f) & 15u;
    const float3 drawn = place_at(pixel);
    if (over.a == 0.0f || class_ != kClassWater || dot(drawn, drawn) == 0.0f) {
        return false;
    }
    const float3 surface = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * over.r;
    const float under = abs(dot(drawn - surface, rt_unpack_normal(over.a)));
    return -drawn.z - over.r > kHiddenSlacks * max(kClearSlack * -drawn.z, 1.0f) && under > kHiddenUnder;
}

// Where the point was in the frame before's eye space: the same point of the triangle, its corners by that frame's rows.
float3 surface_before(RtCorners c, float3 weight, uint first_row) {
    float3 before = float3(0.0f, 0.0f, 0.0f);
    [loop] for (uint k = 0u; k < 3u; ++k) {
        const uint row = mesh_at(8u) + first_row * 16u + c.matrix_[k] * 96u;
        const float4 p = float4(c.own[k], 1.0f);
        before += float3(dot(asfloat(RT_WIDE(g_rows, row)), p), dot(asfloat(RT_WIDE(g_rows, row + 16u)), p), dot(asfloat(RT_WIDE(g_rows, row + 32u)), p)) *
                  (k == 0u ? weight.x : k == 1u ? weight.y : weight.z);
    }
    return before;
}

#if NEBULA_RT_SURFACE_CLEAR
// ---- Water's shape. Its waves are its normal: the light, the mirror and the way through it come of them.
// Where the shore's probe starts over the surface (the water's own sheets are not in its mask): a bed just under the
// surface, or sand standing out of it, is in front of it.
static const float kShoreLift = 2.0f;
// The body's depth (the same probe, further): over a bed nearer than kLagoonDepth under the surface the body keeps its own
// calm (a lagoon, a spring, a pool); from there to kOpenDepth, or with no bed under it at all, its waves come up to the
// open sea's (the stage's calm), so a lagoon and the sea it opens on meet with one sea's waves.
static const float kLagoonDepth = 400.0f, kOpenDepth = 1600.0f;
// The most a grazing look stretches a pixel's footprint on water along the look (1 / cos, 89.1 degrees): past it the
// stretch is the ray's own spread over the waves' slopes, which the footprint's variance (Toksvig) already holds.
static const float kWaterStretch = 64.0f;

// How far the nearest solid thing stands along a ray, or -1 (its own query: the solid ground alone, every triangle whole).
// `level`: how level it lies to a face across the ray, where it stands within kPoolFilmNone (painted_pool); 0 further off.
float water_bed(float3 from, float3 dir, float reach, out float level) {
    level = 0.0f;
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = dir;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_OPAQUE, kMaskSolid, ray);
    query.Proceed();
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return -1.0f;
    }
    [branch] if (query.CommittedRayT() < kPoolFilmNone + kShoreLift) {
        RtHit h;
        rt_hit_read_shape(rt_hit_item(query.CommittedInstanceID()), query.CommittedPrimitiveIndex(), query.CommittedTriangleBarycentrics(),
                          query.CommittedRayT(), from, dir, h);
        level = abs(dot(h.ng, dir));
    }
    return query.CommittedRayT();
}

// What the waves give rt_clear.hlsl besides their normal, in the two channels of the clear layer's material that water leaves
// empty: g the sun's way through a raised crest, a the white water on the surface. A crest starts to let the light through
// kCrestSssStart units over the still surface, whole kCrestSssSpan higher; a trough and a still pool never do.
static const float kCrestSssStart = 1.0f, kCrestSssSpan = 14.0f;
float2 water_own(SeaMeta m, float kept, float foam) {
    const float crest = saturate((m.crest_height - kCrestSssStart) / kCrestSssSpan) * kept * saturate(m.waves_scale * 1.4f);
    return float2(crest, foam);
}
// White water: the open sea's steepest crests, broken into lace, and the swash along a shore. Its patterns drift along a slow
// circle, and its pulse and its circle both close in g_stage.z's hour, so neither jumps where that starts over.
static const float kShoreFoamDepth = 28.0f;                        // units of water over the bed where the swash foams
static const float kShorePulseTime = 7.2f;                         // seconds a lap: 500 to the hour
static const float kFoamDriftTime = 240.0f, kFoamDrift = 160.0f;   // seconds round, units out: 4 units a second
// Two octaves of noise about `at`, `cell` units a cell, 0 to 1; its mean where a pixel (`pixel` units) spans the cells.
float foam_noise(float2 at, float cell, float pixel) {
    const float n = 0.62f * sea_noise(at / cell) + 0.38f * sea_noise(at * (2.71f / cell) + float2(43.0f, 19.0f));
    return lerp(0.5f, n, saturate(1.6f - 1.2f * pixel / cell));
}
// How far `p` lies from the walls between the cells of a net, one cell to the unit, a point thrown at random in each.
float foam_net(float2 p) {
    const int2 cell = int2(floor(p));
    float nearest = 9.0f, next = 9.0f;
    [unroll] for (int k = 0; k < 9; ++k) {
        const int2 c = cell + int2(k % 3 - 1, k / 3 - 1);
        uint h = uint(c.x) * 0x8DA6B343u ^ uint(c.y) * 0xD8163841u;
        h ^= h >> 15u;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12u;
        const float2 at = float2(c) + float2(float(h & 0xFFFFu), float(h >> 16u)) / 65536.0f;
        const float d = length(at - p);
        next = min(next, max(nearest, d));
        nearest = min(nearest, d);
    }
    return next - nearest;
}
// Foam as it lies: a sheet with holes that opens to a net of threads as it thins (`cover`, 1 to 0), a finer net in the
// holes while there is enough of it, bubbles along the edges; where a pixel (`pixel` units) spans the net, its cover evenly.
// Thin foam is a film of bubbles the water shows through, kFoamThin of a thick one's white: laid whole, crests wore grey flakes. The thinnest is none:
// a wave that has only begun to break left lone white threads, flakes all over a bay and a ball of water.
static const float kFoamThin = 0.4f;
static const float kFoamCell = 22.0f;
float foam_lace(float2 at, float cover, float pixel) {
    const float2 p = at / kFoamCell;
    const float2 drawn = float2(sea_noise(1.3f * p + float2(7.3f, -3.1f)), sea_noise(1.3f * p + float2(-11.9f, 5.7f))) - 0.5f;
    const float2 finer = 2.7f * float2(0.6f * p.x - 0.8f * p.y, 0.6f * p.y + 0.8f * p.x) + 1.1f * float2(drawn.y, -drawn.x) + float2(17.0f, 5.0f);
    const float bubbles = sea_noise(at / 1.7f);
    const float wall = 0.75f * cover * (0.45f + 1.1f * sea_noise(0.6f * p + float2(31.0f, -8.0f)));
    const float2 off = float2(foam_net(p + 0.9f * drawn), foam_net(finer)) + float2(0.10f, 0.14f) * (bubbles - 0.5f);
    const float2 net = 1.0f - smoothstep(0.35f * wall, wall + 0.05f, off);
    const float white = max(net.x, 0.75f * net.y * smoothstep(0.12f, 0.5f, cover)) * smoothstep(0.10f, 0.45f, cover) * lerp(kFoamThin, 1.0f, smoothstep(0.10f, 0.60f, cover)) *
                        (0.75f + 0.25f * bubbles);
    return lerp(0.8f * cover, white, saturate(1.5f - 5.0f * pixel / kFoamCell));
}
// A place on the plane of the world's three that the surface lies nearest.
float2 water_plane(float3 at, float3 n) {
    const float3 a = abs(n);
    return a.y >= a.x && a.y >= a.z ? at.xz : a.x >= a.z ? at.zy : at.xy;
}
// `at` the place on the surface's plane, `pixel` a pixel's width there.
float water_foam(SeaMeta m, float2 at, float pixel) {
    const float turn = 2.0f * kWaterPi * frac(g_stage.z / kFoamDriftTime);
    const float2 on = at + kFoamDrift * float2(cos(turn), sin(turn));
    // The crests': more of it the farther the crest has drawn together.
    float cover = jacobian_foam(m.jacobian) * smoothstep(0.55f, 0.90f, m.waves_scale);
    // The shore's: laps that run in over the last of the depth, each place in its own time, thinned to nothing seaward.
    // None on a spring or a fountain (0.25): the whole of its basin is no deeper than a shore, and nothing breaks there.
    if (m.depth >= 0.0f && m.depth < kShoreFoamDepth) {
        const float near_ = 1.0f - m.depth / kShoreFoamDepth;
        const float own = foam_noise(at, 310.0f, pixel);
        const float lap = 0.55f + 0.45f * sin(2.0f * kWaterPi * (frac(g_stage.z / kShorePulseTime) + 2.0f * own) + 0.12f * m.depth);
        const float swash = near_ * near_ * lap + near_ * saturate(40.0f * abs(m.ripple_curv));
        cover = max(cover, saturate(swash) * smoothstep(0.30f, 0.45f, m.waves_scale));
    }
    [branch] if (cover > 0.0f) {
        cover = foam_lace(on, cover, pixel);
    }
    return cover;
}

// The pixel's normal on water (`falls`: a sheet of falling water, WaterFoam) and the slope variance its footprint took
// away; `own` its light and white water (water_own). One sea across every body of water: the field is in the world's space (rt_wave_world). A sheet that lies level (a
// splash's foot) has no way down it and stays smooth.
float3 water_normal(float3 place, float3 smooth_, uint word15, bool falls, out float variance, out float2 own) {
    // The pixel's footprint on the surface: `across` wide, stretched along the look by 1 / cos to kWaterStretch times.
    // The sea's waves take it as it lies (rt_sea.hlsli sea_slopes_seen); a fall's ribs by its longer axis. By the stretch alone, a
    // hundred times at grazing and taken every way, every wave of the far sea fell under the filter at once: flat water past
    // a ring about the eye.
    const float3 eye_way = normalize(place);
    const float across = -place.z * abs(g_ray.x);
    const float stretch = 1.0f / max(abs(dot(smooth_, eye_way)), 1.0f / kWaterStretch);
    const float3 at_world = rt_wave_world(place), n_world = rt_world_dir(smooth_);
    const float pixel = across * stretch;
    float3 gradient;
    float kept;
    own = float2(0.0f, 0.0f);
    g_sea_smooth = !falls;
    [branch] if (falls) {
        const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : rt_eye_dir(float3(0.0f, 1.0f, 0.0f));
        const float3 way = smooth_ * dot(up, smooth_) - up;
        const float along = length(way);
        gradient = fall_field(at_world, n_world, pixel, variance);
        kept = smoothstep(0.2f, 0.5f, along);
    } else {
        // Its bed under it; sand standing over the point (a sheet that runs on under the shore's edge) is the shore.
        float level, unused;
        const float met = water_bed(place + smooth_ * kShoreLift, -smooth_, kOpenDepth + kShoreLift, level) - kShoreLift;
        const float over = water_bed(rt_start(place, smooth_, smooth_), smooth_, max(0.005f * length(place), 1.0f) + kShoreLift, unused);
        const float bed = lerp(met, max(met, kPoolFloor), painted_pool(0u, level, met));
        const bool none = bed < -kShoreLift - 0.5f;
        const float open_sea = none ? 1.0f : smoothstep(kLagoonDepth, kOpenDepth, bed);
        const float3 look_world = rt_world_dir(eye_way);
        SeaWater water = sea_water(0u, word15, none ? kDeepDepth : max(bed, 0.0f));
        water.waves = lerp(water.waves, g_water.x > 0.0f ? g_water.x : 1.0f, open_sea);
        SeaMeta meta;
        gradient = sea_rise(water, at_world, n_world, look_world - n_world * dot(look_world, n_world), -place.z * sea_drawn_angle(), stretch, variance, meta);
        // The waves die down where the bed is near under the surface: the water laps onto a beach and does not break over it.
        kept = over >= 0.0f ? 0.0f : none ? 1.0f : sea_kept(water.waves, bed);
        own = water_own(meta, kept, over >= 0.0f ? 0.0f : water_foam(meta, water_plane(at_world, n_world), pixel));
    }
    variance *= kept * kept;
    return water_tilted(smooth_, gradient * kept);
}

// The same for a pixel on a body's traced rings (`ring`: rt_item_ring), whose own words say how its mesh was raised: the swell, the
// waves and the ripples, as one normal off the still surface. `body_` the surface without the waves too short to turn it as
// a whole (kRingBody units across): the filters' guide and the side a ray leaves by; never turned from the eye.
static const float kRingBody = 24.0f;
static const float kRailWhite = 0.55f;  // how much of a ring's drawing together counts for its white water
float3 ring_toward(float3 n, float3 view) {
    const float facing = dot(n, view);
    return facing >= 0.02f ? n : normalize(n + view * (0.02f - facing));
}
float3 ring_normal(float3 place, uint ring, uint word15, out float3 body_, out float variance, out float2 own) {
    const float3 eye_way = normalize(place);
    const float3 still = ring_still(ring, place);
    const float3 at_world = rt_wave_world(place), n_world = rt_world_dir(still);
    const float across = -place.z * abs(g_ray.x);
    const float stretch = 1.0f / max(abs(dot(still, eye_way)), 1.0f / kWaterStretch);
    const float3 look_world = rt_world_dir(eye_way);
    const SeaWater water = sea_water(ring, word15, kDeepDepth);
    const float3 swell = sea_swell(water, ring, at_world);
    float3 whole;
    SeaMeta meta;
    const float drawn = -place.z * sea_drawn_angle();
    g_sea_smooth = true;
    const float3 rise = sea_rise_pair(water, at_world, n_world, look_world - n_world * dot(look_world, n_world), drawn, stretch,
                                      max(drawn, kRingBody), whole, variance, meta);
    // A ring of water is a sheltered course, not an open sea: its crests whiten a little at their sharpest alone.
    if (sea_on_rail(ring)) {
        meta.jacobian = lerp(1.0f, meta.jacobian, kRailWhite);
    }
    own = water_own(meta, 1.0f, water_foam(meta, water_plane(at_world, n_world), across * stretch));
    const float3 turned = water_tilted(still, swell + whole);
    // Seen from under the surface both look down at the eye.
    const float side = dot(turned, eye_way) > 0.0f && dot(still, eye_way) > 0.0f ? -1.0f : 1.0f;
    body_ = ring_toward(side * turned, -eye_way);
    return side * water_tilted(still, swell + rise);
}

#endif

// ---- The pixel.
struct SurfacePixel {
    float4 guide, normals, motion, material, base;
    float2 shape;  // the smooth normal, octahedral (g_shape)
};
// A distance as the guide's half float holds it. Past the most a half float has, Direct3D stops at the most and Metal goes to infinity, which the guide keeps as
// 0 (rt_finite): a glass cage far off stood at the eye, before everything drawn, and was a dark dot in the picture on the Mac.
float surface_kept(float away) {
    return f16tof32(f32tof16(min(away, kHalfMost)));
}
SurfacePixel surface_none() {
    SurfacePixel p;
    p.guide = float4(0.0f, 0.0f, 0.0f, 0.0f);
    p.normals = p.guide;
    p.motion = p.guide;
    p.material = p.guide;
    p.base = p.guide;
    p.shape = float2(0.0f, 0.0f);
    return p;
}

// A surface whose own light where its art is white is at least this (the scene's light: what a white wall shows under the sun)
// is seen by that light; any dimmer glow is added over its lit face. By the material and not the texel: a lamp's dark frame in
// the same picture was lit rock beside a painted pane. (A record holds white itself to within a hundredth.)
static const float kShowsItself = 0.99f;

// Whether a surface shows itself (rt_apply.hlsl keeps the game's picture of it and adds no light): an emissive class, an
// emission past kShowsItself, a painted material whose light is painted into its art and never de-baked (item word 15,
// kLookShowsItself: rt_record.h, set where the record has no HIT2_PAINTED_LIT), or a draw of the sky's dome (item flag
// kItemSky: the game's Sky, Air and astro dome draws, rt_glue.cpp), which the eye sees as the game draws it and rays see
// through the sky's own mask. The dome's draws are in the visibility buffer as any draw is; the title screen's sky
// (FileSelectSky, CometNearOrbitSky) holds a far Earth (EarthFar_v) whose vertex colours are de-baked, so as ground it was
// lit by the traced sun and read from its first map alone, where the game sums a land map, a dark blue to cyan sea by a
// second map and clouds by a third: a grey to black faceted shell under the logo on every GPU.
bool rt_shows_itself(uint class_, float shines, uint look_index, uint item_flags) {
    return shines >= kShowsItself || class_ == kClassEmissive || (look_index & kLookShowsItself) != 0u || (item_flags & kItemSky) != 0u;
}
// The class a pixel is shaded as: one that shows itself is emissive, but for a painted one under a clear coat (its
// optics' shine, item word 23 bits 16-23: rt_materials.tsv), a gloss pixel that shows itself with the coat's mirror laid
// over it (rt_apply.hlsl); any other painted or emissive one is a de-baked surface, lit as gloss.
uint rt_surface_class(uint class_, bool shows_itself, uint shine) {
    if (shows_itself) {
        return class_ == kClassPainted && shine != 0u ? kClassGloss : kClassEmissive;
    }
    return class_ == kClassPainted || class_ == kClassEmissive ? kClassGloss : class_;
}

SurfacePixel surface_pixel(int2 pixel, uint item, uint triangle_, float depth, bool second) {
    SurfacePixel p = surface_none();
    const float2 centre = float2(pixel) + 0.5f;
    const float3 ray = rt_eye_ray(g_ray, centre);
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    const uint4 w0 = RT_WIDE(g_items, at);
    const uint4 w1 = RT_WIDE(g_items, at + 16u), w2 = RT_WIDE(g_items, at + 32u), w3 = RT_WIDE(g_items, at + 48u);
    if ((w0.y & kItemSurface) != 0u && w0.z < kMeshNone && triangle_ != kItemNoTriangle) {
        // The exact hit: where the eye's ray meets the named triangle, and how its coordinates change from pixel to pixel.
        const RtCorners c = rt_corners(w0, w1, w2.z, g_items.Load(at + 76u), g_items.Load(at + 88u), triangle_);
        const PbrExactHit hit = pbr_exact_hit(c.place[0], c.place[1], c.place[2], c.uv[0], c.uv[1], c.uv[2], ray,
                                              float3(g_ray.x, 0.0f, 0.0f), float3(0.0f, g_ray.z, 0.0f));
        const float3 weight = hit.weight;
        // The clear layer has no depth: its place is the distance the guide holds, a half float's, so that is the one used.
        const float away = second ? surface_kept(hit.t) : hit.t;
        const float3 place = ray * away;
        const RtMaterial m = rt_material(at, w0, w2, w3);
        const float3 view = -normalize(ray);
        RtFace f = rt_face(c, weight, view, m.grey);
        const float3 facet = f.ng;
        const float3 before = surface_before(c, weight, w3.y);
        // How far the surface lies over the place every later pass takes for it (rt_common.hlsli rt_surface), along the
        // facet's normal: the opaque layer's smooth surface over the depth's place, the clear layer's facet over the
        // guide's. A half float holds it to 1/2048: rounded up by that.
        const float3 known = ray * (second ? away : -rt_eye_z(g_depth, depth));
        const float lift_exact = dot(ray * hit.t - known, facet) + (second ? 0.0f : rt_lift(c, weight, place, facet));
        const float lift = lift_exact + abs(lift_exact) * (1.0f / 1024.0f);

        // Its maps' place: the mesh's coordinate as the draw moves it, then where the look meets its height map.
        float4 steps = float4(hit.duv_dx, hit.duv_dy);
        const float4 own_steps = steps;
        float2 uv = rt_moved(at, f.uv, steps);
        const float3 smooth_ = f.ns;
        float relief_shade = 1.0f;
        [branch] if ((m.height & kPbrNoHeight) != kPbrNoHeight) {
            // How far over the maps a unit toward the eye and a unit toward the sun goes: the coordinate's gradient over the
            // facet, which is dual to its two ways along it.
            const float g00 = dot(f.along_u, f.along_u), g01 = dot(f.along_u, f.along_v), g11 = dot(f.along_v, f.along_v);
            const float gram = g00 * g11 - g01 * g01;
            const float over = gram > 1e-24f * max(g00 * g11, 1e-30f) ? 1.0f / max(gram, 1e-38f) : 0.0f;
            const float3 up_u = (f.along_u * g11 - f.along_v * g01) * over, up_v = (f.along_v * g00 - f.along_u * g01) * over;
            const float3 sun_way = rt_sun_about(f.ns);
            float4 ways = float4(dot(view, up_u), dot(view, up_v), dot(sun_way, up_u), dot(sun_way, up_v));
            rt_moved(at, f.uv, ways);
            const PbrHeight raised = pbr_height(m.height, m.maps.x, pbr_texture_index(m.maps.z) == kPbrNoTexture, uv, steps, hit.dpdx, hit.dpdy,
                                                ways.xy, ways.zw, facet, f.ns, view, sun_way, away, abs(g_ray.x));
            uv = raised.uv;
            f.ns = raised.normal;
            relief_shade = raised.shade;
        }
        // A thick liquid's relief is its own picture, under a slow swell (rt_thick.hlsli).
        const bool thick = rt_is_thick(m);
        ThickLook liquid;
        [branch] if (thick) {
            liquid = rt_thick_seen(at, m, f, uv, steps, place, view, away * abs(g_ray.x), true);
            uv = liquid.uv;
            f.ns = liquid.normal;
            relief_shade = liquid.shade;
        }
        RtPaint paint = rt_paint_at(at, m, f, uv, steps, own_steps, kSurfaceTaps);
        [branch] if (thick) {
            if (rt_is_lava(m)) {
                rt_paint_lava(m, liquid, steps, kSurfaceTaps, paint);
                relief_shade *= kLavaSun;
            } else {
                const ThickPaint own = thick_paint(m.height, liquid, paint.colour, paint.rough);
                paint.colour = own.colour;
                paint.rough = rt_rough_with(own.rough, liquid.slope_lost);
                paint.metal = max(paint.metal, own.gold);
            }
        }
        // Ice (rt_ice.hlsli): drawn solid, its picture under its skin; looked through, its skin alone, and the light in its facets.
        const bool skin = second && (w2.w & 255u) == kClassGlass && rt_is_ice_skin(at);
        float within = -1.0f;
        [branch] if (rt_is_ice(m) && !skin) {
            rt_paint_ice(at, m, f, uv, steps, view, kSurfaceTaps, paint);
        }
#if NEBULA_RT_SURFACE_CLEAR
        [branch] if (skin) {
            within = rt_paint_ice_skin(at, m, f, uv, steps, view, kSurfaceTaps, paint);
        }
#endif

        // Where the point was: both layers, each by its own surfaces.
        const float away_before = before.z < -1.0f ? -before.z : 0.0f;
        const float2 was = float2((before.x / max(away_before, 1.0f) - g_ray_before.y) / g_ray_before.x,
                                  (before.y / max(away_before, 1.0f) - g_ray_before.w) / g_ray_before.z);
        p.motion = float4(away_before > 0.0f ? was - centre : float2(0.0f, 0.0f), away_before, lift);
        p.guide = float4(away, float(w0.x & 1023u), float(w0.x >> 10u), rt_pack_normal(smooth_));
        p.shape = rt_oct(smooth_);

        // Water and falling water shade by their waves; the guide keeps the smooth normal for the filters. Its roughness
        // is the slope the footprint's filter took from the waves (Toksvig), 0 where it took none.
        uint class_ = w2.w & 255u;
        const bool falls = class_ == kClassWaterFoam && second;
        float3 shading = dot(paint.ns, ray) < 0.0f ? paint.ns : f.ns;
        float rough = paint.rough;
#if NEBULA_RT_SURFACE_CLEAR
        float2 waves_own = float2(0.0f, 0.0f);
        if (class_ == kClassWater || falls) {
            float variance;
            shading = water_normal(place, f.ns, w3.w, falls, variance, waves_own);
            const float own = falls ? fall_sheet_roughness(fall_water_at(rt_wave_world(place), rt_world_dir(f.ns), -place.z * abs(g_ray.x), saturate(-dot(f.ns, normalize(place))))) : 0.0f;
            rough = sqrt(sqrt(saturate(own * own * own * own + variance)));
        }
#endif
        // The decals pressed into the opaque ground: its colour, its roughness and its normal, before any light.
        float3 colour = m.gold && !second ? rt_coin_look(m, shading, normalize(-ray), f.vertex).takes : paint.colour;
        const uint decals = min(asuint(g_stage.y), kPbrDecalsMost);
        [branch] if (!second && decals != 0u && class_ != kClassWater) {
            PbrDecalSurface s;
            s.albedo = colour;
            s.roughness = rough;
            s.n = shading;
            const float3 hit_at = ray * hit.t;
            [loop] for (uint k = 0u; k < decals; ++k) {
                const uint d_at = asuint(g_stage.x) + k * kPbrDecalBytes;
                PbrDecal d;
                d.to_box[0] = asfloat(RT_WIDE(g_items, d_at));
                d.to_box[1] = asfloat(RT_WIDE(g_items, d_at + 16u));
                d.to_box[2] = asfloat(RT_WIDE(g_items, d_at + 32u));
                d.look = asfloat(RT_WIDE(g_items, d_at + 48u));
                s = pbr_decal_apply(d, hit_at, s);
            }
            colour = s.albedo;
            rough = s.roughness;
            shading = s.n;
        }
        p.normals = float4(rt_oct(shading), rt_oct(facet));

        // Every class but a light's takes light and mirrors at its own roughness; a surface the game drew with its light in
        // its art is a plain one, its art de-lit by the cook.
        // Lava is a lit crust with its own light over it (rt_apply.hlsl own_light), however bright: never the game's picture,
        // nor where it is a sky's (Melty Molten's two suns, whose smaller levels the game paints flat yellow).
        const bool lava = thick && rt_is_lava(m);
        class_ = lava ? kClassGloss : class_;
        // Nor is a gold with a light of its own, however bright: a mirror with that light over it (rt_coin_look).
        // Nor is a lamp that is switched off: dark glass and metal in the room's light, and no picture of it lit.
        const bool off = m.lit < kItemOffGlow;
        const float shines = lava || m.gold || off || rt_lit_by_place(m) ? 0.0f : max(m.s.emission.r, max(m.s.emission.g, m.s.emission.b));
        const bool glows = shines >= kShowsItself || (class_ == kClassEmissive && !off);
        const bool sky = (w0.y & kItemSky) != 0u;
        const bool star = !sky && !second && rt_star(at);  // in every stage's light: the Grand Star's own light is in its painted shine
        const bool shows_itself = star || (!lava && !off && rt_shows_itself(class_, shines, w3.w, w0.y));
        // The dome and a hot body (a sun, burning all over) take no coat; a star is under one always.
        const uint shine = sky || (w0.y & kRtItemHot) != 0u ? 0u : star ? 1u : g_items.Load(at + 92u) >> 16u & 255u;
        class_ = rt_surface_class(star ? kClassPainted : class_, shows_itself, shine);
        rough = star ? kRtStarCoat : rough;
        // The paint it wears (rt_shade.hlsli), on its colour and its shine before any light; one that shows itself is the game's picture,
        // which has it on.
        [branch] if ((g_more.z & kRtHasPaint) != 0u && !second && !shows_itself) {
            const float along = length(ray);
            float3 painted = rt_enc(colour);
            rt_painted_on(rt_paint_layers(float3(0.0f, 0.0f, 0.0f), ray / along, hit.t * along, abs(g_ray.x) / along), painted, rough, paint.metal);
            colour = rt_lin(painted);
        }
        const uint flags = ((w0.y & kItemLit) != 0u ? kSurfaceLit : 0u) | (shows_itself ? kSurfaceEmissive : 0u) |
                           (rt_item_thin(at, w0.y) ? kSurfaceTwoSided : 0u);
        // a: the share of the sun its own relief keeps from it (a height map's horizon: 0 for a surface with none).
        p.material = float4(rough, paint.metal, float((class_ & 15u) | flags) / 255.0f, 1.0f - relief_shade);
#if NEBULA_RT_SURFACE_CLEAR
        if (second && class_ == kClassWater) {
            p.material.ga = waves_own;  // the crest's light and the white water (rt_clear.hlsl)
        }
        if (within >= 0.0f) {
            p.material.a = within;  // whether ice has facets, and what they turn back (rt_clear.hlsl)
        }
#endif
        // a: the opaque layer's 1; the clear layer's that its colour is the mesh's own, or for a sheet of falling water the
        // share of it that is white water (rt_clear.hlsl rt_fall_cover).
        // A water record with a body is a sheet of white over still water (rt_common.hlsli rt_froth_cover): its share by the
        // alpha the game blends it by.
        const float froth = second && class_ == kClassWater ? rt_optics(at).body : 0.0f;
        const float sheet = falls || froth > 0.0f ? kRtLayerPaint + (1.0f - kRtLayerPaint) * saturate(paint.alpha * f.vertex_alpha * (falls ? 1.0f : froth)) : kRtLayerOwn;
        const float own_colour = second ? sheet : 1.0f;
        p.base = float4(rt_enc(glows ? saturate(paint.emission / max(shines, 1.0f)) : colour), own_colour);
        [branch] if ((g_more.z & kRtPassCounts) != 0u) {
            rt_count_sum(51u, second ? 1u : 0u);
        }
    }
    return p;
}

#if NEBULA_RT_SURFACE_CLEAR
// A pixel of the clear layer whose word names a body's traced rings (rt_primary_vis.hlsl, kVisRingHit): its place the
// eye's ray at the distance the word holds, its shape the sea's own there (ring_normal: the mesh's triangles are only where the
// ray met it). Its colour is the record's; it is lit, takes the sun and mirrors as water; its motion is the eye's alone (the
// sea stands in the world).
SurfacePixel surface_ring_pixel(int2 pixel, uint item, float t) {
    SurfacePixel p = surface_none();
    const float2 centre = float2(pixel) + 0.5f;
    const float3 ray = rt_eye_ray(g_ray, centre);
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    const uint4 w0 = RT_WIDE(g_items, at), w2 = RT_WIDE(g_items, at + 32u), w3 = RT_WIDE(g_items, at + 48u);
    const float away = surface_kept(t);  // the clear layer's place is the guide's distance, a half float's
    const float3 place = ray * away;
    const float3 view = -normalize(ray);
    float3 facet;
    float variance;
    float2 waves_own;
    // Where the ray met it whole: the guide's half float stands units off, far out, and its steps would show in the waves.
    const float3 shading = ring_normal(ray * t, rt_item_ring(at), w3.w, facet, variance, waves_own);
    // The later passes take its place from the word, whole (rt_common.hlsli rt_surface): over it by the floats' own steps.
    const float lift = t * (1.0f / 65536.0f) + 1.0f / 128.0f;

    const float4 b = float4(place, 1.0f);
    const float3 before = float3(dot(g_before[0], b), dot(g_before[1], b), dot(g_before[2], b));
    const float away_before = before.z < -1.0f ? -before.z : 0.0f;
    const float2 was = float2((before.x / max(away_before, 1.0f) - g_ray_before.y) / g_ray_before.x,
                              (before.y / max(away_before, 1.0f) - g_ray_before.w) / g_ray_before.z);
    p.motion = float4(away_before > 0.0f ? was - centre : float2(0.0f, 0.0f), away_before, lift);
    p.guide = float4(away, float(w0.x & 1023u), float(w0.x >> 10u), rt_pack_normal(facet));
    p.shape = rt_oct(facet);

    const RtMaterial m = rt_material(at, w0, w2, w3);
    p.normals = float4(rt_oct(shading), rt_oct(facet));
    const uint class_ = w2.w & 255u;
    const uint flags = ((w0.y & kItemLit) != 0u ? kSurfaceLit : 0u) | (rt_item_thin(at, w0.y) ? kSurfaceTwoSided : 0u);
    p.material = float4(sqrt(sqrt(saturate(variance))), waves_own.x, float((class_ & 15u) | flags) / 255.0f, waves_own.y);
    p.base = float4(rt_enc(saturate(m.s.albedo)), 0.0f);  // the record's colour alone (rt_common.hlsli kRtLayerOwn)
    [branch] if ((g_more.z & kRtPassCounts) != 0u) {
        rt_count_sum(51u, 1u);
    }
    return p;
}
#endif

[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 within : SV_GroupThreadID) {
#if NEBULA_RT_SURFACE_CLEAR
    const uint3 id = rt_second_layer() ? clear_tile_thread(kTilesAny, group.xy, within.xy, false) : thread;
#else
    const uint3 id = thread;
#endif
    uint width, height;
    g_guide.GetDimensions(width, height);
    if (id.x < width && id.y < height) {
        const int2 pixel = int2(id.xy);
        const uint2 named = g_item_map.Load(int3(pixel, 0));
#if NEBULA_RT_SURFACE_CLEAR
        const bool second = rt_second_layer();
#else
        const bool second = false;
#endif
        const float depth = g_depth_map.Load(int3(pixel, 0));
        if (second) {
            g_layer_item[id.xy] = rt_finite(float2(float(named.x & 1023u), float(named.x >> 10u)));
        }
        SurfacePixel p = surface_none();
#if NEBULA_RT_SURFACE_CLEAR
        const bool ring = second && named.x != 0u && named.y != kItemNoTriangle && (named.y & kVisRingHit) != 0u && in_viewport(float2(pixel) + 0.5f);
        if (ring) {
            p = surface_ring_pixel(pixel, named.x, asfloat(named.y & ~kVisRingHit));
        }
#else
        const bool ring = false;
#endif
        if (!ring && named.x != 0u && (second || !rt_far(g_depth, depth)) && in_viewport(float2(pixel) + 0.5f) &&
                   (second || g_pass.y == 0u || !hidden_by_water(pixel))) {
            p = surface_pixel(pixel, named.x, named.y, depth, second);
        }
        // On a frame of halves the side its look begins on goes with the surface (kSurfaceUnder), and with a pixel of none (rt_air.hlsli
        // rt_eye_side_column). The opaque layer's, seen through the sea, is the sea's; g_pass.w 1: the clear layer's surfaces are there to say it.
        [branch] if (rt_eye_halves() && (!second || p.guide.a != 0.0f)) {
            bool under;
            if (second) {
                under = rt_clear_under(pixel);
            } else {
                const float4 over = g_pass.w != 0u ? g_clear_guide.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
                const uint kind = over.a != 0.0f ? uint(g_clear_material.Load(int3(pixel, 0)).b * 255.0f + 0.5f) : 0u;
                under = (kind & 15u) == kClassWater ? (kind & kSurfaceUnder) != 0u : g_pass.w != 0u && over.a == 0.0f ? rt_empty_under(over) : rt_look_under(pixel);
            }
            p.material.b += under ? float(kSurfaceUnder) / 255.0f : 0.0f;
        }
        // (One of the clear layer that is empty has its guide from rt_primary_vis.hlsl: none, and the side of the sea it is on.)
        [branch] if (!second || named.x != 0u) {
            g_guide[id.xy] = rt_finite(p.guide);
        }
        g_normals[id.xy] = rt_finite(p.normals);
        if (second) {
            g_shape[id.xy] = rt_finite(p.shape);
        }
        [branch] if (!second && p.guide.a != 0.0f) {
            if (WaveIsFirstLane()) {  // (a wave's pixels are one group's: once is enough)
                g_surface_groups[id.xy / 8u] = g_more.y;
            }
        }
        g_motion[id.xy] = rt_finite(p.motion);
        g_material[id.xy] = saturate(rt_finite(p.material));
        g_base[id.xy] = saturate(rt_finite(p.base));
    }
}
