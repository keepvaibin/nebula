// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What a surface of the scene is: one reading of its item's words and its cooked record, for a ray's hit (rt_shade.hlsli), a
// pixel of the screen (rt_mirror.hlsli) and the surface pass that draws one. Nothing after this asks which of them it was, so
// a wet rock, a varnished plank or a felt cap is one thing looked at, in a mirror, in a bounce and in the reference.
// Included after g_items is declared.
#ifndef NEBULA_RT_MATERIAL_HLSLI
#define NEBULA_RT_MATERIAL_HLSLI

#include "rt_ice.hlsli"
#include "rt_frame.hlsli"
#include "rt_offset.hlsli"
#include "rt_falloff.hlsli"
#include "shade_core.hlsli"
#include "../pbr/surface_record.hlsli"
#include "rt_thick_lava.hlsli"

static const uint kRtHitVertexColour = 8u, kRtHitEnvironment = 16u;
// Item word 1 (rt_glue.cpp): an area light (a glowing part no emitter stands for: wider than one, or with no bound).
static const uint kRtItemArea = 32u;
static const uint kRtItemBeing = 1u << 30u;  // a being's glowing body (a character's, or skinned): lit, its glow over that
static const uint kRtItemHot = 1u << 31u;    // a hot body by its name (lava, a sun): shows its colour whatever light reaches it
// Item word 1 bits 17-24 (rt_glue.cpp kRtItemDarkShift): how much of the part the game holds switched off (the Comet
// Observatory's, until its light is back), of 255. rt_item_lit: the share of itself it shows.
static const uint kItemDarkShift = 17u;
// What a switched-off part keeps: this much of its art's brightness, in a cool slate for every colour (its luminance 1), and this share
// of its mirror and its coat. A metal stays metal: its pipes are dim steel. It is lit as everything is, so shadows lie on it and its pipes take the sky's blue. At 0.06
// and no mirror its floors were one black, on which Mario threw no shadow.
static const float kItemOffShade = 0.18f, kItemOffShine = 0.6f;
static const float3 kItemOffHue = float3(0.87f, 1.0f, 1.37f);
static const float kItemOffPane = 0.05f;  // a pane's own body then, of a white face's light (its art says nothing: it is what lies behind it)
// Over this share a lamp that comes on shows its own light again; under it, it is a surface as every other part that is off.
static const float kItemOffGlow = 0.06f;
float rt_item_lit(uint item_flags) {
    return 1.0f - float(item_flags >> kItemDarkShift & 255u) / 255.0f;
}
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

struct RtMaterial {
    PbrSurface s;         // its emission in the scene's light
    float detail;         // how much of its colour map shows (pbr_art_texel)
    uint4 maps;           // albedo, mask (roughness, metalness or wetness, cavity), normal, emission
    PbrArt art;           // its colour, and the colour its emission is times
    PbrArt light;
    bool art_f0;          // a metal whose reflectance is its art's colour
    bool wet;             // the mask map's green is wetness
    float grey;           // rt_face's
    uint height;          // the record's word of its height map (pbr/surface_height.hlsli)
    float cavity;         // how much of its mask map's cavity counts
    bool gold;            // a coin's metal, with a light of its own: rt_coin_look
    float4 kind_hue;      // a grey metal's kind (silver, iron, chrome): its hue, w 1; its art gives its brightness alone
    float lit;            // rt_item_lit
};

