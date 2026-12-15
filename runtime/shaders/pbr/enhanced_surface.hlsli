// SPDX-License-Identifier: GPL-3.0-only
// A pixel's surface for the enhanced picture (enhanced_shade.hlsl, local_shadows.hlsl), read through the tracer's own
// material reader (rt/rt_shade.hlsli), so that both pictures have one surface: the visibility buffer's triangle, the exact
// hit on it (exact_hit.hlsli), its height map (surface_height.hlsli), its cooked record and its maps. Nothing here traces a
// ray, and a program made of it asks for no ray tracing of the device.
//
// The registers are the tracer's (rt/rt_bindings.hlsli): b0 its frame, t1 the items, t5 the depths, t6 the visibility
// buffer, t21-t29 the meshes, every texture in space1. t4 holds the enhanced picture's own frame (PbrFrame), its lamps and
// their tiles.
#ifndef NEBULA_PBR_ENHANCED_SURFACE_HLSLI
#define NEBULA_PBR_ENHANCED_SURFACE_HLSLI

#include "../rt/rt_shade.hlsli"
#include "enhanced_core.hlsli"
#include "enhanced_io.hlsli"
#include "exact_hit.hlsli"
#include "surface_height.hlsli"

static const uint kPbrTaps = 8u;                // reads along a pixel's footprint on a map (rt_surface.hlsl kSurfaceTaps)
static const uint kPbrNoTriangle = 0xFFFFFFFFu;

PbrFrame pbr_frame() {
    return g_tiles.Load<PbrFrame>(0u);
}

struct PbrPixel {
    bool there;         // a surface of the scene was drawn here
    PbrSurface s;       // at the pixel: its record with its maps in it
    float3 at;          // the eye's space
    float3 view;        // toward the eye
    float3 face;        // the triangle's own, toward the eye
    float3 n;           // the shading normal
    float3 along;       // the way of its brush
    float thickness;    // of a body, units
    float relief;       // what its height map leaves of the sun
    float cavity;       // and its creases of the light about it
    float bend;         // the radius of its bend, units, where light wanders inside it (rt_bend); else flat
};

// The item a pixel shows; none (w 0) where nothing of the scene was drawn.
struct PbrDrawn {
    uint at;            // the item's first byte; 0xFFFFFFFF none
    uint triangle_;
    uint4 w0, w2, w3;
};
PbrDrawn pbr_drawn(int2 pixel) {
    PbrDrawn d = (PbrDrawn)0;
    const uint2 named = g_item_map.Load(int3(pixel, 0));
    d.at = 0xFFFFFFFFu;
    if (named.x != 0u) {
        const uint at = g_at.x + (named.x - 1u) * kItemBytes;
        d.w0 = g_items.Load4(at);
        d.w2 = g_items.Load4(at + 32u);
        d.w3 = g_items.Load4(at + 48u);
        d.at = (d.w0.y & kItemSurface) != 0u ? at : d.at;
        d.triangle_ = named.y;
    }
    return d;
}

