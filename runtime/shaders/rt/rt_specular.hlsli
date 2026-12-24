// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The opaque layer's specular picture, a part of the composite (rt_apply.hlsl adds it to the light on the body): what the surface's faces mirror, its own and its
// clear coat's: their shares of even light (pbr_mirrors) times what they see, and the sun's highlight. What they see comes over what the surface mirrors, so it is
// multiplied by that here, once: the reflections, with the sky's and the bounce's light where no lobe is traced, and the lamps' highlights, as the denoiser leaves
// them or as this frame's rays have them.
//   The sun's highlight: the closure's own lobes widened by the disc (pbr_lit_by), times the sun's light on a face square to it and its visibility V. It is the
//   sun's mirror image: no ray adds the disc.
// The surface is the pixel's whole one (rt_mirror.hlsli mirror_surface). Glass and water on the second layer are rt_transmit.hlsl's and rt_clear.hlsl's.
#ifndef NEBULA_RT_SPECULAR_HLSLI
#define NEBULA_RT_SPECULAR_HLSLI

#include "rt_mirror.hlsli"

// rgb the picture, a what the faces leave of white light. `n` the normal the pixel is shaded by, toward the eye; `look` the way from the eye; `shares` its look by
// the two (mirror_look); `seen` what its faces see, `about` the light from every side; `v` the sun's visibility, less what the surface's own relief keeps from it.
float4 rt_specular_picture(Texture2D<float4> guides, Texture2D<float4> normals, int2 pixel, float4 guide, float3 n, float3 look, PbrSurface made, PbrLook shares,
                           float3 seen, float3 about, float3 v) {
    const float3 mirrors = pbr_mirrors(shares);
    float3 to_eye, to_sun;
    rt_in_frame(n, -look, rt_sun_about(n), to_eye, to_sun);
    const PbrTurn turn = mirror_turn(guides, normals, pixel, guide, n);
    to_eye = pbr_turned(to_eye, turn);
    to_sun = pbr_turned(to_sun, turn);
    const PbrSurface lit = pbr_lit_on(made, g_sun.w, turn.by);
    const PbrLook wide = pbr_look_lit(lit, shares);
    // The paint's own broad highlight is a veil too, and goes with what it mirrors; its coat's sharp one stays the sun's.
    // A planet that lights a stage is in the mirror's own picture, as bright as the eye sees it. Its light on top of that, a highlight as
    // wide as it is, lay as a grey veil over all paint and made black grey; metal, whose colour is its mirror, keeps it.
    const float shines = rt_body_wide(g_sun.w) ? made.metalness : 1.0f;
    const float3 sun = kPbrPi * g_sun_light.rgb * v * shines, broad = pbr_light_mirror(lit, wide, to_eye, to_sun) * sun;
    const float3 sharp = pbr_light_coat(lit, wide, to_eye, to_sun) * sun;
    return rt_finite(float4(mirror_in_paint(made, shares, mirrors * seen + broad, about) + sharp, saturate(1.0f - pbr_luminance(mirrors))));
}

#endif  // NEBULA_RT_SPECULAR_HLSLI
