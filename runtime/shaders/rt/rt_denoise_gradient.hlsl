// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The unified denoiser's second pass: how the light itself has changed since the frame before, whatever the noise. One sample in each 3 x 3 pixels is traced again as
// the frame before traced it, the same ray by the same random numbers from the same point of the same surface, and what it brings now is held against what it
// brought then: A-SVGF's temporal gradients (Schied, Peters, Dachsbacher, "Gradient Estimation for Real-Time Adaptive Temporal Filtering", HPG 2018). Where nothing
// changes the two are the same number, however few rays the picture has, so a still scene keeps the whole of its memory.
// A sample is a ray and a lamp. The ray goes out into the bounce light's half of the world, or on a surface that mirrors, in every other block, into its lobe; what
// it meets is lit by the sun and the lamps, each asked by a ray, and by the sky's mean, never by the light cache, whose own noise changes from frame to frame. The lamp is one
// of the grid's at the surface, with its shadow ray. A block keeps its sample for kRtProbeFrames on average, moved with the surface and the camera, then takes a
// new one, not all of them in the same frame: a frame's gradient needs one ray that way and not two, and where the camera moves in a still scene there is no gradient,
// for the ray stays where it was in the world.
// Pass constants: g_pass.y 0 the bounce rays are Low's (what they meet is dark); g_pass.z bit 0 the frame before's samples are there, 1 the lamps are on, 2 the bounce
// light, 3 the reflections; g_pass.w the shading frame's first byte in t4; g_pass_value[0..2] this frame's eye space from the frame before's.
#include "rt_shade.hlsli"
#include "rt_mirror.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_history.hlsli"

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<uint4> g_place_before : register(t13);  // a sample's: xyz where its ray leaves, eye space, float bits; w the surface's normal (sample_way)
Texture2D<uint4> g_sample_before : register(t14);
RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_place : register(u0);
RT_FORMAT(rgba32ui) RWTexture2D<uint4> g_sample : register(u1);  // x its way, y its random numbers' seed, z the frames it is still kept, times two, and 1 where it is a mirror's; w what the ray and the lamp brought (halves)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_gradient : register(u2);  // xy the diffuse's: the change, signed, and the light it is a change of; zw the specular's; 0, 0: none known

static const int kBlock = 3;
static const float kRayMost = 60000.0f;  // a half float's

uint sample_way(float3 way) {
    const uint2 o = uint2(saturate(rt_oct(way) * 0.5f + 0.5f) * 65535.0f + 0.5f);
    return o.x | o.y << 16u;
}
float3 sample_way(uint kept) {
    return normalize(rt_unoct(float2(kept & 0xFFFFu, kept >> 16u) / 65535.0f * 2.0f - 1.0f));
}

struct Sample {
    float3 at, normal, way;
    uint seed, left;
    bool mirrors;
};