// A grey metal's hue by its kind (item word 15 bits 12-19 on a metal: hit_record.rs METAL_KINDS' place + 1), the kind's
// F0 over its luminance; w 0 for any other kind, whose art's own colour is its reflectance. A painted part of an iron hull
// (Battlerock's disks over a yellow map) mirrors as iron, its art's light and dark kept: a gain of 0 to
// 1 can make no grey of a yellow map but by making it near black.
float4 rt_grey_metal_hue(uint kind) {
    return kind == 2u ? float4(1.0132f, 1.0007f, 0.9538f, 1.0f)    // silver 0.972 0.960 0.915
         : kind == 4u ? float4(0.9942f, 0.9995f, 1.0225f, 1.0f)    // iron 0.562 0.565 0.578
         : kind == 5u ? float4(0.9917f, 1.0025f, 0.9989f, 1.0f)    // chrome 0.550 0.556 0.554
         : kind == 8u ? float4(0.9935f, 0.9995f, 1.0238f, 1.0f)    // weathered steel 0.328 0.330 0.338
         : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

// A metal's reflectance, `art` linear: its art's (art_f0) or its record's F0, a grey kind's hue over its luminance.
float3 rt_metal_f0(RtMaterial m, float3 art) {
    return m.kind_hue.w > 0.0f ? m.kind_hue.rgb * dot(art, float3(0.2126f, 0.7152f, 0.0722f)) : art;
}

// A map times one encoded colour, times the vertices' where `vertex` is 1.
PbrArt rt_plain_art(float3 gain, float vertex) {
    PbrArt a;
    a.gain = gain;
    a.base = float3(0.0f, 0.0f, 0.0f);
    a.vertex_on_map = vertex;
    a.vertex_on_base = 0.0f;
    return a;
}

// Gold with a glow of its own is a thing to collect (a coin, a ? coin, a Power Star): the game paints it shining, and
// by mirroring alone it was olive under a night sky. Its row's glow is a share of the stage's white in the gold's own
// colour (the row's 0.5, held as 50 cd/m2, is seven tenths), so it is as bright in the dark of space as on a beach.
static const float kRtGoldShareNits = 70.0f;  // the record's cd/m2 that stand for the whole of the stage's white
bool rt_gold(float3 f0) {
    return f0.r > 2.0f * f0.b;  // gold mirrors little blue; a coin plate's steel does not
}
float3 rt_gold_glow(float3 nits, float3 f0) {
    return nits / kRtGoldShareNits * f0;
}
// A violet one is a purple coin.
bool rt_coin_metal(float3 f0) {
    return rt_gold(f0) || f0.b > 3.0f * f0.g;
}
// Such a thing is shown in one studio wherever it lies, as the polished stones are (rt_shade.hlsli rt_studio): a wide lamp over it
// and to the eye's side, and brown shade under it. In a room of even bright sand a coin mirrored the same light from every side: its
// rim, its face and its slot were one flat tone. The game paints those three tones on the corners of its coins (`vertex`, encoded):
// the bevel white, the face half as light, the slot near black, and what the metal mirrors keeps them.
// The lamp as each mirrors it, as the game paints it: lemon in gold, pink in violet.
float3 rt_coin_lit(float3 f0) {
    return rt_gold(f0) ? float3(1.0f, 1.28f, 1.0f) : float3(1.2f, 2.6f, 1.0f);
}
struct RtCoinLook {
    float3 takes;  // its reflectance
    float3 gives;  // times its own light
};
bool rt_coin_plain(RtMaterial m) {
    return pbr_texture_index(m.maps.x) == kPbrNoTexture && m.art.vertex_on_map > 0.0f;
}
RtCoinLook rt_coin_look(RtMaterial m, float3 n, float3 view, float3 vertex) {
    const float l2 = dot(g_up.xyz, g_up.xyz);
    const float3 up = l2 > 0.25f ? g_up.xyz * rsqrt(l2) : float3(0.0f, 1.0f, 0.0f);
    const float turned = dot(n, normalize(up + 0.75f * view));
    const float painted = rt_coin_plain(m) ? saturate(max(vertex.r, max(vertex.g, vertex.b))) : 1.0f;
    const float corner = pow(painted, 1.6f);
    const bool violet = !rt_gold(m.s.f0);
    // Of its light, from every side: violet mirrors little of what lies about it. A gold made to shine like a lamp (the Grand Star, past
    // half the stage's white where a coin has two fifths) glows at its rims, and its middle stays the mirror it is: even all over, the
    // light washed the mirror out.
    const float lamp = saturate((max(m.s.emission.r, max(m.s.emission.g, m.s.emission.b)) - 0.5f) / 0.7f);
    const float rim = 1.0f - saturate(dot(n, view));
    const float even = violet ? 0.4f : 0.15f + lamp * (0.1f + 1.6f * rim * rim);
    const float shine = smoothstep(0.3f, 0.78f, turned) * corner;
    const float tone = corner * lerp(0.4f, 1.0f, smoothstep(-0.35f, 0.35f, turned));
    const float3 hue = m.s.f0 / max(max(m.s.f0.r, max(m.s.f0.g, m.s.f0.b)), 0.01f);
    RtCoinLook o;
    o.takes = m.s.f0 * tone * lerp(hue, float3(1.0f, 1.0f, 1.0f), tone);  // the darker the browner
    o.gives = (even * corner + (violet ? 1.5f : 2.9f) * shine) * lerp(float3(1.0f, 1.0f, 1.0f), rt_coin_lit(m.s.f0), shine);
    return o;
}

// A record's own light in the scene's units: the cook writes it as a share of white, kGlowWhite for the whole (glow_face.rs), so a lamp
// is one brightness in the dark of space and on a beach. By the stage's cd/m2 a sign shone twenty times white in space, and an item
// block was the game's flat picture there and a lit block elsewhere. A being shows its art's colour at most.
static const float kGlowWhite = 100.0f, kGlowMost = 3.0f;
float3 rt_glow_shown(float3 nits, uint item_flags) {
    const float most = (item_flags & kRtItemBeing) != 0u ? 1.0f : kGlowMost, bright = max(nits.r, max(nits.g, nits.b)) / kGlowWhite;
    return nits / kGlowWhite * min(1.0f, most / max(bright, 1e-6f));
}

RtMaterial rt_material(uint at, uint4 w0, uint4 w2, uint4 w3) {
    RtMaterial m;
    const uint named = g_items.Load(at + 72u);
    const uint class_ = w2.w & 255u;
    m.lit = rt_item_lit(w0.y);
    if ((named & kRtRecordFlag) != 0u) {
#if defined(NEBULA_RT_WIDE)
        const uint row = (named & ~kRtRecordFlag) * 4u;  // pbr_load_record, read wide
        PbrRecord r;
        r.a = g_items_wide[row];
        r.b = g_items_wide[row + 1u];
        r.c = g_items_wide[row + 2u];
        r.d = g_items_wide[row + 3u];
#else
        const PbrRecord r = pbr_load_record(g_items, named & ~kRtRecordFlag);
#endif
        m.s = pbr_open(r);
        m.maps = pbr_textures(r);
        m.art = pbr_open_art(r);
        m.detail = pbr_art_detail(r);
        m.light = rt_plain_art(float3(1.0f, 1.0f, 1.0f), 0.0f);
        if (pbr_light_is_art(r)) {
            m.light = m.art;
        }
        // What its face shows of its own light (glow_face.rs), a share of the stage's white; a gold's own glow in its own colour.
        m.gold = pbr_own_metal(r) && rt_coin_metal(m.s.f0) && m.s.emission.r > 0.0f;
        m.s.emission = pbr_own_metal(r) && rt_coin_metal(m.s.f0) ? rt_gold_glow(max(m.s.emission.r, max(m.s.emission.g, m.s.emission.b)).xxx, m.s.f0) : rt_glow_shown(m.s.emission, w0.y);
        // A hot body (kRtItemHot: lava, a sun by its name) shines at its glow's luminance over the stage's white (word 14:
        // rt_glue rt_hot_emission_bytes) on this route as on the plain one. Its record's emission is the cook's, none for a
        // lava by name: Melty Molten's lava sea, an area light of this route, sent no light to any ray that met it, at 30
        // cd/m2 or at 500, and the rock at its shore took none (owner 12-17, lava a genuine light).
        // Not a lava with a picture of its own (rt_thick_lava.hlsli): that word is empty where its glow is a lamp's, and a geyser's
        // column at Bowser's last fight was black rock.
        if ((w0.y & kRtItemHot) != 0u && !((r.d.w & kPbrNoHeight) == kPbrNoHeight && thick_is_lava(r.d.w))) {
            const float3 root = rt_bytes3(w3.z);
            m.s.emission = root * root * kRtEmissionMost;
            m.light = rt_plain_art(float3(1.0f, 1.0f, 1.0f), 0.0f);
        }
        m.art_f0 = pbr_f0_is_art(r);
        m.wet = pbr_wet_mask(r);
        m.grey = 1.0f;
        m.height = r.d.w;
        m.cavity = pbr_cavity_share(r);
        // Its metal's kind is the item's (word 15 bits 12-19) on this route too: Battlerock's disks are records.
        m.kind_hue = rt_grey_metal_hue(class_ == kClassMetal ? (w3.w >> 12u & 255u) : 0u);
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
        // A hot body's three bytes are its light already linear (rt_glue rt_hot_emission_bytes), not the display's value:
        // its hue is encoded for the art's route, which decodes it, so it is converted once, as on the record's route.
        const bool hot = (w0.y & kRtItemHot) != 0u;
        const float peak = rt_hot_peak(own.r, own.g, own.b);  // faded to black: no light
        m.light = rt_plain_art(hot ? pbr_srgb_encode(own / rt_hot_over(peak)) : dark ? colour : own / strength, vertex);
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
        m.s.fibre = 0.0f;
        const float lit = !glows || (dark && !shines) ? 0.0f : hot && (peak == 0.0f || !being) ? peak : being ? 1.0f : strength;
        m.s.emission = float3(lit, lit, lit);
        const uint map = w2.x == 0xFFFFFFFFu ? kPbrNoTexture : (w2.x & kPbrNoTexture) | 1u << 23u | 1u << 25u;
        m.maps = uint4(map, kPbrNoTexture, kPbrNoTexture, map);
        m.detail = 1.0f;
        m.art_f0 = true;
        m.gold = false;
        m.kind_hue = rt_grey_metal_hue(class_ == kClassMetal ? ior_bits : 0u);
        m.wet = false;
        m.grey = kVertexGrey;
        m.height = kPbrNoHeight;
        m.cavity = 0.0f;
    }
    return m;
}

// Worn stone: a wet record whose mask is its colour's own map, the one that bends the game's painted sheen (pbr_pack.rs). It has
// a coat of this index over all of it, 0.025 of the light straight on (rt_shade.hlsli rt_worn_normal), and the ground's index is
// the one it has under that coat.
static const float kWornIor = 1.376f, kWornGround = 1.1f;
bool rt_is_worn(RtMaterial m) {
    return m.wet && pbr_texture_index(m.maps.y) != kPbrNoTexture && pbr_texture_index(m.maps.y) == pbr_texture_index(m.maps.x);
}

// The surface at one point of it: `colour` its art there (linear), with the roughness and the metalness its maps and its decals
// left it. A hit and a pixel keep no tangent: a brushed lobe by its mean. Where the mask map's green is wetness the film of
// water is in the roughness already (rt_paint), so it is no coat as well.
PbrSurface rt_surface_at(RtMaterial m, float3 colour, float rough, float metal, float3 emission) {
    PbrSurface s = m.s;
    s.albedo = pbr_within(colour, kShadeBaseMost);
    s.f0 = rt_metal_f0(m, m.art_f0 ? colour : m.gold ? colour : s.f0);  // (a coin's colour is what it takes: rt_coin_look)
    s.roughness = rough;
    s.metalness = metal;
    s.anisotropy = 0.0f;
    const bool worn = rt_is_worn(m);
    s.coat = worn ? 1.0f : m.wet ? 0.0f : s.coat;
    s.coat_ior = worn ? kWornIor : s.coat_ior;
    s.ior = worn ? kWornGround : s.ior;
    s.emission = emission;
    // Ice the game draws as solid is one body whatever its row's stuff is called: its paint holds the light it gives back
    // (rt_ice.hlsli), under one clear skin. By two stuffs a slide and the ice at its top met at a line of another blue.
    if (ice_kind(m.height) != 0u) {
        s.transport = kPbrOpaque;
        s.ior = kIceIndex;
        s.scatter = kIceWanders;
        s.coat = 0.0f;
        s.sheen = float3(0.0f, 0.0f, 0.0f);
        s.film_nm = 0.0f;
    }
    // A part that is switched off is a dark slate (kItemOffShade), with none of its colours, nothing through it and no light of its own,
    // but still metal or stone: its mirror is grey and dimmer.
    if (m.lit < 1.0f) {
        const float3 luma = float3(0.2126f, 0.7152f, 0.0722f);
        const float shine = lerp(kItemOffShine, 1.0f, m.lit);
        s.albedo = lerp(dot(s.albedo, luma) * kItemOffShade * kItemOffHue, s.albedo, m.lit);
        s.f0 = lerp(dot(s.f0, luma) * kItemOffShine, s.f0, m.lit);
        s.coat *= shine;
        s.ior = 1.0f + (s.ior - 1.0f) * sqrt(shine);  // what it mirrors straight on goes by the square of this
        s.through *= m.lit;
        s.sheen *= m.lit;
        s.film_nm = m.lit > 0.0f ? s.film_nm : 0.0f;
        s.transport = m.lit > 0.0f ? s.transport : kPbrOpaque;
    }
    return s;
}

// Whether the item whose words begin at `at` is lava, by its record's height word (rt_thick.hlsli); and what its faces show of the
// light on them: as the closure has it, a lava's mirror outshone by the melt. Every pass that shades an item takes it from here.
bool rt_item_lava(uint at) {
    const uint named = g_items.Load(at + 72u);
    if ((named & kRtRecordFlag) == 0u) {
        return false;
    }
    const uint height = g_items.Load((named & ~kRtRecordFlag) * 64u + 60u);
    return (height & kPbrNoHeight) == kPbrNoHeight && thick_is_lava(height);
}
PbrLook rt_item_look(uint at, PbrSurface s, float nv, float thickness, float bend) {
    const PbrLook o = pbr_look(s, nv, thickness, bend);
    if (!rt_item_lava(at)) {
        return o;
    }
    return lava_outshines(o);
}

#endif  // NEBULA_RT_MATERIAL_HLSLI
