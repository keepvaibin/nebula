// SPDX-License-Identifier: GPL-3.0-only
// The sky behind everything, in scene-linear light: the stage's HDR cube, its stars and its sun, moons and planets, all
// from the stage's one celestial record (galaxy/render/pbr/celestial.h). The light on the ground, the shadows, the flare
// and the disc drawn here read the same `toward`; nothing here knows the player or an area.
//
// A star is a point with a colour and an illuminance, not a texel: it is drawn as a spot one pixel wide at its exact
// place, whose light sums to the same at every resolution, so it stays sharp and does not shimmer.
#include "surface_closure.hlsli"

#ifdef __spirv__
#define PBR_RGBA16F [[vk::image_format("rgba16f")]]
#else
#define PBR_RGBA16F
#endif

static const uint kBodiesMost = 4u;
static const uint kStarCells = 64u;  // a cube face's cells a side (crates/nebula-import/src/cook/sky_hdr.rs STAR_CELLS)

struct SkyBody {
    float3 toward;
    float angular_radius;
    float3 illuminance;  // lux / 100: what a white face square to it shows, times pi
    uint kind;
};

struct SkyFrame {
    // From a pixel to its direction in the stage: the camera's right, up and forward, scaled by the view's half size.
    float3 right;
    float pixel_angle;  // radians a pixel covers at the middle of the view
    float3 up;
    uint body_count;
    float3 forward;
    float sky_scale;    // cd/m2 / 100 a unit of the cube
    float3 turn_x;      // the rows of the stage-to-sky turn (the record's sky_rotation, transposed)
    float star_scale;
    float3 turn_y;
    uint star_count;
    float3 turn_z;
    float far_depth;    // the depth buffer's value where nothing was drawn
    uint2 size;
    float2 jitter;      // pixels
    SkyBody body[kBodiesMost];
};

struct Star {
    float3 toward;      // in the sky's own space
    uint colour;        // three of nine bits and an exponent of five: illuminance, lux / 100
};

ConstantBuffer<SkyFrame> frame_ : register(b0);
TextureCube<float4> cube_ : register(t0);
StructuredBuffer<uint2> star_cells_ : register(t1);  // first star and count, by cell
StructuredBuffer<Star> stars_ : register(t2);
Texture2D<float> depth_ : register(t3);
SamplerState linear_ : register(s0);
PBR_RGBA16F RWTexture2D<float4> scene_ : register(u0);

float3 star_light(uint w) {
    return float3(float(w & 511u), float((w >> 9u) & 511u), float((w >> 18u) & 511u)) * exp2(float(w >> 27u) - 24.0f);
}

// A direction's cell: the cube's face and its place on it (D3D's face order).
uint star_cell(float3 d) {
    const float3 a = abs(d);
    uint face;
    float2 uv;
    if (a.x >= a.y && a.x >= a.z) {
        face = d.x > 0.0f ? 0u : 1u;
        uv = float2(d.x > 0.0f ? -d.z : d.z, -d.y) / a.x;
    } else if (a.y >= a.z) {
        face = d.y > 0.0f ? 2u : 3u;
        uv = float2(d.x, d.y > 0.0f ? d.z : -d.z) / a.y;
    } else {
        face = d.z > 0.0f ? 4u : 5u;
        uv = float2(d.z > 0.0f ? d.x : -d.x, -d.y) / a.z;
    }
    const uint2 at = min(uint2(saturate(uv * 0.5f + 0.5f) * float(kStarCells)), kStarCells - 1u);
    return (face * kStarCells + at.y) * kStarCells + at.x;
}

// The stars of a direction. A star's spot is a Gaussian of half a pixel: its light over its solid angle.
float3 stars(float3 d, float pixel) {
    const float sigma = 0.5f * pixel;
    const float spot = 1.0f / (2.0f * kPbrPi * sigma * sigma);
    const uint2 cell = star_cells_[star_cell(d)];  // holds the stars of its edges' neighbours as well
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    for (uint i = 0u; i < cell.y; ++i) {
        const Star s = stars_[cell.x + i];
        const float3 off = d - s.toward;          // a chord: the angle itself at these sizes
        const float a2 = dot(off, off);
        if (a2 < 16.0f * sigma * sigma) {
            sum += star_light(s.colour) * (spot * exp(-0.5f * a2 / (sigma * sigma)));
        }
    }
    return sum;
}

// A body's disc: even radiance over its solid angle, darker toward a sun's edge, its rim filtered over a pixel.
float3 disc(SkyBody b, float3 d, float pixel) {
    const float c = dot(d, b.toward);
    if (c < cos(min(b.angular_radius + 2.0f * pixel, 1.5f))) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float angle = 2.0f * asin(min(0.5f * length(d - b.toward), 1.0f));
    const float cover = saturate((b.angular_radius - angle) / pixel + 0.5f);
    const float solid = 2.0f * kPbrPi * (1.0f - cos(b.angular_radius));
    float3 radiance = b.illuminance / max(solid, 1e-9f);
    if (b.kind == 0u) {
        // Eddington's limb: 0.4 + 0.6 mu, over its mean of 0.8.
        const float x = saturate(angle / b.angular_radius);
        radiance *= (0.4f + 0.6f * sqrt(1.0f - x * x)) / 0.8f;
    }
    return radiance * cover;
}

// A kind whose body the cube holds already (a planet's lit face, a lava sun, a galaxy's core: sky_hdr.rs
// in_the_picture): it lights, and is not drawn again.
bool in_the_cube(uint kind) {
    return kind == 1u || kind == 2u || kind == 3u;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= frame_.size) || depth_.Load(int3(id.xy, 0)) != frame_.far_depth) {
        return;
    }
    const float2 p = (float2(id.xy) + 0.5f + frame_.jitter) / float2(frame_.size) * 2.0f - 1.0f;
    const float3 d = normalize(frame_.forward + frame_.right * p.x - frame_.up * p.y);
    const float3 in_sky = float3(dot(frame_.turn_x, d), dot(frame_.turn_y, d), dot(frame_.turn_z, d));
    float3 light = cube_.SampleLevel(linear_, in_sky, 0.0f).rgb * frame_.sky_scale;
    if (frame_.star_count != 0u) {
        light += stars(in_sky, frame_.pixel_angle) * frame_.star_scale;
    }
    for (uint i = 0u; i < min(frame_.body_count, kBodiesMost); ++i) {
        if (!in_the_cube(frame_.body[i].kind)) {
            const float3 face = disc(frame_.body[i], d, frame_.pixel_angle);
            // A sun hides the stars and the sky behind it.
            light = any(face > 0.0f) ? max(light, face) : light;
        }
    }
    scene_[id.xy] = float4(min(light, 65000.0f), 1.0f);
}
