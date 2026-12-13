// SPDX-License-Identifier: GPL-3.0-only
// The shadow of the stage's one sun and of its lamps, one text for the shaders (csm_shadows.hlsl, local_shadows.hlsl,
// enhanced_shade.hlsl) and for C++ (galaxy/render/pbr/enhanced_pbr.h), over any maps that answer
//   float4 four(uint map, float2 at)               the four depths about a place, in any order
//   float passes(uint map, float2 at, float depth) the share of them, mixed by nearness, that are no nearer than `depth`
// A shadow's edge is as wide as its light is: the mean depth of what is in the way says how far off it stands, and the
// light's own size over that distance is the edge (Fernando 2005, percentage-closer soft shadows).
#ifndef NEBULA_PBR_SHADOW_CORE_HLSLI
#define NEBULA_PBR_SHADOW_CORE_HLSLI

#include "enhanced_frame.hlsli"

static const float kPbrSunWidest = 24.0f;     // texels: the widest half edge
static const float kPbrSunLeast = 1.0f;       // and the narrowest
static const float kPbrSlopeMost = 4.0f;      // a face steeper to the light than this is held to it
static const float kPbrMapBlend = 0.85f;      // how far out on a map the next one begins to come in
static const float kPbrMapEnd = 0.98f;        // and where it has wholly
static const float kPbrLampFace = 0.96f;      // the share of a lamp's tile that is its side of a cube; the rest its edge
static const float kPbrLampNear = 4.0f;       // units: nothing nearer to a lamp than this is in its way
static const float kPbrLampWidest = 12.0f;    // texels
static const float kPbrLampAcross = 12.0f;    // tiles of the lamps' atlas
static const float kPbrLampDown = 8.0f;

struct PbrShadow {
    float seen;   // the share of the light's disc that is seen
    float wide;   // the edge's half width, units; 0 where nothing is in the way
};

// Where a place lies on a map of the sun's: across and down, 0 to 1, and how far from the sun, 0 to 1.
inline float3 pbr_on_map(PbrFrame f, uint m, float3 at) {
    return pbr_rows(f.map[m * 3u], f.map[m * 3u + 1u], f.map[m * 3u + 2u], at);
}
// How far out on its map a place is: 0 in its middle, 1 at its edge, more past it or past its depths.
inline float pbr_map_out(float3 on) {
    const float out_ = max(abs(on.x - 0.5f), abs(on.y - 0.5f)) * 2.0f;
    return on.z >= 0.0f && on.z <= 1.0f ? out_ : 2.0f;
}

// The sun's disc as a place on one map sees it. `n` the surface's own face there, toward its front; `turn` the cosine and
// sine the reads are turned by.
template <typename Maps>
inline PbrShadow pbr_sun_on_map(Maps maps, PbrFrame f, uint m, float3 at, float3 n, float2 turn) {
    const float texel = f.map_size[m].x;
    const float deep = f.map_size[m].y;
    const float side = f.map_size[m].z;           // a texel of the map's 0 to 1
    const float units = side / texel;             // the map's 0 to 1, a unit
    // The face in the map's own directions: how fast it falls away from the sun across and down.
    const float4 r0 = f.map[m * 3u];
    const float4 r1 = f.map[m * 3u + 1u];
    const float4 r2 = f.map[m * 3u + 2u];
    const float nx = (n.x * r0.x + n.y * r0.y + n.z * r0.z) / units;
    const float ny = (n.x * r1.x + n.y * r1.y + n.z * r1.z) / units;
    const float nz = (n.x * r2.x + n.y * r2.y + n.z * r2.z) * deep;
    const float facing = max(-nz, 1e-3f);
    const float steep = min(sqrt(nx * nx + ny * ny) / facing, kPbrSlopeMost) / max(sqrt(nx * nx + ny * ny), 1e-6f);
    const float2 fall = float2(nx * steep, ny * steep);   // units away a unit across
    // The place is looked up a little off its face, so that a face does not shade itself.
    const float off = texel * (0.5f + 1.5f * saturate(sqrt(nx * nx + ny * ny)));
    const float3 on = pbr_on_map(f, m, at + n * off);
    const float spread = max(f.sun.w, 1e-5f);
    const float widest = clamp(spread * on.z * deep, kPbrSunLeast * texel, kPbrSunWidest * texel);
    // What is in the way.
    float sum = 0.0f;
    float count = 0.0f;
    const uint looks = f.taps.x;
    for (uint k = 0u; k < looks; ++k) {
        const float2 o = pbr_disc(k, looks, turn) * widest;
        const float4 d = maps.four(m, float2(on.x + o.x * units, on.y + o.y * units));
        const float own = on.z + (fall.x * o.x + fall.y * o.y - texel) / deep;
        const float4 in_way = float4(d.x < own ? 1.0f : 0.0f, d.y < own ? 1.0f : 0.0f, d.z < own ? 1.0f : 0.0f, d.w < own ? 1.0f : 0.0f);
        sum += d.x * in_way.x + d.y * in_way.y + d.z * in_way.z + d.w * in_way.w;
        count += in_way.x + in_way.y + in_way.z + in_way.w;
    }
    PbrShadow r;
    r.seen = 1.0f;
    r.wide = 0.0f;
    const bool any_ = count > 0.0f;
    const bool all_ = count >= float(looks) * 4.0f;
    if (any_) {
        const float far_ = max((on.z - sum / count) * deep, 0.0f);
        const float wide = clamp(spread * far_, kPbrSunLeast * texel, widest);
        r.wide = wide;
        r.seen = 0.0f;
        if (!all_) {
            const uint reads = f.taps.y;
            float lit = 0.0f;
            for (uint j = 0u; j < reads; ++j) {
                const float2 o = pbr_disc(j, reads, turn) * wide;
                lit += maps.passes(m, float2(on.x + o.x * units, on.y + o.y * units), on.z + (fall.x * o.x + fall.y * o.y - 0.5f * texel) / deep);
            }
            r.seen = lit / float(reads);
        }
    }
    return r;
}