// The surface with its maps read: what `surface` writes and `whole` lights at once.
PbrPixel pbr_pixel_read(PbrFrame f, int2 pixel) {
    PbrPixel p = (PbrPixel)0;
    const PbrDrawn d = pbr_drawn(pixel);
    [branch] if (d.at != 0xFFFFFFFFu && d.w0.z < kMeshNone && d.triangle_ != kPbrNoTriangle) {
        const uint4 w1 = g_items.Load4(d.at + 16u);
        const float3 ray = pbr_ray(f.ray, float2(pixel) + 0.5f);
        const RtCorners c = rt_corners(d.w0, w1, d.w2.z, g_items.Load(d.at + 76u), d.triangle_);
        const PbrExactHit hit = pbr_exact_hit(c.place[0], c.place[1], c.place[2], c.uv[0], c.uv[1], c.uv[2], ray, float3(f.ray.x, 0.0f, 0.0f),
                                              float3(0.0f, f.ray.z, 0.0f));
        const RtMaterial m = rt_material(d.at, d.w0, d.w2, d.w3);
        const float3 view = -normalize(ray);
        RtFace face = rt_face(c, hit.weight, view, m.grey);
        float4 steps = float4(hit.duv_dx, hit.duv_dy);
        const float4 own_steps = steps;
        float2 uv = rt_moved(d.at, face.uv, steps);
        p.relief = 1.0f;
        [branch] if ((m.height & kPbrNoHeight) != kPbrNoHeight) {
            // As rt_surface.hlsl: how far over the maps a unit toward the eye and a unit toward the sun goes.
            const float g00 = dot(face.along_u, face.along_u), g01 = dot(face.along_u, face.along_v), g11 = dot(face.along_v, face.along_v);
            const float gram = g00 * g11 - g01 * g01;
            const float over = gram > 1e-24f * max(g00 * g11, 1e-30f) ? 1.0f / max(gram, 1e-38f) : 0.0f;
            const float3 up_u = (face.along_u * g11 - face.along_v * g01) * over, up_v = (face.along_v * g00 - face.along_u * g01) * over;
            float4 ways = float4(dot(view, up_u), dot(view, up_v), dot(f.sun.xyz, up_u), dot(f.sun.xyz, up_v));
            rt_moved(d.at, face.uv, ways);
            const PbrHeight raised = pbr_height(m.height, m.maps.x, pbr_texture_index(m.maps.z) == kPbrNoTexture, uv, steps, hit.dpdx, hit.dpdy,
                                                ways.xy, ways.zw, face.ng, face.ns, view, f.sun.xyz, hit.t, abs(f.ray.x));
            uv = raised.uv;
            face.ns = raised.normal;
            p.relief = raised.shade;
        }
        const RtPaint paint = rt_paint_at(d.at, m, face, uv, steps, own_steps, kPbrTaps);
        p.there = true;
        p.s = m.s;
        p.s.albedo = paint.colour;
        p.s.f0 = paint.colour;
        p.s.roughness = paint.rough;
        p.s.metalness = paint.metal;
        p.s.emission = paint.emission;
        p.at = ray * hit.t;
        p.view = view;
        p.face = face.ng;
        p.n = dot(paint.ns, view) > 0.0f ? paint.ns : face.ns;
        // The brush: the map's own way over the surface, turned as the record says.
        const PbrFrameOf own = pbr_frame_of(p.n);
        const float3 along = rt_safe_normalize(face.along_u - p.n * dot(face.along_u, p.n), own.t);
        const uint named = g_items.Load(d.at + 72u);
        const float turn = (named & kRtRecordFlag) != 0u ? pbr_u8(g_items.Load((named & ~kRtRecordFlag) * 64u + 16u), 8u) * 6.2831853f : 0.0f;
        p.along = along * cos(turn) + cross(p.n, along) * sin(turn);
        p.thickness = asfloat(g_items.Load(d.at + 68u));
        p.cavity = paint.cavity;
        p.bend = any(m.s.scatter > 0.0f) ? rt_bend(c) : kRtFlat;
    }
    return p;
}

// ---- The surface in sixteen bytes a pixel.
struct PbrImages {
    float4 colour;      // rgba8: the colour, encoded; what the relief leaves of the sun
    uint face;          // r32ui: the normal and the roughness (pbr_pack_face)
    float4 numbers;     // rgba8: metalness, the brush's way, the cavity, the roughness of its sharpest mirror
    float3 light;       // r11g11b10f: its own light
};
PbrImages pbr_images(PbrPixel p) {
    PbrImages o;
    o.colour = float4(pbr_srgb_encode(saturate(p.s.albedo)), p.relief);
    o.face = pbr_pack_face(p.n, p.s.roughness);
    o.numbers = float4(p.s.metalness, pbr_pack_way(p.n, p.along), p.cavity, p.s.coat > 0.0f ? min(p.s.coat_roughness, p.s.roughness) : p.s.roughness);
    o.light = min(p.s.emission, 60000.0f);
    return o;
}

