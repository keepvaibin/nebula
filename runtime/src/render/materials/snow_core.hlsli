// SPDX-License-Identifier: GPL-3.0-only
// Snow in the enhanced and traced looks (W4d): its height field and its light, the same text for the two written shaders
// (snow_field.hlsl presses, snow_surface.hlsl lights) and for the tests (galaxy/render/snow_field.h, C++).
//
// The field: kSnowFieldSide squared heights of a floor's snow (SnowFloor, SnowFloorTile), in the floor's own depth units
// (0 to 255, as its texture holds them; 20 units are a layer of its shells, 6 world units high), kept from frame to frame
// in two of the game's targets that take turns (one read, one drawn). A texel holds the height's whole units in red and
// its fraction in green (snow_pack): 255 * red + green is the height, a sum that a bilinear filter keeps, so a filtered
// read of the two channels is the filtered height (to a 255th of a unit).
//
// A frame's field is the last one moved toward the game's own coarse field (its texture, which falls snow back in and
// moves what a dig pushes) by at most `rise` units a frame upward, never above it by more than `rim` units, then pressed
// by the frame's stamps in order:
//   - a walk (kSnowStampWalk) is a capsule from `from` to `to` of `radius` (the field's coordinates, 0 to 1 across it):
//     inside it the snow goes down by `amount`, its wall a smooth band (kSnowWall of its radius); just past its edge the
//     snow it moved rises in a rim by `rim` at its crest (kSnowRimAt radii from the axis), never higher than the game's
//     field by more than `rim`;
//   - a dig (kSnowStampDig) is the game's doErase: a disc of `radius` that takes `amount` * (1 - d^2)^2, no rim.
//
// Its light (snow_light): a wrapped diffuse (light reaches past the terminator, as through snow's first grains); a cool fill
// where the light does not fall (the sky scattered through the grains: subsurface); a warm light through a thin edge seen
// against the light (transmittance); and glints, the light mirrored in single ice facets, one cell of kSnowGlintCell world
// units a facet at a hashed tilt. Where a pixel covers many cells it shows their mean instead (snow_glints), so the glints
// do not flicker as the view moves.
#ifndef NEBULA_SNOW_CORE_HLSLI
#define NEBULA_SNOW_CORE_HLSLI

static const uint kSnowFieldSide = 512u;
static const uint kSnowStampsMost = 16u;       // a field pass's stamps at most (a frame with more takes more passes)
static const uint kSnowStampWalk = 0u;
static const uint kSnowStampDig = 1u;
static const float kSnowHeightMost = 255.0f;   // the game's depths reach 255 at most
static const float kSnowWall = 0.3f;           // a walk's wall, a share of its radius
static const float kSnowRimAt = 1.25f;         // its rim's crest, in radii from its axis
static const float kSnowRimWidth = 0.25f;      // and the crest's width (a Gaussian's sigma, in radii)
static const float kSnowWrap = 0.4f;           // the diffuse's reach past the terminator
static const float kSnowGlintCell = 1.5f;      // world units: one facet a cell
static const float kSnowGlintShare = 0.35f;    // the cells that hold a facet
static const float kSnowGlintTilt = 0.2f;      // the facets' slopes: a Gaussian of this deviation each way
static const float kSnowGlintSharp = 1800.0f;  // a facet's mirror lobe: cos^n of the half-way angle
static const float kSnowPi = 3.14159265f;

struct SnowStamp {
    float4 ends;   // xy from, zw to: the field's coordinates (a dig's are the same point)
    float4 shape;  // x radius (the field's coordinates), y amount (units), z rim (units), w kind (kSnowStampWalk, kSnowStampDig)
};

