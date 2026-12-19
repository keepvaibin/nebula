// SPDX-License-Identifier: GPL-3.0-only
// The lamps' highlights over space: one step after their average over time (rt_lights_time.hlsl). Every lit surface has them,
// rough ones no reflection is traced on too, and none was smoothed but by its own frames: a rough floor kept the grain its
// average still had, and one that moved kept most of it.
// The noise left is the highlights' spread about the pixel (RtShort) over the root of the frames held. Under kSettled of
// the light, or on a face smoother than kSmooth (its highlight is a small sharp picture, and one ray finds it), the pixel keeps its own
// value and reads no tap: most of the screen. Else five by five of its own surface, two pixels apart while it holds few frames:
// by the plane, the lobe (the normals' turn against the roughness), a like roughness, and a light within kEdge of the noise left,
// so a highlight's edge stays. Taps that come to less than kFewTaps samples' worth, (sum w)^2 / sum w^2, change nothing but for
// a young pixel, which takes its surface's plain mean of them; with none it stays its own.
// Channels: rgb the highlights in light units, a the frames held over the most (as they came).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_lobe.hlsli"
#include "rt_same_surface.hlsli"

Texture2D<float4> g_in : register(t9);        // LightsSpecAverage
Texture2D<float2> g_short : register(t10);    // LightsSpecShort: mean, spread
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_normals : register(t13);  // rg the shading normal, ba the geometric one (rt_oct)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

static const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
static const float kSettled = 0.03f, kSmooth = 0.1f, kEdge = 3.0f, kFewTaps = 2.5f;

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 centre = g_in.Load(int3(pixel, 0));
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float2 about = g_short.Load(int3(pixel, 0));
    const float frames = max(centre.a * 32.0f * rt_history_scale(), 1.0f);  // rt_lights_time.hlsl most_frames
    const float left = about.y / sqrt(frames), bright = dot(centre.rgb, kLum);
    if (guide.a == 0.0f || (g_more.z & 2048u) != 0u || !(left > kSettled * max(bright, about.x) + 0.0005f)) {
        g_out[id.xy] = centre;
        return;
    }
    const float own = g_material.Load(int3(pixel, 0)).r, roughness = rt_lobe_rough(pixel, own);
    if (roughness < kSmooth) {
        g_out[id.xy] = centre;
        return;
    }
    static const float kTap[3] = {6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
    const int step_ = frames < 6.0f * rt_history_scale() ? 2 : 1;
    const float4 normals = g_normals.Load(int3(pixel, 0));
    const float3 normal = rt_unoct(normals.rg), plane = rt_unoct(normals.ba);
    const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
    const float off_plane = (1.5f * abs(g_ray.x) * guide.r + 0.002f * guide.r + 0.25f) * float(step_);
    const float lobe = max(0.5f / (roughness * roughness), 4.0f), like = 1.0f / (kEdge * left + 0.002f);
    const float kOwn = kTap[0] * kTap[0];
    float3 sum = centre.rgb * kOwn, plain = sum;
    float weight = kOwn, squares = kOwn * kOwn, plain_weight = kOwn;
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            const int2 at = pixel + int2(x, y) * step_;
            if ((x == 0 && y == 0) || at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
                continue;
            }
            const float4 near = g_guide.Load(int3(at, 0));
            if (near.a == 0.0f || near.g != guide.g || near.b != guide.b) {
                continue;
            }
            const float facing = dot(normal, rt_unoct(g_normals.Load(int3(at, 0)).rg));
            const float3 there = rt_eye_ray(g_ray, float2(at) + 0.5f) * near.r;
            const float place_weight = kTap[abs(x)] * kTap[abs(y)] * saturate(1.0f - abs(dot(plane, there - place)) / off_plane) *
                                       pow(saturate(facing), lobe) * saturate(1.0f - 8.0f * abs(g_material.Load(int3(at, 0)).r - own));
            if (!(place_weight > 0.0f)) {
                continue;
            }
            const float3 value = g_in.Load(int3(at, 0)).rgb;
            const float w = place_weight * exp(-abs(dot(value, kLum) - bright) * like);
            sum += value * w;
            weight += w;
            squares += w * w;
            plain += value * place_weight;
            plain_weight += place_weight;
        }
    }
    const float young = saturate((4.0f * rt_history_scale() - frames) / (3.0f * rt_history_scale()));
    const float few = saturate(kFewTaps - weight * weight / squares);
    g_out[id.xy] = rt_finite(float4(lerp(sum / weight, plain / plain_weight, young * few), centre.a));
}
