// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a surface does with light: the one closure of the enhanced raster picture and the traced one. Linear Rec.709.
//
// Layers from the top down, each taking its share of what the one above let through:
//   coat       a clear layer (lacquer, wax, varnish, a wet film): a GGX lobe at its own index and roughness;
//   sheen      the fuzz of cloth, petals and fur: light thrown back at grazing looks;
//   mirror     the surface's own GGX lobe with its multiple scattering (Fdez-Aguera 2019), a thin film's colours
//              (Airy) where it has one, a metal's tint near the edge;
//   body       what enters: diffuse (wrapped by how far light wanders inside), or through a thin sheet, or into a
//              solid or a scattering body.
// A layer's share is its directional albedo at the look: what the parts send back sums to 1 in an even white room where
// nothing absorbs, and never to more (the furnace test, runtime/src/render/pbr/pbr_tests.cpp, V-14). There is no floor,
// no ambient constant and no painted term to add: a metal that faces nothing shows nothing.
//
// Written so C++ compiles it too (runtime/include/galaxy/render/pbr/surface_closure.h), so both renderers and the test
// run this text and not a copy of it: `inline` on each function, no out parameters, no swizzles, no intrinsics beyond the
// ones that header defines.
#ifndef NEBULA_PBR_SURFACE_CLOSURE_HLSLI
#define NEBULA_PBR_SURFACE_CLOSURE_HLSLI

#if !defined(NEBULA_RT_DFG_BUFFER)
#include "../rt/shade_dfg.hlsli"
#endif

static const float kPbrPi = 3.14159265f;
// The table's first column: a look within 0.3 degrees of the surface.
static const float kPbrNvLeast = 0.005f;
// The least GGX alpha of a light's highlight: a point light on a mirror is a dot of a few pixels.
static const float kPbrAlphaLeast = 0.002f;

static const uint kPbrOpaque = 0u;
static const uint kPbrThin = 1u;
static const uint kPbrSolid = 2u;
static const uint kPbrMedium = 3u;

// A surface's colour as its art gives it, in the art's own encoded values (sRGB): its map times a gain, and a base the
// map stands on, each times the mesh's vertex colour or not (1 or 0). pbr_srgb_decode makes it light.
struct PbrArt {
    float3 gain;
    float3 base;
    float vertex_on_map;
    float vertex_on_base;
};
inline float3 pbr_art_mixed(PbrArt a, float3 texel, float3 vertex) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    return a.gain * texel * lerp(one, vertex, a.vertex_on_map) + a.base * lerp(one, vertex, a.vertex_on_base);
}

// A colour no channel of which passes `most`, its hue kept: the whole colour comes down together. By channel the strongest
// stops first and the others catch it up, so a warm skin lifted past white ended as even grey, gold as silver and red as
// pink.
inline float3 pbr_within(float3 colour, float most) {
    const float3 c = max(colour, float3(0.0f, 0.0f, 0.0f));
    const float strongest = max(c.x, max(c.y, c.z));
    return strongest > most ? c * (most / strongest) : c;
}

// The art as a surface's colour: past white it comes down whole (most of the game's programs double their art).
inline float3 pbr_art(PbrArt a, float3 texel, float3 vertex) {
    return pbr_within(pbr_art_mixed(a, texel, vertex), 1.0f);
}

// The art as light: each channel stops at white by itself, as the console's does, so a flame's middle is white.
inline float3 pbr_art_light(PbrArt a, float3 texel, float3 vertex) {
    return saturate(pbr_art_mixed(a, texel, vertex));
}

struct PbrSurface {
    float3 albedo;        // de-lit, 0.02 to 0.90
    float roughness;      // GGX alpha is its square
    float metalness;
    float ior;
    float3 f0;            // a metal's reflectance straight on
    float3 edge_tint;     // and its tint near 82 degrees
    float anisotropy;     // along the tangent
    float coat;
    float coat_roughness;
    float coat_ior;
    float3 sheen;
    float sheen_roughness;
    uint transport;
    float3 through;       // colour left after a thin sheet, or after `depth` units of a body
    float thin_spread;    // thin: 0 straight on, 1 every way behind
    float depth;
    float3 scatter;       // how far light wanders inside, units
    float film_nm;
    float3 emission;      // cd/m2
    float fibre;          // 1: a pigmented strand (hair), its second highlight of its own colour (pbr_fibre_tinted)
};

