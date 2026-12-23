// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a varnish mirrors of a sky that is drawn darker than it lights. Plain arithmetic: rt_reference_tests.cpp runs the same text.
// Under a black sky the shade is lit by a soft glow no one sees (rt_sky.hlsli rt_sky_glow), so that things stay readable. A metal
// has nothing but its mirror, and shows it. A varnished or polished stone mirrors a twenty-fifth of what is before it over its own
// colour: with the glow in that, a grey veil lay on it, two fifths of all that Good Egg's dark marble showed, and its warm squares
// went grey. So such a face mirrors the sky nearly as it is drawn, and its body is lit by the glow in full.
#ifndef NEBULA_RT_VARNISH_HLSLI
#define NEBULA_RT_VARNISH_HLSLI

static const float kRtVarnishGlow = 0.25f;  // of the glow, what a face without metal mirrors
static float g_mirror_metal = 1.0f;         // how much of a metal the face is that a looking ray left from

// `sky` what the ray would bring of the lighting sky, `glow` the glow in it that way.
float3 rt_varnish_sky(float3 sky, float3 glow, float metal) {
    const float3 left = sky - glow * ((1.0f - kRtVarnishGlow) * (1.0f - clamp(metal, 0.0f, 1.0f)));
    return max(left, float3(0.0f, 0.0f, 0.0f));
}

#endif
