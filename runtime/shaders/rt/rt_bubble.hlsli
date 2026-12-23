// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The index a clear face is met at and what it mirrors (rt_shade.hlsli, rt_clear.hlsl; the host's test compiles this text
// too). A bubble under water is a ball of air in water, index 1 / 1.333 across its face: past asin(1 / 1.333) = 48.6
// degrees no light gets through, so the outer quarter of its radius is a whole mirror, a silver ring of what lies about
// it, and its middle mirrors 2 % and shows through.
#ifndef NEBULA_RT_BUBBLE_HLSLI
#define NEBULA_RT_BUBBLE_HLSLI

static const float kRtWaterIor = 1.333f, kRtAirMost = 1.05f;

// A body's index against water about it. A body of air (a record's 1.01, under kRtAirMost) is air: 1.
float rt_ior_in_water(float ior) {
    return (ior < kRtAirMost ? 1.0f : ior) / kRtWaterIor;
}

// Fresnel's share reflected at a face of relative index `eta` met at cosine `c` (Schlick's, at the wider of the two
// angles): 1 past the critical angle where eta is under 1.
float rt_fresnel_seen(float eta, float c) {
    c = saturate(c);
    if (eta < 1.0f) {
        const float s2 = (1.0f - c * c) / (eta * eta);
        if (s2 >= 1.0f) {
            return 1.0f;
        }
        c = sqrt(1.0f - s2);
    }
    const float r = (eta - 1.0f) / (eta + 1.0f);
    const float g = 1.0f - c;
    return r * r + (1.0f - r * r) * g * g * g * g * g;
}

#endif