// How a body is shaded by how the game draws it (`cover`: the record's, 0 opaque, 1 cut out, 2 blended, 3 added). A medium
// drawn opaque (honey, a swamp's mud, jade) shows nothing of what lies behind it, so all the light that enters it comes back by
// its own colour. No model gives such a body a thickness (only clear things have one), and over none of it pbr_look let
// all the light straight through and none meet its colour: Bubble Breeze's mud and Honeyhive's honey showed the light's tint alone.
inline uint pbr_drawn_transport(uint transport, uint cover) {
    return transport == kPbrMedium && cover < 2u ? kPbrOpaque : transport;
}

inline float pbr_luminance(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

// ---- Light that wanders inside (skin, fruit, cream, snow) ----

// The shade's edge is two lobes: the near light comes out close to where it went in, and a share of it kPbrFarShare
// wanders kPbrFarWay times as far round the bend, red the farthest (scatter's red is the longest in skin). Each lobe
// (n.l + w) / (1 + w)^2 over every n.l above -w sums to 1 whatever w is, so the two together take no more than came.
static const float kPbrFarShare = 0.35f;
static const float kPbrFarWay = 3.0f;
// The farthest either reaches past the edge (n.l): a light more than this behind a face gives it nothing.
static const float kPbrWrapMost = 0.35f;
inline float3 pbr_wrap_lobe(float nl, float3 w) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    return max(one * nl + w, float3(0.0f, 0.0f, 0.0f)) / ((one + w) * (one + w));
}
inline float3 pbr_wrapped(float nl, float3 wrap) {
    const float3 most = float3(kPbrWrapMost, kPbrWrapMost, kPbrWrapMost);
    return lerp(pbr_wrap_lobe(nl, min(wrap, most)), pbr_wrap_lobe(nl, min(wrap * kPbrFarWay, most)), kPbrFarShare);
}
// How far the light comes round: `scatter` units inside on a bend of `bend` units (its radius; large: flat).
inline float3 pbr_wrap_of(float3 scatter, float bend) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    return saturate(scatter / (scatter + one * max(bend, 1e-3f)));
}
// A shadow's soft edge on such a surface: light from the lit side wanders in under it, red the farthest, so the edge is
// warm on skin. Whole light stays whole and none stays none: there is no light of its own in the dark.
inline float3 pbr_scattered_shadow(float3 seen, float3 scatter) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    return pow(saturate(seen), one / (one + scatter));
}

inline float pbr_pow5(float x) {
    const float x2 = x * x;
    return x2 * x2 * x;
}

// Reflectance straight on between air and a medium of index n.
inline float pbr_f0_of(float n) {
    const float r = (n - 1.0f) / (n + 1.0f);
    return r * r;
}

// A and B of the lobe's split sum: of even light it reflects F0 A + B.
inline float2 pbr_dfg(float nv, float rough) {
    const float u = sqrt(saturate((max(nv, kPbrNvLeast) - kPbrNvLeast) / (1.0f - kPbrNvLeast))) * 31.0f;
    const float w = saturate(rough) * 31.0f;
    const uint x0 = min(uint(u), 30u);
    const uint y0 = min(uint(w), 30u);
    const float fx = u - float(x0);
    const float fy = w - float(y0);
#if defined(NEBULA_RT_DFG_BUFFER)
    // The tracer's passes: the same table after the frame's items (rt_common.hlsli).
    const uint at = asuint(g_sky.w) + (y0 * 32u + x0) * 8u;
    const float4 upper = asfloat(g_items.Load4(at)), lower = asfloat(g_items.Load4(at + 256u));
    const float2 a = lerp(upper.xy, upper.zw, fx);
    const float2 b = lerp(lower.xy, lower.zw, fx);
#else
    const float2 a = lerp(kShadeDfg[y0 * 32u + x0], kShadeDfg[y0 * 32u + x0 + 1u], fx);
    const float2 b = lerp(kShadeDfg[(y0 + 1u) * 32u + x0], kShadeDfg[(y0 + 1u) * 32u + x0 + 1u], fx);
#endif
    return lerp(a, b, fy);
}

