// SPDX-License-Identifier: GPL-3.0-only
// The surface pass: what every later pass of the frame needs to know of a pixel's surface, worked out once from the
// visibility buffer (the prepass's depth and item map) and written to the surface images (rt_common.hlsli): its
// distance and object, its smooth and geometric normals, where its point was in the frame before, how far the smooth
// surface lies over the facets, its material and its colour. Run once for the opaque surfaces and once (g_pass.x 1)
// for the nearest blended surface a pixel, whose place is where the pixel's eye ray meets its triangle.
//
// A material is its cooked 64-byte record (rt_shade.hlsli rt_material, four loads) and its maps at the pixel
// (rt_paint), the same reader a ray's hit goes through. Nothing here runs a program of the game's, and nothing branches
// on which material it is: the pass compiles to one straight line with a loop over the triangle's corners and one over
// the waves of water.
#include "rt_shade.hlsli"

RT_FORMAT(rgba16f) RWTexture2D<float4> g_guide : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_normals : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_motion : register(u2);
RT_FORMAT(rgba8) RWTexture2D<float4> g_material : register(u3);
RT_FORMAT(rgba8) RWTexture2D<float4> g_base : register(u4);
// The second layer's item at the pixel, from 1 (0: none), as its low ten bits and the rest, each exact in a half: the
// blended draws own this layer's light where it is theirs (program.hlsli traced_mirror_own). Bound on that layer only.
RT_FORMAT(rg16f) RWTexture2D<float2> g_layer_item : register(u5);

// The item map's triangle where the prepass could not name it (a Vulkan device without geometry shaders).
static const uint kItemNoTriangle = 0xFFFFFFFFu;

// The surface's own normal from the depth around the pixel: across and down, each from the neighbour nearer in depth, so
// an edge takes its own side.
float3 surface_step(float3 at, float3 less, float3 more) {
    const bool later = more.z != 0.0f && (less.z == 0.0f || abs(more.z - at.z) < abs(less.z - at.z));
    const float3 back = less.z != 0.0f ? at - less : float3(0.0f, 0.0f, 0.0f);
    return later ? more - at : back;
}
float3 surface_place(int2 pixel) {
    const float depth = g_depth_map.Load(int3(pixel, 0));
    const float3 at = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * -rt_eye_z(g_depth, depth);
    return rt_far(g_depth, depth) ? float3(0.0f, 0.0f, 0.0f) : at;
}
float3 surface_normal(int2 pixel, float3 at) {
    const float3 across = surface_step(at, surface_place(pixel + int2(-1, 0)), surface_place(pixel + int2(1, 0)));
    const float3 down = surface_step(at, surface_place(pixel + int2(0, -1)), surface_place(pixel + int2(0, 1)));
    // Pixels go right and down; the eye looks along -z: this cross faces the eye.
    return rt_safe_normalize(cross(down, across), float3(0.0f, 0.0f, 1.0f));
}

// The pixel's triangle of `item` (from 1) by one ray from the eye along its view ray: of that item's triangles the ray
// meets, the one nearest `away` (the depth; an alpha-cut part of the item may stand nearer and let the pixel through), or
// the nearest where `away` < 0 (no depth of the layer's). kItemNoTriangle where it meets none.
uint triangle_by_ray(uint item, float2 centre, float away) {
    RayDesc ray;
    ray.Origin = float3(0.0f, 0.0f, 0.0f);
    ray.Direction = rt_eye_ray(g_ray, centre);  // z -1: the ray's t is the distance along -z, as `away`
    ray.TMin = 0.0f;
    ray.TMax = away > 0.0f ? away * 1.01f + 1.0f : 1.0e30f;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskDraws, ray);
    uint found = kItemNoTriangle;
    float best = 1.0e30f;
    while (query.Proceed()) {
        const float t = query.CandidateTriangleRayT();
        const float off = away > 0.0f ? abs(t - away) : t;
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && rt_hit_item(query.CandidateInstanceID()) == item - 1u && off < best) {
            best = off;
            found = query.CandidatePrimitiveIndex();
        }
    }
    return found;
}

// A point's weights among a triangle's corners, held to the triangle and summing to 1: by the areas of the triangles it
// makes with the sides, exact for a long sliver too.
float3 surface_weights(float3 place[3], float3 at) {
    const float3 e0 = place[1] - place[0], e1 = place[2] - place[0], e2 = at - place[0];
    const float3 across = cross(e0, e1);
    const float whole = dot(across, across);
    const float over = whole > 1e-24f ? 1.0f / whole : 0.0f;
    const float v = dot(cross(e2, e1), across) * over, w = dot(cross(e0, e2), across) * over;
    const float3 held = saturate(float3(1.0f - v - w, v, w));
    return held / max(held.x + held.y + held.z, 1e-6f);
}

