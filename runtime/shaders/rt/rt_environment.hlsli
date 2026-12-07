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
// `art`: the surface's colour in linear light, for a reflection that takes its hue (rt_env_tint_art).
bool environment_seen(int3 here, float3 n, float roughness, float3 art, out float3 seen) {
    seen = float3(0.0f, 0.0f, 0.0f);
    const uint item = g_item_map.Load(here).x;
    const uint at = item != 0u ? g_at.x + (item - 1u) * kItemBytes : 0u;
    float4 sample_;
    if (item == 0u || !rt_environment_sample(at, n, roughness, sample_)) {
        return false;
    }
    seen = rt_lin(sample_.rgb) * rt_env_tint_art(at, art);
    return rt_is_finite(seen);
}

#endif