// The surface back from its images: what they leave out is its record's, four loads.
PbrPixel pbr_pixel_back(PbrFrame f, int2 pixel, PbrImages i, Texture2D<float> depths) {
    PbrPixel p = (PbrPixel)0;
    const PbrDrawn d = pbr_drawn(pixel);
    [branch] if (d.at != 0xFFFFFFFFu) {
        const RtMaterial m = rt_material(d.at, d.w0, d.w2, d.w3);
        const PbrPlace place = pbr_place(depths, f, pixel);
        p.there = true;
        p.s = m.s;
        p.s.albedo = pbr_srgb_decode(i.colour.rgb);
        p.s.f0 = p.s.albedo;
        p.s.roughness = pbr_rough_of(i.face);
        p.s.metalness = i.numbers.r;
        p.s.emission = i.light;
        p.at = place.at;
        p.view = -normalize(place.at);
        p.face = place.face;
        p.n = pbr_face_of(i.face);
        p.along = pbr_way_of(p.n, i.numbers.g);
        p.thickness = asfloat(g_items.Load(d.at + 68u));
        p.relief = i.colour.a;
        p.cavity = i.numbers.b;
        p.bend = any(m.s.scatter > 0.0f) ? rt_item_bend(d.at, d.triangle_) : kRtFlat;
    }
    return p;
}

// The surface's own directions: what pbr_light takes the look and a light in.
struct PbrAxes {
    float3 t, b, n;
    float3 v;
    float3 in_(float3 d) { return float3(dot(d, t), dot(d, b), dot(d, n)); }
};
PbrAxes pbr_axes(PbrPixel p) {
    PbrAxes a;
    a.n = p.n;
    a.t = rt_safe_normalize(p.along - p.n * dot(p.along, p.n), pbr_frame_of(p.n).t);
    a.b = cross(a.n, a.t);
    const float3 v = a.in_(p.view);
    a.v = float3(v.x, v.y, max(v.z, kPbrNvLeast));
    return a;
}

// One light of `light` on a face square to it along `toward`, `spread` its radius over its distance.
float3 pbr_one_light(PbrPixel p, PbrLook look, PbrAxes a, float3 toward, float spread, float3 light) {
    PbrSurface s = p.s;
    s.roughness = pbr_wide_rough(p.s.roughness, spread);
    s.coat_roughness = pbr_wide_rough(p.s.coat_roughness, spread);
    const float3 l = a.in_(toward);
    const float soft = l.z > 0.0f ? chiang_factor(p.face, p.n, toward) : 1.0f;
    return pbr_light(s, look, a.v, l) * pbr_flesh_light(light * soft, s.scatter);
}

// The lamps that reach a pixel, each with its shadow: the tile's list is a bit a lamp.
float3 pbr_lamps(PbrFrame f, int2 pixel, PbrPixel p, PbrLook look, PbrAxes a, PbrLampAtlas atlas) {
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    const uint2 tile = uint2(pixel) / kPbrLampTile;
    const uint4 list = g_tiles.Load4(f.lamp_tiles.w + (tile.y * f.lamp_tiles.x + tile.x) * 16u);
    const float2 turn = pbr_turn_at(uint2(pixel));
    uint across, down;
    atlas.atlas.GetDimensions(across, down);
    const float texel = kPbrLampAcross / float(across);
    [loop] for (uint w = 0u; w < 4u; ++w) {
        uint bits = list[w];
        [loop] while (bits != 0u) {
            const uint k = firstbitlow(bits);
            bits &= bits - 1u;
            const PbrLamp l = g_tiles.Load<PbrLamp>(f.lamp_tiles.z + (w * 32u + k) * 64u);
            const float3 way = l.centre - p.at;
            const float d2 = dot(way, way);
            const float3 toward = way * rsqrt(max(d2, 1e-6f));
            const float falls = pbr_lamp_falls(l, d2) * pbr_lamp_cone(l, toward);
            const bool behind = p.s.transport == kPbrThin || any(p.s.scatter > 0.0f);
            [branch] if (falls > 0.0f && (behind || dot(p.n, toward) > 0.0f)) {
                const float3 own = dot(p.face, toward) < 0.0f ? -p.face : p.face;
                const float seen = pbr_lamp_shadow(atlas, f, l, pbr_turn(f.stage[0], f.stage[1], f.stage[2], -way),
                                                   pbr_turn(f.stage[0], f.stage[1], f.stage[2], own), texel, turn);
                sum += pbr_one_light(p, look, a, toward, l.radius * rsqrt(max(d2, 1e-6f)), l.light * (falls * seen));
            }
        }
    }
    return sum;
}

#endif