// The place on the smooth surface a triangle stands for, where a ray toward a light leaves from: the point set on each
// corner's tangent plane (never below the triangle), the three by the point's weights (Hanika, "Hacking the Shadow
// Terminator", Ray Tracing Gems II 2021). No farther than half the triangle's width: a mesh whose normals disagree wildly
// keeps its place. `toward`: the side the surface is seen from.
float3 surface_lifted(RtCorners c, float3 weight, float3 at, float3 toward) {
    float3 rise = float3(0.0f, 0.0f, 0.0f);
    [unroll] for (uint k = 0u; k < 3u; ++k) {
        const float w = k == 0u ? weight.x : k == 1u ? weight.y : weight.z;
        const float3 unit = rt_safe_normalize(c.normal[k], toward);
        const float3 n = dot(unit, toward) < 0.0f ? -unit : unit;
        rise -= n * (w * min(0.0f, dot(at - c.place[k], n)));
    }
    const float3 e0 = c.place[1] - c.place[0], e1 = c.place[2] - c.place[0];
    const float limit = 0.5f * sqrt(max(dot(e0, e0), dot(e1, e1)));
    const float size = length(rise);
    return at + rise * (size > limit ? limit / max(size, 1e-6f) : 1.0f);
}

// Where the point was in the frame before's eye space: the same point of the triangle, its corners by that frame's rows.
float3 surface_before(RtCorners c, float3 weight, uint first_row) {
    float3 before = float3(0.0f, 0.0f, 0.0f);
    [loop] for (uint k = 0u; k < 3u; ++k) {
        const uint row = mesh_at(8u) + first_row * 16u + c.matrix_[k] * 96u;
        const float4 p = float4(c.own[k], 1.0f);
        before += float3(dot(asfloat(g_rows.Load4(row)), p), dot(asfloat(g_rows.Load4(row + 16u)), p), dot(asfloat(g_rows.Load4(row + 32u)), p)) *
                  (k == 0u ? weight.x : k == 1u ? weight.y : weight.z);
    }
    return before;
}

// ---- Water's shape. Its waves are its normal: the light, the mirror and the way through it come of them.
static const float kShoreCalm = 60.0f;
// Where the shore's probe starts over the surface (the water's own sheets are not in its mask): a bed just under the
// surface, or sand standing out of it, is in front of it.
static const float kShoreLift = 2.0f;
// The body's depth (the same probe, further): over a bed nearer than kLagoonDepth under the surface the body keeps its own
// calm (a lagoon, a spring, a pool); from there to kOpenDepth, or with no bed under it at all, its waves come up to the
// open sea's (the stage's calm), so a lagoon and the sea it opens on meet with one sea's waves.
static const float kLagoonDepth = 400.0f, kOpenDepth = 1600.0f;
static const float kSlopeMost = 1.7320508f;  // tan 60 degrees: the steepest a wave tilts the normal

// How far the nearest solid thing stands along a ray, or -1 (its own query: the solid ground alone, every triangle whole).
float water_bed(float3 from, float3 dir, float reach) {
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = dir;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_OPAQUE, kMaskSolid, ray);
    query.Proceed();
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() : -1.0f;
}

// A normal tilted against a surface's slope (`gradient`, the world's axes), a slope past kSlopeMost held to it on its own
// bearing: a steep crest never snaps to the flat normal.
float3 water_tilted(float3 smooth_, float3 gradient) {
    const float3 eye = rt_eye_dir(gradient);
    const float3 tilt = eye - smooth_ * dot(eye, smooth_);
    const float slope = length(tilt);
    return normalize(smooth_ - tilt * (slope > kSlopeMost ? kSlopeMost / max(slope, 1e-6f) : 1.0f));
}

