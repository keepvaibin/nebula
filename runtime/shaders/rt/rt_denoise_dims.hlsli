// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The specular signal stands over what the pixel's surface mirrors, and the composite multiplies it by that (rt_reflect_out.hlsl). A surface that mirrors next to
// nothing stands over next to nothing: a lamp's highlight there is hundreds of times its light, and the filters would lay it on a neighbour that mirrors more. So
// between them the signal is over kDenoiseMirrors at the least: the first pass takes it down by this share (rt_denoise_preblur.hlsl), the composite divides by the
// same. By the surface's own index and roughness as the eye meets it, whatever its colour: a metal's is never this dim.
// Included after g_items is declared.
#ifndef NEBULA_RT_DENOISE_DIMS_HLSLI
#define NEBULA_RT_DENOISE_DIMS_HLSLI

#include "rt_mirror.hlsli"

static const float kDenoiseMirrors = 0.04f, kDenoiseDimsLeast = 0.025f;
float denoise_dims(uint item, float4 material, float4 normals, float3 look) {
    const float3 smooth_ = rt_unoct(normals.rg), n = dot(smooth_, look) < 0.0f ? smooth_ : rt_unoct(normals.ba);
    const PbrSurface made = mirror_surface(item, material, float3(1.0f, 1.0f, 1.0f));
    return clamp(pbr_luminance(pbr_mirrors(mirror_look(item, made, -dot(n, look), 0.0f, kRtFlat))) / kDenoiseMirrors, kDenoiseDimsLeast, 1.0f);
}

#endif  // NEBULA_RT_DENOISE_DIMS_HLSLI
