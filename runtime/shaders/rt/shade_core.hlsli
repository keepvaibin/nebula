// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The shading model's plain form, for a pass that knows a surface only by its colour, roughness, metalness and index (the
// surface images of the screen, a clear face): a ShadeMaterial, its lobes and a light's highlight. Every number comes
// from the one closure (pbr/surface_closure.hlsli), so the picture, a mirror, a bounce and the enhanced raster picture
// agree; a hit that knows its whole 64-byte record is shaded by the closure itself (rt_shade.hlsli rt_hit_lit). Below
// them, what a medium (water) does to light inside it.
//
// Units: linear radiance; 1 is 100 cd/m2, what a white wall shows under 314 lux. Light arriving at a surface is given as
// "light": what a white Lambert surface shows under it, irradiance / pi. Lengths in game units (1 unit = 1 cm).
//
// No surface has a floor: what no light reaches shows black. No surface is without its mirror: grass, earth and cloth
// keep the reflectance of their index at their own roughness.
#ifndef NEBULA_SHADE_CORE_HLSLI
#define NEBULA_SHADE_CORE_HLSLI

#include "../pbr/surface_closure.hlsli"

static const float kShadePi = kPbrPi;
static const float kShadeNvLeast = kPbrNvLeast;
// The most a surface's colour reflects: no real one sends back all it receives (fresh snow some 0.9), and a closed
// room's sum of bounces converges.
static const float kShadeBaseMost = 0.9f;
static const float kShadeIorWater = 1.33f;
static const float kShadeIorDefault = 1.5f;

// What lies behind a surface (ShadeMaterial::behind).
static const uint kShadeBehindOpaque = 0u;  // nothing is seen through it
static const uint kShadeBehindCutout = 1u;  // an alpha test: holes, solid elsewhere
static const uint kShadeBehindSheet = 2u;   // a thin clear wall: bends nothing, tints by its colour (both faces)
static const uint kShadeBehindBody = 3u;    // a clear body: refracts at its faces, a medium inside
static const uint kShadeBehindWater = 4u;   // water: a clear body with water's medium

struct ShadeMaterial {
    float3 base;   // a dielectric's albedo, a metal's reflectance straight on; linear
    float rough;   // perceptual roughness 0..1 (GGX alpha = rough^2)
    float metal;   // 0 dielectric .. 1 metal
    float ior;     // a dielectric's index of refraction
    float3 emit;   // emitted radiance
    uint behind;   // kShadeBehind*
};

ShadeMaterial shade_material(float3 base, float rough, float metal, float ior, float3 emit, uint behind) {
    ShadeMaterial m;
    m.metal = saturate(metal);
    // A metal's colour is its reflectance and may near 1 (silver 0.97); an albedo stops at kShadeBaseMost.
    const float most = lerp(kShadeBaseMost, 1.0f, m.metal);
    m.base = pbr_within(base, most);
    m.rough = saturate(rough);
    m.ior = max(ior, 1.0f);
    m.emit = max(emit, float3(0.0f, 0.0f, 0.0f));
    m.behind = behind;
    return m;
}

// The closure's surface with nothing but these numbers: no coat, no sheen, no film, opaque.
PbrSurface shade_surface_of(ShadeMaterial m) {
    PbrSurface s;
    s.albedo = m.base;
    s.roughness = m.rough;
    s.metalness = m.metal;
    s.ior = m.ior;
    s.f0 = m.base;
    s.edge_tint = float3(1.0f, 1.0f, 1.0f);
    s.anisotropy = 0.0f;
    s.coat = 0.0f;
    s.coat_roughness = 0.0f;
    s.coat_ior = kShadeIorDefault;
    s.sheen = float3(0.0f, 0.0f, 0.0f);
    s.sheen_roughness = 0.0f;
    s.transport = kPbrOpaque;
    s.through = float3(0.0f, 0.0f, 0.0f);
    s.thin_spread = 0.0f;
    s.depth = 0.0f;
    s.scatter = float3(0.0f, 0.0f, 0.0f);
    s.film_nm = 0.0f;
    s.emission = float3(0.0f, 0.0f, 0.0f);
    s.fibre = 0.0f;
    return s;
}

// ---- Fresnel ----

// A dielectric's reflectance head-on from its index (in air).
float shade_f0_of_ior(float ior) {
    return pbr_f0_of(ior);
}

