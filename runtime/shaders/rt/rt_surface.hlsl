// SPDX-License-Identifier: GPL-3.0-only
// The surface pass: what every later pass of the frame needs to know of a pixel's surface, worked out once from the
// visibility buffer (the prepass's depth and item map) and written to the surface images (rt_common.hlsli): its
// distance and object, its smooth and geometric normals, where its point was in the frame before, how far the smooth
// surface lies over the facets, its material and its colour. Run once for the opaque surfaces and once (g_pass.x 1)
// for the nearest blended surface a pixel, whose place is where the pixel's eye ray meets its triangle.
#include "rt_common.hlsli"

RT_FORMAT(rgba16f) RWTexture2D<float4> g_guide : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_normals : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_motion : register(u2);
RT_FORMAT(rgba8) RWTexture2D<float4> g_material : register(u3);
RT_FORMAT(rgba8) RWTexture2D<float4> g_base : register(u4);
// The second layer's item at the pixel, from 1 (0: none), as its low ten bits and the rest, each exact in a half: the
// blended draws own this layer's light where it is theirs (program.hlsli traced_mirror_own). Bound on that layer only.
RT_FORMAT(rg16f) RWTexture2D<float2> g_layer_item : register(u5);
// Glass drawn over a copy of the frame (item word 20 kRtFramedCopy): its program's colour with the copy read black, a 1;
// over a mirror's view (kRtFramedMirror) a 0.5 (0 elsewhere). g_base holds it with the copy read white; rt_clear.hlsl lays the view through by the difference, as
// the game lays its copy of the frame. Bound on the second layer only.
RT_FORMAT(rgba8) RWTexture2D<float4> g_framed : register(u6);

// The surface's own normal from the depth around the pixel: across and down, each from the neighbour nearer in
// depth, so an edge takes its own side.
float3 surface_normal(int2 pixel, float3 at) {
    const float3 l = place_at(pixel + int2(-1, 0)), r = place_at(pixel + int2(1, 0));
    const float3 u = place_at(pixel + int2(0, -1)), d = place_at(pixel + int2(0, 1));
    const float3 across = (r.z != 0.0f && (l.z == 0.0f || abs(r.z - at.z) < abs(l.z - at.z))) ? r - at : (l.z != 0.0f ? at - l : float3(0.0f, 0.0f, 0.0f));
    const float3 down = (d.z != 0.0f && (u.z == 0.0f || abs(d.z - at.z) < abs(u.z - at.z))) ? d - at : (u.z != 0.0f ? at - u : float3(0.0f, 0.0f, 0.0f));
    // Pixels go right and down; the eye looks along -z: this cross faces the eye.
    const float3 n = cross(down, across);
    const float size = dot(n, n);
    return size > 0.0f ? n * rsqrt(size) : float3(0.0f, 0.0f, 1.0f);
}

// Where a pixel's eye ray (`ray`, from the eye at the origin) meets its triangle, and the triangle's normal toward the
// eye: the second layer's surfaces have no depth of their own. False where the item gives no mesh or the ray misses
// the triangle's plane.
bool triangle_place(uint4 first, uint4 second, uint stream, uint triangle_, float3 ray, out float3 at, out float3 normal) {
    at = float3(0.0f, 0.0f, 0.0f);
    normal = float3(0.0f, 0.0f, 1.0f);
    float3 place[3];
    if (!triangle_corners_eye(first, second, stream, triangle_, place)) {
        return false;
    }
    float3 n = cross(place[1] - place[0], place[2] - place[0]);
    const float size = dot(n, n);
    if (!(size > 1e-12f)) {
        return false;
    }
    n *= rsqrt(size);
    const float toward = dot(n, ray);
    if (!(abs(toward) > 1e-6f)) {
        return false;
    }
    const float along = dot(n, place[0]) / toward;
    if (!(along > 0.0f)) {
        return false;
    }
    at = ray * along;
    normal = toward < 0.0f ? n : -n;
    return true;
}

// A map's level as the raster's sampler takes it (trilinear: the longer of the footprint's two axes in texels, which the
// quad's differences of the coordinate the draw reads give it; the settings' anisotropy is 1). `f1`, `f2`: the
// footprint's steps on the map's coordinate as the draw moves it (its matrix and its warp, rt_surface main). By the
// mesh coordinate's area alone a scrolled, warped map (Honeyhive's falls: the Fall map moved by WaterIndirect) was read
// levels finer than the raster reads it: fine dark streaks the raster blurs into its broad ones.
float rt_footprint_level(uint texture, float2 f1, float2 f2) {
    uint width, height;
    g_textures[NonUniformResourceIndex(texture)].GetDimensions(width, height);
    const float2 size = float2(width, height);
    const float longer = max(dot(f1 * size, f1 * size), dot(f2 * size, f2 * size));
    return max(0.5f * log2(max(longer, 1e-12f)), 0.0f);
}

// How many levels coarser the raster reads a map by the footprint's longer axis (rt_footprint_level, unclamped) than
// by its area (`per_pixel`, the map's share of the coordinate a pixel covers): the level the game's program adds to
// every other map it reads through the same coordinate (rt_program_colour's lod.y). By the area alone Honeyhive's fall
// took its second map levels finer than the raster: the streaks the raster blurs stood as fine dark lines.
float rt_footprint_bias(uint texture, float2 f1, float2 f2, float per_pixel) {
    uint width, height;
    g_textures[NonUniformResourceIndex(texture)].GetDimensions(width, height);
    const float2 size = float2(width, height);
    const float longer = max(dot(f1 * size, f1 * size), dot(f2 * size, f2 * size));
    return max(0.5f * log2(max(longer, 1e-12f)) - 0.5f * log2(max(per_pixel * size.x * size.y, 1e-12f)), 0.0f);
}

