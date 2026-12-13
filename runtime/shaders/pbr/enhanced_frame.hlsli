// SPDX-License-Identifier: GPL-3.0-only
// What every pass of the enhanced picture is given of a frame, one text for the shaders (csm_shadows, local_shadows,
// bent_gtao, ssr_trace, enhanced_shade) and for C++ (galaxy/render/pbr/enhanced_pbr.h, which fills it). Places are the
// eye's: x right, y up, the look down -z, the game's units (100 a metre). Light is 1 = 100 cd/m2; an illuminance is lux
// over 100, so 314 lux on white shows 1.
#ifndef NEBULA_PBR_ENHANCED_FRAME_HLSLI
#define NEBULA_PBR_ENHANCED_FRAME_HLSLI

static const uint kPbrSunMaps = 4u;       // maps of the sun's shadow, the nearest first
static const uint kPbrLampMaps = 16u;     // lamps with a shadow of their own
static const uint kPbrLampFaces = 6u;
static const uint kPbrLampsMost = 128u;   // lamps a picture is lit by
static const uint kPbrLampTile = 64u;     // pixels a side of a tile with a list of its lamps

// PbrFrame::flags.
static const uint kPbrHistory = 1u;       // the frame before is this shot's: its pictures may be read
static const uint kPbrSunMapped = 2u;     // the stage's sun has its maps
static const uint kPbrReflects = 4u;      // ssr_trace ran
static const uint kPbrHasSky = 8u;        // a sky is open to the stage (the cube is bound)
static const uint kPbrHasProbes = 16u;    // the stage's baked light is bound

struct PbrFrame {
    float4 ray;             // a pixel's look at a distance of one: x * ray.x + ray.y, y * ray.z + ray.w, -1
    float4 depth;           // the depth target's value to the eye's distance (pbr_away)
    float4 stage[3];        // rows: the eye's space to the stage's
    float4 map[12];         // rows, three a map of the sun's: the eye's space to across, down (0 to 1) and away from the sun
    float4 map_size[4];     // of each: a texel's units, the units its depth spans, one over its texels a side, free
    float4 sun;             // toward the stage's one sun, unit; w the tangent of its disc's half angle
    float4 sun_light;       // its illuminance; w free
    float4 sky_turn[3];     // rows: the eye's space to the sky cube's
    float4 sky;             // light a unit of the cube, its levels, and what the sky's baked light is times; w free
    float4 bodies;          // what the bodies' baked light is times, channel by channel; w free
    uint4 size;             // the scene's pixels; half of them, rounded up
    uint flags;
    uint number;            // the frame's
    uint shot;
    uint lamps;             // how many
    uint4 lamp_tiles;       // tiles across and down; the first byte of the lamps and of the tiles' lists in their buffer
    uint4 taps;             // the sun's: reads that look for what is in the way, reads of the edge; a lamp's the same two
    float4 occlusion;       // how far it looks, units; the most pixels that may be; ways round; steps a way
    float4 reflection;      // the farthest a mirrored look goes, units; how deep what it meets is, of its distance; the
                            // roughness from which it fades and at which it is gone
    float4 probes;          // the stage's place of the eye, for the baked light's lattices; w free
};

// A lamp: a ball of light, or a cone of it. 64 bytes.
struct PbrLamp {
    float3 centre;
    float radius;           // the ball's: nothing is nearer to the light than it
    float3 light;           // the illuminance it gives a unit away, times the square of a unit
    float reach;            // where it ends
    float3 axis;            // a cone's way
    float cone;             // the cosine of its half angle; -1 or less: every way
    float cone_over;        // one over what the cosine gains from its edge to its full light
    uint map;               // 0: no shadow of its own, else its place in the atlas from 1
    float tile;             // how much of its tiles it uses, 0 to 1
    float shade;            // how far its shadow has come in since it was given one, 0 to 1
};

