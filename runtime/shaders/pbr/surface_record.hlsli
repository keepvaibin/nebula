// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The 64-byte surface record in a shader: four loads of four words and no branch on what the surface is. The words are
// galaxy/render/pbr/surface_record.h's.
#ifndef NEBULA_PBR_SURFACE_RECORD_HLSLI
#define NEBULA_PBR_SURFACE_RECORD_HLSLI

#include "display_transform.hlsli"
#include "surface_closure.hlsli"

static const uint kPbrNoTexture = 0x000FFFFFu;
static const uint kPbrNoHeight = 0xFFFFu;
static const uint kPbrSlotBits = (1u << 27u) - 1u;

struct PbrRecord {
    uint4 a;
    uint4 b;
    uint4 c;
    uint4 d;
};

PbrRecord pbr_load_record(ByteAddressBuffer records, uint index) {
    PbrRecord r;
    r.a = records.Load4(index * 64u);
    r.b = records.Load4(index * 64u + 16u);
    r.c = records.Load4(index * 64u + 32u);
    r.d = records.Load4(index * 64u + 48u);
    return r;
}

float pbr_u8(uint w, uint at) {
    return float((w >> at) & 255u) / 255.0f;
}
float pbr_s8(uint w, uint at) {
    const int wide = int((w >> at) << 24u) >> 24;
    return max(float(wide), -127.0f) / 127.0f;
}
float3 pbr_colour10(uint w) {
    const float3 v = float3(float(w & 1023u), float((w >> 10u) & 1023u), float((w >> 20u) & 1023u)) / 1023.0f;
    return v * v;
}
float3 pbr_signed10(uint w) {
    const int3 wide = int3(int(w << 22u), int(w << 12u), int(w << 2u)) >> 22;
    return max(float3(wide), -511.0f) / 511.0f;
}
float3 pbr_shared_exponent(uint w) {
    return float3(float(w & 511u), float((w >> 9u) & 511u), float((w >> 18u) & 511u)) * exp2(float(w >> 27u) - 24.0f);
}

bool pbr_f0_is_art(PbrRecord r) { return (r.a.y >> 30u & 1u) != 0u; }
// A metal with a reflectance of its own: word 1 is that, and the art has no base.
bool pbr_own_metal(PbrRecord r) { return (r.a.w >> 8u & 255u) != 0u && !pbr_f0_is_art(r); }

// The art's numbers (surface_closure.hlsli PbrArt).
PbrArt pbr_open_art(PbrRecord r) {
    const float over = float(1u << (r.c.w >> 28u & 3u));
    PbrArt a;
    a.gain = pbr_signed10(r.a.x) * over;
    a.base = pbr_own_metal(r) ? float3(0.0f, 0.0f, 0.0f) : pbr_signed10(r.a.y) * over;
    a.vertex_on_map = float(r.c.w >> 27u & 1u);
    a.vertex_on_base = float(r.c.w >> 30u & 1u);
    return a;
}

// The record's surface before its maps are read: its art's where map and mesh are white.
PbrSurface pbr_open(PbrRecord r) {
    PbrSurface s;
    const float3 white = float3(1.0f, 1.0f, 1.0f);
    s.albedo = pbr_srgb_decode(pbr_art(pbr_open_art(r), white, white));
    s.transport = pbr_drawn_transport(r.a.x >> 30u, r.a.z >> 30u);
    s.f0 = pbr_own_metal(r) ? pbr_colour10(r.a.y) : float3(0.0f, 0.0f, 0.0f);
    s.edge_tint = pbr_colour10(r.a.z);
    s.roughness = pbr_u8(r.a.w, 0u);
    s.metalness = pbr_u8(r.a.w, 8u);
    s.ior = 1.0f + pbr_u8(r.a.w, 16u);
    s.anisotropy = pbr_s8(r.b.x, 0u);
    s.coat = pbr_u8(r.b.x, 16u);
    s.coat_roughness = pbr_u8(r.b.x, 24u);
    s.coat_ior = 1.0f + pbr_u8(r.b.y, 0u);
    s.sheen_roughness = pbr_u8(r.b.y, 8u);
    s.thin_spread = pbr_u8(r.b.y, 16u);
    s.sheen = pbr_colour10(r.b.z);
    s.through = pbr_colour10(r.b.w);
    s.depth = float(r.c.x & 0xFFFFu) / 16.0f;
    s.film_nm = float(r.c.x >> 16u) / 16.0f;
    s.scatter = pbr_shared_exponent(r.c.y);
    s.emission = pbr_shared_exponent(r.c.z);
    s.fibre = float(r.a.y >> 31u);
    return s;
}

bool pbr_is_fibre(PbrRecord r) { return (r.a.y >> 31u) != 0u; }
uint pbr_cover(PbrRecord r) { return r.a.z >> 30u; }
float pbr_cavity_share(PbrRecord r) { return pbr_u8(r.a.w, 24u); }
float pbr_brush(PbrRecord r) { return pbr_u8(r.b.x, 8u); }
float pbr_phase(PbrRecord r) { return pbr_s8(r.b.y, 24u); }
bool pbr_two_sided(PbrRecord r) { return (r.b.z >> 30u & 1u) != 0u; }
bool pbr_wet_mask(PbrRecord r) { return (r.b.z >> 31u) != 0u; }
// A map's slot in the heap, the mesh's coordinate it is read by, and its wraps (across, down).
uint pbr_texture_index(uint word) { return word & kPbrNoTexture; }
uint pbr_texture_coordinate(uint word) { return (word >> 20u) & 7u; }
uint2 pbr_texture_wraps(uint word) { return uint2((word >> 23u) & 3u, (word >> 25u) & 3u); }
uint4 pbr_textures(PbrRecord r) { return uint4(r.c.w & kPbrSlotBits, r.d.x, r.d.y & kPbrSlotBits, r.d.z); }
// The art's map as faintly as the record shows it (ArtColour::detail): white at 0, the map as it is at 1.
float pbr_art_detail(PbrRecord r) { return 1.0f - float(r.d.y >> 27u) / 31.0f; }
float3 pbr_art_texel(float detail, float3 texel) {
    return float3(1.0f, 1.0f, 1.0f) + (texel - float3(1.0f, 1.0f, 1.0f)) * detail;
}
// The emission is times the art's colour: its map is the albedo's, or neither has one.
bool pbr_light_is_art(PbrRecord r) { return (r.c.w & kPbrSlotBits) == r.d.z; }
// A height map, where a pack brought one: its slot, its scale in units, the level on the mesh, its mode.
uint pbr_height_slot(PbrRecord r) { return r.d.w & 0xFFFFu; }
float pbr_height_scale(PbrRecord r) { const float v = pbr_u8(r.d.w, 16u); return v * v * 64.0f; }
float pbr_height_mid(PbrRecord r) { return float((r.d.w >> 24u) & 63u) / 63.0f; }
uint pbr_height_mode(PbrRecord r) { return r.d.w >> 30u; }

#endif
