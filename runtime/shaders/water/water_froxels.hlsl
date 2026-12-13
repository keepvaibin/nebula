// SPDX-License-Identifier: GPL-3.0-only
// The light shafts under water (audit 03 §5.4, §5.5): the sun refracted through the waves and scattered once by the
// water's particles toward the eye (Henyey-Greenstein's forward lobe, g 0.9), in a froxel volume (frustum-aligned
// voxels, exponential in depth) integrated along the eye's rays. The shafts are the caustics' own: each froxel takes
// the focus of the photon path through it (water_caustics_splat.hlsl's resolved cascade, read where that path lands on
// the bed), grown linearly from 1 at the surface to the bed's focus at the bed (the area ratio of a refracted ray bundle
// departs from 1 linearly with its distance from the refracting surface, to first order).
//
//   froxel_inject     one froxel a lane: whether it lies in the water, the sun's light reaching it (Fresnel through the
//                     mean surface, Beer-Lambert along its refracted way down, the caustic focus, the sun's
//                     visibility), scattered toward the eye by the phase function, plus the sky's light scattered many
//                     times (the medium's albedo); blended with last frame's froxel where it reprojects inside the
//                     volume (a jittered sample each frame, the history weighted kHistory).
//   froxel_integrate  one column of froxels a lane, front to back: the energy-conserving integral of the in-scatter
//                     over each slice (S (1 - exp(-sigma_t d)) / sigma_t, Hillaire 2015), and the transmittance to it.
//                     The composite reads (in-scatter, transmittance) at the pixel's depth.
//
// Bindings: b0 the constants; t0 last frame's froxels; t1 the resolved caustics (two cascades); t2 the depth field;
// t3 the sun's visibility in light space (the raster's shadow cascade or the tracer's sun pass, as depth along the sun);
// s0 a linear clamping sampler; u0 this frame's froxels (in-scatter rgb, extinction a); u1 the integrated volume
// (rgb in-scatter to the slice's far face, a its mean transmittance).
#include "water_optics.hlsli"

struct FroxelConstants {
    float4x4 clip_to_world;        // this frame's jittered inverse view-projection
    float4x4 world_to_last_clip;   // last frame's view-projection, for the history
    float3 eye;
    float near_;                   // the volume's near and far, units along the view
    float3 to_sun;                 // toward the sun (unit)
    float far_;
    float3 sun_light;              // the sun's radiance at the surface (the pass's light units)
    uint size;                     // width | height << 16
    float3 sky_light;              // the sky's light at the surface, every way alike (its mean)
    uint slices;
    float3 sigma_a;                // the medium, per unit: the body's from the pak held to the stage's clear way
                                   // (water_optics.hlsli clear_medium; water_pak.h clear_medium fills it)
    float g;
    float3 sigma_s;
    float ior;
    float3 plane_origin;           // the body's surface frame (the mean surface)
    float jitter;                  // this frame's depth jitter in a slice, [0, 1)
    float3 plane_up;
    float history;                 // 0: no history (a cut, the first frame), else its weight
    float3 plane_side;
    uint caustics;                 // 0 none, 1 the fine cascade, 2 both
    float3 plane_front;
    float shadow_texel;            // the visibility map's texel, units; 0: no map (all visible)
    float3 light_origin;           // the caustics' light space (water_caustics_splat.hlsl CausticsConstants)
    float caustics_texel;
    float3 light_right;
    uint caustics_size;
    float3 light_up;
    float coarse_texel;
    float3 coarse_origin;
    float shadow_bias;
    float3 shadow_origin;          // the visibility map's light space: origin, right, up as the caustics' (unit axes)
    uint shadow_size;
    float3 shadow_right;
    float surface_band;            // the waves' height: the shafts fade in over this band under the mean surface
    float3 shadow_up;
    float pad0;
    DepthFieldView depth;
};
ConstantBuffer<FroxelConstants> g_froxels : register(b0);

Texture3D<float4> g_last : register(t0);
Texture2DArray<float4> g_caustics_in : register(t1);
Texture2D<uint> g_depth : register(t2);
Texture2D<float> g_sun_depth : register(t3);
SamplerState g_clamp : register(s0);
WATER_FORMAT(rgba16f) RWTexture3D<float4> g_inject : register(u0);
WATER_FORMAT(rgba16f) RWTexture3D<float4> g_integrated : register(u1);

static const float kFocusMost = 64.0f;   // water_caustics_splat.hlsl focus_limit

uint2 froxel_size() {
    return uint2(g_froxels.size & 0xFFFFu, g_froxels.size >> 16u);
}

