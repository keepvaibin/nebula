// SPDX-License-Identifier: GPL-3.0-only
// The water without ray tracing (audit 03 §5.6, pillar 4 of the overhaul's water): the same optics as the tracer's
// (water_optics.hlsli, water_meniscus.hlsli), the same bodies (the stage's NFLD v1 pak: fluid_pack.rs, water_pak.h),
// the same waves (the FFT cascades, the ripple and wake grids), the same caustics and the same falls (the ribbon's
// flow-advected atlas, waterfall_ribbon.hlsl), resolved in screen space over the raster's water layer.
//
//   water_enhanced   one pixel a lane, after the opaque scene and before the blended things:
//     - water in front of the opaque scene: its normal (the displaced mesh's, the cascades' slopes at the pixel's
//       footprint and the ripples'; a fall's from its flow-advected atlas), the Fresnel mirror (the meniscus at the
//       waterline), the reflection (the planar reflection of the body's plane where it holds the pixel, else a
//       screen-space march, else the prefiltered sky: R1, a share under 5% takes the prefiltered light at once), the
//       refraction (the scene behind bent by the normal, its depth from the depth buffers, Beer-Lambert over the
//       refracted way and the water's own light over it), the bed's caustics (the sun's share of the bed's light, by
//       the caustics' irradiance), the foam (folding, the swash), a fall's white water by its aeration;
//     - the opaque scene in the swash's band above the waterline: the wet sand;
//     - the eye under water: the surface's underside (Snell's window, total internal reflection past it) and the
//       light shafts' volume (water_froxels.hlsl) over everything.
//
// Bindings: b0 the constants; t0 the opaque scene's colour, t1 its depth; t2 the water layer's depth, t3 its normal
// (rg octahedral world normal, b the vertex foam, a the Jacobian), t4 its ids (x body | fall bit, y a fall's atlas
// uv 16:16); t5 the planar reflection; t6 the prefiltered sky; t7 the caustics; t8 the ripple shade; t9 the cascades'
// slopes; t10/t11 the falls' atlases (normal + roughness, albedo + opacity; a slice a fall); t12 the bodies; t13 the
// depth field; t14 the light shafts' volume; s0 linear clamp, s1 linear wrap; u0 the composite.
#include "water_meniscus.hlsli"

struct EnhancedConstants {
    float4x4 clip_to_world;
    float4x4 world_to_clip;
    float3 eye;
    uint size;                  // width | height << 16
    float3 to_sun;
    uint bodies;
    float3 sun_light;           // radiance units of the scene's colour
    float sky_mips;             // the prefiltered sky's mip count
    float3 sky_light;           // the sky's mean radiance (its irradiance / pi)
    uint planar_body;           // the body the planar reflection mirrors (0xFFFFFFFF none)
    float3 planar_origin;       // the mirror plane
    uint flags;                 // kEyeUnder, kShafts, kCaustics
    float3 planar_up;
    uint ssr_steps;             // the screen march's steps (0: none)
    float4 tile;                // the cascades' tiles
    float4 k_mean;              // the cascades' mean wave numbers
    float3 light_origin;        // the caustics' light space (fine cascade)
    float caustics_texel;
    float3 light_right;
    uint caustics_size;
    float3 light_up;
    float froxel_near;
    float froxel_far;
    uint froxel_slices;
    float ssr_thickness;        // units: a march sample behind the scene by less than this is a hit
    float clear_way;            // the stage's clear way (rt_common.hlsli rt_water_clear's): water_optics.hlsli clear_medium
    RippleView ripple[2];
};
ConstantBuffer<EnhancedConstants> g_enhanced : register(b0);

// A body of water as the stage's pak gives it (water_pak.h body_desc; fluid_pack.rs PackBody), its medium (the pak's,
// per unit: clear_medium holds it to the stage's clear way and the calibrated water's hue) and frame.
struct EnhancedBody {
    float3 sigma_a;
    float g;
    float3 sigma_s;
    float ior;
    float3 origin;              // the surface frame
    float waves;                // the spectrum weight
    float3 up;
    float roughness;            // the surface's own (the cook's)
    float3 side;
    uint fall;                  // 0, or 1 + its atlas slice
    float3 front;
    float aeration_length;
    uint fluid_class;           // water_types.h FluidClass: 0 water (the clear water's bounds), else the pak's medium as it is
    uint3 pad;
    DepthFieldView depth;
};
static const uint kFluidWater = 0u;

