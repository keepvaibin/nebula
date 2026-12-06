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
bool environment_seen(int3 here, float3 n, float roughness, out float3 seen) {
    seen = float3(0.0f, 0.0f, 0.0f);
    const uint item = g_item_map.Load(here).x;
    const uint at = item != 0u ? g_at.x + (item - 1u) * kItemBytes : 0u;
    const uint block = item != 0u ? g_items.Load(at + 84u) : 0u;
    if (block == 0u) {
        return false;
    }
    const uint4 head = g_items.Load4(block);
    if ((head.w & kCoordEnvironment) == 0u) {
        return false;
    }
    const float4 c0 = asfloat(g_items.Load4(block + 16u)), c1 = asfloat(g_items.Load4(block + 32u)), c2 = asfloat(g_items.Load4(block + 48u));
    // The draw's matrix (word 7): its place rows, or for a draw whose vertices name their own (word 10) the first
    // matrix's normal rows, as program.hlsli eye_normal_skinned reads them. Its scale is the cube root of its volume.
    const uint row = mesh_at(8u) + g_items.Load(at + 28u) * 16u + (g_items.Load(at + 40u) != 0u ? 48u : 0u);
    const float3x3 m = float3x3(asfloat(g_rows.Load3(row)), asfloat(g_rows.Load3(row + 16u)), asfloat(g_rows.Load3(row + 32u)));
    const float scale = pow(max(abs(determinant(m)), 1e-12f), 1.0f / 3.0f);
    const uint space = head.y & 3u;
    float3 e = n * scale;  // ENV_EYE
    if (space == 1u) {
        e = normalize(mul(n, m));  // the model's own: the place rows turned back (transpose), unit as its vertices hold it
    } else if (space == 2u) {
        e = rt_sharc_world_dir(n) * scale;
    }
    const float4 c = float4(e, 1.0f);
    const float q = (head.y & 4u) != 0u ? dot(c, c2) : 1.0f;
    if (!(abs(q) > 1e-6f)) {
        return false;
    }
    float2 uv = float2(dot(c, c0), dot(c, c1)) / q;
    const uint map = head.x;
    uint map_width, map_height;
    g_textures[NonUniformResourceIndex(map)].GetDimensions(map_width, map_height);
    // Addressed as the draw samples its map (block word 2: s | t << 2; 0 clamp, 1 repeat, 2 mirror), the passes' own
    // sampler repeating: a large model's coordinate runs far past the map, and a clamped map reads its edge there where
    // a repeated one reads its streaks again (Space Junk's chrome sides: dark with light streaks, the raster's silver).
    [unroll] for (uint axis = 0u; axis < 2u; ++axis) {
        const uint mode = head.z >> (axis * 2u) & 3u;
        const float size = float(max(axis == 0u ? map_width : map_height, 1u));
        if (mode == 0u) {
            uv[axis] = clamp(uv[axis], 0.5f / size, 1.0f - 0.5f / size);
        } else if (mode == 2u) {
            const float folded = uv[axis] - 2.0f * floor(uv[axis] * 0.5f);  // 0 to 2
            uv[axis] = folded > 1.0f ? 2.0f - folded : folded;
        }
    }
    const float level = roughness * log2(float(max(max(map_width, map_height), 1u)));
    seen = rt_lin(g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, uv, level).rgb) * rt_env_tint(at);
    return rt_is_finite(seen);
}

#endif
