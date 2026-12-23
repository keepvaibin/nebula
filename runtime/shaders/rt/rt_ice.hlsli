// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ice: the game's own picture of it, under a real clear skin. The game makes its ice of three layers: a picture of crystal facets
// (IceCrystal) that bends a painted reflection and a copy of the frame, or of frozen streaks (Rock_006_C) that bends one; sheets of
// cracks in it; and light added on top. Here the same pictures, read as the game reads them, give each facet its tilt, the ice its
// milky light and its streaks; the reflection and what is seen through are traced (index 1.31), and the way through takes what pure
// ice takes. Nothing in it is invented. Read by the surface pass (rt_surface.hlsl), by a ray's hit (rt_shade.hlsli) and by the clear
// passes (rt_transmit.hlsl, rt_clear.hlsl); one text for the shaders and C++ (ice_tests.cpp).
//
// What one metre of pure ice takes: Warren and Brandt 2008, table at atmos.uw.edu/ice_optical_constants: 4 pi k / wavelength of its
// imaginary index k at 610, 545 and 465 nm. 100 units are a metre.
//
// Which ice a surface is: the upper half of its record's height word (surface_record.hlsli word 15), as a thick liquid's
// (rt_thick.hlsli), beside whose kinds these stand: bits 16-19 the kind, 20-24 and 25-29 how light its picture is where it is
// darkest and where it is lightest, in 31 steps (alike: it names no picture, and its own art is its colour).
#ifndef NEBULA_RT_ICE_HLSLI
#define NEBULA_RT_ICE_HLSLI

static const uint kIceClear = 5u;  // crystal facets: a frozen lake, an island, a slab
static const uint kIceWhite = 6u;  // frosted ice with streaks in it: the slide, boulders, spikes

inline uint ice_kind(uint height_word) {
    const uint kind = (height_word & 0xFFFFu) == 0xFFFFu ? (height_word >> 16u) & 15u : 0u;
    return kind == kIceClear || kind == kIceWhite ? kind : 0u;
}

static const float kIceIndex = 1.31f;
static const float3 kIceWanders = float3(4.0f, 7.0f, 9.0f);              // units light goes in it before it comes out again
static const float kIceMetre = 100.0f;                                   // units
static const float3 kIceTakes = float3(0.14193f, 0.04729f, 0.00443f);    // a metre: red, green, blue

// What a thick body of ice sends back of the light that enters it, its bubbles turning `back` of it a metre: the diffuse
// reflectance of a half space by similarity (van de Hulst 1980; Christensen and Burley 2015 start from the same number).
inline float3 ice_body(float back) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    const float3 s2 = kIceTakes / (kIceTakes + one * max(back, 1e-3f));
    const float3 s = float3(sqrt(s2.x), sqrt(s2.y), sqrt(s2.z));
    return (one - s) * (one - s * 0.139f) / (one + s * 1.17f);
}
// What of that comes out through the skin: the skin turns back 1 - (1 - 0.061) / 1.31^2 of an even light from inside (0.061 what it
// turns back from outside), which goes round again.
static const float kIceKeeps = 0.453f;
inline float3 ice_out(float3 body) {
    return body * (1.0f - kIceKeeps) / (float3(1.0f, 1.0f, 1.0f) - body * kIceKeeps);
}
// Ice that is seen through (a lake's skin, a block, a frozen creature: rt_transmit.hlsl): how much its bubbles turn back a metre,
// for the light they send toward the eye.
static const float kIceSeenBack = 8.0f;
static const float kIcePainted = 0.45f;  // ice of this much body is a creature's: its paint shows in it, its skin has no rime
inline bool ice_by_index(float index) {
    return index >= 1.295f && index <= 1.325f;
}
// What is left of light after `way` units of clear ice.
inline float3 ice_through(float way) {
    const float m = max(way, 0.0f) / kIceMetre;
    return float3(exp(-kIceTakes.x * m), exp(-kIceTakes.y * m), exp(-kIceTakes.z * m));
}

// The way the look goes on in the ice (Snell), and how steeply down it goes.
struct IceWay {
    float3 dir;
    float down;
    float facing;
};
inline IceWay ice_way(float3 view, float3 normal) {
    const float over = 1.0f / kIceIndex;
    const float3 slant = view - normal * dot(view, normal);
    IceWay w;
    w.facing = max(dot(view, normal), 0.02f);
    w.down = sqrt(max(1.0f - dot(slant, slant) * over * over, 0.05f));
    w.dir = normalize(slant * -over - normal * w.down);
    return w;
}
static const float kIceShade = 0.25f;  // of the sun, in the ice under a shadow: it comes in from beside it
// The light in ice under its skin: the sun by what reaches it there, softly about the face, and the sky; both come in about the
// place, so what stands there keeps out its share of either (`open_`). With the sun's part whole a rock and Mario had no dark at their foot.
inline float3 ice_light(float3 seen, float3 sun, float3 sky, float toward, float open_) {
    return (sun * (float3(kIceShade, kIceShade, kIceShade) + seen * (1.0f - kIceShade)) * (0.5f + 0.5f * saturate(toward)) + sky) * open_;
}