// The sun's disc as a place sees it: by the nearest map it lies on, going over to the next before that one ends, and to
// the open past the last.
template <typename Maps>
inline PbrShadow pbr_sun_shadow(Maps maps, PbrFrame f, float3 at, float3 n, float2 turn) {
    PbrShadow r;
    r.seen = 1.0f;
    r.wide = 0.0f;
    uint m = kPbrSunMaps;
    float out_ = 2.0f;
    for (uint k = 0u; k < kPbrSunMaps; ++k) {
        const float here = pbr_map_out(pbr_on_map(f, k, at));
        if (m == kPbrSunMaps && here < kPbrMapEnd) {
            m = k;
            out_ = here;
        }
    }
    if (m < kPbrSunMaps) {
        r = pbr_sun_on_map(maps, f, m, at, n, turn);
        const float x = saturate((out_ - kPbrMapBlend) / (kPbrMapEnd - kPbrMapBlend));
        const float over = x * x * (3.0f - 2.0f * x);
        if (over > 0.0f) {
            PbrShadow next;
            next.seen = 1.0f;
            next.wide = r.wide;
            if (m + 1u < kPbrSunMaps) {
                next = pbr_sun_on_map(maps, f, m + 1u, at, n, turn);
            }
            r.seen = lerp(r.seen, next.seen, over);
            r.wide = lerp(r.wide, next.wide, over);
        }
    }
    return r;
}

// ---- A lamp.
// What a lamp gives a face square to it at a place, by the square of its distance: the inverse square outside its ball,
// none from its reach on, and smooth into that.
inline float pbr_lamp_falls(PbrLamp l, float d2) {
    const float x = d2 / max(l.reach * l.reach, 1e-6f);
    const float w = saturate(1.0f - x * x);
    return w * w / max(d2, max(l.radius * l.radius, 1.0f));
}
// A cone's share at a place `toward` the lamp from it.
inline float pbr_lamp_cone(PbrLamp l, float3 toward) {
    const float s = l.cone <= -1.0f ? 1.0f : saturate((-dot(l.axis, toward) - l.cone) * l.cone_over);
    return s * s * (3.0f - 2.0f * s);
}

// The side of a lamp's cube a way from it goes through, and where on it, -1 to 1 (right and down).
struct PbrCubePlace {
    uint face;
    float x;
    float y;
    float along;  // units along the side's own way
};
inline PbrCubePlace pbr_cube_place(float3 d) {
    const float ax = abs(d.x);
    const float ay = abs(d.y);
    const float az = abs(d.z);
    const bool x = ax >= ay && ax >= az;
    const bool y = !x && ay >= az;
    const float along = x ? d.x : y ? d.y : d.z;
    const float way = along > 0.0f ? 1.0f : -1.0f;
    PbrCubePlace p;
    p.face = (x ? 0u : y ? 2u : 4u) + (along > 0.0f ? 0u : 1u);
    p.along = max(abs(along), 1e-6f);
    p.x = (x ? -way * d.z : y ? d.x : way * d.x) / p.along;
    p.y = (y ? way * d.z : -d.y) / p.along;
    return p;
}
// Where that is in the atlas: a lamp has three tiles by two, four lamps across and four down.
inline float2 pbr_lamp_tile(uint map, uint face) {
    const uint slot = map - 1u;
    return float2(float((slot & 3u) * 3u + face % 3u), float((slot >> 2u) * 2u + face / 3u));
}
// The depth the atlas holds for a distance along a side's way: 0 at kPbrLampNear, 1 at the lamp's reach.
inline float pbr_lamp_depth(PbrLamp l, float along) {
    const float far_ = max(l.reach, kPbrLampNear * 2.0f);
    return far_ / (far_ - kPbrLampNear) * (1.0f - kPbrLampNear / max(along, 1e-3f));
}
inline float pbr_lamp_along(PbrLamp l, float depth) {
    const float far_ = max(l.reach, kPbrLampNear * 2.0f);
    return kPbrLampNear / max(1.0f - depth * (far_ - kPbrLampNear) / far_, 1e-6f);
}

