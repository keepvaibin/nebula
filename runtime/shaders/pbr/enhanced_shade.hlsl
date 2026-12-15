// SPDX-License-Identifier: GPL-3.0-only
// The enhanced picture's surfaces. Each is the tracer's own: the visibility buffer's triangle, its exact hit, its height
// map, its cooked record and maps (enhanced_surface.hlsli) through the one closure (surface_closure.hlsli); the sun and the
// sky are the stage's one celestial record. What lights it:
//   the sun      by its maps (csm_shadows.hlsl)
//   the sky, and what the ground throws on    by the stage's baked light (irradiance_probes.hlsli), as far as the place
//                sees its surroundings and along the way it does (bent_gtao.hlsl)
//   its mirrors  by the picture (ssr_trace.hlsl) for the share that found something; the rest by the sky's cube as far as
//                the sky is open there, and the baked light for what is not
//   the lamps    by local_shadows.hlsl, after this
//
// `surface` reads the maps once and writes sixteen bytes a pixel; `main` lights them. `whole` does both at once and the
// lamps too, for a device whose memory is slower than its arithmetic: it writes the light alone and needs no mirror pass.
//
// Beside enhanced_surface.hlsli's: t7 the baked light about every other pixel
// (probe_gather.hlsl), t9 the sun's shadow, t10 the occlusion, t11 the mirrors, t12-t15 the surface's images,
// t16 the depths' levels, t17 the sky's cube, t18 the baked light, t19 the sun's maps, t20 the decals (`whole`: g_pass.x of
// them, surface_decal_core.hlsli), t30 the lamps' atlas, u0 the light, u1-u4 the surface's images.
#include "enhanced_surface.hlsli"
#include "surface_decal_core.hlsli"

StructuredBuffer<uint4> kept_ : register(t7);
Texture2D<float> sun_seen_ : register(t9);
Texture2D<float4> occlusion_ : register(t10);
Texture2D<float4> mirrored_ : register(t11);
Texture2D<float4> colour_ : register(t12);
Texture2D<uint> face_ : register(t13);
Texture2D<float4> numbers_ : register(t14);
Texture2D<float4> own_light_ : register(t15);
Texture2D<float2> near_mean_ : register(t16);
TextureCube<float4> sky_ : register(t17);
ByteAddressBuffer probes_ : register(t18);
Texture2DArray<float> sun_maps_ : register(t19);
StructuredBuffer<PbrDecal> decals_ : register(t20);
Texture2D<float> atlas_ : register(t30);
SamplerState near_ : register(s1);
SamplerComparisonState no_nearer_ : register(s2);
PBR_IMAGE(rgba16f) RWTexture2D<float4> light_ : register(u0);
PBR_IMAGE(rgba8) RWTexture2D<float4> colour_out_ : register(u1);
PBR_IMAGE(r32ui) RWTexture2D<uint> face_out_ : register(u2);
PBR_IMAGE(rgba8) RWTexture2D<float4> numbers_out_ : register(u3);
PBR_IMAGE(r11g11b10f) RWTexture2D<float4> own_light_out_ : register(u4);

struct Probes {
    uint word(uint at) { return probes_.Load(at * 4u); }
    uint4 four(uint at) { return probes_.Load4(at * 4u); }
};

float3 sky_at(PbrFrame f, float3 way, float rough) {
    const float3 in_sky = pbr_turn(f.sky_turn[0], f.sky_turn[1], f.sky_turn[2], way);
    return sky_.SampleLevel(near_, in_sky, pbr_sky_level(rough, f.sky.y)).rgb * f.sky.x;
}

// The baked light of a pixel's place, and the open's beside it.
struct Baked {
    bool there;
    PbrProbeHeld held, open_;
    float3 face(PbrFrame f, float3 way) {
        float3 light = float3(0.0f, 0.0f, 0.0f);
        [branch] if (there) {
            light = pbr_probe_face(held, pbr_turn(f.stage[0], f.stage[1], f.stage[2], way));
        } else if ((f.flags & kPbrHasSky) != 0u) {
            light = sky_at(f, way, 1.0f);
        }
        return light;
    }
    // What surrounds the place along `way`, for a lobe of a roughness.
    float3 around(PbrFrame f, float3 way, float rough) {
        const float3 own = face(f, way);
        float3 light = own;
        [branch] if ((f.flags & kPbrHasSky) != 0u) {
            float most = 1.0f;
            if (there) {
                most = pbr_sky_open(own, pbr_baked(open_, pbr_turn(f.stage[0], f.stage[1], f.stage[2], way), f.sky.z, f.bodies.xyz));
            }
            light = pbr_surroundings(sky_at(f, way, rough), own, most);
        }
        return light;
    }
};
Baked baked_at(PbrFrame f, uint place) {
    Baked b = (Baked)0;
    b.there = (f.flags & kPbrHasProbes) != 0u;
    [branch] if (b.there) {
        Probes store;
        b.held = pbr_probe_kept(kept_[place * 2u], kept_[place * 2u + 1u]);
        b.open_ = pbr_probe_open(store);
    }
    return b;
}