Texture2D<float4> g_scene : register(t0);
Texture2D<float> g_scene_depth : register(t1);
Texture2D<float> g_water_depth : register(t2);
Texture2D<float4> g_water_normal : register(t3);
Texture2D<uint2> g_water_id : register(t4);
Texture2D<float4> g_planar : register(t5);
TextureCube<float4> g_sky : register(t6);
Texture2DArray<float4> g_caustics : register(t7);
Texture2DArray<float4> g_ripple_shade : register(t8);
Texture2DArray<float2> g_cascade_slopes : register(t9);
Texture2DArray<float4> g_fall_normal : register(t10);
Texture2DArray<float4> g_fall_albedo : register(t11);
StructuredBuffer<EnhancedBody> g_bodies : register(t12);
Texture2D<uint> g_depth_field : register(t13);
Texture3D<float4> g_shafts : register(t14);
SamplerState g_clamp : register(s0);
SamplerState g_wrap : register(s1);
WATER_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

static const uint kEyeUnder = 1u;
static const uint kShafts = 2u;
static const uint kCausticsOn = 4u;
static const uint kFallBit = 0x80000000u;
static const uint kNoBody = 0xFFFFu;
static const float kFallSheet = 20.0f;      // units: a fall's sheet seen through (rt_transmit.hlsl kFoamVeil's)
static const float kRefractReach = 400.0f;  // units: the farthest the bent view is pushed off the straight one

uint2 screen_size() {
    return uint2(g_enhanced.size & 0xFFFFu, g_enhanced.size >> 16u);
}

float3 world_of(float2 pixel, float device_depth) {
    const float2 uv = pixel / float2(screen_size());
    const float4 w = mul(g_enhanced.clip_to_world, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, device_depth, 1.0f));
    return w.xyz / w.w;
}

// A world point's screen pixel and device depth (w < 0 behind the eye).
float4 screen_of(float3 p) {
    const float4 c = mul(g_enhanced.world_to_clip, float4(p, 1.0f));
    const float2 ndc = c.xy / c.w;
    return float4((ndc.x * 0.5f + 0.5f) * float(screen_size().x), (0.5f - ndc.y * 0.5f) * float(screen_size().y), c.z / c.w, c.w);
}

bool on_screen(float2 pixel) {
    return all(pixel >= 0.0f) && all(pixel < float2(screen_size()));
}

float3 decode_octahedral(float2 e) {
    float3 n = float3(e, 1.0f - abs(e.x) - abs(e.y));
    if (n.z < 0.0f) {
        n.xy = (1.0f - abs(n.yx)) * float2(n.x >= 0.0f ? 1.0f : -1.0f, n.y >= 0.0f ? 1.0f : -1.0f);
    }
    return normalize(n);
}

float3 scene_at(float2 pixel) {
    return g_scene.SampleLevel(g_clamp, pixel / float2(screen_size()), 0.0f).rgb;
}

float3 sky_at(float3 dir, float roughness) {
    return g_sky.SampleLevel(g_wrap, dir, saturate(sqrt(roughness)) * max(g_enhanced.sky_mips - 1.0f, 0.0f)).rgb;
}

// The surface's normal at a pixel: the displaced mesh's (its long waves) tilted by the cascades' slopes the mesh is too
// coarse to carry, at the pixel's footprint (each attenuated by the bed's depth, tanh(k d), as the vertices are), and
// the ripples' and the wake's slopes.
float3 surface_normal(EnhancedBody b, float3 mesh_n, float3 p, float footprint, float bed, out float curvature) {
    const float3 r = p - b.origin;
    const float2 q = float2(dot(r, b.side), dot(r, b.front));
    float2 slopes = float2(0.0f, 0.0f);
    [unroll] for (uint c = 0u; c < kCascades; ++c) {
        const float tile = g_enhanced.tile[c];
        const float atten = tanh(min(g_enhanced.k_mean[c] * max(bed, 0.0f), 10.0f));
        const float lod = clamp(log2(max(footprint / (tile / float(kFftSize)), 1.0f)), 0.0f, 8.0f);
        slopes += atten * g_cascade_slopes.SampleLevel(g_wrap, float3(q / tile, float(c)), lod);
    }
    // The mesh carries the cascades down to its vertex spacing; the pixel takes what lies between that and its footprint.
    slopes *= b.waves;
    const float4 ripple = ripple_shade_at(g_ripple_shade, g_enhanced.ripple[0], p.xz) +
                          ripple_shade_at(g_ripple_shade, g_enhanced.ripple[1], p.xz);
    slopes += ripple.xy;
    curvature = ripple.z;
    const float3 detail = -b.side * slopes.x - b.front * slopes.y;
    return normalize(mesh_n + detail - b.up * dot(detail, b.up));
}