// The cosine of the refracted ray's angle for a ray meeting a face at cos_i (>= 0) from a medium of index n_i into
// one of n_t, eta = n_t / n_i; -1 where the ray is totally reflected.
float shade_refracted_cos(float cos_i, float eta) {
    const float c = saturate(cos_i);
    const float s2 = (1.0f - c * c) / (eta * eta);
    return s2 >= 1.0f ? -1.0f : sqrt(max(1.0f - s2, 0.0f));
}

// The exact reflectance of a smooth dielectric face for unpolarized light (the mean of s and p), eta = n_t / n_i;
// 1 under total internal reflection.
float shade_fresnel_exact(float cos_i, float eta) {
    const float ci = saturate(cos_i);
    const float ct = shade_refracted_cos(ci, eta);
    const float c = max(ct, 0.0f);
    const float rs = (ci - eta * c) / (ci + eta * c);
    const float rp = (eta * ci - c) / (eta * ci + c);
    return ct < 0.0f ? 1.0f : 0.5f * (rs * rs + rp * rp);
}

// A metal's reflectance as the surface images hold it: the record's own, or the art's where the record says so. The
// kind (item word 15) names no colour of its own any more.
float3 shade_metal_colour(uint kind, float3 art) {
    return art;
}

// ---- The surface ----

// How a surface splits what reaches it, at one n.v (pbr_look):
//   mirror   what it mirrors of even light over its lobe, the lobe's multiple scattering included: times the radiance
//            the reflection brings (filtered over the lobe);
//   diffuse  what its body sends back of the light that enters it, times irradiance / pi (a metal none);
//   boost    what a light's single-scattering highlight is times, so that highlights summed over every direction are
//            what the surface mirrors of even light.
struct ShadeLobes {
    float3 mirror;
    float3 diffuse;
    float3 boost;
};

ShadeLobes shade_lobes(ShadeMaterial m, float nv) {
    const PbrLook look = pbr_look(shade_surface_of(m), nv, 0.0f, 1.0e6f);
    ShadeLobes l;
    l.mirror = look.mirror;
    l.diffuse = look.diffuse;
    l.boost = look.mirror_boost;
    return l;
}

// Which way a glowing body of the lamps' list shows in a lobe of this roughness: the share its lamp's highlight gives, the
// rest the body itself, met by the mirror's ray. A smooth face shows the body sharp; on a rough one a ray seldom finds a thin
// rail, so the lamp's own sample carries it. The two sum to one at every roughness: no light is lost or counted twice.
// A lamp with no body (`body` false: one the game asked, an effect's) is all highlight.
float shade_lamp_share(bool body, float rough) {
    return body ? smoothstep(0.05f, 0.2f, rough) : 1.0f;
}

// The radiance a light sends to the eye off the lobe, per unit of the light's light on a face square to it (its
// irradiance there / pi): pi D Vis F n.l with the multiple-scattering boost.
float3 shade_highlight(ShadeMaterial m, ShadeLobes lobes, float3 n, float3 v, float3 l, float spread) {
    const float nl = saturate(dot(n, l));
    const float nv = saturate(dot(n, v));
    const float3 h = normalize(l + v);
    const float wide = pbr_widened(m.rough, spread), alpha = wide * wide;
    const float nh = saturate(dot(n, h));
    const float at_nh = sqrt(max(1.0f - nh * nh, 0.0f)), at_nv = sqrt(max(1.0f - nv * nv, 0.0f)), at_nl = sqrt(max(1.0f - nl * nl, 0.0f));
    const float d = pbr_ggx(nh, at_nh, 0.0f, alpha, alpha);
    const float vis = pbr_smith(nv, at_nv, 0.0f, nl, at_nl, 0.0f, alpha, alpha);
    const float f0d = pbr_f0_of(m.ior);
    const float3 f0 = lerp(float3(f0d, f0d, f0d), m.base, m.metal);
    const float3 f = f0 + (float3(1.0f, 1.0f, 1.0f) - f0) * pbr_pow5(1.0f - saturate(dot(v, h)));
    const float seen = nl > 0.0f && nv > 0.0f ? kShadePi * d * vis * nl : 0.0f;
    return f * lobes.boost * seen;
}

// ---- Media ----

// A medium's coefficients per unit of length.
//   absorb   absorption a;
//   water    scattering by the medium itself, isotropic (b_w);
//   grains   scattering by particles in it, forward by Henyey-Greenstein g (b_p);
//   g        the particles' asymmetry.
struct ShadeMedium {
    float3 absorb;
    float3 water;
    float3 grains;
    float g;
};

