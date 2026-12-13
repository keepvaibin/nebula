// SPDX-License-Identifier: GPL-3.0-only
// The water's optics (audit 03 §5.4-§5.6, §6.2-§6.3, R1): what a surface sample does with light. Shared by the
// surface's hit shading, the caustics splat and the waterfall's material pass.
//
//   fresnel_dielectric       the exact unpolarized dielectric Fresnel (water n = 1.333; total internal reflection
//                            past 48.6 degrees from below), as water_plan.cpp's.
//   beer_lambert             transmittance exp(-sigma_t d) per channel; sigma per unit (per metre / 100).
//   henyey_greenstein        the phase function, g = 0.9 (forward scattering of suspended matter).
//   single_scatter           the sun's light scattered once into a view ray under the surface, in closed form for a
//                            homogeneous medium (the sun's own path lengthening with depth included).
//   R1                       the expected-contribution path cut: a path is traced when weight x its prefiltered
//                            radiance is at least 5% of the sample's expected total, and otherwise takes that
//                            prefiltered value, never zero (water_plan.cpp decide_paths, shade_paths; T18).
//   foam                     the folding (Jacobian < 1) and shore-wash terms.
//   wet sand                 the bed above the waterline that the swash wetted: darker and smoother.
//   meniscus, Snell's window the eye at the surface: the waterline's line, and the window's edge from below.
//   flow                     two-phase flow advection (Vlachos 2010) for the falls' normals.
//   aeration                 a fall's white water down its length: a(s) = 1 - exp(-s / L_a); roughness 0.05 -> 0.5,
//                            opacity 0.2 -> 0.9 (§6.3).
#ifndef NEBULA_WATER_OPTICS_HLSLI
#define NEBULA_WATER_OPTICS_HLSLI

#include "water_common.hlsli"

static const float kScatterG = 0.9f;
static const float kPathCut = 0.05f;                       // water_plan.h kPathCut
static const float3 kClearSigmaA = float3(0.45f, 0.064f, 0.0145f) / 100.0f;   // §5.4, per unit
static const float kFoamJacobian = 0.9f;                   // folding starts to whiten below this
static const float kFoamJacobianFull = 0.4f;
static const float kWashDepth = 30.0f;                     // units of water over the bed where the swash foams
static const float kWetSandDarkening = 0.55f;              // a saturated porous albedo (Lekner and Dorf 1988)
static const float kWetSandRoughness = 0.15f;
static const float kMeniscusPixels = 1.5f;
static const float kFallRoughnessLip = 0.05f;
static const float kFallRoughnessAerated = 0.5f;
static const float kFallOpacityLip = 0.2f;
static const float kFallOpacityAerated = 0.9f;

// ---------------------------------------------------------------------------------------------------------------
// The interface.

float fresnel_dielectric(float cos_i, float n1, float n2) {
    cos_i = saturate(cos_i);
    const float eta = n1 / n2;
    const float sin_t2 = eta * eta * (1.0f - cos_i * cos_i);
    if (sin_t2 >= 1.0f) {
        return 1.0f;
    }
    const float cos_t = sqrt(1.0f - sin_t2);
    const float rs = (n1 * cos_i - n2 * cos_t) / (n1 * cos_i + n2 * cos_t);
    const float rp = (n1 * cos_t - n2 * cos_i) / (n1 * cos_t + n2 * cos_i);
    return 0.5f * (rs * rs + rp * rp);
}

// The refracted direction of `incident` (unit, toward the surface) through `normal` (unit, on the incident side);
// false on total internal reflection.
bool refract_dielectric(float3 incident, float3 normal, float eta, out float3 refracted) {
    const float cos_i = -dot(incident, normal);
    const float sin_t2 = eta * eta * (1.0f - cos_i * cos_i);
    if (sin_t2 >= 1.0f) {
        refracted = reflect(incident, normal);
        return false;
    }
    refracted = eta * incident + (eta * cos_i - sqrt(1.0f - sin_t2)) * normal;
    return true;
}

// The angle from the vertical past which the surface, seen from below, reflects everything: asin(1 / n).
float snell_window_cos(float ior) {
    return sqrt(1.0f - 1.0f / (ior * ior));
}

// ---------------------------------------------------------------------------------------------------------------
// The medium.

float3 beer_lambert(float3 sigma_t, float distance) {
    return exp(-sigma_t * max(distance, 0.0f));
}

float henyey_greenstein(float cos_theta, float g) {
    const float g2 = g * g;
    const float denom = max(1.0f + g2 - 2.0f * g * cos_theta, 1e-6f);
    return (1.0f - g2) / (4.0f * kWaterPi * denom * sqrt(denom));
}

// Single scattering of the sun into a view ray of `length` under the surface, starting `depth0` below it and descending
// `view_sink` units of depth per unit of length; the refracted sun descends `sun_sink` per unit of its path (its cosine
// to the vertical). Integral over s of sigma_s p(theta) E T_sun(depth0 + view_sink s) T_view(s) ds, in closed form.
float3 single_scatter(float3 sigma_s, float3 sigma_t, float cos_theta, float g, float3 sun_at_surface, float depth0,
                      float view_sink, float sun_sink, float length) {
    const float sun = 1.0f / max(sun_sink, 0.05f);
    const float3 rate = sigma_t * (1.0f + view_sink * sun);
    const float3 start = exp(-sigma_t * depth0 * sun);
    const float3 along = (1.0f - exp(-rate * length)) / max(rate, 1e-7f);
    return sigma_s * henyey_greenstein(cos_theta, g) * sun_at_surface * start * along;
}