// The view distance of a slice coordinate (0 the near face, slices the far face): exponential, as the eye resolves
// depth.
float slice_distance(float slice) {
    return g_froxels.near_ * pow(g_froxels.far_ / g_froxels.near_, slice / float(g_froxels.slices));
}

float distance_slice(float d) {
    return float(g_froxels.slices) * log(max(d, g_froxels.near_) / g_froxels.near_) / log(g_froxels.far_ / g_froxels.near_);
}

// The world point of a froxel coordinate (texel-space x, y; slice-space z).
float3 froxel_world(float3 f) {
    const float2 uv = f.xy / float2(froxel_size());
    const float4 far_point = mul(g_froxels.clip_to_world, float4(uv.x * 2.0f - 1.0f, 1.0f - uv.y * 2.0f, 1.0f, 1.0f));
    const float3 dir = normalize(far_point.xyz / far_point.w - g_froxels.eye);
    return g_froxels.eye + dir * slice_distance(f.z);
}

// The caustic focus of the photon path through a point `depth` units under the mean surface, refracted down along
// `down` (sink: its cosine to the vertical), with `bed` units of water under the surface there. 1 with no caustics.
float caustic_focus(float3 p, float3 down, float sink, float depth, float bed, float3 flat_energy) {
    if (g_froxels.caustics == 0u || bed <= 0.0f || bed >= kDeepDepth) {
        return 1.0f;
    }
    const float3 landing = p + down * (max(bed - depth, 0.0f) / sink);
    float3 focus_rgb = float3(1.0f, 1.0f, 1.0f);
    [unroll] for (uint c = 0u; c < 2u; ++c) {
        if (c >= g_froxels.caustics) {
            break;
        }
        const float3 origin = c == 0u ? g_froxels.light_origin : g_froxels.coarse_origin;
        const float texel = c == 0u ? g_froxels.caustics_texel : g_froxels.coarse_texel;
        const float3 r = landing - origin;
        const float2 at = float2(dot(r, g_froxels.light_right), dot(r, g_froxels.light_up)) / texel;
        const float2 uv = at / float(g_froxels.caustics_size);
        if (all(uv > 0.0f) && all(uv < 1.0f)) {
            // The resolved cascade holds the irradiance on the bed relative to the unrefracted sun with no medium:
            // Fresnel, Beer-Lambert and the focus. The focus alone is that over the flat surface's energy.
            const float3 e = g_caustics_in.SampleLevel(g_clamp, float3(uv, float(c)), 0.0f).rgb;
            focus_rgb = min(e / max(flat_energy, 1e-6f), kFocusMost.xxx);
            break;
        }
    }
    const float focus = luminance(focus_rgb);
    return max(1.0f + (focus - 1.0f) * saturate(depth / bed), 0.0f);
}

// The sun's visibility at a world point: its depth along the sun against the visibility map's (1 with no map).
float sun_visible(float3 p) {
    if (g_froxels.shadow_texel <= 0.0f || g_froxels.shadow_size == 0u) {
        return 1.0f;
    }
    const float3 r = p - g_froxels.shadow_origin;
    const float2 uv = float2(dot(r, g_froxels.shadow_right), dot(r, g_froxels.shadow_up)) / g_froxels.shadow_texel /
                      float(g_froxels.shadow_size);
    if (any(uv <= 0.0f) || any(uv >= 1.0f)) {
        return 1.0f;
    }
    const float along = dot(r, -g_froxels.to_sun);
    const float blocker = g_sun_depth.SampleLevel(g_clamp, uv, 0.0f);
    return along <= blocker + g_froxels.shadow_bias ? 1.0f : 0.0f;
}

