// SPDX-License-Identifier: GPL-3.0-only
// Particles (Game/Particle: ParticleShape, ParticleResource::setPTev/setCTev): the particle texture (0, or 1
// for child particles; its lookup moved by the indirect texture 2 when the emitter has one) combined with the
// emitter's prm and env colours (each particle's or corner's, from the vertex stage) by its colour mode, alpha the
// texture's by prm's or prm's alone; a second texture (3) multiplied in; the shape's alpha test; fog. A flipbook goes
// from the image of the game frame before (4) to this one's over the frame. Under enhanced lighting and ray tracing
// (view_flags bit 3) the sprite takes the light where it is (particle_shapes.hlsl) as far as its substance scatters it,
// gives its own brightness past white in the wide target, and fades out toward the surface behind it (5: the scene's
// depth) instead of ending in a hard line.
struct MaterialConstants {
    float4 prj[4];        // rows 0-2: the emitter's projection of a place in the view (particle_shapes.hlsl, R4.4)
    float4 coord_anim[4]; // the shape's coordinate animation (particle_shapes.hlsl): rows 0-1 the translation's and
                          // scale's start and step a frame (s start, s step, t start, t step), row 2 the turn's start
                          // and step and the tile's centre (s, t)
    float4 prj_before[4]; // rows 0-2: prj a game frame ago
    float4 ind_mtx[6];    // the indirect matrices (rows 2m, 2m + 1; their scale applied)
    float4 fog;
    float4 fog_color;
    float4 alpha_ref;     // the alpha test's references (0-1)
    float4 params;        // x: the colour mode (ParticleShapeData::mColorMode 0-5), y: the alpha mode (0-1), z: flags (1
                          // indirect, 2 second texture, 4 projected coordinates, 8 child: texture 1, 16 the image
                          // changed this game frame: texture 4 the one before), w: an instanced
                          // draw's first corner place (particle_quads.hlsli kQuadPlace)
    float4 test;          // x, y: the alpha test's compares 0 and 1, z: its logic (and, or, xor, xnor), w: an instanced
                          // draw's first corner coordinate (kQuadCoord)
    float4 substance;     // x: its brightness over paper white in linear light, y: the share of its light it scatters
                          // from the light about it, z: Henyey-Greenstein's g, w: the soft fade's length in the world
    float4 key_way;       // the way to the scene's key light in the world, w: how much of it reaches the emitter
    float4 key_light;     // the key light in linear light
    float4 ambient;       // the light from all about in linear light; w: what the soft fade takes: 1 the alpha, 2 the
                          // colour, 3 both, 0 no fade; and 4 where the sprite is a spray's mist, 8 a thin
                          // veil, 16 a cloud with a depth of its own (rt_particles.h kRtWhiteMist, kRtWhiteCloud)
};

#define NATIVE_PARTICLE 1
#define NATIVE_BRIGHT 1
#define NATIVE_COORDS 3
#include "native_material.hlsli"

// What the vertex stage hands on: coordinate 0 final (with its projection's q in z), 1 the corner's own, 2 the light it
// takes (a factor of its colour in linear light) and the soft fade's length there (below 0 a cloud's half depth); prm and env.
#define PARTICLE_NEAR 0.9  // a cloud's near side before its middle, of its half depth: where its depth is
void particle_out(float2 uv, float q, float2 corner_uv, float4 prm, float4 env, inout NativeVaryings o) {
    o.color = prm;
    o.uv[0] = float4(uv, q, 1.0);
    o.uv[1] = float4(corner_uv, 1.0, 0.0);
    o.uv[2] = float4(1.0, 1.0, 1.0, 0.0);
    o.color1 = env;
}

#if !NATIVE_OWN_VERTEX
// Corners the game made (stripes, lines, points): coordinate 2 holds the projection's q.
void material_vertex(NativeVertex v, inout NativeVaryings o) {
    particle_out(v.uv[0], v.uv[2].x, v.uv[1], v.color0, v.color1, o);
}
#endif

bool particle_compare(uint op, float a8, float r8) {
    switch (op) {
    case 0u: return false;
    case 1u: return a8 < r8;
    case 2u: return a8 == r8;
    case 3u: return a8 <= r8;
    case 4u: return a8 > r8;
    case 5u: return a8 != r8;
    case 6u: return a8 >= r8;
    default: return true;
    }
}

