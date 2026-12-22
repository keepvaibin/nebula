// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The light every surface of a frame takes, one rule for the screen (rt_apply.hlsl), the hits (rt_shade.hlsli), the
// reflections' rough lobe (rt_reflect_out.hlsl) and the radiance cache (rt_sharc.hlsl): the stage's one sun by its
// visibility and n.l, the lamps, and the sky's and the bounce's light as they were traced. There is nothing else. No
// draw has a light set of its own, no colour is laid under the shade, and a face that no light reaches shows black: a
// dark stage is lit by the bodies, the sky and the lamps its record gives it (data/celestial.tsv), where every other
// surface is; a closed room by the light its own air carries (rt_room.hlsli).
#ifndef NEBULA_RT_AMBIENT_HLSLI
#define NEBULA_RT_AMBIENT_HLSLI

#include "rt_sky.hlsli"
#include "rt_room.hlsli"

// The sun's diffuse light on a face at `facing` (its n.l, or the share of the sun a thin sheet passes), before its
// visibility.
float3 rt_sun_on(float facing) {
    return rt_sun_light() * saturate(facing);
}

// How open a point is to the sky and the bounce: what it takes (`o`) over the sky's mean, 0 to 1.
float rt_open_share(float3 o) {
    const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
    return saturate(dot(max(o, 0.0f), luma) / max(dot(rt_sky_mean(), luma), 1e-6f));
}

#endif
