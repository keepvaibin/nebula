// SPDX-License-Identifier: GPL-3.0-only
// NVIDIA NRD's inputs from the tracer's images (the denoiser tier for every GPU without DLSS-RR; spec 4.2), at the
// picture's size, written where the host runs NRD in place of the tracer's own filters (g_more.z bit 2048, signals
// handed over raw):
//   nrd_pack     IN_VIEWZ (u0): the eye's depth along its axis, positive ahead (the guide's distance on the pixel's
//                  ray); kNrdNone where no surface is.
//                IN_NORMAL_ROUGHNESS (u1, R10G10B10A2_UNORM, NRD's default encodings): the world-space shading
//                  normal octahedral in xy (0 to 1), linear roughness in z, the material's kind in w (materialID / 3:
//                  0 plain, 1 metal, 2 glass, water and foam, 3 what shows itself), so metal, water and grass do not
//                  blend across their edges.
//                IN_MV (u2): (du, dv, dz): the point's move in the picture before, in the picture's units (0 to 1), and
//                  its depth's change (NRD's 2.5D motion; the surface pass's motion: prev - cur).
//                IN_PENUMBRA (u3): SIGMA's: the sun's penumbra at the surface, the occluder's distance times the
//                  tangent of the sun's half angle (SIGMA_FrontEnd_PackPenumbra); kNrdNone where nothing stood.
//                IN_DIFF_RADIANCE_HITDIST, IN_SPEC_RADIANCE_HITDIST for RELAX (u4, u5): the lamps' light (D raw)
//                  and its highlight, with their way (0: RELAX's own estimate).
//   nrd_pack_sh  REBLUR's spherical-harmonic inputs (u0 to u3): the bounce (I raw) and the reflection (R raw), each
//                its light (sh0 rgb) with its hit distance normalised (sh0 a, REBLUR_FrontEnd_GetNormHitDist with
//                NRD's default parameters, kNrdHit*) and its direction's first order (sh1 xyz, the direction times
//                the light's luminance: L1 of the light's luminance), so the resolve keeps the normal maps' detail.
//                The direction: the bounce's from the reservoir's kept point (t15), the reflection's the view
//                reflected about the normal.
// The world from the eye: g_pass_value rows (as rt_rr_guides.hlsl's).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"

Texture2D<float4> g_guide : register(t9);        // eye distance, the object's slot, the normal packed (a 0: no surface)
Texture2D<float4> g_normals : register(t10);     // S.normal: rg the shading normal (rt_oct)
Texture2D<float4> g_material : register(t11);    // S.material: r roughness, g metal, b class and flags (bytes)
Texture2D<float4> g_motion : register(t12);      // xy the move to the picture before (pixels), z the depth there
Texture2D<float4> g_sun_raw : register(t13);     // V raw: a the nearest caster's distance (kNoOccluder: none)
Texture2D<float4> g_lights_raw : register(t14);  // D raw (rt_lights.hlsl: r, -, g, b)
Texture2D<float4> g_lights_spec : register(t15); // its highlight, rgb
Texture2D<float4> g_indirect_raw : register(t16); // I raw (r, hit distance, g, b)
Texture2D<float4> g_reflect_raw : register(t17);  // R raw (rgb, a the ray's length)
Texture2D<uint4> g_gi_reservoirs : register(t18); // rt_indirect.hlsl's reservoirs: xyz the kept point (eye space)

static const float kNrdNone = 65504.0f;            // NRD_FP16_MAX
// REBLUR's hit distance parameters, NRD's defaults (A 3 m, B 0.1, C 20, D -25), the game's units 100 a metre.
static const float kNrdUnitsPerMetre = 100.0f;
static const float4 kNrdHit = float4(3.0f * kNrdUnitsPerMetre, 0.1f, 20.0f, -25.0f);

float3 nrd_world(float3 eye) {
    return float3(dot(g_pass_value[0].xyz, eye), dot(g_pass_value[1].xyz, eye), dot(g_pass_value[2].xyz, eye));
}

float nrd_norm_hit(float hit, float view_z, float roughness) {
    const float f = (kNrdHit.x + abs(view_z) * kNrdHit.y) * lerp(1.0f, kNrdHit.z, saturate(exp2(kNrdHit.w * roughness * roughness)));
    return saturate(hit / f);
}

float nrd_material(uint bits) {
    const uint klass = bits & 15u;
    if (klass == 2u) {
        return 1.0f;  // metal
    }
    if (klass == 3u || klass == 9u || klass == 10u) {
        return 2.0f;  // glass, water, foam
    }
    if (klass == 6u || klass == 7u) {
        return 3.0f;  // what shows itself: emissive, painted
    }
    return 0.0f;
}