// The half-size pictures at a pixel: the four about it that are of its own surface.
struct Halves {
    float seen;
    float3 bent;
    float4 mirrored;
    uint place;         // the one that is most its own, in rows
};
Halves halves(PbrFrame f, int2 pixel, float away, float3 n, bool mirrors) {
    Halves h;
    float3 bent = float3(0.0f, 0.0f, 0.0f);
    float seen = 0.0f, whole = 0.0f, most = 0.0f;
    h.place = 0u;
    float4 mirrored = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float2 at = (float2(pixel) + 0.5f) * 0.5f - 0.5f;
    const int2 first = int2(floor(at));
    const float2 part = at - float2(first);
    const int2 last = int2(f.size.zw) - 1;
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const uint2 o = uint2(k & 1u, k >> 1u);
        const int2 p = clamp(first + int2(o), int2(0, 0), last);
        const float nearness = (o.x == 1u ? part.x : 1.0f - part.x) * (o.y == 1u ? part.y : 1.0f - part.y);
        const float w = pbr_half_weight(nearness, away, near_mean_.Load(int3(p, 0)).y);
        const float4 c = occlusion_.Load(int3(p, 0));
        seen += c.z * w;
        bent += pbr_unocta(c.xy) * w;
        if (mirrors) {
            mirrored += mirrored_.Load(int3(p, 0)) * w;
        }
        whole += w;
        h.place = w > most ? uint(p.y) * f.size.z + uint(p.x) : h.place;
        most = max(most, w);
    }
    h.seen = saturate(seen / whole);
    h.bent = normalize(bent / whole + n * 1e-3f);
    h.mirrored = mirrored / whole;
    return h;
}

float3 lit(PbrFrame f, int2 pixel, PbrPixel p, PbrLook look, PbrAxes a, float sun_seen, bool mirrors) {
    const Halves h = halves(f, pixel, -p.at.z, p.n, mirrors);
    const float seen = min(h.seen, p.cavity);
    const float4 mirrored = h.mirrored;
    const float3 bent = h.bent;
    const Baked baked = baked_at(f, h.place);

    PbrAround o;
    // The light about it, from the way the place sees the most of: its own normal in the open.
    o.front = pbr_flesh_light(baked.face(f, normalize(p.n + bent * (1.0f - seen))), p.s.scatter);
    o.behind = float3(0.0f, 0.0f, 0.0f);
    o.beyond = float3(0.0f, 0.0f, 0.0f);
    [branch] if (p.s.transport != kPbrOpaque) {
        o.behind = baked.face(f, -p.n);
        o.beyond = baked.around(f, -p.view, 0.0f);
    }
    o.seen = seen;
    const float3 way = reflect(-p.view, p.n);
    o.mirror_open = pbr_lobe_open(seen, bent, p.n, way, p.s.roughness);
    const float sharpest = p.s.coat > 0.0f ? min(p.s.coat_roughness, p.s.roughness) : p.s.roughness;
    // What was found is for the sharpest mirror; a duller one under it takes it as far as the two are alike.
    const float alike = saturate(1.0f - (p.s.roughness - sharpest) * 4.0f);
    const float3 found = mirrored.rgb / max(mirrored.a, 1e-4f);
    o.mirror_sees = pbr_mirror_light(found, mirrored.a * alike, baked.around(f, way, p.s.roughness));
    o.coat_open = 1.0f;
    o.coat_sees = float3(0.0f, 0.0f, 0.0f);
    [branch] if (p.s.coat > 0.0f) {
        o.coat_open = pbr_lobe_open(seen, bent, p.n, way, p.s.coat_roughness);
        o.coat_sees = pbr_mirror_light(found, mirrored.a, baked.around(f, way, p.s.coat_roughness));
    }
    o.lights = float3(0.0f, 0.0f, 0.0f);
    [branch] if (sun_seen > 0.0f && any(f.sun_light.rgb > 0.0f)) {
        o.lights = pbr_one_light(p, look, a, f.sun.xyz, f.sun.w, f.sun_light.rgb * (sun_seen * p.relief));
    }
    return pbr_enhanced_sum(p.s, look, o);
}

