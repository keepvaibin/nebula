// SPDX-License-Identifier: GPL-3.0-only
// What a surface of the scene is: one reading of its item's words and its cooked record, for a ray's hit (rt_shade.hlsli), a
// pixel of the screen (rt_mirror.hlsli) and the surface pass that draws one. Nothing after this asks which of them it was, so
// a wet rock, a varnished plank or a felt cap is one thing looked at, in a mirror, in a bounce and in the reference.
// Included after g_items is declared.
#ifndef NEBULA_RT_MATERIAL_HLSLI
#define NEBULA_RT_MATERIAL_HLSLI

#include "rt_frame.hlsli"
#include "rt_offset.hlsli"
#include "shade_core.hlsli"
#include "../pbr/surface_record.hlsli"

static const uint kRtHitVertexColour = 8u, kRtHitEnvironment = 16u;
// Item word 1 (rt_glue.cpp): an area light (a glowing part no emitter stands for: wider than one, or with no bound).
static const uint kRtItemArea = 32u;
static const uint kRtItemBeing = 1u << 30u;  // a being's glowing body (a character's, or skinned): lit, its glow over that
static const uint kRtItemHot = 1u << 31u;    // a hot body by its name (lava, a sun): shows its colour whatever light reaches it
// Item word 14 bits 0-23: the record's emission, a channel's square root over this (rt_record.h kRtEmissionMost).
static const float kRtEmissionMost = 16.0f;
static const float kRtFlat = 1.0e6f;  // the bend of a face that does not bend (PbrLook::wrap)
// What multiplies the vertex's colour on a hit record's base: the cooker read the material with the vertex's colour mid
// grey (hit_record.rs raster_colour) and undoes only the colour map's grey (`read`: twice where a stage samples a
// colour map, once where none does), so the vertex's grey is undone here, map or none. Both the hit (rt_hit_read) and
// the surface (rt_surface.hlsl S.base).
static const float kVertexGrey = 2.0f;

float3 rt_bytes3(uint w) {
    return float3(float(w & 255u), float(w >> 8u & 255u), float(w >> 16u & 255u)) / 255.0f;
}

// ---- What a surface is: its cooked record (pbr/surface_record.h), sixteen words by four loads.
// An item's word 18: bit 31 and the record's number, its first byte in g_items over 64 (the step's copy of the
// material's record, its tint and its light as the game animates them this step). A draw nothing cooked a record for (a
// mod's mesh, code-drawn water) has none, and is what its item's own words say: a colour, a roughness, a metalness, an
// index and an emission. Both give one RtMaterial; nothing after this asks which it was.
static const float kRtSceneNits = 100.0f;  // the scene's 1.0, cd/m2

struct RtMaterial {
    PbrSurface s;         // its emission in the scene's light
    uint4 maps;           // albedo, mask (roughness, metalness or wetness, cavity), normal, emission
    PbrArt art;           // its colour, and the colour its emission is times
    PbrArt light;
    bool art_f0;          // a metal whose reflectance is its art's colour
    bool wet;             // the mask map's green is wetness
    float grey;           // rt_face's
    uint height;          // the record's word of its height map (pbr/surface_height.hlsli)
    float cavity;         // how much of its mask map's cavity counts
};

// A map times one encoded colour, times the vertices' where `vertex` is 1.
PbrArt rt_plain_art(float3 gain, float vertex) {
    PbrArt a;
    a.gain = gain;
    a.base = float3(0.0f, 0.0f, 0.0f);
    a.vertex_on_map = vertex;
    a.vertex_on_base = 0.0f;
    return a;
}