// What a sample brings now, luminance: x its ray, y its lamp.
float2 brought(Sample p, uint self) {
    float2 light = float2(0.0f, 0.0f);
    [branch] if ((g_pass.z & 2u) != 0u) {
        uint seed = p.seed;
        light.y = rt_lum(rt_grid_light(p.at, p.normal, self, true, seed));
    }
    [branch] if ((g_pass.z & (p.mirrors ? 8u : 4u)) != 0u) {
        uint seed = rt_hash(p.seed), item, triangle_;
        float2 where_;
        float far_;
        const float3 from = rt_start(p.at, p.normal, p.way);
        const uint met = rt_gather(from, p.way, item, triangle_, where_, far_);
        float3 seen = float3(0.0f, 0.0f, 0.0f);
        if (met == kGatherSky) {
            seen = rt_sky_light(p.way);
        } else if (met == 0u) {
            seen = rt_sky_mean();
        } else if (met == 1u || p.mirrors || g_pass.y != 0u) {
            RtHit h;
            rt_hit_read(item, triangle_, where_, far_, from, p.way, 0.05f, h);
            seen = rt_hit_radiance(h, kRtShadeSunRay | kRtShadeSunSolid | kRtShadeLightRay | kRtShadeLighting | (p.mirrors ? kRtShadeLampsShown : 0u), rt_sky_about(h.ns), seed);
        }
        light.x = rt_lum(seen);
    }
    return clamp(rt_finite(light), 0.0f, kRayMost);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height, wide, high;
    g_place.GetDimensions(width, height);
    g_guide.GetDimensions(wide, high);
    if (id.x < width && id.y < height) {
        const int2 middle = min(int2(id.xy) * kBlock + 1, int2(wide, high) - 1);
        const int3 here = int3(middle, 0);
        const float4 guide = g_guide.Load(here), material = g_material.Load(here);
        const uint bits = uint(material.b * 255.0f + 0.5f);
        uint4 place = uint4(0u, 0u, 0u, 0u), sample_ = uint4(0u, 0u, 0u, 0u);
        float4 gradient = float4(0.0f, 0.0f, 0.0f, 0.0f);
        // (The sky and a surface that shows itself take no light.)
        [branch] if (guide.a != 0.0f && (bits & kSurfaceEmissive) == 0u) {
            rt_shade_begin(g_pass.w);
            const float4 motion = g_motion.Load(here);
            const RtSurface s = rt_surface(middle, guide, g_normals.Load(here), motion.w);
            const uint item = g_item_map.Load(here).x;
            const uint self = item == 0u || (g_items.Load(g_at.x + (item - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? s.slot : s.slot | kSelfOnlyOwnBody;
            Sample p = (Sample)0;
            float2 then = float2(0.0f, 0.0f);
            bool kept = false;
            [branch] if ((g_pass.z & 1u) != 0u && motion.z > 0.0f) {
                const int2 stood = int2(floor((float2(middle) + 0.5f + motion.xy) / float(kBlock)));
                [branch] if (all(stood >= 0) && all(stood < int2(width, height))) {
                    const uint4 was = g_place_before.Load(int3(stood, 0)), had = g_sample_before.Load(int3(stood, 0));
                    const float3x4 now_from_before = float3x4(g_pass_value[0], g_pass_value[1], g_pass_value[2]);
                    p.at = mul(now_from_before, float4(asfloat(was.xyz), 1.0f));
                    p.normal = mul((float3x3)now_from_before, sample_way(was.w));
                    p.way = mul((float3x3)now_from_before, sample_way(had.x));
                    p.seed = had.y;
                    p.left = had.z >> 1u;
                    p.mirrors = (had.z & 1u) != 0u;
                    then = float2(f16tof32(had.w & 0xFFFFu), f16tof32(had.w >> 16u));
                    if (rt_surface_moves(middle, guide.r, motion)) {
                        // A body that moves by itself takes its sample along, and turns under it.
                        p.at += rt_eye_ray(g_ray, float2(middle) + 0.5f) * guide.r -
                                mul(now_from_before, float4(rt_eye_ray(g_ray_before, float2(middle) + 0.5f + motion.xy) * motion.z, 1.0f));
                        p.normal = s.smooth_;
                    }
                    int3 shown;
                    // Looked for where its surface is: a ray leaves a face whose normals bend from above its triangle (rt_surface), by more than a pixel or the
                    // depth's room on a wide one, and no sample was ever kept there: Dreadnought's deck held its fire rods' light where they had been.
                    kept = p.left > 1u && rt_is_finite(p.at) && dot(p.normal, p.way) > 0.0f && rt_screen_pixel(g_guide, p.at - s.normal * s.lift, s.slot, p.normal, shown) &&
                           all(abs(shown.xy - middle) <= kBlock);
                }
            }
            if (kept) {
                --p.left;
            } else {
                p.seed = rt_seed(id.xy, g_more.y, 53u);
                uint seed = p.seed;
                const float life = rt_lasts(kRtProbeFrames, rt_history_scale());
                p.left = 2u + uint(rt_unit(rt_hash(seed ^ 0x9E3779B9u)) * 2.0f * life);
                p.at = s.origin;
                p.normal = s.smooth_;
                const uint klass = bits & 15u;
                p.mirrors = ((id.x ^ id.y) & 1u) != 0u && (g_pass.z & 8u) != 0u &&
                            (klass == kRtGlass || klass == kRtWater || (mirror_lit(bits) && material.r <= kTracedRoughHigh));
                const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
                p.way = !p.mirrors            ? rt_cosine(p.normal, rt_sample(id.xy, g_more.y, kSampleIndirect))
                        : material.r < 0.03f ? reflect(look, p.normal)
                                             : rt_ggx_way(p.normal, -look, s.normal, material.r * material.r, rt_sample(id.xy, g_more.y, kSampleReflect));
            }
            const float2 now = brought(p, self);
            if (kept) {
                const float2 change = now - then, most = max(now, then);
                const float2 ray = float2(change.x, most.x), lamp = float2(change.y, most.y);
                // The lamps' highlight goes with their light on the body as far as the lobe is as wide as the body's.
                gradient = p.mirrors ? float4(lamp, ray + lamp * material.r) : float4(ray + lamp, lamp * material.r);
            }
            place = uint4(asuint(p.at), sample_way(p.normal));
            sample_ = uint4(sample_way(p.way), p.seed, p.left << 1u | (p.mirrors ? 1u : 0u), f32tof16(now.x) | f32tof16(now.y) << 16u);
        }
        g_place[id.xy] = place;
        g_sample[id.xy] = sample_;
        g_gradient[id.xy] = rt_finite(gradient);
    }
}