// Water: pure water's absorption (Pope and Fry 1997: 0.340, 0.0565, 0.0092 per metre at 650, 550, 450 nm), scaled so
// green's 1/e way is `clear` units (1770: pure water's own); its own scattering (Morel 1974: 0.00288 (lambda /
// 500)^-4.32 per metre); clear ocean's particles (0.05 per metre at 550 nm, (lambda / 550)^-1; Petzold's phase, g 0.92).
ShadeMedium shade_water(float clear) {
    ShadeMedium w;
    w.absorb = float3(0.00340f, 0.000565f, 0.000092f) * (1770.0f / max(clear, 1.0f));
    w.water = float3(0.0000093f, 0.000018f, 0.000045f);
    w.grains = float3(0.0005f * 550.0f / 650.0f, 0.0005f, 0.0005f * 550.0f / 450.0f);
    w.g = 0.92f;
    return w;
}

// Extinction of light that goes on (the similarity rule: light scattered a few degrees forward stays in the beam).
float3 shade_extinction(ShadeMedium w) {
    return w.absorb + w.water + w.grains * (1.0f - w.g);
}

// What of the light comes through `d` units of the medium.
float3 shade_beer(float3 sigma, float d) {
    return exp(-sigma * d);
}

float shade_phase_hg(float g, float cos_theta) {
    const float g2 = g * g;
    const float t = max(1.0f + g2 - 2.0f * g * cos_theta, 1e-6f);
    return (1.0f - g2) / (4.0f * kShadePi * t * sqrt(t));
}

// The integral of exp(-k s) over s in [0, d]: what a straight way of length d gathers of a source that is 1 at its
// start, each part dimmed by k over the way back (k < 0 where the source grows along the way faster than the way
// dims it: looking up toward the surface from under water). d may be huge (no floor): the limit 1 / k.
float shade_gathered1(float k, float d) {
    const float kd = k * d;
    if (abs(kd) < 0.01f) {
        return d * (1.0f - kd * (0.5f - kd / 6.0f));  // the series: 1 - exp loses its digits there in floats
    }
    return (1.0f - exp(-k * d)) / k;
}

float3 shade_gathered(float3 source, float3 k, float d) {
    return source * float3(shade_gathered1(k.x, d), shade_gathered1(k.y, d), shade_gathered1(k.z, d));
}

// The light water scatters toward the eye along a way of length d inside it, before the way's own extinction to the
// eye (shade_beer) is applied to what lies at its end. The light is as it is at the way's start (the end nearer the
// eye: the surface for a look from above, the eye under water):
//   sun_in      the sun's light there (irradiance / pi), after the surface's Fresnel, on a face square to its refracted
//               direction, with its visibility;
//   sun_cos     the cosine of the refracted sun's angle to the surface's normal (> 0);
//   sun_theta   the cosine of the angle between the refracted sun's direction of travel and the way toward the eye;
//   sky_in      the sky's and the local lights' light entering the water on a face square to the normal;
//   depth_rate  how much deeper the way goes a unit of its length (the refracted eye ray's cosine to the normal for a
//               look from above; negative toward the surface from below);
//   from_above  the eye looks into the water from the air (the diffuse light's back-scattered share), else from
//               within it.
// Each source fades with depth as it goes down (k = sigma + K depth_rate, K = sigma / cos for the sun and sigma / 0.8,
// the mean cosine of diffuse light under water, for the sky).
float3 shade_water_gathered(ShadeMedium w, float3 sun_in, float sun_cos, float sun_theta, float3 sky_in,
                            float depth_rate, bool from_above, float d) {
    const float3 sigma = shade_extinction(w);
    const float3 b_sun = w.water / (4.0f * kShadePi) + w.grains * shade_phase_hg(w.g, sun_theta);
    const float3 k_sun = sigma + sigma / max(sun_cos, 0.05f) * depth_rate;
    const float3 b_back = 0.5f * w.water + (from_above ? 0.018f : 0.982f) * w.grains;
    const float3 k_sky = sigma + sigma / 0.8f * depth_rate;
    // Irradiance pi * light; the sky's back-scattered share spread over the half of directions toward the eye's side.
    return shade_gathered(b_sun * (kShadePi * sun_in), k_sun, d) + shade_gathered(b_back * (0.5f * sky_in), k_sky, d);
}

#endif