// ---- Dyed fibres ----

// Matter this rough has no face to mirror with: felt, wool and earth send light back off fibres and grains that it meets
// more than once, so what they mirror has their own colour, as what their body sends back has. With a mirror of no colour
// a violet sky lay over Mario's red cap and made it pink.
// From 0.55, whole by 0.85 (owner 12-17): from 0.75 a lawn (0.75) and dry wood (0.70) mirrored the sky colourless over
// their art, a grey-blue veil that took their green and brown down toward grey.
static const float kPbrMattFrom = 0.55f;
static const float kPbrMattWhole = 0.85f;
// A colour's hue: its strongest channel 1. White, grey and black have none.
inline float3 pbr_hue(float3 colour) {
    const float strongest = max(colour.x, max(colour.y, colour.z));
    return strongest > 1e-4f ? colour * (1.0f / strongest) : float3(1.0f, 1.0f, 1.0f);
}
// How much of its body's hue a mirror this rough has.
inline float pbr_matt(float rough, float metalness) {
    return saturate((rough - kPbrMattFrom) / (kPbrMattWhole - kPbrMattFrom)) * (1.0f - metalness);
}
// A hair's strand shows two highlights (Marschner 2003): the cuticle's own off its outside, of no colour, and the light that
// goes into the strand, meets its far wall and comes back out (TRT), through its pigment twice, so of its colour. For a
// pigmented strand (brown, black, red) the second is about as strong as the first (d'Eon 2011), so half of what a strand
// mirrors is of its hue. Its energy is the mirror's own, none added: the rest goes to the body. Shaded as one colourless
// mirror (the record's fibre bit read by nothing), Mario's brown hair in the shade under a blue sky was grey (gold6 playtest).
static const float kPbrFibreTinted = 0.5f;
inline float pbr_fibre_tinted(float fibre) {
    return fibre * kPbrFibreTinted;
}

// ---- Thin films ----

// The reflectance of a film of index n and thickness d (nanometres) in air at a look, one wavelength: every reflection
// between its faces summed (Airy). `blur` fades the bands a thick film packs closer than a channel's own width.
inline float pbr_film1(float nv, float n, float d, float wavelength, float width) {
    const float sin2 = (1.0f - nv * nv) / (n * n);
    const float ct = sqrt(max(1.0f - sin2, 0.0f));
    const float rs = (nv - n * ct) / (nv + n * ct);
    const float rp = (n * nv - ct) / (n * nv + ct);
    const float r = 0.5f * (rs * rs + rp * rp);
    const float path = 2.0f * n * d * ct;
    const float phase = 2.0f * kPbrPi * path / wavelength;
    const float spread = kPbrPi * path * width / (wavelength * wavelength);
    const float s2 = 0.5f - 0.5f * cos(phase) * exp(-0.5f * spread * spread);
    const float one = 1.0f - r;
    return 4.0f * r * s2 / max(one * one + 4.0f * r * s2, 1e-6f);
}

inline float3 pbr_film(float nv, float n, float d) {
    return float3(pbr_film1(nv, n, d, 610.0f, 80.0f), pbr_film1(nv, n, d, 550.0f, 80.0f), pbr_film1(nv, n, d, 465.0f, 60.0f));
}

// Two faces of a thin sheet, every reflection between them summed: what it mirrors.
inline float3 pbr_sheet_mirror(float3 r, float3 tau) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    const float3 rt = r * tau;
    return r + (one - r) * (one - r) * r * tau * tau / max(one - rt * rt, float3(1e-4f, 1e-4f, 1e-4f));
}

// ---- The shares of a look ----

// What each layer does with the light of one look, n.v. `coat`, `sheen` and `mirror` are what they send back of even
// light over their lobes; `diffuse` what the body sends back over the half-sphere in front, `behind` over the one behind,
// `straight` what goes on through the surface in one direction: a sheet's straight on, a body's refracted at `ior`. A
// body's own colour over its length is in `straight` and `diffuse` already, for `thickness` units of it.
struct PbrLook {
    float nv;
    float coat;
    float coat_boost;
    float3 sheen;
    float3 mirror;
    float3 mirror_f0;
    float3 mirror_f90;
    float3 mirror_boost;
    float3 diffuse;
    float3 behind;
    float3 straight;
    float3 wrap;
};