// The pixel's normal on water (`falls`: a sheet of falling water, WaterFoam) and the slope variance its footprint took
// away. One sea across every body of water: the field is in the world's space (rt_wave_world). A sheet that lies level (a
// splash's foot) has no way down it and stays smooth.
float3 water_normal(float3 place, float3 smooth_, float calm_body, bool falls, out float variance) {
    // The pixel's footprint on the surface: stretched along the look by 1 / cos, to a hundred times.
    const float pixel = -place.z * abs(g_ray.x) / max(abs(dot(smooth_, normalize(place))), 0.01f);
    const float3 at_world = rt_wave_world(place), n_world = rt_world_dir(smooth_);
    float3 gradient;
    float kept;
    [branch] if (falls) {
        const float3 up = dot(g_up.xyz, g_up.xyz) > 0.25f ? normalize(g_up.xyz) : rt_eye_dir(float3(0.0f, 1.0f, 0.0f));
        const float3 way = smooth_ * dot(up, smooth_) - up;
        const float along = length(way);
        gradient = fall_field(at_world, n_world, rt_world_dir(way / max(along, 0.05f)), pixel, variance);
        kept = smoothstep(0.2f, 0.5f, along);
    } else {
        // Its bed under it; sand standing over the point (a sheet that runs on under the shore's edge) is the shore.
        const float bed = water_bed(place + smooth_ * kShoreLift, -smooth_, kOpenDepth + kShoreLift) - kShoreLift;
        const float over = water_bed(place, smooth_, max(0.005f * length(place), 1.0f) + kShoreLift);
        const bool none = bed < -kShoreLift - 0.5f;
        const float open_sea = none ? 1.0f : smoothstep(kLagoonDepth, kOpenDepth, bed);
        gradient = sea_field(at_world, n_world, pixel, lerp(calm_body, g_water.x > 0.0f ? g_water.x : 1.0f, open_sea), variance);
        // The waves die down where the bed is near under the surface: the water laps onto a beach and does not break over it.
        kept = over >= 0.0f ? 0.0f : none ? 1.0f : smoothstep(0.0f, kShoreCalm, bed);
    }
    variance *= kept * kept;
    return water_tilted(smooth_, gradient * kept);
}

// ---- The pixel.
struct SurfacePixel {
    float4 guide, normals, motion, material, base;
};
SurfacePixel surface_none() {
    SurfacePixel p;
    p.guide = float4(0.0f, 0.0f, 0.0f, 0.0f);
    p.normals = p.guide;
    p.motion = p.guide;
    p.material = p.guide;
    p.base = p.guide;
    return p;
}

// A surface whose own light is at least this (the scene's light: what a white wall shows under the sun) is seen by that
// light; any dimmer glow is added over its lit face.
static const float kShowsItself = 1.0f;