// ---- The game's pictures in it, each surface by its own registers (pbr_pack.rs ice_register).
static const float kIceFacetSkin = 0.415f;  // repeats of the facets a repeat of the mesh's coordinate: at the skin (FaceMat's matrix)
static const float kIceFacetDeep = -0.21f;  // and deeper in it (BackFaceMat's)
static const float kIceDeep = 45.0f;        // units under the skin at which the deeper facets lie
static const float kIceUnder = 12.0f;       // and the streaks of frosted ice
static const float kIceTilt = 0.04f;       // how far a facet leans: 2 degrees; at 5 what stood under the lake was a mosaic, at 11 it curled like water
static const float kIceFacetPicture = 128.0f;  // texels of that picture a repeat
static const float kIceStreakRise = 1.6f;   // units a streak stands up, and the most it may lean
static const float kIceStreakLean = 0.12f;
static const float kIceFacetTexels = 10.0f; // a facet's width in its picture
static const float kIceMean = 0.433f;       // the picture's mean light
static const float kIceDeepShare = 0.6f;    // of the deeper facets' light, over the skin's
static const float kIceOver = 0.12f;        // the light behind it over which the game adds a facet's, encoded
static const float kIceWhitens = 0.6f;      // the white in a facet's light where it is all there: much light added is pale
static const float3 kIceDyed = float3(0.1f, 0.3f, 0.5f);  // what the game's far wall leaves of what lies behind it: blue
static const float kIceDepthAt = 40.0f;     // and after how many units two thirds of that is done
static const float kIceLitAt = 80.0f;       // after how many units of it two thirds of its light stand before what lies in it
static const float kIceCrack = 0.1f;        // the most a facet with air behind it turns back whole
static const float kIceMirrorLean = 0.4f;   // of a facet's lean, for its mirror: 2 degrees, so what is mirrored is still known
static const float kIceMirrorShown = 0.35f; // what a slab mirrors beside its Fresnel share: its picture's second face

// How open ice is to the sky about what stands on it (rt_clear.hlsl): what a thing `far_` along a ray takes of the ray's share, all
// of it at its foot and nothing at the reach.
static const float kIceOpenReach = 300.0f;  // units
static const uint kIceOpenRays = 8u;
inline float ice_taken(float far_) {
    const float left = saturate(1.0f - far_ / kIceOpenReach);
    return left * left;
}
// What is left of the light there, `taken` the share of all the rays: twice over, for the light goes in and comes out beside the
// same foot. Once over, a drum and Mario stood on the lake with no dark one could see.
inline float ice_open(float taken) {
    const float left = 1.0f - saturate(taken);
    return left * left;
}
// Of the look through it, what is left there: the light it sees by came in beside the foot too.
inline float ice_through_open(float open_) {
    return 0.4f + 0.6f * open_;
}