// ---------------------------------------------------------------------------------------------------------------
// R1: the expected-contribution path cut.

struct InterfacePaths {
    float fresnel;
    float transmittance;          // through the medium to the bed and back, as estimated
    float reflect_prefiltered;    // the prefiltered radiance along the mirror lobe (sky cube, reflection probe)
    float refract_estimate;       // the running estimate under the surface (last frame's, or the medium's own)
};

struct PathDecision {
    bool trace_reflection;
    bool trace_refraction;
    float reflection_fallback;
    float refraction_fallback;
};

PathDecision decide_paths(InterfacePaths p) {
    const float reflect_part = p.fresnel * p.reflect_prefiltered;
    const float refract_part = (1.0f - p.fresnel) * p.transmittance * p.refract_estimate;
    const float total = reflect_part + refract_part;
    PathDecision d;
    d.reflection_fallback = p.reflect_prefiltered;
    d.refraction_fallback = p.refract_estimate;
    d.trace_reflection = total > 0.0f && reflect_part >= kPathCut * total;
    d.trace_refraction = total > 0.0f && refract_part >= kPathCut * total;
    return d;
}

// The sample's radiance (luminance or one channel) from the paths traced and the fallbacks of those cut.
float shade_paths(InterfacePaths p, PathDecision d, float reflect_traced, float refract_traced) {
    const float r = d.trace_reflection ? reflect_traced : d.reflection_fallback;
    const float t = d.trace_refraction ? refract_traced : d.refraction_fallback;
    return p.fresnel * r + (1.0f - p.fresnel) * p.transmittance * t;
}

float3 shade_paths_rgb(InterfacePaths p, PathDecision d, float3 reflect_traced, float3 refract_traced,
                       float3 reflect_prefiltered, float3 refract_estimate, float3 transmittance) {
    const float3 r = d.trace_reflection ? reflect_traced : reflect_prefiltered;
    const float3 t = d.trace_refraction ? refract_traced : refract_estimate;
    return p.fresnel * r + (1.0f - p.fresnel) * transmittance * t;
}

float luminance(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

// ---------------------------------------------------------------------------------------------------------------
// Foam, wet sand, the waterline.

// Folding: where the choppy displacement compresses the surface (Jacobian below 1) the crest breaks white.
float jacobian_foam(float jacobian) {
    return saturate((kFoamJacobian - jacobian) / (kFoamJacobian - kFoamJacobianFull));
}

// The swash: shallow water over the bed churned by the ripples' curvature.
float wash_foam(float depth, float ripple_curvature) {
    const float shallow = 1.0f - saturate(depth / kWashDepth);
    return saturate(shallow * shallow * (0.35f + 40.0f * abs(ripple_curvature)));
}

// The bed above the still waterline, wetted to `wetness` (0 dry .. 1 soaked) by the swash's reach.
void wet_sand(inout float3 albedo, inout float roughness, float wetness) {
    const float w = saturate(wetness);
    // Water fills the pores: light scatters longer inside the grains and more of it is absorbed (the albedo darkens),
    // and the water film smooths the surface.
    albedo *= lerp(1.0f, kWetSandDarkening, w);
    roughness = lerp(roughness, kWetSandRoughness, w);
}

// The meniscus: the bright line where the surface meets a lens that straddles it (the eye half under). `pixels` is
// the screen distance to the projected waterline.
float meniscus(float pixels) {
    const float x = pixels / kMeniscusPixels;
    return exp(-x * x);
}

// Snell's window seen from below: 1 inside the window (the sky through the surface), falling to 0 at its edge, where
// the Fresnel term (fresnel_dielectric from below) takes over with total internal reflection.
float snell_window(float cos_up, float ior) {
    const float edge = snell_window_cos(ior);
    return saturate((cos_up - edge) / max(1.0f - edge, 1e-4f) * 8.0f);
}

// ---------------------------------------------------------------------------------------------------------------
// Flow (Vlachos 2010): two phases half a period apart, each advecting the texture along the flow and restarting when
// its weight is zero, so no stretch builds up and no reset shows.

struct FlowPhases {
    float2 offset0;
    float2 offset1;
    float weight0;   // weight1 = 1 - weight0
};

FlowPhases flow_phases(float2 flow_uv, float time, float period) {
    const float t0 = frac(time / period);
    const float t1 = frac(time / period + 0.5f);
    FlowPhases f;
    f.offset0 = flow_uv * (t0 - 0.5f) * period;
    f.offset1 = flow_uv * (t1 - 0.5f) * period;
    f.weight0 = 1.0f - abs(2.0f * t0 - 1.0f);
    return f;
}

// ---------------------------------------------------------------------------------------------------------------
// A fall's aeration (§6.3).

float fall_aeration(float s, float aeration_length) {
    return 1.0f - exp(-max(s, 0.0f) / max(aeration_length, 1.0f));
}

float fall_roughness(float aeration) {
    return lerp(kFallRoughnessLip, kFallRoughnessAerated, aeration);
}

float fall_opacity(float aeration) {
    return lerp(kFallOpacityLip, kFallOpacityAerated, aeration);
}

float fall_speed(float v0, float s) {
    return sqrt(v0 * v0 + 2.0f * kWaterGravity * max(s, 0.0f));
}

#endif  // NEBULA_WATER_OPTICS_HLSLI
