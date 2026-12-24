// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The water's optics (audit 03 §5.4-§5.6, §6.2-§6.3, R1): what a surface sample does with light. Shared by the
// surface's hit shading and the tracer's clear layer.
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
static const float kFoamJacobian = 0.78f;                  // a crest drawn together past this starts to whiten, in threads
static const float kFoamJacobianFull = 0.35f;              // (rt_surface.hlsl water_foam): 2 % of an open sea is white, not a third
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

// ---------------------------------------------------------------------------------------------------------------
// The media and the falls' shared numbers (the cook's: crates/nebula-import fluid_bodies.rs MEDIA, fluid_pack.rs; the
// shader guard test fluid_shader_guard_tests.rs holds both sides equal).

// The sea (MEDIA "sea": pure water's absorption, Pope and Fry 1997, and the open sea's particles' scattering), per
// metre / 100 at the 2200 water clear: what a pass takes where the stage's pak gives no medium.
static const float3 kSeaSigmaA = float3(0.2224f, 0.0565f, 0.0092f) / 100.0f;
static const float3 kSeaSigmaS = float3(0.010f, 0.012f, 0.015f) / 100.0f;
static const float kFallAerationLength = 400.0f;           // fluid_pack.rs FALL_AERATION_LENGTH (L_a)
// Aerated white water's albedo: air bubbles in clear water scatter every wavelength alike many times (no tint: the
// owner's bar, clearer and never bluer).
static const float3 kFoamAlbedo = float3(0.86f, 0.86f, 0.86f);
// The falls' two-phase flow (Vlachos 2010): each phase's period, seconds, and the sheet's speed, units/s (what a fall of
// sixteen metres has at its foot; the game's falls are four to thirty metres high, and its own art of them runs faster still). A phase's offset never passes half a period of flow, so the field keeps its
// precision however long the stage runs.
static const float kFallFlowPeriod = 1.0f;
static const float kFallFlowSpeed = 1800.0f;

// The water as the passes show it (the owner's bar, 12-08: clearer each pass, never bluer). The stage's clear way (its
// green 1/e way: rt_common.hlsli rt_water_clear) sets how far one sees; the
// pak's medium (NFLD v1) sets its hue within the calibrated water's bounds (kClearAbsorbRatio's absorption, pure water's
// as the stage's water shows it, and its particles): its whole green extinction (absorption and scattering) held to the
// calibrated water's, 1 + 1 / kClearParticleWays per clear way, so no medium the pak gives reads murkier; its red
// extinction never over the calibrated water's and its blue never under it, so none reads bluer. What the water sends back where it is deep is the calibrated
// kWaterDeepBody of the light it takes in (matched to the path tracer, RTAAA-029), every medium alike; the medium shapes
// how it grows with the way (each colour by its own extinction) and the sun's single-scattered forward lobe.
// These are the sea's (water_plan.h kWaterOptics, which water_tests.cpp holds them to); the tracer takes the stage's water
// kind's from its frame (rt_frame.hlsli g_water_absorb, g_water_body).
static const float3 kClearAbsorbRatio = float3(0.154f, 0.0565f, 0.0226f) / 0.0565f;
static const float kClearParticleWays = 8.0f;
static const float3 kWaterDeepBody = float3(0.010f, 0.130f, 0.210f);  // water_plan.h kClearDeep, the sea's

struct ClearMedium {
    float3 sigma_a;
    float3 sigma_s;
};

// The medium a pass uses, per unit, from the pak's (`given`: its sigma_a, sigma_s per unit, green absorption above 0)
// or the stage's water's own (`absorb`: its ratios to green, `particle_ways`), at the stage's clear way.
ClearMedium clear_medium(float3 pak_a, float3 pak_s, float clear_way, bool given, float3 absorb, float particle_ways) {
    ClearMedium m;
    const float clear_ = max(clear_way, 1e-3f);
    const float ways = max(particle_ways, 1e-3f);
    const float green_t = 1.0f + 1.0f / ways;
    if (given && pak_a.y > 0.0f && all(pak_a >= 0.0f) && all(pak_s >= 0.0f)) {
        // Its colours to green, scaled to the calibrated green extinction; then its red extinction never over the
        // calibrated water's and its blue never under it (what is seen through it never bluer), the absorption taking
        // the change (the particles' own red held to the bound too).
        const float scale = green_t / (1.0f + pak_s.y / pak_a.y);
        float3 a = pak_a / pak_a.y * scale;
        float3 s = pak_s / pak_a.y * scale;
        const float red_most = absorb.r + 1.0f / ways;
        const float blue_least = absorb.b + 1.0f / ways;
        s.r = min(s.r, red_most);
        a.r = min(a.r, red_most - s.r);
        a.b = max(a.b, blue_least - s.b);
        m.sigma_a = a / clear_;
        m.sigma_s = s / clear_;
    } else {
        m.sigma_a = absorb / clear_;
        m.sigma_s = (1.0f / ways / clear_).xxx;
    }
    return m;
}

