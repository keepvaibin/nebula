// SPDX-FileCopyrightText: 2026 keepvaibin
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
// not kept: few overlap in a mirror). The ray finds them in the scene's structure (kMaskParticles), where each is an
// eight-sided body round its square turned every way (rt_pose_pass.h ParticleQuads): however many the frame has, a ray
// reads only those it passes. It leaves each body by one face, the one whose way out goes with the ray.
// The sprite's look word (z): its colour mode (bits 0-7), kSpriteAdds, kSpriteAlphaPrm (its alpha the prim colour's
// alone, not the map's by it), kSpriteHasMask (a second map, TEX(3), masks it: particle.hlsl flags bit 2, c and a by
// its colour and alpha) and that map's index in bits 12-31. Rosalina's aura is an opaque rainbow square in its first
// map shaped into soft sparkles by the second: by the first alone a mirror drew it as hard rainbow squares.
static const uint kSpriteAdds = 1u << 8u, kSpriteAlphaPrm = 1u << 9u, kSpriteHasMask = 1u << 10u, kSpriteMist = 1u << 11u;
static const uint kSpriteBytes = 48u, kSpriteFaces = 8u, kSpriteHead = 48u;  // rt_walk.h kSpriteHeadWords
static const float kSpriteReach = 2.4494898f;     // rt_pose_pass.h kParticleReach
static const float kSpriteLightMost = 4.0f;      // rt_particles.h kRtSpriteLightMost
static const float kSpriteManyTimes = 0.75f;     // particle_shapes.hlsl PARTICLE_MANY_TIMES
float4 sprite_rgba(uint w) {
    return float4(float(w >> 24u), float(w >> 16u & 255u), float(w >> 8u & 255u), float(w & 255u)) / 255.0f;
}
float3 sprite_unit10(uint w) {
    return float3(float(w & 1023u), float(w >> 10u & 1023u), float(w >> 20u & 1023u)) / 1023.0f;
}
// The light the sprite shows for a ray along `dir`, by its draw's (rt_particles.h RtSpriteLight): what particle.hlsl and
// particle_shapes.hlsl's particle_light give it for the eye, here for the ray. `peak`: its brightest channel as painted.
float3 sprite_light(uint4 light, float3 dir, float peak) {
    const float gain = max(float(light.w & 0xFFFFu) / 16.0f, 1.0f);
    const float g = float(light.w >> 16u & 255u) / 255.0f, scatter = float(light.w >> 24u) / 255.0f;
    float3 about = sprite_unit10(light.x), direct = sprite_unit10(light.y);
    about *= about * kSpriteLightMost;
    direct *= direct * kSpriteLightMost;
    const float3 key = sprite_unit10(light.z) * 2.0f - 1.0f;
    const float turn = max(1.0f + g * g - 2.0f * g * dot(key, dir), 1e-4f);
    const float once = min((1.0f - g * g) / (turn * sqrt(turn)), 4.0f);
    const float wrapped = 0.35f + 0.65f * saturate((0.5f - dot(dir, key)) / 1.5f);
    const float3 taken = about * (1.0f - 0.3f * dot(dir, g_up.xyz)) + direct * lerp(once, wrapped, kSpriteManyTimes);
    return lerp(float3(1.0f, 1.0f, 1.0f), clamp(taken, 0.15f, 3.0f), scatter) * lerp(1.0f, gain, peak * peak);
}
float3 mirror_sprites(float3 from, float3 dir, float reach, float cone, float3 behind) {
    if (g_clip.w == 0u) {
        return behind;
    }
    const uint head = g_at.x + g_clip.w;
    const uint count = g_items.Load(head);
    const float widest = asfloat(g_items.Load(head + 4u));
    // The box every square lies in (rt_walk.cpp sprite_head): a ray clear of it meets none of them, however they turn, and the scene's
    // structure, which a ray walks from its start to its reach, is not asked.
    {
        const float3 low = asfloat(g_items.Load3(head + 16u)), high = asfloat(g_items.Load3(head + 32u));
        const float3 along = float3(abs(dir.x) > 1e-12f ? dir.x : 1e-12f, abs(dir.y) > 1e-12f ? dir.y : 1e-12f, abs(dir.z) > 1e-12f ? dir.z : 1e-12f);
        const float3 a = (low - from) / along, b = (high - from) / along;
        const float3 in_ = min(a, b), out_by = max(a, b);
        if (max(max(in_.x, in_.y), max(in_.z, 0.0f)) > min(min(out_by.x, out_by.y), min(out_by.z, reach + widest))) {
            return behind;
        }
    }
    const float3 hint = abs(dir.y) < 0.9f ? float3(0.0f, 1.0f, 0.0f) : float3(1.0f, 0.0f, 0.0f);
    const float3 across = normalize(cross(hint, dir));
    const float3 up = cross(dir, across);
    float3 added = float3(0.0f, 0.0f, 0.0f), laid = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f, clear = 1.0f;
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = dir;
    ray.TMin = 0.0f;
    ray.TMax = reach + widest * (1.0f + kSpriteReach);  // a square before the reach may have its body's far side past it
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskParticles, ray);
    while (query.Proceed()) {
        const uint primitive_ = query.CandidatePrimitiveIndex();
        const uint i = primitive_ / kSpriteFaces, face = primitive_ % kSpriteFaces;
        // The face's way out, along the eye's axes by its bits: the ray comes in by the faces against it.
        const float3 out_ = float3((face & 1u) != 0u ? 1.0f : -1.0f, (face & 2u) != 0u ? 1.0f : -1.0f, (face & 4u) != 0u ? 1.0f : -1.0f);
        if (i >= count || dot(out_, dir) <= 0.0f) {
            continue;
        }
        const uint at = head + kSpriteHead + i * kSpriteBytes;
        const float4 place = asfloat(RT_WIDE(g_items, at));
        const float t = dot(place.xyz - from, dir);
        if (t <= 0.0f || t - place.w >= reach) {
            continue;
        }
        const float3 off = from + dir * t - place.xyz;
        const float2 q = float2(dot(off, across), dot(off, up)) / place.w;
        if (abs(q.x) >= 1.0f || abs(q.y) >= 1.0f || t - place.w * sqrt(max(1.0f - dot(q, q), 0.0f)) >= reach) {
            continue;
        }
        const uint4 look = RT_WIDE(g_items, at + 16u);
        float4 map = float4(1.0f, 1.0f, 1.0f, 1.0f);
        if (look.w != 0xFFFFFFFFu) {
            const uint texture = look.w & kRtMapIndex;
            uint w, h;
            g_textures[NonUniformResourceIndex(texture)].GetDimensions(w, h);
            const float level = max(log2(max(cone * t / (2.0f * place.w) * float(max(w, h)), 1e-6f)), 0.0f);
            const bool mist = (look.z & kSpriteMist) != 0u;  // particle.hlsl particle_mist, its drops too fine for a mirror
            map = g_textures[NonUniformResourceIndex(texture)].SampleLevel(g_wrap, float2(0.5f + 0.5f * q.x, 0.5f - 0.5f * q.y), mist ? max(level, 3.0f) : level);
            map.a *= mist ? 1.0f - smoothstep(0.5f, 1.0f, length(q)) : 1.0f;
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
        c = saturate(c);
        const float3 light = rt_lin(c) * sprite_light(RT_WIDE(g_items, at + 32u), dir, max(c.r, max(c.g, c.b))) * a;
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
