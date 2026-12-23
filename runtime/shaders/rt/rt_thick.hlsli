// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Thick liquids: swamp, goo, tar, mud and lava. Their own picture is their relief (its lines are ridges, its darks hollows),
// and a slow swell, always calmer than the water's, lifts it and carries it a little. All of it is only to the eye: no mesh, no
// collision and no ray structure moves. Read by the surface pass (rt_surface.hlsl) and by a ray's hit (rt_shade.hlsli).
//
// Which liquid a surface is: the upper half of its record's height word (surface_record.hlsli word 15) where the lower half
// names no height map. 0 there is any other surface, for which nothing here is read or run.
//   bits 16-19  the kind (kThick*)
//   bits 20-31  the kind's own, 0 for its plain look
// Everything is in one space, the eye's, but for `place`, which is where the swell stands: the waves' world (rt_wave_world).
#ifndef NEBULA_RT_THICK_HLSLI
#define NEBULA_RT_THICK_HLSLI

static const uint kThickNone = 0u;
static const uint kThickSlime = 1u;      // swamp and goo: a wet skin, a soft mirror
static const uint kThickMud = 2u;        // mud, tar, ink: the same, stiffer
static const uint kThickLava = 8u;       // the melt itself: falls, flows
static const uint kThickLavaCrust = 9u;  // plates of crust with the melt between them

// The kind a record's height word names (kThickNone: no thick liquid).
inline uint thick_kind(uint height_word) {
    return (height_word & 0xFFFFu) == 0xFFFFu ? (height_word >> 16u) & 15u : kThickNone;
}

// What a surface knows of itself at the point looked at.
struct ThickPlace {
    uint word;       // the record's height word
    uint map;        // the record's colour map word (its slot and wraps)
    float2 uv;       // the place on that map, as the draw moves it (rt_moved)
    float4 steps;    // the pixel's (or the ray cone's) two steps there
    float3 over_u;   // how far over the map a unit of the way along the surface goes, u then v (each across the other's way)
    float3 over_v;
    float3 place;    // where the swell stands: the waves' world
    float3 facet;    // the geometric and the smooth normal, both toward the eye
    float3 smooth_;
    float3 view;     // to the eye and to the sun, unit
    float3 sun;
    float width;     // a pixel's (or the cone's) width at the point, units
    float seconds;   // the game's time, wrapped at an hour (g_stage.z)
};

// How it looks there. For a surface that is no thick liquid: the place's own uv and smooth normal, 0, 1 and 0.
struct ThickLook {
    float2 uv;         // where the look meets the relief: the maps are read there
    float3 normal;     // the shading normal: relief and swell
    float height;      // the picture's height there, 0 its hollows to 1 its ridges
    float shade;       // what its own ridges leave of the sun, 1 all
    float slope_lost;  // the slope variance the footprint no longer shows: into the roughness (Toksvig)
};

inline ThickLook thick_flat(ThickPlace p) {
    ThickLook l;
    l.uv = p.uv;
    l.normal = p.smooth_;
    l.height = 0.0f;
    l.shade = 1.0f;
    l.slope_lost = 0.0f;
    return l;
}

// At a pixel of the screen.
inline ThickLook thick_look(ThickPlace p) {
    return thick_flat(p);
}

// At a ray's hit (a mirror, a bounce): the same surface by the cone's footprint, with no search along the look and no shadow
// of its own.
inline ThickLook thick_hit(ThickPlace p) {
    return thick_flat(p);
}

#endif