inline float snow_step(float a, float b, float v) {
    const float t = saturate((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

// The height's two channels, each a 255th (an 8-bit UNORM texel writes them as they are), and back.
inline float2 snow_pack(float h) {
    const float held = clamp(h, 0.0f, kSnowHeightMost);
    const float whole = floor(held);
    return float2(whole / 255.0f, (held - whole));
}
inline float snow_unpack(float red, float green) { return 255.0f * red + green; }

// A stamp's distance from a place of the field, in its radii.
inline float snow_stamp_distance(float px, float py, SnowStamp s) {
    const float abx = s.ends.z - s.ends.x, aby = s.ends.w - s.ends.y;
    const float apx = px - s.ends.x, apy = py - s.ends.y;
    const float ab2 = abx * abx + aby * aby;
    // A stamp whose ends meet is a disc. The divisor stays at least the smallest normal float, so no compiler sees a
    // division by zero in the branch it may evaluate anyway; every other length divides as it is.
    const float along = ab2 > 0.0f ? saturate((apx * abx + apy * aby) / max(ab2, 1.175494351e-38f)) : 0.0f;
    const float dx = apx - abx * along, dy = apy - aby * along;
    return sqrt(dx * dx + dy * dy) / max(s.shape.x, 1e-6f);
}

// The height `h` after the stamp at the place (px, py), `coarse` the game's own height there.
inline float snow_stamped(float h, float px, float py, SnowStamp s, float coarse) {
    const float d = snow_stamp_distance(px, py, s);
    if (s.shape.w > 0.5f) {
        // A dig: the game's falloff, (1 - d^2)^2 of its amount.
        const float fall = saturate(1.0f - d * d);
        return max(h - s.shape.y * fall * fall, 0.0f);
    }
    // A walk: down by its amount inside, its wall rising to nothing at its edge.
    const float press = s.shape.y * (1.0f - snow_step(1.0f - kSnowWall, 1.0f, d));
    float out_ = max(h - press, 0.0f);
    // The snow moved aside: a rim past the edge, never above the game's field by more than the rim.
    if (d > 1.0f && s.shape.z > 0.0f) {
        const float k = (d - kSnowRimAt) / kSnowRimWidth;
        const float raised = out_ + s.shape.z * exp(-0.5f * k * k);
        out_ = max(out_, min(raised, coarse + s.shape.z));
    }
    return out_;
}

// The last frame's height moved toward the game's: up by `rise` at most, down to `coarse` + `rim` where it stands higher.
inline float snow_settled(float h, float coarse, float rise, float rim) {
    const float up = h < coarse ? min(h + rise, coarse) : h;
    return min(up, coarse + rim);
}

// The snow's normal in the field's frame (x across, y along, z up) from its height a texel either side across (`left`,
// `right`) and along (`back`, `front`), `units` world units a height unit and `texel` world units a texel across and along.
inline float3 snow_normal(float left, float right, float back, float front, float units, float texel_x, float texel_y) {
    return normalize(float3((left - right) * units / (2.0f * texel_x), (back - front) * units / (2.0f * texel_y), 1.0f));
}

// An integer hash (PCG's output step) of a cell, and a share 0-1 of it.
inline uint snow_hash(uint x, uint y, uint salt) {
    uint v = x * 1664525u + y * 22695477u + salt * 2891336453u + 1013904223u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (v >> 22u) ^ v;
}
inline float snow_share(uint h) { return float(h & 0xFFFFFFu) / 16777216.0f; }

// A cell's facet: its slope across and along (a Gaussian of kSnowGlintTilt each way, Box and Muller's way), and 1 where
// the cell holds one (0 none).
inline float3 snow_facet(uint cx, uint cy) {
    const float r = kSnowGlintTilt * sqrt(-2.0f * 0.69314718f * log2(1.0f - snow_share(snow_hash(cx, cy, 11u))));
    const float a = 2.0f * kSnowPi * snow_share(snow_hash(cx, cy, 13u));
    return float3(r * cos(a), r * sin(a), snow_share(snow_hash(cx, cy, 7u)) < kSnowGlintShare ? 1.0f : 0.0f);
}

// One facet's mirror lobe, (n + 1) / (2 pi) cos^n of the half-way angle: a whole (1) over the hemisphere.
inline float snow_lobe(float mh) { return (kSnowGlintSharp + 1.0f) / (2.0f * kSnowPi) * pow(saturate(mh), kSnowGlintSharp); }

// What the facets come to over many cells, the mean of one cell's lobe: with the lobe narrow, the slopes' density at the
// half-way vector's slope over the solid angle's measure there (cos^3), by the share of cells that hold a facet. `nh`: the
// half-way vector against the snow's normal.
inline float snow_glint_mean(float nh) {
    const float c = max(nh, 1e-2f);
    const float slope2 = (1.0f - c * c) / (c * c);
    const float variance = kSnowGlintTilt * kSnowGlintTilt;
    return kSnowGlintShare * exp(-slope2 / (2.0f * variance)) / (2.0f * kSnowPi * variance * c * c * c);
}

// The glints at a place of the field's plane (world units across and along), `n` the snow's normal and `hv` the half-way
// vector (the field's frame), `footprint` the pixel's width there in world units: each facet's own lobe where the pixel is
// finer than the cells, their mean where it is coarser, the two blended between so nothing pops or flickers.
inline float snow_glints(float at_x, float at_y, float3 n, float3 hv, float footprint) {
    const float mean = snow_glint_mean(dot(n, hv));
    const float coarse = snow_step(0.5f, 2.0f, footprint / kSnowGlintCell);
    float fine = 0.0f;
    if (coarse < 1.0f) {
        // The four cells about the place, each by its share of the place (no seam where cells meet).
        const float gx = at_x / kSnowGlintCell - 0.5f, gy = at_y / kSnowGlintCell - 0.5f;
        const float fx = floor(gx), fy = floor(gy);
        const float tx = gx - fx, ty = gy - fy;
        for (uint k = 0u; k < 4u; ++k) {
            const float ox = float(k & 1u), oy = float(k >> 1u);
            const uint cx = uint(int(fx + ox) + 1048576), cy = uint(int(fy + oy) + 1048576);
            const float3 slope = snow_facet(cx, cy);
            if (slope.z == 0.0f) {
                continue;
            }
            const float3 facet = normalize(float3(n.x + slope.x, n.y + slope.y, n.z));
            const float w = (ox > 0.5f ? tx : 1.0f - tx) * (oy > 0.5f ? ty : 1.0f - ty);
            fine += w * snow_lobe(dot(facet, hv));
        }
    }
    return fine + (mean - fine) * coarse;
}

struct SnowLook {
    float3 albedo;   // the layer's colour
    float3 sky;      // the light all about (the scene's ambient)
    float fill;      // the cool fill where the light does not fall, a share of the sky
    float through;   // the warm light through a thin edge, a share of the light
    float glint;     // the glints' strength
};

// One light's share of the snow's colour, in the field's frame: `n` the snow's normal, `l` toward the light, `v` toward the
// eye, `light` its colour at the place; `at_*` the place on the field's plane (world units), `footprint` the pixel's width.
inline float3 snow_lit(SnowLook s, float3 n, float3 l, float3 v, float3 light, float at_x, float at_y, float footprint) {
    const float nl = dot(n, l);
    const float wrap = saturate((nl + kSnowWrap) / (1.0f + kSnowWrap));
    // Light through a thin edge seen against it: strongest looking into the light, where the face turns from it.
    const float against = pow(saturate(-dot(v, l)), 4.0f) * (1.0f - saturate(nl));
    const float3 hv = normalize(l + v);
    const float glints = s.glint * saturate(nl) * snow_glints(at_x, at_y, n, hv, footprint);
    return s.albedo * light * wrap + float3(1.0f, 0.8f, 0.6f) * light * (s.through * against) + light * glints;
}

// The light all about: the sky on the albedo, and its cool fill where `lit` (the lights' share that reaches the face,
// 0-1) is short.
inline float3 snow_ambient(SnowLook s, float lit) {
    return s.albedo * s.sky + float3(0.55f, 0.75f, 1.0f) * s.sky * (s.fill * (1.0f - saturate(lit)));
}

#endif