void put(uint2 at, float3 light) {
    light_[at] = float4(min(max(rt_finite(float4(light, 1.0f)).rgb, 0.0f), 65000.0f), 1.0f);
}

[numthreads(8, 8, 1)]
void surface(uint3 id : SV_DispatchThreadID) {
    const PbrFrame f = pbr_frame();
    if (all(id.xy < f.size.xy)) {
        const PbrPixel p = pbr_pixel_read(f, int2(id.xy));
        PbrImages o;
        o.colour = float4(0.0f, 0.0f, 0.0f, 1.0f);
        o.face = pbr_pack_face(float3(0.0f, 0.0f, 1.0f), 1.0f);
        o.numbers = float4(0.0f, 0.0f, 1.0f, 1.0f);
        o.light = float3(0.0f, 0.0f, 0.0f);
        if (p.there) {
            o = pbr_images(p);
        }
        colour_out_[id.xy] = o.colour;
        face_out_[id.xy] = o.face;
        numbers_out_[id.xy] = o.numbers;
        own_light_out_[id.xy] = float4(o.light, 0.0f);
    }
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const PbrFrame f = pbr_frame();
    if (all(id.xy < f.size.xy)) {
        const int3 at = int3(id.xy, 0);
        PbrImages i;
        i.colour = colour_.Load(at);
        i.face = face_.Load(at);
        i.numbers = numbers_.Load(at);
        i.light = own_light_.Load(at).rgb;
        const PbrPixel p = pbr_pixel_back(f, at.xy, i, g_depth_map);
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        [branch] if (p.there) {
            const PbrLook look = pbr_look(p.s, dot(p.n, p.view), p.thickness, p.bend);
            sum = lit(f, at.xy, p, look, pbr_axes(p), sun_seen_.Load(at), (f.flags & kPbrReflects) != 0u);
        }
        put(id.xy, sum);
    }
}

[numthreads(8, 8, 1)]
void whole(uint3 id : SV_DispatchThreadID) {
    const PbrFrame f = pbr_frame();
    if (all(id.xy < f.size.xy)) {
        PbrPixel p = pbr_pixel_read(f, int2(id.xy));
        float3 sum = float3(0.0f, 0.0f, 0.0f);
        [branch] if (p.there) {
            // The decals before any light, as surface_decals.hlsl puts them on the images.
            PbrDecalSurface s;
            s.albedo = p.s.albedo;
            s.roughness = p.s.roughness;
            s.n = p.n;
            const uint count = min(g_pass.x, kPbrDecalsMost);
            [loop] for (uint k = 0u; k < count; ++k) {
                s = pbr_decal_apply(decals_[k], p.at, s);
            }
            p.s.albedo = s.albedo;
            p.s.f0 = s.albedo;
            p.s.roughness = s.roughness;
            p.n = s.n;
            const PbrLook look = pbr_look(p.s, dot(p.n, p.view), p.thickness, p.bend);
            const PbrAxes a = pbr_axes(p);
            float seen = 1.0f;
            [branch] if ((f.flags & kPbrSunMapped) != 0u) {
                PbrSunMaps maps;
                maps.maps = sun_maps_;
                maps.near_ = near_;
                maps.no_nearer = no_nearer_;
                seen = pbr_sun_shadow(maps, f, p.at, dot(p.face, f.sun.xyz) < 0.0f ? -p.face : p.face, pbr_turn_at(id.xy)).seen;
            }
            sum = lit(f, int2(id.xy), p, look, a, seen, false);
            [branch] if (f.lamps != 0u) {
                PbrLampAtlas atlas;
                atlas.atlas = atlas_;
                atlas.near_ = near_;
                atlas.no_nearer = no_nearer_;
                sum += pbr_lamps(f, int2(id.xy), p, look, a, atlas);
            }
        }
        put(id.xy, sum);
    }
}