// The water's own light toward the eye over `length` units of view: the sun scattered once (single_scatter) and the
// diffuse light it takes in (`diffuse`: the sky's and the sun's, in the pass's units) sent back at `deep` of it where it
// is deep, every colour growing alike, by green's extinction: each by its own, blue came last and a few metres of water were green.
float3 water_light(float3 sigma_a, float3 sigma_s, float g, float cos_theta, float3 sun_at_surface, float view_sink,
                   float sun_sink, float3 diffuse, float3 deep, float length) {
    const float3 sigma_t = sigma_a + sigma_s;
    const float3 sun = single_scatter(sigma_s, sigma_t, cos_theta, g, sun_at_surface, 0.0f, view_sink, sun_sink, length);
    return sun + diffuse * deep * (1.0f - exp(-sigma_t.g * max(length, 0.0f)));
}

// Water thinner than this along the look to the ground behind it shows ever less of its own surface, down to nothing: its
// mirror, its colour and its bend. A sixth of a ring's swell (180 units): where a swell lies a few units over stone it
// mirrored the sky at full strength and ended in a straight edge, an oily blue film on the rock. Its white water stays.
static const float kWaterEdgeWay = 30.0f;
float water_edge_share(float way) {
    return smoothstep(0.0f, kWaterEdgeWay, way);
}

// A row colour that gives a clear thing no cast of its own, white or black: its art's colour stands for it.
bool clear_blank_row(uint colour) {
    return (colour & 0xF0F0F0u) == 0xF0F0F0u || (colour & 0xFFFFFFu) == 0u;
}

// ---------------------------------------------------------------------------------------------------------------
// The multi-interface walk (§5.4-§5.6): at each interface a path meets (a water surface from either side, a glass or a
// bubble's face) R1 decides its branches by their expected contribution. A branch at or above kPathCut of the sum is
// traced; one below takes its prefiltered radiance (the sky or the probe along it, the medium's own light), never zero.
// Both at or above: one walk a pixel follows one, picked by its share (the other frames' picks trace the other: the
// clear layer's filter over time averages them, unbiased). A walk with no pane left takes both prefiltered. Total
// internal reflection is the Fresnel term's own 1 (fresnel_dielectric): the refraction carries nothing and is never
// followed.
static const uint kPanesLow = 2u;    // Medium and High: two panes (a surface and the face behind it); Low takes one (rt_transmit.hlsl)
static const uint kPanesHigh = 4u;   // Ultra: four (a bubble in water behind glass, a ring seen through a bowl)

struct PaneChoice {
    bool traced;       // a branch is followed (a pane was left)
    bool reflect;      // the mirror is followed (else the refraction)
    float weight;      // the followed branch's weight: its Fresnel share over the probability it was picked with
    float3 fallback;   // what the branches not followed give, each its share times its prefiltered radiance
};

PaneChoice choose_pane(float fresnel, float3 reflect_prefiltered, float3 refract_prefiltered, float xi, uint panes_left) {
    InterfacePaths p;
    p.fresnel = saturate(fresnel);
    p.transmittance = 1.0f;
    p.reflect_prefiltered = luminance(reflect_prefiltered);
    p.refract_estimate = luminance(refract_prefiltered);
    const PathDecision d = decide_paths(p);
    PaneChoice c;
    c.traced = panes_left > 0u;
    c.reflect = false;
    c.weight = 0.0f;
    c.fallback = float3(0.0f, 0.0f, 0.0f);
    const float3 r_part = p.fresnel * reflect_prefiltered;
    const float3 t_part = (1.0f - p.fresnel) * refract_prefiltered;
    if (!c.traced) {
        c.fallback = r_part + t_part;
        return c;
    }
    if (d.trace_reflection && d.trace_refraction) {
        const float lr = p.fresnel * p.reflect_prefiltered;
        const float lt = (1.0f - p.fresnel) * p.refract_estimate;
        const float pick = lr / max(lr + lt, 1e-12f);   // within [kPathCut, 1 - kPathCut]: both are at or above the cut
        c.reflect = xi < pick;
        c.weight = c.reflect ? p.fresnel / pick : (1.0f - p.fresnel) / (1.0f - pick);
    } else if (d.trace_reflection) {
        c.reflect = true;
        c.weight = p.fresnel;
        c.fallback = t_part;
    } else if (d.trace_refraction) {
        c.weight = 1.0f - p.fresnel;
        c.fallback = r_part;
    } else {
        // Neither carries light by its estimate (a black sky over black water): the refraction is followed for what
        // the estimate cannot see, the mirror's own estimate kept.
        c.reflect = p.fresnel >= 1.0f;
        c.weight = c.reflect ? 1.0f : 1.0f - p.fresnel;
        c.fallback = c.reflect ? t_part : r_part;
    }
    return c;
}

// The view through a fall's sheet: in by its flow-advected face `n` (the falls' Vlachos normals), out by its back (`n`
// mirrored over the sheet's own normal `sheet`: a rib is a lens across it), so what lies behind wavers twice the face's
// turn and moves down with the flow. `look` toward the sheet; `n` and `sheet` toward the eye. Turned back whole at
// either face: the look goes on unbent.
float3 fall_refract(float3 look, float3 n, float3 sheet, float ior) {
    const float3 back = normalize(2.0f * dot(n, sheet) * sheet - n);
    float3 in_, out_;
    if (!refract_dielectric(look, n, 1.0f / ior, in_)) {
        return look;
    }
    if (!refract_dielectric(normalize(in_), back, ior, out_)) {
        return look;
    }
    return normalize(out_);
}

#endif  // NEBULA_WATER_OPTICS_HLSLI