// The surface as its mesh shades it at the pixel, in the eye's space: its triangle's three vertex normals by where the
// pixel lies among the corners, through the mesh's matrix (`geometric` where the item gives no triangle, a skinned or
// frame-made mesh, or the numbers fail; it faces the way `geometric` does).
// `lifted`: the pixel's place on the smooth surface the triangle stands for, where a ray toward a light leaves from.
// The place set on each corner's tangent plane (never below the triangle), the three by the same weights (Hanika,
// "Hacking the Shadow Terminator", Ray Tracing Gems II 2021): a ray from a rounded mesh's facet near the edge of the
// light then clears the facets beside it, and the edge of the light is the smooth normal's, not the facets'.
// `before`: where the pixel's point was in the frame before's eye space (its corners through the rows of the frame
// before, `row_before`), and `known` whether the mesh gave it. `coordinate`, `vertex_colour`: the vertices' first map
// coordinate and colour at the pixel; `texels_per_pixel` how much of the map (in its own units: multiply by its size)
// a pixel covers there; `map_axes` the pixel's footprint on that coordinate as two steps (xy across the look, zw along
// it: the pixel's width, and that over the facing), 0 where the triangle gives none.
float3 shading_normal(uint4 first, uint4 second, uint stream, uint row_before, uint triangle_, float3 at, float3 geometric,
                      uint gains, out float3 lifted, out float3 before, out bool known, out float2 coordinate,
                      out float4 vertex_colour, out float map_per_pixel, out float3 gain, out float3 along_u, out float3 along_v,
                      out float4 map_axes) {
    gain = float3(1.0f, 1.0f, 1.0f);
    along_u = float3(0.0f, 0.0f, 0.0f);
    along_v = float3(0.0f, 0.0f, 0.0f);
    lifted = at;
    before = at;
    known = false;
    coordinate = float2(0.0f, 0.0f);
    vertex_colour = float4(1.0f, 1.0f, 1.0f, 1.0f);
    map_per_pixel = 0.0f;
    map_axes = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const uint arena = first.z;
    if (arena >= kMeshNone) {
        return geometric;
    }
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    float3 place[3], normal[3], place_before[3], gain_at[3];
    float2 uv[3];
    float4 colour[3];
    for (uint c = 0u; c < 3u; ++c) {
        const uint row = vertex_rows(arena, base, second.w, stream, corner[c]);
        const float4 r0 = asfloat(g_rows.Load4(row)), r1 = asfloat(g_rows.Load4(row + 16u)), r2 = asfloat(g_rows.Load4(row + 32u));
        const float3 n0 = asfloat(g_rows.Load3(row + 48u)), n1 = asfloat(g_rows.Load3(row + 64u)), n2 = asfloat(g_rows.Load3(row + 80u));
        const float4 p = float4(asfloat(arena_words(arena, base + second.z + corner[c] * 12u)), 1.0f);
        place[c] = float3(dot(r0, p), dot(r1, p), dot(r2, p));
        const float3 n = asfloat(arena_words(arena, base + first.w + corner[c] * 24u));
        normal[c] = float3(dot(n0, n), dot(n1, n), dot(n2, n));
        const uint3 rest = arena_words(arena, base + first.w + corner[c] * 24u + 12u);  // colour word, first coordinate
        colour[c] = float4(float(rest.x & 255u), float(rest.x >> 8u & 255u), float(rest.x >> 16u & 255u), float(rest.x >> 24u)) / 255.0f;
        uv[c] = asfloat(rest.yz);
        // Its de-baking gain (item word 19: the first gain's word in the arena, bits 28-31 the words a vertex).
        gain_at[c] = gains != 0u ? rt_gain(arena_word(arena, base + (gains & 0x0FFFFFFFu) * 4u + corner[c] * ((gains >> 28u) * 4u)))
                                 : float3(1.0f, 1.0f, 1.0f);
        const uint old_row = vertex_rows(arena, base, row_before, stream, corner[c]);
        const float4 b0 = asfloat(g_rows.Load4(old_row)), b1 = asfloat(g_rows.Load4(old_row + 16u)), b2 = asfloat(g_rows.Load4(old_row + 32u));
        place_before[c] = float3(dot(b0, p), dot(b1, p), dot(b2, p));
    }
    // Where the pixel lies among the corners: the exact hit's weights (triangle_weights), held to the triangle. Every
    // attribute follows from them, a sliver's too (no early way out that left the coordinate at 0 and the colour white:
    // the dots and dashes along thin strips).
    const float3 e0 = place[1] - place[0], e1 = place[2] - place[0];
    const float d00 = dot(e0, e0), d11 = dot(e1, e1);
    const float3 weights = saturate(triangle_weights(place, at));
    const float u = weights.x, v = weights.y, w = weights.z;
    const float total = max(u + v + w, 1e-6f);
    // The same point of the triangle, where its corners were.
    before = (place_before[0] * u + place_before[1] * v + place_before[2] * w) / total;
    known = true;
    coordinate = (uv[0] * u + uv[1] * v + uv[2] * w) / total;
    vertex_colour = (colour[0] * u + colour[1] * v + colour[2] * w) / total;
    gain = (gain_at[0] * u + gain_at[1] * v + gain_at[2] * w) / total;
    // The map's footprint, as a ray's cone (rt_hit_read; Akenine-Moller et al., "Improved Shader and Texture Level of
    // Detail Using Ray Cones", JCGT 2021): the triangle's area on the map over its area in the eye's space, times the
    // pixel's width at the point squared over the facing squared (lambda = 0.5 log2(ta / pa) + log2 w - log2 |n.d|).
    // Its corners' screen places would not do: a corner behind the eye (a large floor's) has none.
    const float2 m1 = uv[1] - uv[0], m2 = uv[2] - uv[0];
    // The surface's way along the map's two directions (eye space, unit): e0 = m1.x Pu + m1.y Pv, e1 = m2.x Pu + m2.y Pv.
    float3 pu = float3(0.0f, 0.0f, 0.0f), pv = float3(0.0f, 0.0f, 0.0f);
    {
        const float det = m1.x * m2.y - m1.y * m2.x;
        if (abs(det) > 1e-12f) {
            pu = (e0 * m2.y - e1 * m1.y) / det;
            pv = (e1 * m1.x - e0 * m2.x) / det;
            along_u = dot(pu, pu) > 1e-18f ? normalize(pu) : along_u;
            along_v = dot(pv, pv) > 1e-18f ? normalize(pv) : along_v;
        }
    }
    // |e0 x e1| from the cross itself: `scale` is its square only in exact arithmetic (a long sliver's d00 d11 - d01^2
    // cancels to below 0, and its root is NaN).
    const float3 across = cross(e0, e1);
    const float area = length(across);
    if (area > 0.0f) {
        const float facing = max(abs(dot(across, at)) / (area * max(length(at), 1e-6f)), 0.05f);
        const float width = rt_cone_width(at, 0.0f, 0.0f) / facing;
        map_per_pixel = abs(m1.x * m2.y - m1.y * m2.x) / area * width * width;
        // The footprint's two steps on the surface (across the look the pixel's width, along it that over the facing),
        // as steps of the coordinate: F = a pu + b pv solved over the plane (its Gram matrix).
        const float g00 = dot(pu, pu), g01 = dot(pu, pv), g11 = dot(pv, pv);
        const float gram = g00 * g11 - g01 * g01;
        if (gram > 1e-24f * max(g00 * g11, 1e-30f)) {
            const float3 ng = across / area;
            const float3 look = at / max(length(at), 1e-6f);
            const float3 slant = look - ng * dot(look, ng);
            const float3 along = dot(slant, slant) > 1e-12f ? normalize(slant) : normalize(e0);
            const float3 side = cross(ng, along);
            const float2 r_side = float2(dot(pu, side), dot(pv, side)) * (width * facing);
            const float2 r_along = float2(dot(pu, along), dot(pv, along)) * width;
            map_axes = float4(float2(g11 * r_side.x - g01 * r_side.y, g00 * r_side.y - g01 * r_side.x),
                              float2(g11 * r_along.x - g01 * r_along.y, g00 * r_along.y - g01 * r_along.x)) / gram;
        }
    }
    float3 n = normal[0] * u + normal[1] * v + normal[2] * w;
    const float size = dot(n, n);
    if (!(size > 1e-12f)) {
        return geometric;
    }
    n *= rsqrt(size);
    // Vertex normals that do not go with the surface they are on (an unlit model's, never looked at when it was
    // made: a flat slab with normals along the ground) are not its shape: the surface's own normal serves.
    if (abs(dot(n, geometric)) < 0.5f) {
        return geometric;
    }
    const float side = dot(n, geometric) < 0.0f ? -1.0f : 1.0f;
    const float3 weight = float3(u, v, w);
    float3 rise = float3(0.0f, 0.0f, 0.0f);
    for (uint k = 0u; k < 3u; ++k) {
        const float size_k = dot(normal[k], normal[k]);
        if (size_k > 1e-12f) {
            const float3 n_k = normal[k] * (side * rsqrt(size_k));
            rise -= n_k * (weight[k] * min(0.0f, dot(at - place[k], n_k)));
        }
    }
    // No farther than the triangle is wide: a mesh with normals that disagree wildly keeps its place.
    const float limit = 0.5f * sqrt(max(d00, d11));
    const float rise_size = length(rise);
    lifted = at + (rise_size > limit ? rise * (limit / rise_size) : rise);
    return n * side;
}