RtMaterial rt_material(uint at, uint4 w0, uint4 w2, uint4 w3) {
    RtMaterial m;
    const uint named = g_items.Load(at + 72u);
    const uint class_ = w2.w & 255u;
    if ((named & kRtRecordFlag) != 0u) {
        const PbrRecord r = pbr_load_record(g_items, named & ~kRtRecordFlag);
        m.s = pbr_open(r);
        m.maps = pbr_textures(r);
        m.art = pbr_open_art(r);
        m.light = rt_plain_art(float3(1.0f, 1.0f, 1.0f), 0.0f);
        if (pbr_light_is_art(r)) {
            m.light = m.art;
        }
        m.s.emission /= kRtSceneNits;
        m.art_f0 = pbr_f0_is_art(r);
        m.wet = pbr_wet_mask(r);
        m.grey = 1.0f;
        m.height = r.d.w;
        m.cavity = pbr_cavity_share(r);
    } else {
        const float3 colour = rt_bytes3(w3.x);  // encoded, as its map and its vertices' colour are
        const uint ior_bits = w3.w >> 12u & 255u;
        const bool clear = class_ == kClassGlass || class_ == kClassWater || class_ == kClassWaterFoam;
        // Its emission: a root of the display's value over kRtEmissionMost, its strength past 1 times the light.
        const float3 root = rt_bytes3(w3.z);
        const float3 own = root * root * kRtEmissionMost;
        const float strength = max(max(own.r, max(own.g, own.b)), 1.0f);
        const bool area = (w0.y & kRtItemArea) != 0u;
        const bool body = (w3.z >> 25u & 1u) != 0u;
        const bool being = (body || area) && (w0.y & kRtItemBeing) != 0u;  // shows its art's colour at most
        const bool shines = class_ == kClassEmissive || (w0.y & kRtItemHot) != 0u;
        const bool dark = max(own.r, max(own.g, own.b)) <= 0.002f;
        // A glowing body or an area light shines over its own surface; any other class's word is a light of the lamps' list.
        const bool glows = shines || body || area;
        const float vertex = (w2.w >> 8u & kRtHitVertexColour) != 0u ? 1.0f : 0.0f;
        m.art = rt_plain_art(shines ? float3(0.0f, 0.0f, 0.0f) : colour, vertex);
        m.light = rt_plain_art(dark ? colour : own / strength, vertex);
        m.s.albedo = pbr_srgb_decode(m.art.gain);
        m.s.roughness = float(w2.w >> 16u & 255u) / 255.0f;
        m.s.metalness = float(w2.w >> 24u) / 255.0f;
        m.s.ior = clear && ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : class_ == kClassWater || class_ == kClassWaterFoam ? kShadeIorWater : kShadeIorDefault;
        m.s.f0 = float3(0.0f, 0.0f, 0.0f);
        m.s.edge_tint = float3(1.0f, 1.0f, 1.0f);
        m.s.anisotropy = 0.0f;
        m.s.coat = 0.0f;
        m.s.coat_roughness = 0.0f;
        m.s.coat_ior = kShadeIorDefault;
        m.s.sheen = float3(0.0f, 0.0f, 0.0f);
        m.s.sheen_roughness = 0.0f;
        // A crown of leaves, a cloud: what its far side lets through (word 14 bits 26 up).
        const float through = float(w3.z >> 26u) / 63.0f;
        m.s.transport = through > 0.0f ? kPbrThin : kPbrOpaque;
        m.s.through = pbr_srgb_decode(colour) * through;
        m.s.thin_spread = 1.0f;
        m.s.depth = 0.0f;
        m.s.scatter = float3(0.0f, 0.0f, 0.0f);
        m.s.film_nm = 0.0f;
        const float lit = !glows || (dark && !shines) ? 0.0f : being ? 1.0f : strength;
        m.s.emission = float3(lit, lit, lit);
        const uint map = w2.x == 0xFFFFFFFFu ? kPbrNoTexture : (w2.x & kPbrNoTexture) | 1u << 23u | 1u << 25u;
        m.maps = uint4(map, kPbrNoTexture, kPbrNoTexture, map);
        m.art_f0 = true;
        m.wet = false;
        m.grey = kVertexGrey;
        m.height = kPbrNoHeight;
        m.cavity = 0.0f;
    }
    return m;
}

// The surface at one point of it: `colour` its art there (linear), with the roughness and the metalness its maps and its decals
// left it. A hit and a pixel keep no tangent: a brushed lobe by its mean. Where the mask map's green is wetness the film of
// water is in the roughness already (rt_paint), so it is no coat as well.
PbrSurface rt_surface_at(RtMaterial m, float3 colour, float rough, float metal, float3 emission) {
    PbrSurface s = m.s;
    s.albedo = pbr_within(colour, kShadeBaseMost);
    s.f0 = m.art_f0 ? colour : s.f0;
    s.roughness = rough;
    s.metalness = metal;
    s.anisotropy = 0.0f;
    s.coat = m.wet ? 0.0f : s.coat;
    s.emission = emission;
    return s;
}

#endif  // NEBULA_RT_MATERIAL_HLSLI