inline float3 pbr_rows(float4 a, float4 b, float4 c, float3 p) {
    return float3(a.x * p.x + a.y * p.y + a.z * p.z + a.w, b.x * p.x + b.y * p.y + b.z * p.z + b.w, c.x * p.x + c.y * p.y + c.z * p.z + c.w);
}
inline float3 pbr_turn(float4 a, float4 b, float4 c, float3 d) {
    return float3(a.x * d.x + a.y * d.y + a.z * d.z, b.x * d.x + b.y * d.y + b.z * d.z, c.x * d.x + c.y * d.y + c.z * d.z);
}
inline float3 pbr_ray(float4 ray, float2 pixel) {
    return float3(pixel.x * ray.x + ray.y, pixel.y * ray.z + ray.w, -1.0f);
}
// The eye's distance along its look for a value of the depth target (rt_bindings.hlsli rt_eye_z, the other way round).
inline float pbr_away(float4 terms, float depth) {
    const float ndc = (depth - terms.z) / max(terms.w - terms.z, 1e-7f);
    return terms.y / (ndc + terms.x);
}
inline bool pbr_nothing(float4 terms, float depth) {
    return depth <= terms.z + 1e-6f;
}
// The pixel a place shows at.
inline float2 pbr_pixel(float4 ray, float3 p) {
    const float over = 1.0f / max(-p.z, 1e-6f);
    return float2((p.x * over - ray.y) / ray.x, (p.y * over - ray.w) / ray.z);
}

// A unit way on the octahedral map, -1 to 1, and back.
inline float2 pbr_octa(float3 n) {
    const float over = 1.0f / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-20f);
    const float x = n.x * over;
    const float y = n.y * over;
    const float fx = (1.0f - abs(y)) * (x >= 0.0f ? 1.0f : -1.0f);
    const float fy = (1.0f - abs(x)) * (y >= 0.0f ? 1.0f : -1.0f);
    return n.z >= 0.0f ? float2(x, y) : float2(fx, fy);
}
inline float3 pbr_unocta(float2 o) {
    const float z = 1.0f - abs(o.x) - abs(o.y);
    const float t = saturate(-z);
    return normalize(float3(o.x + (o.x >= 0.0f ? -t : t), o.y + (o.y >= 0.0f ? -t : t), z));
}

// Sixteen turns over four by four pixels, each once, neighbours far apart: 0 to 1. What each pass with few reads a pixel
// turns them by; four by four pixels together have them all, so a mean over those has none of the pattern.
inline float pbr_turn_of(uint x, uint y) {
    const uint a = (x ^ y) & 3u;
    const uint b = y & 3u;
    const uint order = ((a & 1u) << 3u) | ((b & 1u) << 2u) | (a & 2u) | (b >> 1u);
    return (float(order) + 0.5f) / 16.0f;
}

// Points spread evenly over a disc of one: the k-th of so many.
static const float2 kPbrDisc[16] = {
    float2(1.000000f, 0.000000f),  float2(-0.737369f, 0.675490f), float2(0.087426f, -0.996171f), float2(0.608439f, 0.793601f),
    float2(-0.984713f, -0.174182f), float2(0.843755f, -0.536728f), float2(-0.259604f, 0.965715f), float2(-0.460907f, -0.887448f),
    float2(0.939321f, 0.343039f),  float2(-0.924346f, 0.381556f), float2(0.423846f, -0.905734f), float2(0.299284f, 0.954164f),
    float2(-0.865211f, -0.501408f), float2(0.976676f, -0.214719f), float2(-0.575129f, 0.818062f), float2(-0.128511f, -0.991708f)};
inline float2 pbr_disc(uint k, uint of, float2 turn) {
    const float2 d = kPbrDisc[k & 15u];
    const float r = sqrt((float(k) + 0.5f) / float(of));
    return float2(d.x * turn.x - d.y * turn.y, d.x * turn.y + d.y * turn.x) * r;
}

#endif
