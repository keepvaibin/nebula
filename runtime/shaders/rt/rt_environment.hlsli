// SPDX-License-Identifier: GPL-3.0-only
// A surface's painted reflection (its draw's environment map) as the tracer reads it: the reflections pass (rt_reflect.hlsl)
// and the clear layer's mirror (rt_clear.hlsl), where a traced ray meets nothing. The pass's item map (g_item_map) names
// the surface: the opaque layer's in the reflections pass, the clear layer's in its own.
#ifndef NEBULA_RT_ENVIRONMENT_HLSLI
#define NEBULA_RT_ENVIRONMENT_HLSLI

// What a surface with a painted reflection mirrors where no ray says otherwise: its own map of it, in linear light, as
// its draw reads it (item word 21: its block, rt_glue.cpp rt_coordinates): the smooth normal `n` (the eye's, unit) made
// the normal the draw's coordinate reads (the eye's, the world's or the model's own: rt_measure.rs ENV_*; the eye's and
// the world's keep the model's scale, as program.hlsli eye_normal_rigid does: a large model repeats its map), then
// through the coordinate's matrix rows as the game made them at this draw (its SRT and effect matrix: Battlerock's
// saucers' streaks where the raster puts them), divided by the third where it has three; the map's level by the lobe's
// roughness. What a traced reflection that meets nothing shows where it is brighter than the sky, and the whole
// reflection past the preset's roughness: the dome alone mirrored open space's black (Space Junk's chrome, black where
// the game shows it bright). False where the item names no such block.
// `vertex`: the surface's vertex colour over the cook's grey (environment_vertex, h.vertex), for a reflection its stage
// multiplies by that colour (rt_env_tint_art).
bool environment_seen(int3 here, float3 n, float roughness, float3 vertex, out float3 seen) {
    seen = float3(0.0f, 0.0f, 0.0f);
    const uint item = g_item_map.Load(here).x;
    const uint at = item != 0u ? g_at.x + (item - 1u) * kItemBytes : 0u;
    float4 sample_;
    if (item == 0u || !rt_environment_sample(at, n, roughness, sample_)) {
        return false;
    }
    seen = rt_lin(sample_.rgb) * rt_env_tint_art(at, vertex);
    return rt_is_finite(seen);
}

// The vertex colour at the screen's pixel `here` (its point `at`, the eye's space) over the cook's grey, as rt_hit_read
// gives a hit's h.vertex: kVertexGrey times its triangle's corners' colours (each de-lit by its gain) by the point's
// weights. Read only for a draw whose painted reflection its stage multiplies by the vertex colour (item word 24 bit
// 25, rt_env_tint_art); 1, the grey its tint was measured at, for any other draw, a draw without vertex colours or a
// pixel whose triangle the visibility buffer does not name. The surface's colour stood for it: a program's, its
// reflection map taken out (C0 + 0 x vertex), black, so the tint's grey for every vertex (RTAAA-021).
static const uint kEnvironmentNoTriangle = 0xFFFFFFFFu;  // the visibility buffer names no triangle (rt_primary_vis.hlsl)
float3 environment_vertex(int3 here, float3 at) {
    const uint2 named = g_item_map.Load(here).xy;
    if (named.x == 0u || named.y == kEnvironmentNoTriangle) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    const uint at_item = g_at.x + (named.x - 1u) * kItemBytes;
    if ((g_items.Load(at_item + 96u) & 0x2000000u) == 0u || (g_items.Load(at_item + 44u) >> 8u & kRtHitVertexColour) == 0u) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    const uint4 first = g_items.Load4(at_item), second = g_items.Load4(at_item + 16u);
    float3 place[3];
    if (!triangle_corners_eye(first, second, g_items.Load(at_item + 40u), named.y, place)) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    const float3 weights = saturate(triangle_weights(place, at));
    const uint arena = first.z, base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, named.y);
    const uint gains = g_items.Load(at_item + 76u);  // item word 19: the vertices' de-light gains
    float3 vc = float3(0.0f, 0.0f, 0.0f);
    for (uint c = 0u; c < 3u; ++c) {
        const uint colour = arena_words(arena, base + first.w + corner[c] * 24u + 12u).x;
        const uint gain = gains != 0u ? arena_word(arena, base + (gains & 0x0FFFFFFFu) * 4u + corner[c] * ((gains >> 28u) * 4u)) : 0u;
        vc += rt_vertex_gain(float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f, gain) * weights[c];
    }
    return vc / max(weights.x + weights.y + weights.z, 1e-6f) * kVertexGrey;
}

#endif