[numthreads(8, 8, 1)]
void froxel_inject(uint3 id : SV_DispatchThreadID) {
    const uint2 size = froxel_size();
    if (any(id.xy >= size) || id.z >= g_froxels.slices) {
        return;
    }
    const float3 p = froxel_world(float3(float2(id.xy) + 0.5f, float(id.z) + g_froxels.jitter));
    const float depth = dot(g_froxels.plane_origin - p, g_froxels.plane_up);   // under the mean surface
    const float3 sigma_t = g_froxels.sigma_a + g_froxels.sigma_s;
    float4 froxel = float4(0.0f, 0.0f, 0.0f, 0.0f);   // in air: no medium (the air's own is rt_volume's / the fog's)
    if (depth > 0.0f) {
        const float band = g_froxels.surface_band > 0.0f ? saturate(depth / g_froxels.surface_band) : 1.0f;
        const float3 r = p - g_froxels.plane_origin;
        const float bed = depth_at(g_depth, g_froxels.depth, float2(dot(r, g_froxels.plane_side), dot(r, g_froxels.plane_front)));
        if (bed > 0.0f && depth > bed + g_froxels.surface_band) {
            // Under the bed: inside the ground, no water.
            g_inject[id] = float4(0.0f, 0.0f, 0.0f, 0.0f);
            return;
        }
        float3 in_scatter = float3(0.0f, 0.0f, 0.0f);
        float3 down;
        const float sun_up = dot(g_froxels.to_sun, g_froxels.plane_up);
        if (sun_up > 0.0f && refract_dielectric(-g_froxels.to_sun, g_froxels.plane_up, 1.0f / g_froxels.ior, down)) {
            const float sink = max(-dot(down, g_froxels.plane_up), 1e-3f);
            const float transmit = 1.0f - fresnel_dielectric(sun_up, 1.0f, g_froxels.ior);
            const float3 reach = transmit * beer_lambert(sigma_t, depth / sink);
            const float3 flat_bed = bed > 0.0f && bed < kDeepDepth ? transmit * beer_lambert(sigma_t, bed / sink) : float3(1.0f, 1.0f, 1.0f);
            const float focus = caustic_focus(p, down, sink, depth, bed, flat_bed);
            const float3 surface_point = p - down * (depth / sink);
            const float visible = sun_visible(surface_point);
            // Toward the eye: the angle between the light's way (down) and the way to the eye.
            const float cos_theta = dot(down, normalize(g_froxels.eye - p));
            in_scatter = g_froxels.sun_light * reach * (focus * visible * henyey_greenstein(cos_theta, g_froxels.g)) * g_froxels.sigma_s;
        }
        // The diffuse light (the sky's, the sun's taken in) the water sends back every way: the source that grows a
        // view's light toward kWaterDeepBody of it over its extinction (water_optics.hlsli water_light's,
        // sigma_t deep diffuse a unit), of what reaches this depth from above (Beer-Lambert down a hemisphere's mean
        // slant, twice the vertical).
        const float3 diffuse = g_froxels.sky_light + g_froxels.sun_light * saturate(sun_up);
        in_scatter += sigma_t * kWaterDeepBody * diffuse * beer_lambert(sigma_t, 2.0f * depth);
        froxel = float4(in_scatter * band, luminance(sigma_t) * band);
    }
    // The history: last frame's froxel at this one's world point, where it lies inside last frame's volume.
    if (g_froxels.history > 0.0f) {
        const float4 clip = mul(g_froxels.world_to_last_clip, float4(p, 1.0f));
        if (clip.w > 0.0f) {
            const float2 ndc = clip.xy / clip.w;
            const float2 uv = float2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
            const float w = distance_slice(clip.w) / float(g_froxels.slices);
            if (all(uv > 0.0f) && all(uv < 1.0f) && w > 0.0f && w < 1.0f) {
                const float4 last = g_last.SampleLevel(g_clamp, float3(uv, w), 0.0f);
                if (all(isfinite(last))) {
                    froxel = lerp(froxel, last, g_froxels.history);
                }
            }
        }
    }
    g_inject[id] = froxel;
}

[numthreads(8, 8, 1)]
void froxel_integrate(uint3 id : SV_DispatchThreadID) {
    const uint2 size = froxel_size();
    if (any(id.xy >= size)) {
        return;
    }
    const float3 sigma_t = g_froxels.sigma_a + g_froxels.sigma_s;
    const float sigma_l = max(luminance(sigma_t), 1e-8f);
    float3 scattered = float3(0.0f, 0.0f, 0.0f);
    float3 transmittance = float3(1.0f, 1.0f, 1.0f);
    float d0 = slice_distance(0.0f);
    for (uint z = 0u; z < g_froxels.slices; ++z) {
        const float d1 = slice_distance(float(z + 1u));
        const float4 f = g_inject[uint3(id.xy, z)];
        // The froxel's medium share (its extinction against the water's: 0 in air, 1 in the water, between at the
        // surface band), its extinction each colour by it.
        const float share = saturate(f.a / sigma_l);
        const float3 ext = sigma_t * share;
        const float3 step_t = exp(-ext * (d1 - d0));
        // The in-scatter over the slice, integrated against its own extinction (energy-conserving: a thick slice of a
        // dense medium sends what its front layer does, not its whole depth's).
        const float3 integral = any(ext > 1e-8f) ? f.rgb * (1.0f - step_t) / max(ext, 1e-8f) : f.rgb * (d1 - d0);
        scattered += transmittance * integral;
        transmittance *= step_t;
        g_integrated[uint3(id.xy, z)] = float4(scattered, luminance(transmittance));
        d0 = d1;
    }
}