// How far behind `at` the scene's surface stands at a pixel.
float particle_gap(float2 pixel, float at) {
    const float device = TEX(5).SampleLevel(SAMP(5), pixel / line_point_raster.xy, 0.0).r;
    // The projection's depth row: device = -P22 + P23 / distance, reversed (the farthest 0).
    return projection[2][3] / max(device + projection[2][2], 1.0e-9) - at;
}

// How much of the particle shows against the surface behind it: none where they meet, all from `length` in front of it. A
// particle that lies along the surface (a ring on the ground) meets it nowhere and keeps its picture; so does one at a
// jump of the scene's depth, where the change between pixels is no slope.
float particle_soft(float4 pos, float length) {
    const float gap = particle_gap(pos.xy, pos.w);
    const float pixel = pos.w * 2.0 / max(abs(projection[1][1]) * line_point_raster.y, 1.0e-6);
    const float slope = (abs(ddx(gap)) + abs(ddy(gap))) / max(pixel, 1.0e-6);
    const float meets = smoothstep(0.1, 0.5, slope) * (1.0 - smoothstep(16.0, 32.0, slope));
    const float shown = saturate(gap / max(length, 1.0e-3));
    return lerp(1.0, shown * shown * (3.0 - 2.0 * shown), meets);
}

// How much of a cloud shows: white water that faces the eye, `deep` before and behind its middle. It shows or hides as one body, by
// what stands before its middle and half way out from it: cut pixel by pixel, a puff half behind a rock (the cave behind Beach Bowl's
// fall) ended in a line of the rock's edge. What stands well before the whole of it (Mario, a crate) hides it pixel by pixel alone.
float particle_cloud(float4 pos, float2 corner_uv, float deep) {
    const uint first = uint(material.test.w);  // its picture's tiles: two across, two down (ParticleResource.cpp)
    const float2 middle = float2((first & 4u) != 0u ? 1.0 : 0.5, (first & 8u) != 0u ? 1.0 : 0.5);
    const float2 across = ddx(corner_uv), down = ddy(corner_uv);
    const float turn = across.x * down.y - across.y * down.x;
    const float4 step = float4(down.y, -down.x, -across.y, across.x) / (abs(turn) > 1.0e-12 ? turn : 1.0e-12);
    float asked = 0.0, seen = 0.0;
    [unroll] for (uint n = 0u; n < 5u; ++n) {
        const float2 out_by = n == 0u ? float2(0.0, 0.0) : float2((n & 1u) != 0u ? 0.45 : -0.45, (n & 2u) != 0u ? 0.45 : -0.45);
        const float2 way = middle + middle * out_by - corner_uv;
        const float gap = particle_gap(pos.xy + float2(dot(step.xy, way), dot(step.zw, way)), pos.w) / deep;
        const float near = smoothstep(-2.5, -1.5, gap);
        asked += near;
        seen += near * smoothstep(-0.5, 0.25, gap);
    }
    const float body = lerp(1.0, smoothstep(0.35, 0.7, seen / max(asked, 1.0e-3)), saturate(asked));
    return body * smoothstep(-PARTICLE_NEAR, -0.4, particle_gap(pos.xy, pos.w) / deep);
}

// A spray's picture is of dots, for drops too fine to see one by one: its sprite is a soft round puff as dense as the dots are
// (the picture's small copy, read by hand: the game's sampler holds this picture to its first level), a part PARTICLE_DROPS of them
// still drawn over it.
#define PARTICLE_DROPS 0.2
#define PARTICLE_VEIL 0.6  // the share of its cover the steam about a clear jet keeps, the water seen through it
float4 particle_mist(float4 dots, float2 uv, float2 corner_uv) {
    uint w, h;
    TEX(0).GetDimensions(w, h);
    const uint level = 3u;
    const int2 last = int2(max(uint2(w, h) >> level, 1u)) - 1;
    const float2 at = saturate(uv) * float2(last + 1) - 0.5;
    const int2 low = int2(floor(at)), a = clamp(low, 0, last), b = clamp(low + 1, 0, last);
    const float2 f = at - float2(low);
    const float4 puff = lerp(lerp(TEX(0).Load(int3(a, level)), TEX(0).Load(int3(b.x, a.y, level)), f.x),
                             lerp(TEX(0).Load(int3(a.x, b.y, level)), TEX(0).Load(int3(b, level)), f.x), f.y);
    const float4 mist = lerp(puff, dots, PARTICLE_DROPS);
    return float4(mist.rgb, mist.a * (1.0 - smoothstep(0.5, 1.0, length(2.0 * corner_uv - 1.0))));
}

