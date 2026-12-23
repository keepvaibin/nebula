// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// A surface's decals in the traced look (W4d): a print pressed into the ground (FootPrint, the game's
// footprints in snow and sand), changing the surface before any light reaches it: its colour darker, its roughness by
// a step, its normal tilted along the walls of the dent. rt_surface.hlsl runs it, and
// galaxy/render/pbr/surface_decal.h gives the same text to the tests.
//
// A decal is a box in the eye's space: three rows taking a point of it to the unit box (x across the print, y along it
// heel to toe, z out of the ground; inside where x and y are within 1 and z lies from -kPbrDecalBelow to 1), and its look: x the share of the colour taken at the
// print's floor, y the roughness added there (negative: smoother, packed snow), z the dent's depth in units, w its
// strength (the print's fade as it melts away, 0 to 1). The print's shape is a sole: a toe and a heel, each an ellipse,
// joined smoothly; its depth goes from the rim to the floor over a band of the box's size, and its walls give the normal
// by the depth's slope.
#ifndef NEBULA_PBR_SURFACE_DECAL_CORE_HLSLI
#define NEBULA_PBR_SURFACE_DECAL_CORE_HLSLI

static const uint kPbrDecalsMost = 256u;      // a frame's decals at most (NebulaFrameList.surface_decal_count)
static const uint kPbrDecalBytes = 64u;
static const float kPbrDecalWall = 0.22f;     // the dent's wall, in the unit box: from its rim to its floor
static const float kPbrDecalStep = 0.02f;     // the step the depth's slope is measured over, in the unit box
// The box reaches this many of its half depths under the print's place, and fades over the last one. The game lays a print at
// Mario's own place, which stands over the drawn ground: by one to two half depths on Good Egg's bean planet, where no print
// showed with the box even about its place. The original's quad floats over the ground there and is seen all the same.
static const float kPbrDecalBelow = 3.0f;

struct PbrDecal {
    float4 to_box[3];   // the eye's space to the unit box
    float4 look;        // the colour's share taken, the roughness added, the depth in units, the strength
};

// What a decal changes of a surface.
struct PbrDecalSurface {
    float3 albedo;      // linear
    float roughness;
    float3 n;           // the shading normal, the eye's space
};

// A smooth step from 0 at `a` to 1 at `b`.
inline float pbr_decal_step(float a, float b, float v) {
    const float t = saturate((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

// How far a place of the unit box's floor plane lies outside an ellipse about `c` with radii `r`, in the radii's units
// (negative inside; its distance along the ellipse's normal, near enough for a wall's band).
inline float pbr_decal_ellipse(float2 q, float2 c, float2 r) {
    const float x = (q.x - c.x) / r.x, y = (q.y - c.y) / r.y;
    const float k = sqrt(x * x + y * y);
    return (k - 1.0f) * min(r.x, r.y);
}

// The print's depth at a place of its plane, 0 outside to 1 at its floor, as the game's own print picture draws it: one
// rounded sole filling the quad, a notch at its heel's end (y -1) and three treads across it that the floor stands up in.
inline float pbr_decal_print(float2 q) {
    const float sole = pbr_decal_ellipse(q, float2(0.0f, 0.0f), float2(0.8f, 0.92f));
    const float notch = 0.3f - sqrt(q.x * q.x + (q.y + 0.95f) * (q.y + 0.95f));
    const float d = max(sole, notch);
    const float tread = pbr_decal_step(0.3f, 0.8f, cos(q.y * 11.3f)) * pbr_decal_step(kPbrDecalWall, 2.0f * kPbrDecalWall, -d);
    return pbr_decal_step(0.0f, kPbrDecalWall, -d) * (1.0f - 0.3f * tread);
}

inline float3 pbr_decal_row(float4 row) { return float3(row.x, row.y, row.z); }
inline float pbr_decal_dot(float4 row, float3 at) { return row.x * at.x + row.y * at.y + row.z * at.z + row.w; }

// One decal on a surface at `at` (the eye's space), its normal `s.n` facing the eye. One way out: the tracer's main pass
// takes this in a loop, and returns from the middle of it make dxc's SPIR-V branch on a switch, which that pass may not
// hold (pbr_shader_tests judge); a surface the decal does not take is given back as it came.
inline PbrDecalSurface pbr_decal_apply(PbrDecal d, float3 at, PbrDecalSurface s) {
    const float3 q = float3(pbr_decal_dot(d.to_box[0], at), pbr_decal_dot(d.to_box[1], at), pbr_decal_dot(d.to_box[2], at));
    const float3 across = pbr_decal_row(d.to_box[0]), along = pbr_decal_row(d.to_box[1]), out_of = pbr_decal_row(d.to_box[2]);
    const float out_size = dot(out_of, out_of);
    const bool inside = abs(q.x) < 1.0f && abs(q.y) < 1.0f && q.z < 1.0f && q.z > -kPbrDecalBelow && d.look.w > 0.0f && out_size > 0.0f;
    // Only a face that turns the way the print was pressed takes it (not a wall the box reaches over), and the box's top
    // and bottom fade it.
    const float facing = inside ? dot(s.n, out_of) / sqrt(out_size) : 0.0f;
    const float w = inside ? d.look.w * pbr_decal_step(0.35f, 0.7f, facing) * pbr_decal_step(0.0f, 0.25f, 1.0f - q.z) * pbr_decal_step(0.0f, 1.0f, q.z + kPbrDecalBelow) : 0.0f;
    const float2 p = float2(q.x, q.y);
    const float depth = inside ? pbr_decal_print(p) : 0.0f;
    PbrDecalSurface o = s;
    if (w > 0.0f && depth > 0.0f) {
        // The depth's slope over the eye's space: its change along the box's x and y, by the rows that give them.
        const float dx = (pbr_decal_print(float2(p.x + kPbrDecalStep, p.y)) - pbr_decal_print(float2(p.x - kPbrDecalStep, p.y))) / (2.0f * kPbrDecalStep);
        const float dy = (pbr_decal_print(float2(p.x, p.y + kPbrDecalStep)) - pbr_decal_print(float2(p.x, p.y - kPbrDecalStep))) / (2.0f * kPbrDecalStep);
        const float3 slope = across * dx + along * dy;
        // A ground lowered by `depth` x the dent's depth: its normal leans by the depth's slope toward the floor.
        const float3 lean = (slope - s.n * dot(s.n, slope)) * (d.look.z * w);
        o.n = normalize(s.n + lean);
        o.albedo = s.albedo * (1.0f - saturate(d.look.x) * w * depth);
        o.roughness = saturate(s.roughness + d.look.y * w * depth);
    }
    return o;
}

#endif
