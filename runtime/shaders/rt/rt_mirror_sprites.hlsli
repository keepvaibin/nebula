// SPDX-License-Identifier: GPL-3.0-only
// The particles on a mirror ray's way, shared by the opaque layer's mirrors (rt_reflect.hlsl) and the clear
// layer's (rt_clear.hlsl: the Observatory's glass floor showed Rosalina without her bubble). Needs rt_shade.hlsli.
#ifndef NEBULA_RT_MIRROR_SPRITES
#define NEBULA_RT_MIRROR_SPRITES

// The particles on the ray's way (rt_glue.cpp rt_mirror_sprites; g_clip.w their block, 0 none): the game draws its
// effects over the picture, so a ray met none, and the glass floor showed Rosalina without her bubble (RTQA-024). Each
// a square of its half side facing the ray, read from its sprite map and coloured as the raster colours it
// (particle.hlsl: its colour mode, prm and env); hidden where the ray met a thing before the near side of its round. One
// that adds adds its light; the others lie over what the ray met by their weighted mean (their order along the ray is
// not kept: few overlap in a mirror).
// The sprite's look word (z): its colour mode (bits 0-7), kSpriteAdds, kSpriteAlphaPrm (its alpha the prim colour's
// alone, not the map's by it), kSpriteHasMask (a second map, TEX(3), masks it: particle.hlsl flags bit 2, c and a by
// its colour and alpha) and that map's index in bits 12-31. Rosalina's aura is an opaque rainbow square in its first
// map shaped into soft sparkles by the second: by the first alone a mirror drew it as hard rainbow squares.
static const uint kSpriteAdds = 1u << 8u, kSpriteAlphaPrm = 1u << 9u, kSpriteHasMask = 1u << 10u, kSpritesMost = 128u;
float4 sprite_rgba(uint w) {
    return float4(float(w >> 24u), float(w >> 16u & 255u), float(w >> 8u & 255u), float(w & 255u)) / 255.0f;
}
float3 mirror_sprites(float3 from, float3 dir, float reach, float cone, float3 behind) {
    if (g_clip.w == 0u) {
        return behind;
    }
    const uint head = g_at.x + g_clip.w;
    const uint count = min(g_items.Load(head), kSpritesMost);
    const float3 hint = abs(dir.y) < 0.9f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 across = normalize(cross(hint, dir));
    const float3 up = cross(dir, across);
    float3 added = float3(0.0f, 0.0f, 0.0f), laid = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f, clear = 1.0f;
    [loop] for (uint i = 0u; i < count; ++i) {
        const uint at = head + 16u + i * 32u;
        const float4 place = asfloat(g_items.Load4(at));
        const float t = dot(place.xyz - from, dir);
        if (t <= 0.0f || t - place.w >= reach) {
            continue;
        }
        const float3 off = from + dir * t - place.xyz;
        const float2 q = float2(dot(off, across), dot(off, up)) / place.w;
        if (abs(q.x) >= 1.0f || abs(q.y) >= 1.0f || t - place.w * sqrt(max(1.0f - dot(q, q), 0.0f)) >= reach) {
            continue;
        }
        const uint4 look = g_items.Load4(at + 16u);
        float4 map = float4(1.0f, 1.0f, 1.0f, 1.0f);
        if (look.w != 0xFFFFFFFFu) {
            const uint texture = look.w & kRtMapIndex;
            uint w, h;
            g_textures[NonUniformResourceIndex(texture)].GetDimensions(w, h);
            const float level = max(log2(max(cone * t / (2.0f * place.w) * float(max(w, h)), 1e-6f)), 0.0f);
            map = g_textures[NonUniformResourceIndex(texture)].SampleLevel(g_wrap, float2(0.5f + 0.5f * q.x, 0.5f - 0.5f * q.y), level);
        }
        const float4 prm = sprite_rgba(look.x);
        const float3 env = sprite_rgba(look.y).rgb;
        float3 c = prm.rgb;
        switch (look.z & 255u) {
        case 1u: c = map.rgb; break;
        case 2u: c = prm.rgb * map.rgb; break;
        case 3u: c = lerp(prm.rgb, float3(1.0f, 1.0f, 1.0f), map.rgb); break;
        case 4u: c = lerp(env, prm.rgb, map.rgb); break;
        case 5u: c = env + prm.rgb * map.rgb; break;
        default: break;
        }
        float a = (look.z & kSpriteAlphaPrm) != 0u ? prm.a : saturate(map.a * prm.a);
        if ((look.z & kSpriteHasMask) != 0u) {
            const uint mask = look.z >> 12u;
            uint w2, h2;
            g_textures[NonUniformResourceIndex(mask)].GetDimensions(w2, h2);
            const float level2 = max(log2(max(cone * t / (2.0f * place.w) * float(max(w2, h2)), 1e-6f)), 0.0f);
            const float4 t3 = g_textures[NonUniformResourceIndex(mask)].SampleLevel(g_wrap, float2(0.5f + 0.5f * q.x, 0.5f - 0.5f * q.y), level2);
            c *= t3.rgb;
            a *= t3.a;
        }
        const float3 light = rt_lin(saturate(c)) * a;
        if ((look.z & kSpriteAdds) != 0u) {
            added += light;
        } else {
            laid += light;
            weight += a;
            clear *= 1.0f - a;
        }
    }
    return behind * clear + (weight > 1e-4f ? laid / weight * (1.0f - clear) : float3(0.0f, 0.0f, 0.0f)) + added;
}

#endif
