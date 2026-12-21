// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The lamps' highlights over space: three steps after their average over time (rt_lights_time.hlsl), one, two and four pixels
// apart (g_pass.y), each reading the step before's (rt_walk.h kRtNodes), as the lamps' light is smoothed. Every lit surface has
// them, rough ones no reflection is traced on too, and none was smoothed but by its own frames: a rough floor kept the grain its
// average still had, and one that moved kept most of it. One step was too short: a pixel keeps one lamp a frame, shared with the
// neighbours of the frame before as far as twelve pixels off and kept over frames, so its highlight's grain is one over that
// reach (the Observatory's lamp-lit floors, 12-21: the raw highlight 0.49 alike from frame to frame; the one step's five by five
// left a speckle, the three take it). Each step's noise is over the root of its spacing, as rt_lights_space.hlsl's.
// The noise left is the highlights' spread about the pixel (RtShort) over the root of a quarter of the frames held (the lamps'
// rays are reused from frame to frame: rt_lights_variance.hlsl). Under kSettled of
// the light, or on a face smoother than kSmooth (its highlight is a small sharp picture, and one ray finds it), the pixel keeps its own
// value and reads no tap: most of the screen. A rough body under a sharp coat is smoothed as a rough face, the coat's highlight held by
// its own light (rt_lobe_blurred): taken for a sharp face whole, a lacquer's body kept its grain. Else the twelve taps of the five by
// five within two steps of the pixel on its own surface, two pixels apart while it holds few frames:
// by the plane, the lobe (the normals' turn against the roughness), a like roughness, and a light within kEdge of the noise left
// and a fiftieth of its own (by its luminance or half its colour's distance, the larger), so a highlight's edge stays and a red
// lamp's does not run into a blue one's. kSettled was 0.03: a highlight with a thirtieth of its light still noise was left as it
// was, and a lamp's on a rough stone at night is most of what shows there. Taps that come to less than kFewTaps samples' worth, (sum w)^2 / sum w^2, change nothing but for
// a young pixel, which takes its surface's plain mean of them; with none it stays its own.
// Channels: rgb the highlights in light units, a the frames held over the most (as they came).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_lobe.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"

Texture2D<float4> g_in : register(t9);        // LightsSpecAverage
Texture2D<float2> g_short : register(t10);    // LightsSpecShort: mean, spread
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_normals : register(t13);  // rg the shading normal, ba the geometric one (rt_oct)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

static const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);
static const float kSettled = 0.004f, kSmooth = 0.1f, kEdge = 4.0f, kFewTaps = 2.5f;