// The share of a lamp's ball a place sees. `from` the way from the lamp to the place and `n` the face there, both in the
// stage's directions, which the lamp's cube keeps whatever the eye does; `texel` one over the atlas's texels a tile.
template <typename Atlas>
inline float pbr_lamp_shadow(Atlas atlas, PbrFrame f, PbrLamp l, float3 from, float3 n, float texel, float2 turn) {
    float seen = 1.0f;
    const float d = sqrt(dot(from, from));
    if (l.map != 0u && d > kPbrLampNear && l.shade > 0.0f) {
        const float3 toward = from * (-1.0f / d);
        const float facing = saturate(dot(n, toward));
        const PbrCubePlace rough = pbr_cube_place(from);
        // A texel's units at the place, and the place a little off its face by it.
        const float own = texel / max(l.tile, 1e-3f) * 2.0f / kPbrLampFace * rough.along;
        const float3 at = from + n * (own * (1.0f + 2.0f * sqrt(saturate(1.0f - facing * facing))));
        const PbrCubePlace p = pbr_cube_place(at);
        const float2 tile = pbr_lamp_tile(l.map, p.face);
        const float half_ = 0.5f * kPbrLampFace;
        const float least = 0.75f * texel / max(l.tile, 1e-3f);
        const float widest = max(clamp(l.radius / max(p.along - kPbrLampNear, 1.0f) * half_, least, kPbrLampWidest * texel / max(l.tile, 1e-3f)), least);
        const float ref = pbr_lamp_depth(l, p.along - 0.5f * own);
        const float edge = 1.0f * texel / max(l.tile, 1e-3f);
        float sum = 0.0f;
        float count = 0.0f;
        const uint looks = f.taps.z;
        for (uint k = 0u; k < looks; ++k) {
            const float2 o = pbr_disc(k, looks, turn) * widest;
            const float u = clamp(0.5f + p.x * half_ + o.x, edge, 1.0f - edge) * l.tile;
            const float v = clamp(0.5f + p.y * half_ + o.y, edge, 1.0f - edge) * l.tile;
            const float4 z = atlas.four(0u, float2((tile.x + u) / kPbrLampAcross, (tile.y + v) / kPbrLampDown));
            const float4 in_way = float4(z.x < ref ? 1.0f : 0.0f, z.y < ref ? 1.0f : 0.0f, z.z < ref ? 1.0f : 0.0f, z.w < ref ? 1.0f : 0.0f);
            sum += z.x * in_way.x + z.y * in_way.y + z.z * in_way.z + z.w * in_way.w;
            count += in_way.x + in_way.y + in_way.z + in_way.w;
        }
        // Nothing nearer the lamp: all of it is seen. Every look nearer: none of it, for the reads stay within the looks.
        if (count == float(looks) * 4.0f) {
            seen = 1.0f - saturate(l.shade);
        } else if (count > 0.0f) {
            const float blocker = pbr_lamp_along(l, sum / count);
            const float wide = clamp(l.radius * max(p.along - blocker, 0.0f) / max(blocker, 1.0f) / p.along * half_, least, widest);
            const uint reads = f.taps.w;
            float lit = 0.0f;
            for (uint j = 0u; j < reads; ++j) {
                const float2 o = pbr_disc(j, reads, turn) * wide;
                const float u = clamp(0.5f + p.x * half_ + o.x, edge, 1.0f - edge) * l.tile;
                const float v = clamp(0.5f + p.y * half_ + o.y, edge, 1.0f - edge) * l.tile;
                lit += atlas.passes(0u, float2((tile.x + u) / kPbrLampAcross, (tile.y + v) / kPbrLampDown), ref);
            }
            seen = lerp(1.0f, lit / float(reads), saturate(l.shade));
        }
    }
    return seen;
}

#endif