// The screen-space march along a reflected ray: the scene's colour where the ray passes behind the depth buffer by less
// than ssr_thickness; `found` false where it leaves the screen or meets nothing.
float3 screen_march(float3 from, float3 dir, float reach, out bool found) {
    found = false;
    if (g_enhanced.ssr_steps == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float step_ = reach / float(g_enhanced.ssr_steps);
    float t = step_;
    for (uint i = 0u; i < g_enhanced.ssr_steps; ++i, t += step_ * (1.0f + 0.1f * float(i))) {
        const float3 p = from + dir * t;
        const float4 s = screen_of(p);
        if (s.w <= 0.0f || !on_screen(s.xy)) {
            return float3(0.0f, 0.0f, 0.0f);
        }
        const float scene_d = g_scene_depth.Load(int3(int2(s.xy), 0));
        const float3 scene_p = world_of(floor(s.xy) + 0.5f, scene_d);
        const float behind = distance(g_enhanced.eye, p) - distance(g_enhanced.eye, scene_p);
        if (behind > 0.0f && behind < g_enhanced.ssr_thickness) {
            found = true;
            return g_scene.Load(int3(int2(s.xy), 0)).rgb;
        }
    }
    return float3(0.0f, 0.0f, 0.0f);
}

// The reflection along `dir` from the surface point `p`: the planar reflection where this body is the mirrored one
// and the pixel's mirror holds it (offset by the normal's tilt from the plane), else the march, else the sky.
float3 reflection(uint body, float3 p, float3 n, float3 dir, float roughness, float2 pixel, bool trace) {
    if (!trace) {
        return sky_at(dir, roughness);
    }
    if (body == g_enhanced.planar_body) {
        const float3 tilt = n - g_enhanced.planar_up * dot(n, g_enhanced.planar_up);
        const float4 shifted = screen_of(p + tilt * distance(g_enhanced.eye, p) * 0.5f);
        const float2 at = shifted.w > 0.0f && on_screen(shifted.xy) ? shifted.xy : pixel;
        const float4 planar = g_planar.SampleLevel(g_clamp, at / float2(screen_size()), 0.0f);
        if (planar.a > 0.0f) {
            return planar.rgb;
        }
    }
    bool found;
    const float3 marched = screen_march(p, dir, distance(g_enhanced.eye, p), found);
    return found ? marched : sky_at(dir, roughness);
}

// The caustics' irradiance on the bed at a world point, relative to the sun through a flat surface with no medium
// (water_caustics_splat.hlsl caustics_resolve); `valid` false outside the cascade.
float3 caustic_at(float3 bed, out bool valid) {
    valid = false;
    if ((g_enhanced.flags & kCausticsOn) == 0u || g_enhanced.caustics_size == 0u) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    const float3 r = bed - g_enhanced.light_origin;
    const float2 uv = float2(dot(r, g_enhanced.light_right), dot(r, g_enhanced.light_up)) / g_enhanced.caustics_texel /
                      float(g_enhanced.caustics_size);
    if (any(uv <= 0.0f) || any(uv >= 1.0f)) {
        return float3(1.0f, 1.0f, 1.0f);
    }
    valid = true;
    return g_caustics.SampleLevel(g_clamp, float3(uv, 0.0f), 0.0f).rgb;
}

// The bed's light under water: the sun's share of what the scene shaded it with (as if dry) taken by the caustics'
// irradiance (the sun's light through the waves and the water: Fresnel, Beer-Lambert and the focus), the rest (sky,
// lamps) as the scene gives it. The bed's facing is taken as the surface's up (the sun's share of a sloped bed's light
// differs by its cosine, which the scene's own shading already carries in `lit`).
float3 bed_with_caustics(float3 lit, float3 bed, float3 up) {
    bool valid;
    const float3 c = caustic_at(bed, valid);
    if (!valid) {
        return lit;
    }
    const float sun = luminance(g_enhanced.sun_light) * saturate(dot(g_enhanced.to_sun, up));
    const float sky = luminance(g_enhanced.sky_light);
    const float sun_share = sun / max(sun + sky, 1e-6f);
    return lit * (1.0f - sun_share + sun_share * c);
}

// The water's depth along the view at a pixel (from its surface to the opaque scene behind), or -1 where no water.
float through_at(int2 q) {
    const uint2 ids = g_water_id.Load(int3(q, 0));
    const float wd = g_water_depth.Load(int3(q, 0));
    const float sd = g_scene_depth.Load(int3(q, 0));
    if ((ids.x & 0xFFFFu) == kNoBody || wd <= sd) {
        return -1.0f;
    }
    const float2 centre = float2(q) + 0.5f;
    return distance(world_of(centre, wd), world_of(centre, sd));
}

// The screen distance from a pixel of water to its waterline: its depth along the view over that depth's change to the
// next pixel across and down (the line where it runs out). Far (1e4) where the depth does not fall.
float waterline_seen(int2 pixel, float through_here) {
    const int2 last = int2(screen_size()) - 1;
    float fall = 0.0f;
    [unroll] for (int k = 0; k < 2; ++k) {
        const float there = through_at(clamp(pixel + (k == 0 ? int2(1, 0) : int2(0, 1)), int2(0, 0), last));
        if (there >= 0.0f) {
            fall = max(fall, abs(there - through_here));
        }
    }
    return fall > 1e-3f ? through_here / fall : 1.0e4f;
}

// The light shafts' volume at a pixel's distance (in-scatter, transmittance): none where the eye is in air.
float4 shafts_at(float2 pixel, float distance_) {
    if ((g_enhanced.flags & (kEyeUnder | kShafts)) != (kEyeUnder | kShafts) || g_enhanced.froxel_slices == 0u) {
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }
    const float slice = float(g_enhanced.froxel_slices) * log(max(distance_, g_enhanced.froxel_near) / g_enhanced.froxel_near) /
                        log(g_enhanced.froxel_far / g_enhanced.froxel_near);
    const float3 uvw = float3(pixel / float2(screen_size()), saturate((slice - 0.5f) / float(g_enhanced.froxel_slices)));
    return g_shafts.SampleLevel(g_clamp, uvw, 0.0f);
}

[numthreads(8, 8, 1)]
void water_enhanced(uint3 id : SV_DispatchThreadID) {
    const uint2 size = screen_size();
    if (any(id.xy >= size)) {
        return;
    }
    const float2 pixel = float2(id.xy) + 0.5f;
    const int3 here = int3(id.xy, 0);
    const float scene_d = g_scene_depth.Load(here);
    const float water_d = g_water_depth.Load(here);
    const float3 scene_p = world_of(pixel, scene_d);
    const float3 scene = g_scene.Load(here).rgb;
    const uint2 ids = g_water_id.Load(here);
    const uint body_index = ids.x & 0xFFFFu;
    const bool eye_under = (g_enhanced.flags & kEyeUnder) != 0u;
    // Water in front of the opaque scene (device depth: nearer is greater, reversed-Z) and a body the pak gives.
    const bool water = body_index != kNoBody && body_index < g_enhanced.bodies && water_d > scene_d;
    float3 colour = scene;
    float seen_distance = distance(g_enhanced.eye, scene_p);
    if (!water) {
        // The swash's band above the still waterline of the nearest body under it: the wet sand.
        [loop] for (uint i = 0u; i < min(g_enhanced.bodies, 8u); ++i) {
            const EnhancedBody b = g_bodies[i];
            if (b.fall != 0u) {
                continue;
            }
            const float height = dot(scene_p - b.origin, b.up);
            const float3 r = scene_p - b.origin;
            const float bed = depth_at(g_depth_field, b.depth, float2(dot(r, b.side), dot(r, b.front)));
            // Ground the field knows (inside the body's bounds, kNoBedDepth outside): within the swash's reach of the
            // waterline, above it (the shore) or just under (the band the ripples uncover).
            if (bed < kNoBedDepth && abs(height) < kSwashReach) {
                colour *= wet_bed_factor(swash_wetness(height, kSwashReach));
                break;
            }
        }
    } else {
        const EnhancedBody b = g_bodies[body_index];
        const bool fall = (ids.x & kFallBit) != 0u && b.fall != 0u;
        const float3 p = world_of(pixel, water_d);
        const float3 look = normalize(p - g_enhanced.eye);
        const float distance_ = distance(g_enhanced.eye, p);
        const float footprint = distance_ * 2.0f / float(size.y);
        const float4 gbuffer = g_water_normal.Load(here);
        const float3 mesh_n = decode_octahedral(gbuffer.rg);
        const float3 r = p - b.origin;
        const float bed = depth_at(g_depth_field, b.depth, float2(dot(r, b.side), dot(r, b.front)));
        float curvature = 0.0f;
        float roughness = b.roughness;
        float opacity = 0.0f;
        float3 albedo = kFoamAlbedo;
        float3 n;
        if (fall) {
            // A fall: its normal the ribbon's flow-advected one (the raster wrote it from the atlas: Vlachos two-phase
            // flow), its roughness, white water and albedo by its aeration down the sheet (waterfall_ribbon.hlsl).
            const float2 atlas_uv = float2(ids.y & 0xFFFFu, ids.y >> 16u) / 65535.0f;
            const float3 at = float3(atlas_uv, float(b.fall - 1u));
            const float4 nr = g_fall_normal.SampleLevel(g_clamp, at, 0.0f);
            const float4 ao = g_fall_albedo.SampleLevel(g_clamp, at, 0.0f);
            n = mesh_n;
            roughness = clamp(nr.a, kFallRoughnessLip, kFallRoughnessAerated);
            opacity = clamp(ao.a, 0.0f, kFallOpacityAerated);
            albedo = ao.rgb;
        } else {
            n = surface_normal(b, mesh_n, p, footprint, bed, curvature);
        }
        if (eye_under) {
            n = -n;   // the underside, toward the eye
        }
        const float c = saturate(-dot(look, n));
        // The mirror: the exact dielectric Fresnel, from air (the meniscus at the waterline: its screen distance from
        // the water's depth over the scene behind against its change across a pixel) or from inside (total internal
        // reflection past Snell's window's edge).
        const float through_d = distance(p, scene_p);
        const float edge = waterline_seen(int2(id.xy), through_d);
        const float f = eye_under ? fresnel_dielectric(c, b.ior, 1.0f) : meniscus_fresnel(c, b.ior, fall ? 1.0e4f : edge);
        // The way through: refracted into the water (from inside, out of it), on to the scene behind by the depth
        // buffers' distance, pushed no farther than kRefractReach off the straight view.
        float3 bent;
        const bool passes = refract_dielectric(look, n, eye_under ? b.ior : 1.0f / b.ior, bent);
        const float way = fall ? kFallSheet / max(c, 0.2f) : min(through_d, kRefractReach * 4.0f);
        float2 bent_pixel = pixel;
        if (passes) {
            const float4 s = screen_of(p + bent * min(way, kRefractReach));
            // Taken where the bent point lies on the screen and behind the water there; else the straight view.
            if (s.w > 0.0f && on_screen(s.xy) && g_scene_depth.Load(int3(int2(s.xy), 0)) < water_d) {
                bent_pixel = s.xy;
            }
        }
        const float3 behind_p = world_of(bent_pixel, g_scene_depth.Load(int3(int2(bent_pixel), 0)));
        const float refracted_way = fall ? way : (eye_under ? way : min(distance(p, behind_p), 1.0e5f));
        // Water by the clear water's bounds and its calibrated deep colour (clear_medium, kWaterDeepBody); any other
        // fluid (a swamp's poison, honey, mud) by the pak's medium as it is, its deep colour its own albedo.
        const bool clear_water = b.fluid_class == kFluidWater;
        ClearMedium medium;
        medium.sigma_a = b.sigma_a;
        medium.sigma_s = b.sigma_s;
        if (clear_water) {
            medium = clear_medium(b.sigma_a, b.sigma_s, g_enhanced.clear_way, true);
        }
        const float3 sigma_t = medium.sigma_a + medium.sigma_s;
        const float3 deep_body = clear_water ? kWaterDeepBody : medium.sigma_s / max(sigma_t, 1e-8f);
        const float3 sun_in = g_enhanced.sun_light;
        const float3 diffuse_in = g_enhanced.sky_light + sun_in * saturate(dot(g_enhanced.to_sun, b.up));
        float3 behind = scene_at(bent_pixel);
        if (!eye_under && !fall && bed < kNoBedDepth) {
            behind = bed_with_caustics(behind, behind_p, b.up);
        }
        float3 refract_rgb;
        if (eye_under) {
            // Out through the window: the scene above as it is (the air's way is the fog's, already in it).
            refract_rgb = passes ? behind : float3(0.0f, 0.0f, 0.0f);
        } else {
            float3 sun_down;
            const float3 toward = refract_dielectric(-g_enhanced.to_sun, b.up, 1.0f / b.ior, sun_down) ? -sun_down : float3(0.0f, 0.0f, 0.0f);
            const float3 glow = water_light(medium.sigma_a, medium.sigma_s, b.g, dot(toward, look), sun_in, c, saturate(dot(toward, b.up)),
                                            diffuse_in, deep_body, refracted_way);
            refract_rgb = behind * beer_lambert(sigma_t, refracted_way) + glow;
        }
        // R1: the reflection traced (planar, the march) where it carries 5% of the pixel's expected light at least.
        InterfacePaths paths;
        paths.fresnel = f;
        paths.transmittance = 1.0f;
        const float3 mirror_dir = reflect(look, n);
        const float3 sky_pre = sky_at(mirror_dir, roughness);
        paths.reflect_prefiltered = luminance(sky_pre);
        paths.refract_estimate = luminance(refract_rgb);
        const PathDecision cut = decide_paths(paths);
        const bool trace_mirror = cut.trace_reflection || !cut.trace_refraction;
        float3 mirrored;
        if (eye_under) {
            // From inside the mirror sends the eye's view back down into the water (whole past the critical angle): the
            // scene under water along it by the march, through the water's way to it, else the deep water's own light.
            const float3 deep = water_light(medium.sigma_a, medium.sigma_s, b.g, -dot(g_enhanced.to_sun, mirror_dir), sun_in,
                                            saturate(-dot(mirror_dir, -n)), 1.0f, diffuse_in, deep_body, 1.0e30f);
            bool found = false;
            const float3 marched = trace_mirror ? screen_march(p, mirror_dir, kRefractReach * 4.0f, found) : float3(0.0f, 0.0f, 0.0f);
            mirrored = found ? marched * beer_lambert(sigma_t, kRefractReach) + deep * (1.0f - beer_lambert(sigma_t, kRefractReach)) : deep;
        } else {
            mirrored = reflection(body_index, p, n, mirror_dir, roughness, pixel, trace_mirror);
        }
        // The sun's glint off the surface (GGX at the surface's roughness, the same Fresnel).
        const float3 h = normalize(g_enhanced.to_sun - look);
        const float nh = saturate(dot(n, h));
        const float a2 = max(roughness * roughness, 1e-4f);
        const float d = a2 / (kWaterPi * pow(nh * nh * (a2 - 1.0f) + 1.0f, 2.0f));
        const float nl = saturate(dot(n, g_enhanced.to_sun));
        // GGX's D with the Fresnel at the half vector, its shadowing taken as 1 (a water surface's slopes are small at
        // its own roughness): the sun's radiance D F / (4 n.v) (n.l of the BRDF cancels the irradiance's).
        const float f_h = fresnel_dielectric(saturate(dot(h, g_enhanced.to_sun)), 1.0f, b.ior);
        const float3 glint = eye_under || nl <= 0.0f ? float3(0.0f, 0.0f, 0.0f) : sun_in * (f_h * d / max(4.0f * c, 1e-2f));
        colour = f * mirrored + (1.0f - f) * refract_rgb + glint;
        // Foam: a fall's white water, else the crests' folding and the swash.
        const float foam = fall ? opacity : max(gbuffer.b, shore_foam(max(bed, 0.0f), gbuffer.a, curvature));
        const float3 foam_rgb = albedo / kFoamAlbedo * foam_light(n, g_enhanced.to_sun, sun_in, g_enhanced.sky_light, float3(0.0f, 0.0f, 0.0f));
        colour = lerp(colour, foam_rgb, saturate(foam));
        seen_distance = distance_;
    }
    if (eye_under) {
        const float4 shafts = shafts_at(pixel, seen_distance);
        colour = colour * shafts.a + shafts.rgb;
    }
    g_out[id.xy] = float4(all(isfinite(colour)) ? max(colour, 0.0f) : float3(0.0f, 0.0f, 0.0f), 1.0f);
}