// The game reads its facets' light in a second picture of them (IceRingRefLight), at a place the first (IceCrystal) moves by its
// own level: `level` the first's there; the way to the read, in repeats.
inline float ice_bend(uint word, float level) {
    return 4.0f * (float((word >> 20u) & 31u) / 31.0f) * (level - 0.5f);
}
// The light its far wall adds everywhere, encoded.
inline float ice_even(uint word) {
    return float((word >> 25u) & 31u) / 31.0f;
}
// The second picture is the first, darkened: 0.877 of it less 0.235, within 0.006 in the mean over its 128 x 128 texels.
inline float ice_ring(float level) {
    return saturate(0.877f * level - 0.235f);
}
inline float ice_opened(float shown) {
    return shown <= 0.04045f ? shown / 12.92f : pow((shown + 0.055f) / 1.055f, 2.4f);
}
// A body of ice has one hue, its blue whole: its red as deep as its register's (`own`: halved, encoded), its green what as much pure
// ice leaves beside that red. By the register's green an island was violet, which no ice is.
inline float3 ice_hue(float3 own) {
    const float red = pow(clamp(own.x / max(max(own.x, max(own.y, own.z)), 1e-3f), 0.02f, 1.0f), 3.0f);
    return float3(red, pow(red, (kIceTakes.y - kIceTakes.z) / (kIceTakes.x - kIceTakes.z)), 1.0f);
}
// The light in the ice's facets as a surface's colour (linear), that our own light then lights: the game adds `own` twice times the
// picture over what is behind; as much light here, all of the ice's hue. Its grey parts, laid evenly, stood over the ice as milk.
inline float3 ice_glow(float3 own, float picture, float even_) {
    const float added = max(own.x, max(own.y, own.z)) * (2.0f * picture) + even_;
    const float all = ice_opened(added + kIceOver) - ice_opened(kIceOver);
    const float light = all / (1.0f + all);  // eased: left whole, its light facets were white and it stood as a crackle
    return lerp(ice_hue(own), float3(1.0f, 1.0f, 1.0f), kIceWhitens * light * light) * light;
}
// What of the look through a body of ice comes back after `way` units in it: dyed in ice's blue and dimmed, as the game's far wall does
// both, the more of it the deeper; what lies close under the skin (a stone rim) keeps its colour. By what pure ice takes alone, every
// slab showed the white frost under it, the lake the sky's cyan and Toy Time's the room.
inline float3 ice_dye(float way) {
    const float deep = 1.0f - exp(-max(way, 0.0f) / kIceDepthAt);
    return lerp(float3(1.0f, 1.0f, 1.0f), kIceDyed, deep);
}
// The share of its light that stands before what lies `way` units in it, as rt_transmit.hlsl leaves it to rt_clear.hlsl beside the
// look (a half and more: 0 is no look at all), and back: a stone rim close under the skin shows through less of it than the ground.
inline float ice_lit_kept(float way) {
    return 1.0f - 0.5f * exp(-max(way, 0.0f) / kIceLitAt);
}
inline float ice_lit(float kept) {
    return saturate(2.0f * kept - 1.0f);
}
static const float kIceFrostMirror = 0.3f;  // the share of its light that frosted ice mirrors, as a slab does (kIceMirrorShown); the rest is its white
// Frosted ice: its register's own colour, whiter where its streaks are light (`level` their picture, 0 to 1). White all over (from 0.45 up
// to 0.95) it was a matt slab in which no mirror showed; from the bare register up its scratches read as grey marble.
inline float3 ice_frost(float3 own, float level) {
    const float white = 0.25f + 0.6f * saturate(level);
    const float most = max(max(own.x, max(own.y, own.z)), 1e-3f);
    const float3 pale = lerp(own / most, float3(1.0f, 1.0f, 1.0f), 0.6f) * 0.98f;
    return float3(ice_opened(lerp(own.x, pale.x, white)), ice_opened(lerp(own.y, pale.y, white)), ice_opened(lerp(own.z, pale.z, white)));
}
// How much of its facets a look still tells apart whose footprint on their picture is `texels` wide.
inline float ice_told(float texels) {
    return saturate(1.5f - texels * 2.0f / kIceFacetTexels);
}
// The lean of a facet of this level: one way for one level, so a facet is one plane, and its neighbours lean other ways. `u`, `v`
// the ways of the mesh's coordinate over the face, unit.
inline float3 ice_lean(float3 u, float3 v, float level) {
    const float turn = level * 23.0f;
    return u * cos(turn) + v * sin(turn);
}
inline float3 ice_leaned(float3 normal, float3 lean, float told) {
    return normalize(normal + lean * (kIceTilt * told));
}
inline float3 ice_facet(float3 normal, float3 u, float3 v, float level, float told) {
    return ice_leaned(normal, ice_lean(u, v, level), told);
}
static const float kIceFaceted = 0.5f;      // in the skin's word for the clear pass: it has facets; over it, what they turn back
// The share a facet turns back beyond its Fresnel's: a crack with air behind it, where the picture is light.
inline float ice_crack(float picture) {
    const float light = saturate((picture - 0.2f) * 5.0f);
    return kIceCrack * light * light * (3.0f - 2.0f * light);
}
// ---- The sheets in it (Ice02_v: the long splinters the game draws in a slab): cracks, each a gap of air between two faces of ice. At a
// steep look a crack is clear; past the angle at which ice turns light back whole (49.8 degrees) it is a mirror. `c` the look's cosine
// to it, in the ice.
static const uint kIceSheetsMost = 4u;      // of them on a look, the nearest
static const float kIceSheetFrost = 0.08f;  // what a crack's frosted faces send back at any angle
static const float kIceSheetLit = 0.8f;    // and of the light on them, one that faces the sun: every splinter as bright as it is turned
static const float kIceSheetDye = 0.3f;     // of the way to it, as the ice dyes what lies in it: light stands in it, not behind it
static const float3 kIceSheetHue = float3(0.42f, 0.95f, 1.0f);  // and of that light: the pale cyan of the game's splinters
inline float ice_sheet_share(float c) {
    const float out2 = 1.0f - kIceIndex * kIceIndex * (1.0f - c * c);  // the cosine in the air, squared
    if (out2 <= 0.0f) {
        return 1.0f;
    }
    const float o = sqrt(out2);
    const float s = (kIceIndex * c - o) / (kIceIndex * c + o), p = (c - kIceIndex * o) / (c + kIceIndex * o);
    const float f = 0.5f * (s * s + p * p);
    return max(2.0f * f / (1.0f + f), kIceSheetFrost);  // both its faces, again and again between them
}
inline float ice_sheet_lit(float toward) {  // `toward` the cosine of its face to the sun, from either side
    const float c = saturate(abs(toward));
    return kIceSheetLit * (0.05f + 0.95f * c * c * c * c);
}
// The skin over streaks: `rise` how fast the level grows over the face, a unit.
inline float3 ice_streaked(float3 normal, float3 rise) {
    const float3 lean = rise * kIceStreakRise;
    const float much = sqrt(dot(lean, lean));
    return normalize(normal - lean * (min(much, kIceStreakLean) / max(much, 1e-6f)));
}
inline float ice_skin_rough(float level) {
    return 0.04f + 0.05f * level;
}

#endif