float4 nrd_pack_normal_roughness(float3 n, float roughness, float material) {
    const float2 o = rt_oct(n) * 0.5f + 0.5f;
    return float4(o, saturate(roughness), saturate(material / 3.0f));
}

RT_FORMAT(r32f) RWTexture2D<float> g_view_z : register(u0);
RT_FORMAT(rgb10a2) RWTexture2D<float4> g_normal_roughness : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_mv : register(u2);
RT_FORMAT(r16f) RWTexture2D<float> g_penumbra : register(u3);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diff_hit : register(u4);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_spec_hit : register(u5);

[numthreads(8, 8, 1)]
void nrd_pack(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_view_z.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    if (guide.a == 0.0f) {
        g_view_z[id.xy] = kNrdNone;
        g_normal_roughness[id.xy] = float4(0.5f, 0.5f, 1.0f, 0.0f);
        g_mv[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_penumbra[id.xy] = kNrdNone;
        g_diff_hit[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_spec_hit[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    const float3 at = rt_eye_ray(g_ray, float2(id.xy) + 0.5f) * guide.r;
    const float view_z = -at.z;
    const float4 material = g_material.Load(here);
    const uint bits = uint(material.b * 255.0f + 0.5f);
    const float3 n = normalize(nrd_world(rt_unoct(g_normals.Load(here).rg)));
    const float4 motion = g_motion.Load(here);
    g_view_z[id.xy] = rt_finite(view_z);
    g_normal_roughness[id.xy] = rt_finite(nrd_pack_normal_roughness(n, material.r, nrd_material(bits)));
    g_mv[id.xy] = rt_finite(float4(motion.xy / float2(width, height), motion.z > 1.0f ? motion.z - view_z : 0.0f, 0.0f));
    const float occluder = g_sun_raw.Load(here).a;
    g_penumbra[id.xy] = rt_finite(occluder >= kNoOccluder ? kNrdNone : min(occluder * g_sun.w, 32768.0f));
    const float4 d = g_lights_raw.Load(here);
    g_diff_hit[id.xy] = rt_finite(float4(max(float3(d.r, d.b, d.a), 0.0f), 0.0f));
    g_spec_hit[id.xy] = rt_finite(float4(max(g_lights_spec.Load(here).rgb, 0.0f), 0.0f));
}

RT_FORMAT(rgba16f) RWTexture2D<float4> g_diff_sh0 : register(u0);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_diff_sh1 : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_spec_sh0 : register(u2);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_spec_sh1 : register(u3);

[numthreads(8, 8, 1)]
void nrd_pack_sh(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_diff_sh0.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    if (guide.a == 0.0f) {
        g_diff_sh0[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_diff_sh1[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_spec_sh0[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_spec_sh1[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    // The point: the eye's ray times its distance along -z (guide r, as rt_surface.hlsl S.at), not the unit ray's (C3).
    const float3 at = rt_eye_ray(g_ray, float2(id.xy) + 0.5f) * guide.r;
    const float3 look = normalize(at);  // the eye's way to it
    const float view_z = -at.z;
    const float roughness = g_material.Load(here).r;
    const float3 eye_n = rt_unoct(g_normals.Load(here).rg);
    const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
    {
        // I raw and its reservoirs are at half size (the indirect pass's grid, rt_walk.h RtGrid::Half): the pixel's own
        // half-size pixel. At the full-size pixel the pack read a quarter of the picture, stretched (C3).
        const int3 half_at = int3(id.xy / 2u, 0);
        const float4 raw = g_indirect_raw.Load(half_at);
        const float3 light = max(float3(raw.r, raw.b, raw.a), 0.0f);
        const float3 kept = asfloat(g_gi_reservoirs.Load(half_at).xyz);
        const float3 toward = kept - at;
        const float3 dir = dot(toward, toward) > 1e-6f ? normalize(nrd_world(normalize(toward))) : normalize(nrd_world(eye_n));
        g_diff_sh0[id.xy] = float4(light, nrd_norm_hit(raw.g, view_z, 1.0f));
        g_diff_sh1[id.xy] = float4(dir * dot(light, kLum), 0.0f);
    }
    {
        const float4 raw = g_reflect_raw.Load(here);
        const float3 light = max(raw.rgb, 0.0f);
        const float3 dir = normalize(nrd_world(reflect(look, eye_n)));
        g_spec_sh0[id.xy] = float4(light, nrd_norm_hit(max(raw.a, 0.0f), view_z, roughness));
        g_spec_sh1[id.xy] = float4(dir * dot(light, kLum), 0.0f);
    }
}
