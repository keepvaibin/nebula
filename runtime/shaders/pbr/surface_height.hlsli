// SPDX-License-Identifier: GPL-3.0-only
// A material's height map at a pixel (the cooked record's word 15: surface_record.hlsli), one text for the tracer's surface
// pass (rt/rt_surface.hlsl) and the enhanced raster's shading (enhanced_shade.hlsl): the parallax hit (height_core.hlsli)
// with the surface's own coordinates, the level of the field that lies on the mesh (the mesh stays where it is drawn, the
// field rises over it and falls under it by the same numbers the geometry tier moves vertices by: rt/height_displace.h),
// the normal of the field where the material brought no normal map, and the field's own shadow.
//
// The file that includes this has the renderer's textures at `g_textures` and a repeating sampler at `g_wrap`. A record
// with no height returns with nothing read. A mesh whose vertices were already moved by the field (the geometry tier) is
// drawn with a record that names no height (surface_record.h with_maps).
#ifndef NEBULA_PBR_SURFACE_HEIGHT_HLSLI
#define NEBULA_PBR_SURFACE_HEIGHT_HLSLI

#include "height_core.hlsli"
#include "surface_record.hlsli"

// A height map of the renderer's textures, at the wraps of the material's colour map (they share their coordinate).
struct PbrHeapField {
    uint slot;
    uint2 wraps;
    float2 size;
    float depth(float2 uv, float lod) {
        const float2 held = clamp(uv, 0.5f / size, 1.0f - 0.5f / size);
        const float2 mirrored = 1.0f - abs(frac(uv * 0.5f) * 2.0f - 1.0f);
        const float2 at = select(wraps == 0u, held, select(wraps == 2u, mirrored, uv));
        return 1.0f - g_textures[NonUniformResourceIndex(slot)].SampleLevel(g_wrap, at, lod).r;
    }
};

struct PbrHeight {
    float2 uv;      // where the look meets the field
    float3 normal;  // the shading normal, the field's slope in it where the material has no normal map
    float shade;    // what its own horizon leaves of the sun: 1 all
};

// `art` the record's colour map word (its wraps), `slope` whether the field gives the normal. `uv` and `steps` the place on
// the maps and the pixel's two steps there; `px`, `py` the same two steps on the surface, units. `view_uv`, `sun_uv` how
// far over the maps a unit of the way to the eye and to the sun goes; `ng`, `ns` the facet's and the shading normal toward
// the eye; `view`, `sun` those ways, unit; `away` the distance and `pixel` a pixel's angle.
PbrHeight pbr_height(uint height, uint art, bool slope, float2 uv, float4 steps, float3 px, float3 py, float2 view_uv, float2 sun_uv,
                     float3 ng, float3 ns, float3 view, float3 sun, float away, float pixel) {
    PbrHeight o;
    o.uv = uv;
    o.normal = ns;
    o.shade = 1.0f;
    const uint slot = height & kPbrNoHeight;
    [branch] if (slot != kPbrNoHeight) {
        PbrRecord words = (PbrRecord)0;
        words.d.w = height;
        const float scale = pbr_height_scale(words), mid = pbr_height_mid(words);
        uint width, tall;
        g_textures[NonUniformResourceIndex(slot)].GetDimensions(width, tall);
        PbrHeapField field;
        field.slot = slot;
        field.wraps = pbr_texture_wraps(art);
        field.size = float2(width, tall);
        const float2 a = steps.xy * field.size, b = steps.zw * field.size;
        const float lod = max(0.5f * log2(max(max(dot(a, a), dot(b, b)), 1e-12f)), 0.0f);
        // Whole while the field is four pixels deep at its distance, none where it is one.
        const float far_ = scale / max(pixel, 1e-7f);
        const float fade = pbr_relief_fade(away, 0.25f * far_, far_);
        const float cos_view = dot(ng, view);
        // The look enters the field over the mesh, by what the field has above the level that lies on it.
        const float2 from = uv + view_uv * (scale * (1.0f - mid) * fade / max(cos_view, kPbrReliefCos));
        const PbrParallax hit = pbr_parallax(field, from, float3(view_uv, cos_view), scale, lod, fade);
        o.uv = hit.strength > 0.0f ? hit.uv : uv;
        o.shade = pbr_parallax_shade(field, hit, float3(sun_uv, dot(ng, sun)), scale, lod);
        [branch] if (slope && hit.strength > 0.0f) {
            // The field's rise over a pixel's two steps, taken to the surface's plane by their Gram matrix.
            const float2 rise = 0.5f * scale * hit.strength *
                                float2(field.depth(o.uv - steps.xy, lod) - field.depth(o.uv + steps.xy, lod),
                                       field.depth(o.uv - steps.zw, lod) - field.depth(o.uv + steps.zw, lod));
            const float g00 = dot(px, px), g01 = dot(px, py), g11 = dot(py, py);
            const float gram = g00 * g11 - g01 * g01;
            const float3 up = px * (g11 * rise.x - g01 * rise.y) + py * (g00 * rise.y - g01 * rise.x);
            o.normal = gram > 1e-12f * g00 * g11 ? normalize(ns - up / max(gram, 1e-30f)) : ns;
        }
    }
    return o;
}

#endif