// The sheen's share of a look: none straight on, its colour at the edge. Rough fuzz reaches farther in.
inline float pbr_sheen_rise(float nv, float rough) {
    return pow(saturate(1.0f - nv), lerp(5.0f, 1.5f, saturate(rough)));
}

// `bend`: the surface's radius of curvature in units, how far light that wanders inside may come round it (large: flat).
inline PbrLook pbr_look(PbrSurface s, float nv_in, float thickness, float bend) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    PbrLook o;
    o.nv = max(saturate(nv_in), kPbrNvLeast);
    // The coat.
    const float2 dc = pbr_dfg(o.nv, s.coat_roughness);
    const float fc0 = pbr_f0_of(s.coat_ior);
    const float coat_single = fc0 * dc.x + dc.y;
    const float coat_e = max(dc.x + dc.y, 1e-4f);
    const float coat_avg = fc0 + (1.0f - fc0) / 21.0f;
    const float coat_all = coat_single + coat_single * coat_avg / (1.0f - (1.0f - coat_e) * coat_avg) * (1.0f - coat_e);
    o.coat = saturate(s.coat) * coat_all;
    o.coat_boost = saturate(s.coat) * coat_all / max(coat_single, 1e-4f);
    float3 left = one * (1.0f - o.coat);
    // The sheen: the cloth's own fibres, so of its colour.
    const float3 hue = pbr_hue(s.albedo);
    o.sheen = left * s.sheen * hue * pbr_sheen_rise(o.nv, s.sheen_roughness);
    left = left - o.sheen;
    // The mirror. Under a coat the surface meets the coat and not air, but a coat of 1.5 over paint of 1.5 is one body:
    // what it loses there is the coat's to show.
    const float dielectric = pbr_f0_of(s.ior) * (1.0f - saturate(s.coat) * 0.75f);
    o.mirror_f0 = lerp(one * dielectric, s.f0, s.metalness);
    // Nor does it rise at a flat look there: in a coat of 1.5 no way is flatter than 42 degrees from straight in, where a
    // mirror has not begun to rise. Risen to 1 as in air, paint under lacquer lay white under every low sun.
    // A surface that mirrors next to nothing straight on has no edge that does (Lagarde 2014): one the game holds black, its
    // index sent to 1 with its paint (rt_records.cpp), is black at every look. Every real index, 1.22 and up, is as it was.
    const float real = saturate(max(o.mirror_f0.x, max(o.mirror_f0.y, o.mirror_f0.z)) * 100.0f);
    o.mirror_f90 = lerp(one * real, o.mirror_f0, saturate(s.coat));
    const float2 d = pbr_dfg(o.nv, s.roughness);
    const float e = max(d.x + d.y, 1e-4f);
    const float3 single = o.mirror_f0 * d.x + o.mirror_f90 * d.y;
    const float3 avg = o.mirror_f0 + (o.mirror_f90 - o.mirror_f0) / 21.0f;
    float3 mirror = single + single * avg / (one - avg * (1.0f - e)) * (1.0f - e);
    // A metal's tint toward the edge, strongest near 82 degrees and gone at 90 (Kutz 2021's curve, at the look).
    const float edge = saturate(o.nv * pow(1.0f - o.nv, 6.0f) * 13.0f) * s.metalness;
    mirror = mirror * lerp(one, s.edge_tint, edge);
    const bool thin = s.transport == kPbrThin;
    if (s.film_nm > 0.0f) {
        mirror = lerp(pbr_film(o.nv, s.ior, s.film_nm), mirror, s.metalness);
    } else if (thin) {
        mirror = pbr_sheet_mirror(mirror, s.through);
    }
    mirror = saturate(mirror) * lerp(one, hue, max(pbr_matt(s.roughness, s.metalness), pbr_fibre_tinted(s.fibre) * (1.0f - s.metalness)));
    o.mirror = left * mirror;
    o.mirror_boost = o.mirror / max(single, one * 1e-4f);
    left = (left - o.mirror) * (1.0f - s.metalness);
    // The body.
    o.diffuse = float3(0.0f, 0.0f, 0.0f);
    o.behind = float3(0.0f, 0.0f, 0.0f);
    o.straight = float3(0.0f, 0.0f, 0.0f);
    if (s.transport == kPbrOpaque) {
        o.diffuse = left * s.albedo;
    } else if (thin && s.thin_spread > 0.0f) {
        // A pigmented sheet (a leaf, a petal, paper, a wing: light spreads behind it) passes light through its own
        // pigment: what comes through, spread or straight, is of its colour (`through` the share that passes, its hue the
        // art's). What it sends back is its colour less what passes of it, albedo (1 - through albedo): the sum
        // albedo (1 + through (1 - albedo)) stays within what reaches the body for every albedo (whole at albedo 1, the
        // white room's), and a bright channel keeps its colour in front. As (1 - through) albedo in front and through
        // alone behind, a backlit flower showed grey-white and a petal lost 60 % of its colour face on.
        const float3 passed = left * s.through * s.albedo;
        o.diffuse = left * s.albedo * (one - s.through * s.albedo);
        o.behind = passed * s.thin_spread;
        o.straight = passed * (1.0f - s.thin_spread);
    } else if (thin) {
        // A clear sheet (spread 0: a pane, a bubble) passes light as its `through` leaves it; what does not pass meets its
        // own colour.
        o.diffuse = left * (one - s.through) * s.albedo;
        o.straight = left * s.through;
    } else {
        const float3 kept = pow(saturate(s.through), one * (max(thickness, 0.0f) / max(s.depth, 1e-3f)));
        o.straight = left * kept;
        if (s.transport == kPbrMedium) {
            // What the body takes out of the way through, it scatters: back out by its own colour.
            o.diffuse = left * (one - kept) * s.albedo;
        }
    }
    // Light that wanders `scatter` units comes out round a bend of `bend` units: the shade's edge softens, the sum stays.
    o.wrap = s.transport == kPbrThin ? float3(0.0f, 0.0f, 0.0f) : pbr_wrap_of(s.scatter, bend);
    return o;
}

