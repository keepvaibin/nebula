// SPDX-License-Identifier: GPL-3.0-only
// The waterline (audit 03 §5.5-§5.6): the meniscus, the shore's foam and the wet sand, one model for the tracer's
// clear layer (runtime/shaders/rt: rt_clear.hlsl, rt_transmit.hlsl) and the raster's water (water_enhanced.hlsl).
#ifndef NEBULA_WATER_MENISCUS_HLSLI
#define NEBULA_WATER_MENISCUS_HLSLI

#include "water_optics.hlsli"

// The meniscus. Water wets the shore and climbs it in a concave lip about a capillary length high (2.7 mm, under a
// pixel at any distance the game shows), so a pixel at the waterline sees the lip's slope, not the flat surface: its
// normal leans toward the shore and its reflectance rises toward a grazing one (the bright line along every waterline).
// kMeniscusLean is how far the cosine to the eye falls at the line itself; meniscus() (water_optics.hlsli) spreads it
// over kMeniscusPixels (1.5 px), the lip's projected width at the resolution's own filter.
static const float kMeniscusLean = 0.75f;

// The Fresnel reflectance of water of index `ior` met from air at the flat surface's cosine `c`, `pixels` from the
// waterline.
float meniscus_fresnel(float c, float ior, float pixels) {
    const float m = meniscus(max(pixels, 0.0f));
    return fresnel_dielectric(c * (1.0f - kMeniscusLean * m), 1.0f, ior);
}

// The screen distance to the waterline from a pixel of water `depth` units over a bed rising `slope` (rise over run)
// toward the shore, the pixel's footprint `footprint` units on the surface.
float waterline_pixels(float depth, float slope, float footprint) {
    return max(depth, 0.0f) / max(slope, 0.02f) / max(footprint, 1e-3f);
}

// The Jacobian of a choppy surface's horizontal map from its height field's curvature (h_xx, h_xy, h_yy) in its own
// plane: a choppy wave moves the surface by -lambda grad(h) / k, so J = det(I - lambda H / k), k the waves' mean
// wave number. Below 1 the surface is compressed; past 0 it folds over (the crest breaks).
float jacobian_of_curvature(float3 hessian, float choppiness, float k_mean) {
    const float s = choppiness / max(k_mean, 1e-6f);
    const float a = 1.0f - s * hessian.x;
    const float d = 1.0f - s * hessian.z;
    const float b = s * hessian.y;
    return a * d - b * b;
}

// The shore's foam: the crests folding (jacobian_foam) and the swash over a shallow bed (wash_foam), whichever whitens
// more.
float shore_foam(float depth, float jacobian, float ripple_curvature) {
    return saturate(max(jacobian_foam(jacobian), wash_foam(depth, ripple_curvature)));
}

// Foam's own light: aerated water scatters every wavelength alike many times (kFoamAlbedo: white, never tinted), lit by
// the sun on its face and through it from behind (its bubbles pass light forward: kFoamThroughShare of the sun), the
// sky's and the lamps' light. `n` its normal, `to_sun` toward the sun; the light in the pass's own units.
static const float kFoamThroughShare = 0.5f;
float3 foam_light(float3 n, float3 to_sun, float3 sun, float3 sky, float3 lamps) {
    const float facing = dot(n, to_sun);
    return kFoamAlbedo * (sun * (max(facing, 0.0f) + kFoamThroughShare * max(-facing, 0.0f)) + sky + lamps);
}

// How wet the sand of the swash is: 1 at the still waterline, dry by `reach` units of depth over it or height above it.
// The raster wets the beach above the line; the tracer the band just under it, which the game's art paints dry.
static const float kSwashReach = 30.0f;   // water_optics.hlsli kWashDepth: the swash's own reach
float swash_wetness(float depth_or_height, float reach) {
    return 1.0f - saturate(abs(depth_or_height) / max(reach, 1e-3f));
}

// A wet bed's light: its albedo darkened and its sheen smoothed by the water in its pores (water_optics.hlsli wet_sand),
// as a factor on light already shaded with the dry albedo.
float3 wet_bed_factor(float wetness) {
    float3 albedo = float3(1.0f, 1.0f, 1.0f);
    float roughness = 1.0f;
    wet_sand(albedo, roughness, wetness);
    return albedo;
}

#endif