// What the taps one pixel apart read, once for a group of 16 x 16 and only where a pixel of it has noise left (s_wanted), packed
// (rt_tile.hlsli: 16 bytes a pixel). Those two apart, a young pixel's, read the images themselves.
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;  // (the walk's dispatch: RtGrid::Tiles)
static const int kTile = kGroupSide + 4;
groupshared uint s_wanted;
groupshared uint s_light[kTile * kTile];  // g_in's light
groupshared uint s_away[kTile * kTile];   // the distance; 1 over it where a surface is
groupshared uint s_slot[kTile * kTile];   // the object's slot
groupshared uint s_face[kTile * kTile];   // the shading normal and the roughness

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_wanted = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const int2 pixel = int2(id.xy);
    const float4 centre = g_in.Load(int3(pixel, 0));
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float2 about = g_short.Load(int3(pixel, 0));
    const float frames = max(centre.a * 32.0f * rt_history_scale(), 1.0f);  // rt_lights_time.hlsl most_frames
    const int level = max(int(g_pass.y), 1);  // 1, 2, 4
    const float left = about.y * rsqrt(max(frames * 0.25f, 1.0f)) * rsqrt(float(level)), bright = dot(centre.rgb, kLum);
    const int step_ = (frames < 6.0f * rt_history_scale() ? 2 : 1) * level;
    float own = 0.0f;  // the body's roughness
    bool wanted = false;
    if (id.x < width && id.y < height) {
        if (guide.a != 0.0f && (g_more.z & 2048u) == 0u && left > kSettled * max(bright, about.x) + 0.0005f) {
            bool coated;
            own = rt_lobe_blurred(pixel, g_material.Load(int3(pixel, 0)).r, coated);
            wanted = own >= kSmooth;
        }
        if (!wanted) {
            g_out[id.xy] = centre;
        } else if (step_ == 1) {
            s_wanted = 1u;  // any writer: the same value
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (s_wanted != 0u) {
        const int2 corner = int2(group.xy) * kGroupSide - 2;
        [loop] for (int e = int(flat); e < kTile * kTile; e += kGroupThreads) {
            const int2 at = clamp(corner + int2(e % kTile, e / kTile), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            s_light[e] = rt_pack_light(g_in.Load(int3(at, 0)).rgb);
            s_away[e] = f32tof16(near.r) | (near.a != 0.0f ? 1u << 16u : 0u);
            s_slot[e] = rt_halves(near.g, near.b);
            s_face[e] = rt_pack_face(g_normals.Load(int3(at, 0)).rg, g_material.Load(int3(at, 0)).r);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (!wanted) {
        return;
    }
    static const float kTap[3] = {6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
    const int here = (int(local.y) + 2) * kTile + int(local.x) + 2;
    const uint slot = rt_halves(guide.g, guide.b);
    const float4 normals = g_normals.Load(int3(pixel, 0));
    const float3 normal = rt_unoct(normals.rg), plane = rt_unoct(normals.ba);
    const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
    const float off_plane = (1.5f * abs(g_ray.x) * guide.r + 0.002f * guide.r + 0.25f) * float(step_);
    const float lobe = max(0.5f / (own * own), 4.0f), like = 1.0f / (kEdge * left + 0.02f * bright + 0.003f);
    const float kOwn = kTap[0] * kTap[0];
    float3 sum = centre.rgb * kOwn, plain = sum;
    float weight = kOwn, squares = kOwn * kOwn, plain_weight = kOwn;
    [loop] for (int y = -2; y <= 2; ++y) {
        [loop] for (int x = -2; x <= 2; ++x) {
            const int2 at = pixel + int2(x, y) * step_;
            if ((x == 0 && y == 0) || at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
                continue;
            }
            const int e = here + y * kTile + x;
            uint there_slot, far_;
            [branch] if (step_ == 1) {
                there_slot = s_slot[e];
                far_ = s_away[e];
            } else {
                const float4 near = g_guide.Load(int3(at, 0));
                there_slot = rt_halves(near.g, near.b);
                far_ = f32tof16(near.r) | (near.a != 0.0f ? 1u << 16u : 0u);
            }
            if (far_ >> 16u == 0u || there_slot != slot) {
                continue;
            }
            float3 faces, value;
            float rough;
            [branch] if (step_ == 1) {
                faces = rt_face_of(s_face[e]);
                rough = rt_share_of(s_face[e]);
                value = rt_light_of(s_light[e]);
            } else {
                faces = rt_unoct(g_normals.Load(int3(at, 0)).rg);
                rough = g_material.Load(int3(at, 0)).r;
                value = g_in.Load(int3(at, 0)).rgb;
            }
            const float3 there = rt_eye_ray(g_ray, float2(at) + 0.5f) * f16tof32(far_ & 0xFFFFu);
            const float place_weight = kTap[abs(x)] * kTap[abs(y)] * saturate(1.0f - abs(dot(plane, there - place)) / off_plane) *
                                       pow(saturate(dot(normal, faces)), lobe) * saturate(1.0f - 8.0f * abs(rough - own));
            if (!(place_weight > 0.0f)) {
                continue;
            }
            const float w = place_weight * exp(-max(abs(dot(value, kLum) - bright), 0.5f * length(value - centre.rgb)) * like);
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