// ---- One light ----

// GGX with its own width along the tangent and across it, and Smith's height-correlated visibility (Heitz 2014).
inline float pbr_ggx(float nh, float th, float bh, float at, float ab) {
    const float x = th / at;
    const float y = bh / ab;
    const float k = x * x + y * y + nh * nh;
    return 1.0f / (kPbrPi * at * ab * k * k);
}

inline float pbr_smith(float nv, float tv, float bv, float nl, float tl, float bl, float at, float ab) {
    const float gv = nl * sqrt(tv * tv * at * at + bv * bv * ab * ab + nv * nv);
    const float gl = nv * sqrt(tl * tl * at * at + bl * bl * ab * ab + nl * nl);
    return 0.5f / max(gv + gl, 1e-7f);
}

// The GGX widths along the tangent and across it; their product is alpha squared at every anisotropy.
inline float2 pbr_alphas(float rough, float anisotropy) {
    const float alpha = max(rough * rough, kPbrAlphaLeast);
    const float aspect = sqrt(1.0f - 0.9f * abs(anisotropy));
    const float wide = min(alpha / aspect, 1.0f);
    const float narrow = max(alpha * aspect, kPbrAlphaLeast);
    return anisotropy >= 0.0f ? float2(wide, narrow) : float2(narrow, wide);
}

// What a brushed lobe's boost is times at a look: the share in PbrLook is for a lobe as wide every way round, and along
// the brush the lobe is wider, across it narrower. With this the lobe sums to its share from every side.
inline float3 pbr_brushed(PbrSurface s, PbrLook o, float3 v, float2 a) {
    const float flat_ = max(v.x * v.x + v.y * v.y, 1e-8f);
    const float wide = sqrt((v.x * v.x * a.x * a.x + v.y * v.y * a.y * a.y) / flat_);
    const float2 even = pbr_dfg(o.nv, s.roughness);
    const float2 here = pbr_dfg(o.nv, sqrt(wide));
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    return (o.mirror_f0 * even.x + o.mirror_f90 * even.y) / max(o.mirror_f0 * here.x + o.mirror_f90 * here.y, one * 1e-4f);
}

