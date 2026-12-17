// SPDX-License-Identifier: GPL-3.0-only
// What a pixel of the screen is made of: the surface the surface pass left there (S.material, S.base) with its item's own
// record (rt_material.hlsli), the very surface a ray finds at that point. Every pass that shades a pixel takes it from here:
// the lamps' highlights, the reflections, the sun's highlight, the light on its body and the denoiser's guides.
// Included after g_items is declared.
#ifndef NEBULA_RT_MIRROR_HLSLI
#define NEBULA_RT_MIRROR_HLSLI

#include "rt_material.hlsli"
#include "rt_sampling.hlsli"

static const uint kMirrorGloss = 1u, kMirrorMetal = 2u, kMirrorGlass = 3u, kMirrorEmissive = 6u, kMirrorPainted = 7u,
                  kMirrorWater = 9u, kMirrorFoam = 10u;

// sRGB's decode: its own name, this header stands without rt_common.hlsli.
float3 mirror_lin(float3 c) {
    c = max(c, 0.0f);
    return lerp(pow((c + 0.055f) / 1.055f, 2.4f), c / 12.92f, step(c, 0.04045f));
}

// The surface at a pixel: `item` its item from 1 (0: not known, plain matter of index 1.5), `material` S.material (r
// roughness, g metalness), `colour` S.base (sRGB).
PbrSurface mirror_surface(uint item, float4 material, float3 colour) {
    const float3 none = float3(0.0f, 0.0f, 0.0f);
    if (item == 0u) {
        return shade_surface_of(shade_material(mirror_lin(colour), material.r, material.g, kShadeIorDefault, none, kShadeBehindOpaque));
    }
    const uint at = g_at.x + (item - 1u) * kItemBytes;
    const RtMaterial m = rt_material(at, g_items.Load4(at), g_items.Load4(at + 32u), g_items.Load4(at + 48u));
    return rt_surface_at(m, mirror_lin(colour), material.r, material.g, none);
}

// Whether a surface has a clear coat on it, by its item alone.
bool mirror_coated(uint item) {
    const uint named = item != 0u ? g_items.Load(g_at.x + (item - 1u) * kItemBytes + 72u) : 0u;
    return (named & kRtRecordFlag) != 0u && pbr_u8(g_items.Load((named & ~kRtRecordFlag) * 64u + 16u), 16u) > 0.0f;
}

// The roughness up to which the reflections pass traces a lobe (rt_reflect.hlsl): past it the lobe is so wide that
// the sky and bounce light I stands for what it mirrors (Lumen's cut).
static const float kTracedRoughHigh = 0.7f, kTracedRoughMedium = 0.5f;

// Whether a pixel's class takes light at all (an emissive or painted surface shows itself: no lobe).
bool mirror_lit(uint bits) {
    const uint klass = bits & 15u;
    return klass != kMirrorEmissive && klass != kMirrorPainted;
}

// The sun's highlight on a pixel, demodulated (over lobes.mirror) as the specular picture holds it, per unit of the
// sun's light on a face square to it: `n` the shading normal toward the eye, `v` toward the eye, `sun` toward the sun,
// `spread` the sun disc's radius over its distance (g_sun.w).
float3 mirror_sun_spec(ShadeMaterial m, ShadeLobes lobes, float3 n, float3 v, float3 sun, float spread) {
    return shade_highlight(m, lobes, n, v, sun, spread) / max(lobes.mirror, float3(1e-3f, 1e-3f, 1e-3f));
}

// The ways a surface mirrors, as one signal: a ray leaves by its own face's lobe or its coat's, each as often as the light it
// carries, and what it finds is weighed so that the sum over both, times pbr_mirrors, is what the two faces show.
// `u` uniform. `rough` the lobe's that was chosen; `weight` what the ray's light is times.
void mirror_choose(PbrSurface s, PbrLook o, float u, RT_OUT(float) rough, RT_OUT(float3) weight) {
    rough = s.roughness;
    weight = float3(1.0f, 1.0f, 1.0f);
    if (o.coat > 0.0f) {
        const float3 all = max(pbr_mirrors(o), float3(1e-4f, 1e-4f, 1e-4f));
        const float coat = o.coat / max(o.coat + pbr_luminance(o.mirror), 1e-6f);
        const bool top = u < coat;
        rough = top ? s.coat_roughness : s.roughness;
        weight = top ? float3(1.0f, 1.0f, 1.0f) * (o.coat / coat) / all : o.mirror / (1.0f - coat) / all;
    }
}

#endif