SurfacePixel surface_pixel(int2 pixel, uint item, uint named_triangle, float depth, bool second) {
    SurfacePixel p = surface_none();
    const float2 centre = float2(pixel) + 0.5f;
    const float3 ray = rt_eye_ray(g_ray, centre);
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    uint4 w0 = g_items.Load4(at);
    const uint4 w1 = g_items.Load4(at + 16u), w2 = g_items.Load4(at + 32u), w3 = g_items.Load4(at + 48u);
    const float away_depth = -rt_eye_z(g_depth, depth);
    // The place every later pass takes for the opaque layer (rt_surface: the depth's, at full precision). The lift is
    // measured from it, so a ray leaves from the smooth surface's point off by the skin wherever the depth stands from the
    // facet.
    const float3 at_depth = ray * away_depth;

    // The pixel's triangle: the prepass's, or where it could not name one the ray's.
    uint triangle_ = named_triangle;
    if (triangle_ == kItemNoTriangle) {
        triangle_ = triangle_by_ray(item, centre, second ? -1.0f : away_depth);
    }
    const bool meshed = w0.z < kMeshNone && triangle_ != kItemNoTriangle;
    RtCorners c = (RtCorners)0;
    if (meshed) {
        c = rt_corners(w0, w1, w2.z, g_items.Load(at + 76u), triangle_);
    }
    // Where the eye's ray meets the facet's plane: its map coordinate, colour and lifted place are the triangle's there,
    // not a quantized depth's (a strip one or two pixels wide took its neighbour's or none). The opaque layer takes it
    // where the depth agrees; a planet's facet as far as its curved form stands off it (kPlanetBulge).
    const float3 across = cross(c.place[1] - c.place[0], c.place[2] - c.place[0]);
    const float size = dot(across, across);
    const float3 plane = across * rsqrt(max(size, 1e-24f));
    const float toward = dot(plane, ray);
    const float met = dot(plane, c.place[0]) / (abs(toward) > 1e-6f ? toward : 1e-6f);
    const bool on_plane = meshed && size > 1e-12f && abs(toward) > 1e-6f && met > 0.0f;
    const float slack = ((w0.y & kItemSetPlanet) != 0u ? kPlanetBulge + 0.01f : 0.02f) * away_depth + 1.0f;
    const bool on_facet = on_plane && (second || abs(met - away_depth) < slack);

    if ((w0.y & kItemSurface) != 0u && (on_facet || !second)) {
        const float away = on_facet ? met : away_depth;
        const float3 place = ray * away;
        float3 facet = toward < 0.0f ? plane : -plane;
        if (!on_facet) {
            facet = surface_normal(pixel, place);
        }
        const RtMaterial m = rt_material(at, w0, w2, w3);
        RtFace f;
        f.ng = facet;
        f.ns = facet;
        f.area = 0.0f;
        f.uv = float2(0.0f, 0.0f);
        f.vertex = float3(1.0f, 1.0f, 1.0f);
        f.clean = float3(1.0f, 1.0f, 1.0f);
        f.vertex_alpha = 1.0f;
        f.along_u = float3(0.0f, 0.0f, 0.0f);
        f.along_v = float3(0.0f, 0.0f, 0.0f);
        const float4 here = float4(place, 1.0f);
        float3 before = float3(dot(g_before[0], here), dot(g_before[1], here), dot(g_before[2], here));  // the camera's move alone
        float3 lifted = place;
        if (meshed) {
            const float3 weight = surface_weights(c.place, place);
            f = rt_face(c, weight, facet, m.grey);
            before = surface_before(c, weight, w3.y);
            lifted = surface_lifted(c, weight, place, facet);
        }
        const RtPaint paint = rt_paint(at, m, f, rt_footprint(f, normalize(place), rt_cone_width(place, 0.0f, 0.0f)));

        // Where the point was: both layers, each by its own surfaces.
        const float away_before = before.z < -1.0f ? -before.z : 0.0f;
        const float2 was = float2((before.x / max(away_before, 1.0f) - g_ray_before.y) / g_ray_before.x,
                                  (before.y / max(away_before, 1.0f) - g_ray_before.w) / g_ray_before.z);
        p.motion = float4(away_before > 0.0f ? was - centre : float2(0.0f, 0.0f), away_before, dot(lifted - (second ? place : at_depth), facet));
        p.guide = float4(away, float(w0.x & 1023u), float(w0.x >> 10u), rt_pack_normal(f.ns));

        // Water and falling water shade by their waves; the guide keeps the smooth normal for the filters. Its roughness
        // is the slope the footprint's filter took from the waves (Toksvig), 0 where it took none.
        uint class_ = w2.w & 255u;
        const bool falls = class_ == kClassWaterFoam && second;
        float3 shading = dot(paint.ns, ray) < 0.0f ? paint.ns : f.ns;
        float rough = paint.rough;
        if (class_ == kClassWater || falls) {
            float variance;
            shading = water_normal(place, f.ns, sea_calm(w3.w), falls, variance);
            const float own = falls ? lerp(kFallGloss, kFoamRough, rt_fall_white(rt_enc(paint.colour))) : 0.0f;
            rough = sqrt(sqrt(saturate(own * own * own * own + variance)));
        }
        p.normals = float4(rt_oct(shading), rt_oct(facet));

        // Every class but a light's takes light and mirrors at its own roughness; a surface the game drew with its light in
        // its art is a plain one, its art de-lit by the cook.
        const float shines = max(paint.emission.r, max(paint.emission.g, paint.emission.b));
        const bool shows_itself = shines >= kShowsItself || class_ == kClassEmissive;
        class_ = shows_itself ? kClassEmissive : class_ == kClassPainted || class_ == kClassEmissive ? kClassGloss : class_;
        const uint flags = ((w0.y & kItemLit) != 0u ? kSurfaceLit : 0u) | (shows_itself ? kSurfaceEmissive : 0u) |
                           (rt_item_leaf(w0.y) ? kSurfaceTwoSided : 0u);
        p.material = float4(rough, paint.metal, float((class_ & 15u) | flags) / 255.0f, 0.0f);
        // a: the opaque layer's 1 where the mesh gave the colour, 0 where only the record did; the clear layer's that it is
        // the mesh's own, or for a sheet of falling water the share of it that is white water (rt_clear.hlsl rt_fall_cover).
        const float sheet = falls ? kRtLayerPaint + (1.0f - kRtLayerPaint) * saturate(paint.alpha * f.vertex_alpha) : kRtLayerOwn;
        const float own_colour = second ? sheet : 1.0f;
        p.base = float4(rt_enc(shows_itself ? saturate(paint.emission / max(shines, 1.0f)) : paint.colour), meshed ? own_colour : 0.0f);
        rt_count_sum(51u, second ? 1u : 0u);
    }
    return p;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_guide.GetDimensions(width, height);
    if (id.x < width && id.y < height) {
        const int2 pixel = int2(id.xy);
        const uint2 named = g_item_map.Load(int3(pixel, 0));
        const bool second = rt_second_layer();
        const float depth = g_depth_map.Load(int3(pixel, 0));
        if (second) {
            g_layer_item[id.xy] = rt_finite(float2(float(named.x & 1023u), float(named.x >> 10u)));
        }
        SurfacePixel p = surface_none();
        if (named.x != 0u && (second || !rt_far(g_depth, depth)) && in_viewport(float2(pixel) + 0.5f)) {
            p = surface_pixel(pixel, named.x, named.y, depth, second);
        }
        g_guide[id.xy] = rt_finite(p.guide);
        g_normals[id.xy] = rt_finite(p.normals);
        g_motion[id.xy] = rt_finite(p.motion);
        g_material[id.xy] = saturate(rt_finite(p.material));
        g_base[id.xy] = saturate(rt_finite(p.base));
    }
}