void no_surface(uint2 id, bool second) {
    g_guide[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    g_normals[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    g_motion[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    g_material[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    g_base[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (second) {
        g_framed[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
}

// The item map's triangle where the prepass could not name it (a Vulkan device without geometry shaders).
static const uint kItemNoTriangle = 0xFFFFFFFFu;

// The pixel's triangle of `item` (from 1) by one ray from the eye along its view ray: of that item's triangles the
// ray meets, the one nearest `away` (the depth; an alpha-cut part of the item may stand nearer and let the pixel
// through), or the nearest where `away` < 0 (no depth of the layer's). kItemNoTriangle where it meets none.
uint triangle_by_ray(uint item, float2 centre, float away) {
    RayDesc ray;
    ray.Origin = float3(0.0f, 0.0f, 0.0f);
    ray.Direction = rt_eye_ray(g_ray, centre);  // z -1: the ray's t is the distance along -z, as `away`
    ray.TMin = 0.0f;
    ray.TMax = away > 0.0f ? away * 1.01f + 1.0f : 1.0e30f;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, 0xFFu, ray);
    uint found = kItemNoTriangle;
    float best = 1.0e30f;
    while (query.Proceed()) {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE && rt_hit_item(query.CandidateInstanceID()) == item - 1u) {
            const float t = query.CandidateTriangleRayT();
            const float off = away > 0.0f ? abs(t - away) : t;
            if (off < best) {
                best = off;
                found = query.CandidatePrimitiveIndex();
            }
        }
    }
    rt_count(17u);
    return found;
}

// A water surface's normal at the pixel under ray tracing: bent by the sea's waves alone (sea_field, in the mesh's
// space: a code-drawn sea as model water; the field in the world's: rt_wave_world). The game's moving ripple maps are its colour, not its shape: their tiles,
// added to the waves, repeated as a grid across a whole sea. `place`: the pixel's point on the triangle (eye space);
// `calm_body` the body's calm (rt_waves.hlsli sea_calm).
static const float kShoreCalm = 60.0f;
// Where the shore's probe starts over the surface (the water's own sheets are not in its mask): a bed just under the
// surface, or sand standing out of it, is in front of it.
static const float kShoreLift = 2.0f;
// The body's depth (the same probe, further): over a bed nearer than kLagoonDepth under the surface the body keeps its own
// calm (a lagoon, a spring, a pool); from there to kOpenDepth, or with no bed under it at all, its waves come up to the
// open sea's (the stage's calm). A lagoon and the sea it opens on then meet with one sea's waves: Beach Bowl's lagoon
// (0.45) against its code-drawn sea (1) met at a straight line along the reef, both over the void there.
static const float kLagoonDepth = 400.0f, kOpenDepth = 1600.0f;
static const float kSlopeMost = 1.7320508f;  // tan 60 degrees: the steepest a wave tilts the normal
// A fall's sheet (main): its foam's density by how white it shows, its clear streaks' roughness, its streaks' relief.
static const float kFoamClear = 0.55f, kFoamWhite = 0.9f, kFoamRelief = 6.0f;
// A fall's foam by its art: white water over the whole of a stretch (the lip, the splash) at most kFoamSolid of the
// sheet (a veil, the rock behind it through its gaps); a streak (the map brighter than its own neighbourhood, its
// level kFoamNear coarser, by kFoamStreakLow to kFoamStreakHigh of luminance) whole wherever it runs.
static const float kFoamSolid = 0.6f, kFoamNear = 3.0f, kFoamStreakLow = 0.03f, kFoamStreakHigh = 0.18f;
// The coarse map's whiteness over which a stretch churns (kFoamCoarseClear to kFoamCoarseWhite: an average over
// kFoamNear levels, lower than a texel's), and the share of the sheet's own streaks that are foam where it does not
// (white ribbons down the clear middle, as the game's fall shows them).
static const float kFoamCoarseClear = 0.35f, kFoamCoarseWhite = 0.75f, kFoamStreaks = 0.6f;
// A code-drawn sea's own paint at the pixel (rt_glue.cpp rt_sea_block; its shader's own steps): its colour (display
// values) and alpha. Its water map read at its two coordinates (both from the one its corners carry), at the level of the
// pixel's footprint; the highlight a band one step of the map's red wide (the raster's is a pixel's: no screen
// derivatives here). Its painted environment (kRtSeaEnvironment) added as its shader adds it, by the model's normal
// (`n` the eye's, the item's at `at`). Its shore mask (kRtSeaMask) multiplies its alpha, as its shader's does.
// `steps`: the footprint's two steps on `uv` (rt_surface main's map_steps), where known: each map read at the level the
// raster's sampler takes for it (the longer axis in its texels, rt_footprint_level), its own coordinate's rows turning
// the steps. By the area alone a sea seen at a slant (Sea Slide's ring, Tear Drop's sphere, Loopdeeswoop's slide) read
// its pattern levels finer than the game: dark sparkle along the waves where the game's are smooth.
float sea_level(float4 s_row, float4 t_row, float4 steps, float2 size) {
    const float2 a = float2(dot(s_row.xy, steps.xy), dot(t_row.xy, steps.xy)) * size;
    const float2 b = float2(dot(s_row.xy, steps.zw), dot(t_row.xy, steps.zw)) * size;
    return max(0.5f * log2(max(max(dot(a, a), dot(b, b)), 1e-12f)), 0.0f);
}
float4 sea_paint(uint block, float2 uv, float map_per_pixel, float4 steps, float vertex_alpha, uint at, float3 n) {
    const uint4 head = g_items.Load4(block);
    const float4 highlight = asfloat(g_items.Load4(block + 16u));
    const float4 c = float4(uv, 1.0f, 1.0f);
    const float4 s0 = asfloat(g_items.Load4(block + 96u)), t0_row = asfloat(g_items.Load4(block + 112u));
    const float4 s1 = asfloat(g_items.Load4(block + 128u)), t1_row = asfloat(g_items.Load4(block + 144u));
    const float2 uv0 = float2(dot(c, s0), dot(c, t0_row));
    const float2 uv1 = float2(dot(c, s1), dot(c, t1_row));
    uint map_width, map_height;
    g_textures[NonUniformResourceIndex(head.y)].GetDimensions(map_width, map_height);
    const bool stepped = any(steps != 0.0f);
    const float2 size = float2(map_width, map_height);
    const float level = 0.5f * log2(max(map_per_pixel * float(map_width) * float(map_height), 1.0f));
    const float level0 = stepped ? sea_level(s0, t0_row, steps, size) : level;
    const float level1 = stepped ? sea_level(s1, t1_row, steps, size) : level;
    const float3 t0 = g_textures[NonUniformResourceIndex(head.y)].SampleLevel(g_wrap, uv0, level0).rgb;
    const float3 t1 = g_textures[NonUniformResourceIndex(head.y)].SampleLevel(g_wrap, uv1, level1).rgb;
    float3 colour;
    if (head.x == kRtSeaSphere) {
        const float3 base = saturate(t1 * (t0 * asfloat(g_items.Load3(block + 48u))) * 2.0f);
        const float3 shade = base + highlight.rgb * saturate((0.5f / 255.0f - abs(base.r - highlight.a)) * 255.0f + 0.5f);
        const float3 wrapped = shade - floor(shade * 255.0f / 256.0f) * 256.0f / 255.0f;  // low8, as the game's register wraps
        colour = lerp(asfloat(g_items.Load3(block + 64u)), asfloat(g_items.Load3(block + 80u)), wrapped);
    } else {
        const float3 pattern = t0 * t1 * 0.5f;
        colour = pattern + highlight.rgb * saturate((0.5f / 255.0f - abs(pattern.r - highlight.a)) * 255.0f + 0.5f);
    }
    if ((head.w & kRtSeaEnvironment) != 0u) {
        const float4 e = float4(rt_model_dir(at, n), 1.0f);
        const float2 uv_env = saturate(float2(dot(e, asfloat(g_items.Load4(block + 160u))), dot(e, asfloat(g_items.Load4(block + 176u)))));
        colour += g_textures[NonUniformResourceIndex(g_items.Load(block + 192u))].SampleLevel(g_wrap, uv_env, 0.0f).rgb;
    }
    float alpha = asfloat(head.z) * ((head.w & kRtSeaVertexAlpha) != 0u ? vertex_alpha : 1.0f);
    if ((head.w & kRtSeaMask) != 0u) {
        const float4 s_row = asfloat(g_items.Load4(block + 160u)), t_row = asfloat(g_items.Load4(block + 176u));
        const uint mask = g_items.Load(block + 192u);
        uint mask_width, mask_height;
        g_textures[NonUniformResourceIndex(mask)].GetDimensions(mask_width, mask_height);
        const float2 edge = 0.5f / float2(mask_width, mask_height);  // held inside its edge texels: one mask, not tiled
        const float2 uv_mask = clamp(float2(dot(c, s_row), dot(c, t_row)), edge, 1.0f - edge);
        const float mask_area = abs(s_row.x * t_row.y - s_row.y * t_row.x);
        const float mask_level = stepped ? sea_level(s_row, t_row, steps, float2(mask_width, mask_height))
                                         : 0.5f * log2(max(map_per_pixel * mask_area * float(mask_width) * float(mask_height), 1.0f));
        alpha *= g_textures[NonUniformResourceIndex(mask)].SampleLevel(g_wrap, uv_mask, mask_level).a;
    }
    return float4(saturate(colour), saturate(alpha));
}
float3 water_ripple(uint4 first, uint4 second, uint stream, uint triangle_, float3 place, float3 smooth_, float calm_body,
                    out float wave_variance) {
    wave_variance = 0.0f;
    // The field in the world's space (rt_wave_world): one sea across every body of water. In each mesh's own space
    // Beach Bowl's lagoon model and its code-drawn sea (OceanBowl) took waves of other sizes on other axes, and met
    // at a line of changed waves along the reef.
    const float3 at_world = rt_wave_world(place);
    const float3 n_world = rt_world_dir(smooth_);
    // The pixel's footprint on the surface, in units: stretched along the look by 1 / cos, to a hundred times (a sea's
    // limb, a ring's far side). Held at twenty, the waves past it stayed under the footprint's filter and their
    // normals turned from pixel to pixel: Tear Drop's limb and Sea Slide's far ring showed dark moire stripes.
    const float pixel = -place.z * abs(g_ray.x) / max(abs(dot(smooth_, normalize(place))), 0.01f);
    // The bed under the surface: the nearest solid or cut-out thing along the normal down, to kOpenDepth.
    uint met;
    const float bed = occluder_at(place + smooth_ * kShoreLift, -smooth_, kOpenDepth + kShoreLift, kMaskSolid | kMaskCutout, false, met) -
                      kShoreLift;
    const float open_sea = met != 0u ? smoothstep(kLagoonDepth, kOpenDepth, bed) : 1.0f;
    const float calm_here = lerp(calm_body, g_water.x > 0.0f ? g_water.x : 1.0f, open_sea);
    float3 g = sea_field(at_world, n_world, pixel, calm_here, wave_variance);
    // The shore's calm: the waves die down where the bed is near under the surface (smoothstep over kShoreCalm units
    // to it), so the water laps onto a beach and does not break over it.
    {
        // Sand standing over the point (a sheet that runs on under the shore's edge, inside the depth's slack): no
        // waves. The probe down started inside the sand there and met nothing, which read as open sea, full waves
        // against the sand's edge.
        uint over;
        occluder_at(place, smooth_, max(0.005f * length(place), 1.0f) + kShoreLift, kMaskSolid | kMaskCutout, false, over);
        const float calm = over != 0u ? 0.0f : met != 0u ? smoothstep(0.0f, kShoreCalm, bed) : 1.0f;
        g *= calm;
        wave_variance *= calm * calm;
    }
    // The gradient in the eye's space (slopes keep under a scale), along the surface; the normal tilted against it.
    float3 tilt = rt_eye_dir(g);
    tilt -= smooth_ * dot(tilt, smooth_);
    // A slope past kSlopeMost (60 degrees) held to it on its own bearing: a steep crest never snaps to the flat normal.
    const float slope = length(tilt);
    tilt *= slope > kSlopeMost ? kSlopeMost / slope : 1.0f;
    return normalize(smooth_ - tilt);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_guide.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float2 centre = float2(id.xy) + 0.5f;
    const uint2 named = g_item_map.Load(int3(pixel, 0));
    const uint item = named.x;
    const bool second = rt_second_layer();
    if (second) {
        g_layer_item[id.xy] = rt_finite(float2(float(item & 1023u), float(item >> 10u)));
    }
    if (second && item == 0u) {
        g_guide[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);  // no blended surface here: its filters leave the pixel
        g_framed[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;  // and the picture keeps the opaque layer's light
    }
    const float depth = g_depth_map.Load(int3(pixel, 0));
    if (item == 0u || (!second && rt_far(g_depth, depth)) || !in_viewport(centre)) {
        no_surface(id.xy, second);
        return;
    }
    const uint at_item = g_at.x + (item - 1u) * kItemBytes;
    const uint4 words4 = g_items.Load4(at_item);
    const uint4 mesh = g_items.Load4(at_item + 16u);
    const uint4 third = g_items.Load4(at_item + 32u);  // first map, alpha from, matrix stream, look
    const uint4 fourth = g_items.Load4(at_item + 48u);  // colour and painted share, row before
    if ((words4.y & kItemSurface) == 0u) {
        no_surface(id.xy, second);  // in the prepass for its depth only (the sky): no light of the scene's falls on it
        return;
    }
    float away = -rt_eye_z(g_depth, depth);
    float3 at = rt_eye_ray(g_ray, centre) * away;
    float3 normal;
    // The pixel's triangle: the prepass's, or where it could not name one the ray's. The first layer with none
    // found keeps the depth's own normal (no mesh: kMeshNone).
    uint triangle_ = named.y;
    if (triangle_ == kItemNoTriangle) {
        triangle_ = triangle_by_ray(item, centre, second ? -1.0f : away);
    }
    const uint4 shaded = triangle_ == kItemNoTriangle ? uint4(words4.xy, kMeshNone, words4.w) : words4;
    if (second) {
        if (!triangle_place(shaded, mesh, third.z, triangle_, rt_eye_ray(g_ray, centre), at, normal)) {
            no_surface(id.xy, second);
            return;
        }
        away = -at.z;
    } else {
        // The facet's own normal where the triangle is named and its plane passes through the pixel's place: the
        // depth's is quantized, takes a neighbour facet across an edge and moves with the jitter, and a ray's origin
        // and the terminator's lift go along it (the shadow terminator's sawtooth and its shimmer).
        // Its place too: the eye's ray on the facet's plane, not the depth's quantized point, so its map coordinate, vertex
        // colour, gains and lifted place are the triangle's at the pixel (a strip one or two pixels wide took its
        // neighbour's or none from the depth's: dotted and dashed).
        float3 on_facet, facet;
        // A planet's facet as far as its curved form stands off it (kPlanetBulge): by the depth's normal its rings
        // showed in steps.
        const float facet_slack = (words4.y & kItemSetPlanet) != 0u ? kPlanetBulge + 0.01f : 0.02f;
        if (triangle_ != kItemNoTriangle && triangle_place(shaded, mesh, third.z, triangle_, rt_eye_ray(g_ray, centre), on_facet, facet) &&
            abs(-on_facet.z - away) < facet_slack * away + 1.0f) {
            normal = facet;
            at = on_facet;
            away = -on_facet.z;
        } else {
            normal = surface_normal(pixel, at);
        }
    }
    float3 lifted, before;
    bool before_known;
    float2 coordinate;
    float4 vertex_colour;
    float map_per_pixel;
    float3 gain, along_u, along_v;
    float4 map_axes;
    const uint gains = shaded.z < kMeshNone ? g_items.Load(at_item + 76u) : 0u;  // item word 19
    const float3 smooth_ = shading_normal(shaded, mesh, third.z, fourth.y, triangle_, at, normal, gains, lifted, before,
                                          before_known, coordinate, vertex_colour, map_per_pixel, gain, along_u, along_v, map_axes);
    // The footprint's steps on the coordinate the colour map is read through (`map_steps`, xy and zw): the mesh's
    // steps (map_axes) taken through the same matrix and warp as the pixel's own coordinate; 0 where it has none.
    float4 map_steps = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 other_at = float3(0.0f, 0.0f, 0.0f);  // its program's other coordinate (rt_other_coordinate), z its area a pixel
    {
        float stretch;  // the colour map's coordinate as the draw moves it (a scrolling fall's)
        const float2 own = coordinate;           // the mesh's first coordinate, which the warp map is read through
        const float own_per_pixel = map_per_pixel;
        other_at = rt_other_coordinate(at_item, own);
        other_at.z *= own_per_pixel;
        const bool stepped = any(map_axes != 0.0f);
        float step_stretch;
        coordinate = rt_base_coordinate(at_item, coordinate, stretch);
        float2 c1 = rt_base_coordinate(at_item, own + map_axes.xy, step_stretch);
        float2 c2 = rt_base_coordinate(at_item, own + map_axes.zw, step_stretch);
        map_per_pixel *= stretch;
        // Moved by its warp (rt_warp_coordinate: a fall's fine streaks), in texels of its first map.
        if (third.x != 0xFFFFFFFFu) {
            uint map_width, map_height;
            g_textures[NonUniformResourceIndex(third.x)].GetDimensions(map_width, map_height);
            const uint program = g_items.Load(at_item + 72u);
            coordinate = rt_warp_coordinate(at_item, program, own, coordinate, float2(map_width, map_height), own_per_pixel, map_axes);
            if (stepped) {
                c1 = rt_warp_coordinate(at_item, program, own + map_axes.xy, c1, float2(map_width, map_height), own_per_pixel, map_axes);
                c2 = rt_warp_coordinate(at_item, program, own + map_axes.zw, c2, float2(map_width, map_height), own_per_pixel, map_axes);
            }
        }
        map_steps = stepped ? float4(c1 - coordinate, c2 - coordinate) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    {
        // Where the point was the frame before (both layers: each follows its own surfaces).
        if (!before_known) {
            const float4 here = float4(at, 1.0f);
            before = float3(dot(g_before[0], here), dot(g_before[1], here), dot(g_before[2], here));
        }
        float2 move = float2(0.0f, 0.0f);
        float away_before = 0.0f;
        if (before.z < -1.0f) {
            away_before = -before.z;
            const float2 was = float2((before.x / away_before - g_ray_before.y) / g_ray_before.x, (before.y / away_before - g_ray_before.w) / g_ray_before.z);
            move = was - centre;
        }
        g_motion[id.xy] = rt_finite(float4(move, away_before, dot(lifted - at, normal)));  // xy, z: both layers
    }
    g_guide[id.xy] = rt_finite(float4(away, float(words4.x & 1023u), float(words4.x >> 10u), rt_pack_normal(smooth_)));
    // Water shades by its rippled normal; the guide keeps the smooth one for the filters. `shaded` and the
    // resolved `triangle_`: with no triangle found its slot is kMeshNone and the ripple stays out.
    float wave_variance = 0.0f;  // the slope variance the waves' filter took away
    const float3 shading = (third.w & 255u) == kClassWater
                               ? water_ripple(shaded, mesh, third.z, triangle_, at, smooth_, sea_calm(g_items.Load(at_item + 60u)), wave_variance)
                               : smooth_;
    g_normals[id.xy] = rt_finite(float4(rt_oct(shading), rt_oct(normal)));
    // The material: the hit record's numbers as the item table carries them.
    const uint look = third.w;
    const uint class_ = look & 255u, hit_flags = look >> 8u & 255u;
    // It shows itself: an emissive class, or a painted one whose light is painted into its art (kLookShowsItself).
    const bool shows_itself = class_ == kClassEmissive || (g_items.Load(at_item + 60u) & kLookShowsItself) != 0u;
    const uint flags = ((words4.y & kItemLit) != 0u ? kSurfaceLit : 0u) | (shows_itself ? kSurfaceEmissive : 0u) |
                       ((hit_flags & 16u) != 0u ? kSurfaceEnvironment : 0u) | (rt_item_leaf(words4.y) ? kSurfaceTwoSided : 0u);
    // Water's roughness is its waves' (Toksvig): alpha^2 the slope variance the level's filter took away,
    // written as sqrt(alpha) as every pass squares it; 0 where nothing was lost (a mirror, as before).
    const float rough_byte = class_ == kClassWater ? saturate(sqrt(sqrt(saturate(wave_variance)))) * 255.0f
                                                   : float(look >> 16u & 255u);
    g_material[id.xy] = rt_finite(float4(rough_byte, float(look >> 24u), float((class_ & 15u) | flags), float(fourth.x >> 24u)) / 255.0f);
    // Its colour: the record's under its first map at the pixel (the map's level by the pixel's footprint on it), by
    // the vertex's colour where the material takes it.
    float4 base = float4(float(fourth.x & 255u), float(fourth.x >> 8u & 255u), float(fourth.x >> 16u & 255u), 255.0f) / 255.0f;
    float4 sample_ = float4(1.0f, 1.0f, 1.0f, 1.0f);  // the map's colour at the pixel, for the program
    float level_bias = 0.0f;  // the program's other maps' levels past the area's (rt_footprint_bias)
    if (third.x != 0xFFFFFFFFu) {
        uint map_width, map_height;
        g_textures[NonUniformResourceIndex(third.x)].GetDimensions(map_width, map_height);
        const bool stepped = any(map_steps != 0.0f);
        level_bias = stepped ? rt_footprint_bias(third.x, map_steps.xy, map_steps.zw, map_per_pixel) : 0.0f;
        // The census of footprints (rt_glue.cpp's coverage line): pixels with a map read by its steps, of the clear
        // layer's, and the clear layer's with a map.
        rt_count_sum(46u, stepped ? 1u : 0u);
        rt_count_sum(47u, second && stepped ? 1u : 0u);
        rt_count_sum(51u, second ? 1u : 0u);
        // At the raster's level: the footprint's, and the bias its sampler adds (rt_map_bias: the material's own, a
        // hand-drawn map's lines). Without it Reverse's and Honeyhive's falls (their map's bias past a level) read their
        // streaks fine and dark where the game's are broad and soft.
        const float level = max((stepped ? rt_footprint_level(third.x, map_steps.xy, map_steps.zw)
                                         : 0.5f * log2(max(map_per_pixel * float(map_width) * float(map_height), 1.0f))) +
                                    rt_map_bias(at_item),
                                0.0f);
        float4 m = g_textures[NonUniformResourceIndex(third.x)].SampleLevel(g_wrap, coordinate, level);
        // Its colour from the map whose colour it shows (item word 20; rt_shade.hlsli rt_hit_read), its alpha from
        // the first.
        const uint colour_map = g_items.Load(at_item + 80u);
        if (colour_map != third.x && colour_map != 0xFFFFFFFFu) {
            g_textures[NonUniformResourceIndex(colour_map)].GetDimensions(map_width, map_height);
            const float colour_level = stepped ? rt_footprint_level(colour_map, map_steps.xy, map_steps.zw)
                                               : 0.5f * log2(max(map_per_pixel * float(map_width) * float(map_height), 1.0f));
            m.rgb = g_textures[NonUniformResourceIndex(colour_map)].SampleLevel(g_wrap, coordinate, colour_level).rgb;
        }
        // Read through the normal's coordinate (rt_map_painted): black under the program, the record's colour whole.
        const bool painted_map = (colour_map == third.x || colour_map == 0xFFFFFFFFu) && rt_map_painted(at_item, third.x);
        base *= (hit_flags & kHitBaseAlone) != 0u || painted_map ? float4(1.0f, 1.0f, 1.0f, m.a) : m;
        sample_ = painted_map ? float4(0.0f, 0.0f, 0.0f, m.a) : m;
    }
    // The vertex colour as the hit record reads it (kVertexGrey: the cooker read it mid grey; rt_hit_read the same); its
    // alpha as it is. A colour that is the record's alone takes neither colour.
    if ((hit_flags & 8u) != 0u && (hit_flags & kHitBaseAlone) == 0u) {
        base *= float4(vertex_colour.rgb * kVertexGrey, vertex_colour.a);
    }
    // The light painted into its vertex colour or its map taken out (RTGN, debake.rs; rt_materials.tsv's debake per
    // material): the tracer lights it again. As a hit reads it (rt_hit_read).
    if (gains != 0u) {
        base.rgb = rt_gained(base.rgb, gain);
    }
    // Its material's program (item word 18; rt_hit_read): on the map's sample and the vertex's colour, the light painted
    // into whichever carries it taken out first.
    const uint program = g_items.Load(at_item + 72u);
    float4 framed = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float over = 1.0f;  // what its program passes white by (rt_program_colour_over)
    float paint_alpha = -1.0f;  // the alpha the game blends its colour by, where that colour is the game's own
    if ((program & kRtProgramFlag) != 0u && shaded.z < kMeshNone) {
        float4 vertex = vertex_colour;
        if (gains != 0u) {
            if ((hit_flags & 8u) != 0u) {
                vertex.rgb = rt_gained(vertex.rgb, gain);
            } else {
                sample_.rgb = rt_gained(sample_.rgb, gain);
            }
        }
        const uint program_arena = program >> 24u & 15u;  // its material's arena (rt_glue.cpp: another model's for a face)
        float program_alpha;
        base.rgb = rt_program_colour_over(program_arena, mesh_at(program_arena) + (program & 0x00FFFFFFu) * 4u, sample_, vertex,
                                          g_items.Load(at_item + 64u), g_items.Load(at_item + 100u), coordinate,
                                          float2(map_per_pixel, level_bias), other_at, program_alpha, over);
        paint_alpha = program_alpha;
        // Glass over the frame's copy: the copy is its colour map, read white above (no map); read black, what the
        // program lays over it whatever shows through (Freezeflame's cyan lake and crystal cages: lerp(K, copy, ras)).
        const uint framed_word = g_items.Load(at_item + 80u);
        if (second && (framed_word == kRtFramedCopy || framed_word == kRtFramedMirror)) {
            framed = float4(saturate(rt_program_colour(program_arena, mesh_at(program_arena) + (program & 0x00FFFFFFu) * 4u,
                                                       float4(0.0f, 0.0f, 0.0f, sample_.a), vertex, g_items.Load(at_item + 64u),
                                                       g_items.Load(at_item + 100u), coordinate, float2(map_per_pixel, level_bias))),
                            framed_word == kRtFramedMirror ? 0.5f : 1.0f);
        }
        // A glass shell whose colour is its painted reflection (its colour map is its environment map: the air bubbles
        // of Space Junk and StarDust, lerp(C1, C0, env x env)): its program on that map read as the draw reads it (the
        // normal's coordinate, not the mesh's), with its alpha, for the clear layer to lay over the view through as the
        // game blends it. Read through the mesh's coordinate the shells traced as dark glass with a grey rim.
        if (second && framed.a == 0.0f && class_ == kClassGlass) {
            const uint shell_block = g_items.Load(at_item + 84u);
            // Its reflection's map the map its program samples: the item's colour map, or, where its colour reads no map
            // (the bubbles' FaceMat: a register's white by the reflection's alpha), none, its program's map that alpha's.
            const bool own_map = shell_block != 0u && (g_items.Load(shell_block) == third.x || third.x == 0xFFFFFFFFu);
            float4 shell_map;
            const bool sampled = own_map && rt_environment_sample(at_item, normalize(smooth_), 0.0f, shell_map);
            // The census of the glass shells (rt_glue.cpp): candidates, with a block, its map the colour map, sampled.
            rt_count_sum(40u, 1u);
            rt_count_sum(41u, shell_block != 0u ? 1u : 0u);
            rt_count_sum(42u, own_map ? 1u : 0u);
            rt_count_sum(43u, sampled ? 1u : 0u);
            if (sampled) {
                float shell_alpha;
                const float3 shell = rt_program_colour_alpha(program_arena, mesh_at(program_arena) + (program & 0x00FFFFFFu) * 4u, shell_map,
                                                             vertex, g_items.Load(at_item + 64u), g_items.Load(at_item + 100u), coordinate,
                                                             float2(map_per_pixel, level_bias), shell_alpha);
                framed = float4(saturate(shell), kRtShellLeast + (kRtShellMost - kRtShellLeast) * saturate(shell_alpha));
            }
        }
        // A body of water whose colour map is its painted environment (Beach Bowl's and the Floater Land's sea, GxCupMat:
        // the sphere map by the normal plus K0, at the register's alpha): its program on that map read as the draw reads
        // it, by the normal's coordinate. Read through the mesh's coordinate the sea took one texel of the sphere map,
        // and over the sand it read a pale mint where the game paints a deep turquoise.
        if (second && class_ == kClassWater && (g_items.Load(at_item + 92u) & kRtOpticsSea) == 0u) {
            const uint sea_block = g_items.Load(at_item + 84u);
            float4 sea_map;
            if (sea_block != 0u && (g_items.Load(sea_block) == third.x || third.x == 0xFFFFFFFFu) &&
                rt_environment_sample(at_item, normalize(smooth_), 0.0f, sea_map)) {
                float sea_alpha;
                base.rgb = rt_program_colour_alpha(program_arena, mesh_at(program_arena) + (program & 0x00FFFFFFu) * 4u, sea_map, vertex,
                                                   g_items.Load(at_item + 64u), g_items.Load(at_item + 100u), coordinate,
                                                   float2(map_per_pixel, level_bias), sea_alpha);
                paint_alpha = sea_alpha;
            }
        }
    }
    // A code-drawn sea (its draw a site's own shader: no program) in the colour and at the alpha its shader paints it.
    if (second && class_ == kClassWater && (g_items.Load(at_item + 92u) & kRtOpticsSea) != 0u && shaded.z < kMeshNone) {
        const float4 paint = sea_paint(g_items.Load(at_item + 68u), coordinate, map_per_pixel, map_steps, vertex_colour.a, at_item,
                                       normalize(smooth_));
        base.rgb = paint.rgb;
        paint_alpha = paint.a;
    }
    // Falling water and foam (WaterFoam) as what they are: water, its streaks clear and glossy (water's Fresnel mirror
    // of the sky and the sun's glint on the ribbons and the lip), its aerated white rough (droplets scatter light every
    // way). The art's scrolling map says which is where, by its brightness: the foam's density (kFoamClear to
    // kFoamWhite, luminance), the roughness from kFallGloss to 1. The streaks are relief too: the map's brightness as a
    // height, its slope across the map (one texel either way at the pixel's level, along the map's directions on the
    // surface) tilting the shading normal by kFoamRelief, so the ribbons catch the light along their length. A slope is
    // the height's change over its step: at a coarser level the step is that many texels of the first level wide, the
    // tilt that much less (the relief filtered with the map). By the change alone a far fall kept its near tilt at every
    // pixel, each mirroring its own patch of sky: Reverse's and Honeyhive's falls a speckle of white and blue where the
    // game's are soft streaks.
    if (class_ == kClassWaterFoam && third.x != 0xFFFFFFFFu && dot(along_u, along_u) > 0.0f && dot(along_v, along_v) > 0.0f) {
        // The map whose colour the sheet shows (item word 20): its streaks and their cover. Honeyhive's fall reads its
        // streaked map (Fall, intensity as alpha) as its second, warped by its first (an indirect warp map, smooth):
        // by the first the sheet had no streaks and one cover, a flat cream column (e18).
        const uint shown = g_items.Load(at_item + 80u);
        const uint foam_map = shown != 0xFFFFFFFFu ? shown : third.x;
        uint map_width, map_height;
        g_textures[NonUniformResourceIndex(foam_map)].GetDimensions(map_width, map_height);
        // At the level the raster reads it (rt_footprint_level), as the sheet's colour is read.
        const float foot = any(map_steps != 0.0f) ? rt_footprint_level(foam_map, map_steps.xy, map_steps.zw)
                                                  : 0.5f * log2(max(map_per_pixel * float(map_width) * float(map_height), 1.0f));
        const float foam_bias = foam_map == third.x ? rt_map_bias(at_item) : 0.0f;
        const float level = max(foot + foam_bias, 0.0f);
        // The relief at the footprint's level where the map is read at its first level only (kRtFirstLevelBias): the
        // tilt is the tracer's own, filtered by what the pixel covers; at the first level a far fall's every pixel
        // tilted by its own texels.
        const float relief_level = foam_bias <= kRtFirstLevelBias + 0.5f ? max(foot, 0.0f) : level;
        const float2 texel = exp2(relief_level) / float2(max(map_width, 1u), max(map_height, 1u));
        const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
        // The sheet's own surface (rt_waves.hlsli fall_waves_at): its way down (gravity's way on the sheet, the
        // player's down; where the sheet lies level, the map's v), the field on the sheet's plane in the world, so the
        // ribbons stand on the fall and run down it. The art's map is the fall's colour and cover, never its relief: its
        // scrolled, warped streaks as a height tilted the sheet into zig-zag teeth.
        float3 down = -g_up.xyz - smooth_ * dot(-g_up.xyz, smooth_);
        if (!(dot(down, down) > 0.04f)) {
            down = along_v - smooth_ * dot(along_v, smooth_);
        }
        down = dot(down, down) > 1e-12f ? normalize(down) : float3(0.0f, -1.0f, 0.0f);
        const float3 across = cross(smooth_, down);
        const float3 at_world = rt_wave_world(at);
        const float2 sheet_at = float2(dot(at_world, rt_world_dir(across)), dot(at_world, rt_world_dir(down)));
        const float fall_pixel = -at.z * abs(g_ray.x) / max(abs(dot(smooth_, normalize(at))), 0.05f);
        float2 fall_slope;
        float fall_variance, fall_foam;
        fall_waves_at(sheet_at, fall_pixel, fall_slope, fall_variance, fall_foam);
        const float3 tilted = smooth_ - (fall_slope.x * across + fall_slope.y * down);
        const float3 bumped = dot(tilted, tilted) > 1e-12f ? normalize(tilted) : smooth_;
        g_normals[id.xy] = rt_finite(float4(rt_oct(dot(bumped, normal) > 0.05f ? bumped : smooth_), rt_oct(normal)));
        // Its foam where the fall shows white: the colour its program gives (the raster's) by its least channel, as
        // white water is white in every channel and the clear streaks' cyan is not; the map's luminance where no
        // program draws it. By the map's luminance alone Beach Bowl's fall read foam nowhere: a smooth cyan sheet.
        // Where the streaks are in the map's alpha (white art the game blends by it: Honeyhive's fall), the foam is
        // only where that alpha (the map's by the vertex's: a fall's fading edge) covers: by whiteness alone the whole
        // sheet read foam, a grey slab; a map without alpha reads 1. Whiteness alone gave nothing down Beach Bowl's cyan
        // middle (its white-water streaks gone) and all of its lip and splash (solid white walls): it gives the stretch's
        // veil (kFoamSolid), the streaks (the map over its neighbourhood) give the rest.
        // Its foam: the art says where the water churns (the lip, the splash: where the fall shows white over a
        // stretch), read coarse (kFoamNear levels over the footprint: where, never its drawn streaks' teeth); the
        // sheet's own streaks (fall_waves_at, by the flow) carry it down the face, more of them where it churns. The
        // art's alpha and the vertex's (the fall's fading edges) shape the sheet's outline alone, read coarse too.
        const float coarse_level = level + kFoamNear;
        const float4 coarse = g_textures[NonUniformResourceIndex(foam_map)].SampleLevel(g_wrap, coordinate, coarse_level);
        // By the coarse map alone (its least channel and its luminance): the program's colour at the pixel carries
        // the art's warped streaks whole, and through it Beach Bowl's foam kept their zig-zag teeth.
        const float churn = smoothstep(kFoamCoarseClear, kFoamCoarseWhite, 0.5f * (min(coarse.r, min(coarse.g, coarse.b)) + dot(coarse.rgb, luma)));
        const float edge = coarse.a * ((hit_flags & 8u) != 0u && (hit_flags & kHitBaseAlone) == 0u ? vertex_colour.a : 1.0f);
        const float outline = paint_alpha >= 0.0f ? saturate(max(paint_alpha, edge)) : saturate(foam_map == third.x ? max(base.a, edge) : edge);
        const float foam = saturate(kFoamSolid * churn + fall_foam * (kFoamStreaks + (1.0f - kFoamStreaks) * churn)) * saturate(outline);
        // The roughness: the sheet's (kFallGloss to kFoamRough by its foam) over the waves the footprint filtered away.
        g_material[id.xy] = rt_finite(float4(lerp(kFallGloss, kFoamRough, foam) * 255.0f, float(look >> 24u), float((class_ & 15u) | flags),
                                             float(fourth.x >> 24u)) / 255.0f);
    }
    rt_count_sum(35u, gains != 0u ? 1u : 0u);  // pixels de-baked
    // a: over 0.5 where the colour is the mesh's own (its maps and vertices read at the pixel; 0.5 + 0.5 / what its
    // program passes white by, rt_base_alpha), 0 where only the record's is known (no triangle, or a skinned draw:
    // rt_apply.hlsl).
    // The clear layer's: kRtLayerOwn, or from kRtLayerPaint by the game's alpha where its colour is the game's own
    // (rt_common.hlsli; rt_transmit.hlsl lays it over the way through, rt_clear.hlsl a fall's foam and a body of glass).
    const float layer_alpha = shaded.z >= kMeshNone ? 0.0f : paint_alpha >= 0.0f ? kRtLayerPaint + (1.0f - kRtLayerPaint) * saturate(paint_alpha)
                                                                                 : kRtLayerOwn;
    g_base[id.xy] = rt_finite(float4(saturate(base.rgb), second ? layer_alpha : rt_base_alpha(shaded.z < kMeshNone, over)));
    if (second) {
        g_framed[id.xy] = rt_finite(framed);
    }
}
