// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a pixel of the screen is made of: the surface the surface pass left there (S.material, S.base) with its item's own
// record (rt_material.hlsli), the very surface a ray finds at that point. Every pass that shades a pixel takes it from here:
// the lamps' highlights, the reflections, the sun's highlight, the light on its body and the denoiser's guides.
// Included after g_items is declared.
#ifndef NEBULA_RT_MIRROR_HLSLI
#define NEBULA_RT_MIRROR_HLSLI

#include "rt_wide.hlsli"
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
    const RtMaterial m = rt_material(at, RT_WIDE(g_items, at), RT_WIDE(g_items, at + 32u), RT_WIDE(g_items, at + 48u));
    return rt_surface_at(m, mirror_lin(colour), material.r, material.g, none);
}

// What its faces show of the light on them, `item` as mirror_surface's.
PbrLook mirror_look(uint item, PbrSurface made, float nv, float thickness, float bend) {
    if (item == 0u) {
        return pbr_look(made, nv, thickness, bend);
    }
    return rt_item_look(g_at.x + (item - 1u) * kItemBytes, made, nv, thickness, bend);
}

// How the surface turns within the pixel (pbr_lit_on): its normal against its neighbours' on the screen, the nearer of the two
// each way, so a crease beside the pixel is none of its own. `n` the normal it is shaded by; `guides`, `normals` S.guide and
// S.normal. Smooth normals against smooth normals: a pixel shaded by its flat face (its smooth normal turned from the eye)
// does not turn. Its face against its neighbours' smooth normals read as a sharp bend, the sun's highlight a pale patch.
float3 mirror_turn_step(Texture2D<float4> guides, Texture2D<float4> normals, int2 pixel, int2 by, float4 guide, float3 n) {
    float3 least = float3(0.0f, 0.0f, 0.0f);
    float far2 = 1.0f;  // past a radian: another face
    [unroll] for (int side = -1; side <= 1; side += 2) {
        const int2 at = pixel + by * side;
        const float4 near = guides.Load(int3(at, 0));
        if (near.a != 0.0f && near.g == guide.g && near.b == guide.b) {
            const float3 turn = rt_unoct(normals.Load(int3(at, 0)).rg) - n;
            if (dot(turn, turn) < far2) {
                far2 = dot(turn, turn);
                least = turn;
            }
        }
    }
    return least;
}
PbrTurn mirror_turn(Texture2D<float4> guides, Texture2D<float4> normals, int2 pixel, float4 guide, float3 n) {
    if (dot(rt_unoct(normals.Load(int3(pixel, 0)).rg), n) < 0.9999f) {
        return pbr_turn(float2(0.0f, 0.0f), float2(0.0f, 0.0f));
    }
    float3 t, b;
    rt_basis(n, t, b);
    const float3 across = mirror_turn_step(guides, normals, pixel, int2(1, 0), guide, n);
    const float3 down = mirror_turn_step(guides, normals, pixel, int2(0, 1), guide, n);
    return pbr_turn(float2(dot(across, t), dot(across, b)), float2(dot(down, t), dot(down, b)));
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
// `u` uniform: a pass that is filtered gives the samples' own, rt_sample(px, g_more.y, kSampleCoat).x, so that beside each other
// and frame by frame the two faces take turns; a number of the pixel's own stream left clumps of one face alone. `rough` the
// lobe's that was chosen; `weight` what the ray's light is times.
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
// What a painted surface under a clear coat mirrors (`mirrored`, its share in it), in the paint's colour up to three
// times the paint's own light (`light`: from every side, without the sun): a wall in the shade wore the pale floor, or a blue sky, as a grey veil,
// and a green or rusty thing lost its colour. What is brighter than that, and all on white or black paint, stays as it is.
float3 mirror_in_paint(PbrSurface s, PbrLook o, float3 mirrored, float3 light) {
    const float own = pbr_luminance(o.diffuse * light), seen = pbr_luminance(mirrored);
    const float faint = o.coat > 0.0f ? saturate(4.0f * own / max(own + seen, 1e-6f)) * (1.0f - s.metalness) : 0.0f;
    return mirrored * lerp(float3(1.0f, 1.0f, 1.0f), pbr_hue(s.albedo), faint);
}
// A ray's way in the lobe mirror_choose chose, by one draw (`u`: the samples' own pair whole in it, never drawn again); its light is
// times `weight` as well. Over the draws a mean of the light by the lobe, as rt_ggx_way's is. A way under the geometric face is the
// caller's to lay along it (rt_reflect.hlsl kReflectLift). `rough` under 0.03: the mirror's own.
float3 mirror_way(float3 n, float3 v, float rough, float2 u, RT_OUT(float) weight) {
    weight = 1.0f;
    if (rough < 0.03f) {
        return reflect(-v, n);
    }
    const float3 l = rt_ggx_way_weighed(n, v, rough * rough, u, weight);
    const float2 whole = pbr_dfg(max(dot(n, v), 0.0f), rough);
    weight /= max(whole.x + whole.y, 1e-4f);
    return l;
}

#endif