float4 material_color(NativeVaryings i) {
    const uint flags = uint(material.params.z);
    float2 uv = i.uv[0].xy;
    if ((flags & 4u) != 0u && i.uv[0].z != 0.0) {
        uv /= i.uv[0].z;
    }
    if ((flags & 1u) != 0u) {
        // the game's indirect lookup: the indirect texture's alpha, blue, green less 128 by indirect matrix 0, in texels.
        uint w, h;
        TEX(0).GetDimensions(w, h);
        const float3 sv = round(TEX(2).Sample(SAMP(2), i.uv[1].xy).abg * 255.0) - 128.0;
        uv += float2(dot(material.ind_mtx[0].xyz, sv), dot(material.ind_mtx[1].xyz, sv)) / float2(w, h);
    }
    float4 t = (flags & 8u) != 0u ? TEX(1).Sample(SAMP(1), uv) : TEX(0).Sample(SAMP(0), uv);
    if ((flags & 16u) != 0u) {
        t = lerp(TEX(4).Sample(SAMP(4), uv), t, saturate(view_scale.y));
    }
    const uint soft = uint(material.ambient.w);
    if ((view_flags & 8u) != 0u && (soft & 4u) != 0u && (flags & 8u) == 0u) {
        t = particle_mist(t, uv, i.uv[1].xy);
    }
    const float veil = (view_flags & 8u) != 0u && (soft & 8u) != 0u ? PARTICLE_VEIL : 1.0;
    const float3 prm = i.color.rgb;
    const float3 env = i.color1.rgb;
    float3 c;
    switch (uint(material.params.x)) {
    case 0u: c = t.rgb; break;
    case 1u: c = prm * t.rgb; break;
    case 2u: c = lerp(prm, float3(1.0, 1.0, 1.0), t.rgb); break;
    case 3u: c = lerp(env, prm, t.rgb); break;
    case 4u: c = env + prm * t.rgb; break;
    default: c = prm; break;
    }
    c = saturate(c);
    float a = uint(material.params.y) == 0u ? t.a * i.color.a : i.color.a;
    if ((flags & 2u) != 0u) {
        const float4 t3 = TEX(3).Sample(SAMP(3), i.uv[1].xy);
        c *= t3.rgb;
        a *= t3.a;
    }
    const float a8 = round(a * 255.0);
    const bool p0 = particle_compare(uint(material.test.x), a8, round(material.alpha_ref.x * 255.0));
    const bool p1 = particle_compare(uint(material.test.y), a8, round(material.alpha_ref.y * 255.0));
    const uint logic = uint(material.test.z);
    const bool passed = logic == 0u ? (p0 && p1) : logic == 1u ? (p0 || p1) : logic == 2u ? (p0 != p1) : (p0 == p1);
    if (!passed) {
        discard;
    }
    if ((view_flags & 8u) != 0u) {
        float3 light = pow(abs(c), 2.2) * i.uv[2].rgb;
        const float peak = max(c.r, max(c.g, c.b));
        light *= lerp(1.0, max(material.substance.x, 1.0), peak * peak);
        c = pow(abs(light), 1.0 / 2.2);
        if ((view_flags & 4u) == 0u) {
            c = saturate(c);
        }
    }
    c = native_fog(c, i.pos, i.fog_eye, material.fog, material.fog_color);
    if ((view_flags & 8u) != 0u && (soft & 3u) != 0u) {
        const float shown = i.uv[2].w < 0.0 ? particle_cloud(i.pos, i.uv[1].xy, -i.uv[2].w) : particle_soft(i.pos, i.uv[2].w);
        a *= (soft & 1u) != 0u ? shown : 1.0;
        c *= (soft & 2u) != 0u ? shown : 1.0;
    }
    a *= veil;
    return float4(c, a);
}