// What the surface sends to the eye of a light of unit irradiance on a face square to it: reflectance times n.l, with
// the straight and refracted ways left out (they are rays, not lobes). `v` toward the eye and `l` toward the light in
// the surface's own frame: z the normal, x the tangent. Two parts: what its body sends back (its edge wrapped by what
// wanders inside, its fuzz's grazing light, what comes through a sheet from behind it) and what its faces mirror.
inline float3 pbr_light_body(PbrSurface s, PbrLook o, float3 l) {
    const float3 sum = o.diffuse * pbr_wrapped(l.z, o.wrap) / kPbrPi;
    if (l.z < 0.0f) {
        return sum + o.behind * (-l.z) / kPbrPi;
    }
    // The sheen leans to grazing lights too: (1 - n.l)^m over the half-sphere sums to 2 / ((m + 1)(m + 2)). A light straight over
    // the face comes in a hair over 1, and the root of what is then under 0 is no number: every level floor went black for the
    // frame the sun stood square over it, sheen or none.
    const float m = lerp(3.0f, 1.0f, saturate(s.sheen_roughness));
    return sum + o.sheen * (pow(saturate(1.0f - l.z), m) * (m + 1.0f) * (m + 2.0f) * 0.5f * l.z / kPbrPi);
}
inline float3 pbr_light_coat(PbrSurface s, PbrLook o, float3 v, float3 l) {
    if (!(s.coat > 0.0f) || l.z < 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 h = normalize(v + l);
    const float ac = max(s.coat_roughness * s.coat_roughness, kPbrAlphaLeast);
    const float fc0 = pbr_f0_of(s.coat_ior);
    const float fc = fc0 + (1.0f - fc0) * pbr_pow5(1.0f - saturate(dot(v, h)));
    const float lobe = pbr_ggx(h.z, h.x, h.y, ac, ac) * pbr_smith(max(v.z, kPbrNvLeast), v.x, v.y, l.z, l.x, l.y, ac, ac) * l.z;
    return float3(1.0f, 1.0f, 1.0f) * (fc * o.coat_boost * lobe);
}
inline float3 pbr_light_mirror(PbrSurface s, PbrLook o, float3 v, float3 l) {
    if (l.z < 0.0f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    const float3 h = normalize(v + l);
    const float2 a = pbr_alphas(s.roughness, s.anisotropy);
    const float3 f = o.mirror_f0 + (o.mirror_f90 - o.mirror_f0) * pbr_pow5(1.0f - saturate(dot(v, h)));
    const float lobe = pbr_ggx(h.z, h.x, h.y, a.x, a.y) * pbr_smith(max(v.z, kPbrNvLeast), v.x, v.y, l.z, l.x, l.y, a.x, a.y) * l.z;
    if (s.anisotropy != 0.0f) {
        return f * o.mirror_boost * pbr_brushed(s, o, v, a) * lobe;
    }
    return f * o.mirror_boost * lobe;
}
inline float3 pbr_light(PbrSurface s, PbrLook o, float3 v, float3 l) {
    return pbr_light_body(s, o, l) + pbr_light_coat(s, o, v, l) + pbr_light_mirror(s, o, v, l);
}

// The surface as a light `spread` wide (its radius over its distance) finds it: each lobe and the light's face folded
// together. The lobes stay whole ones, so the light's highlight keeps its energy at every size.
inline float pbr_widened(float rough, float spread) {
    return sqrt(saturate(max(rough * rough, kPbrAlphaLeast) + 0.5f * max(spread, 0.0f)));
}
inline PbrSurface pbr_lit_by(PbrSurface s, float spread) {
    PbrSurface lit = s;
    lit.roughness = pbr_widened(s.roughness, spread);
    lit.coat_roughness = pbr_widened(s.coat_roughness, spread);
    return lit;
}
// The same where the surface itself turns within the pixel (a thin rim, a small ball): the square of its normal's turn a pixel
// along the frame's x and along its y. Each way is widened by its own turn alone: the lobe's mean over the rim is then the rim's
// own, where one widened every way round lost six sevenths of a thin rim's light.
static const float kPbrTurnShare = 0.5f, kPbrTurnMost = 0.18f;  // of the turn squared; what a lobe's width squared gains at most
struct PbrTurn {
    float2 way;  // the cosine and sine of the angle from the frame's x to the way it turns most
    float2 by;   // the squares of the turn along that way and across it
};
// From how the normal moves in the surface's frame a pixel across the screen (`a`) and a pixel down it (`b`).
inline PbrTurn pbr_turn(float2 a, float2 b) {
    const float xx = a.x * a.x + b.x * b.x, yy = a.y * a.y + b.y * b.y, xy = a.x * a.y + b.x * b.y;
    const float apart = sqrt((xx - yy) * (xx - yy) + 4.0f * xy * xy);
    PbrTurn t;
    t.by = float2(0.5f * (xx + yy + apart), max(0.5f * (xx + yy - apart), 0.0f));
    const float c = apart > 1e-12f ? sqrt(saturate(0.5f + 0.5f * (xx - yy) / apart)) : 1.0f;
    t.way = float2(c, sqrt(1.0f - c * c) * (xy < 0.0f ? -1.0f : 1.0f));
    return t;
}
// A direction of the surface's frame in the frame that turns most along x.
inline float3 pbr_turned(float3 d, PbrTurn t) {
    return float3(d.x * t.way.x + d.y * t.way.y, d.y * t.way.x - d.x * t.way.y, d.z);
}
inline PbrSurface pbr_lit_on(PbrSurface s, float spread, float2 turn) {
    PbrSurface lit = pbr_lit_by(s, spread);
    if (s.anisotropy == 0.0f && turn.x + turn.y > 1e-8f) {
        const float even = lit.roughness * lit.roughness;
        const float x = min(sqrt(even * even + min(kPbrTurnShare * turn.x, kPbrTurnMost)), 1.0f);
        const float y = min(sqrt(even * even + min(kPbrTurnShare * turn.y, kPbrTurnMost)), 1.0f);
        lit.roughness = sqrt(sqrt(x * y));
        lit.anisotropy = x >= y ? (1.0f - y / x) / 0.9f : -(1.0f - x / y) / 0.9f;  // pbr_alphas gives x and y back
    }
    return lit;
}
// And its shares as those lobes have them: a wider lobe loses more to its own bumps, and its boost makes that good, so what
// the lights of a whole sky add is what the faces mirror of it.
inline PbrLook pbr_look_lit(PbrSurface lit, PbrLook look) {
    PbrLook o = look;
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    const float2 d = pbr_dfg(look.nv, lit.roughness);
    o.mirror_boost = look.mirror / max(look.mirror_f0 * d.x + look.mirror_f90 * d.y, one * 1e-4f);
    if (look.coat > 0.0f) {
        const float2 c = pbr_dfg(look.nv, lit.coat_roughness);
        o.coat_boost = look.coat / max(pbr_f0_of(lit.coat_ior) * c.x + c.y, 1e-4f);
    }
    return o;
}

// What both its faces mirror of even light, and the roughness one lobe in their place has: each by the light it carries.
inline float3 pbr_mirrors(PbrLook o) {
    return o.mirror + float3(1.0f, 1.0f, 1.0f) * o.coat;
}
inline float pbr_mirrors_rough(PbrSurface s, PbrLook o) {
    const float own = pbr_luminance(o.mirror);
    return o.coat > 0.0f ? lerp(s.roughness, s.coat_roughness, o.coat / max(o.coat + own, 1e-6f)) : s.roughness;
}

// What the surface sends to the eye in all: the light that reaches it from every side but its mirrors (irradiance / pi
// in front and behind), the radiance its coat and its own mirror bring (each filtered over its lobe), what is seen
// through it, the lights' part (the sum of pbr_light times each light's irradiance), and its own light.
inline float3 pbr_gather(PbrSurface s, PbrLook o, float3 front, float3 behind, float3 coat_sees, float3 mirror_sees, float3 beyond, float3 lights) {
    return (o.diffuse + o.sheen) * front + o.behind * behind + coat_sees * o.coat + o.mirror * mirror_sees + o.straight * beyond + lights +
           s.emission;
}

#endif
