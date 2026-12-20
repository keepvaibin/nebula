// SPDX-License-Identifier: GPL-3.0-only
// The reflections over space: an a-trous step (5 by 5 taps `step` pixels apart; run with
// steps 1 and 2). A mirror (roughness under 0.05) stays as it is: it must stay sharp. Otherwise a neighbour counts
// by the same object, the same plane, the reflection lobe (its normal against the pixel's, sharper the smoother the
// surface), a like roughness and a like ray length, so near and far reflections do not mix; and only within the
// lobe's own footprint on the screen (ReBLUR: a constant radius over-blurs): the lobe's half angle (90 m / (1 + m)
// degrees, m the roughness squared) at the ray's length t, as the eye at distance d sees the mirror image (at d + t).
// While the average holds fewer frames than it will (n of `frames`, rt_reflect_time.hlsl), the footprint is wider by
// sqrt(frames / n): the estimate's variance goes as 1 / (n taps) and taps as the radius squared, so the blur stands in
// for the frames not yet held (ReBLUR: the accumulated frame count drives the radius, widest just after a disocclusion).
// The ray's length sets apart near and far mirror images. In a rough lobe the rays meet things at every distance
// (Battlerock's saucers at roughness 0.3: a ray now and then on a small dark rock floating far off, the rest on the
// sky) and each is a sample of the same lobe; so from roughness 0.05 to 0.25 the bound loosens from a tenth of the
// length to the length itself, against the neighbours' mean length, not the pixel's own (ReBLUR's hit distance
// reconstruction: one short ray would shrink the pixel's footprint to itself and keep it a dark speck). Never off: a
// reflection's edge where a near object meets the sky (a pillar mirrored in the floor) stays an edge at any roughness.
// A sky miss's image is at infinity, where the footprint is the lobe's angle alone (hundreds of pixels at roughness
// 0.5): it is held to kMissFootprint pixels (times the widening), so the sky's blur does not carry across a near
// image's edge. The lobe's normal bound is the cosine to the power 0.5 / m (at least 4: 60 degrees apart weigh 0.06).
// A clear coat over a rough body: one signal of two images. The body's rays are the noise, so the body's lobe sets the taps
// (the coat's, sharp, set none, and a varnished stone kept its body's grain); a tap then counts by its light as well, within
// kCoatEdge of the noise left, so the coat's sharp image keeps its edges.
// The noise left is the light's spread about the pixel over the root of the frames it holds (rt_reflect_time.hlsl). Under
// kSettled of the light the pixel keeps its own value and reads no taps; over it a rough lobe always has the taps beside it,
// for rays that end close by (a chin over a collar, a wheel in its arch) made the footprint less than a pixel, and left them
// one ray each. Taps that came to less than kFewTaps samples' worth, (sum w)^2 / sum w^2, are no mean of anything: a young
// pixel takes its surface's plain mean there instead, and one with no such tap stays its own.
// Channels: rgb the radiance seen, a the ray's length (0: no reflection here). Pass constants: g_pass.y the step;
// g_pass.w bit 1: S.normal bound at t13 (the lobe by the shading normal, the plane by the geometric one, each whole;
// without it the guide's packed normal for both); bit 2: n bound at t14.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_lobe.hlsli"

Texture2D<float4> g_in : register(t9);
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_normals : register(t13);  // S.normal: rg the shading normal, ba the geometric one (rt_oct)
Texture2D<float4> g_frames : register(t14);  // this frame's (rt_reflect_time.hlsl): r n, b the light's spread about the pixel
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

// A sky miss's footprint at most, pixels (before the widening): the kernel's reach at step 2 (2 taps of 2, 4 to 5.7).
static const float kMissFootprint = 4.0f;
static const float kCoatEdge = 3.0f;
static const float kSettled = 0.02f;
// The least footprint of a rough lobe whose noise is not settled, pixels: the eight beside it at step 1.
static const float kLeastFootprint = 2.5f;
static const float kFewTaps = 2.5f;
static const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);

// What the taps read, once for a group of 16 x 16 pixels and as far about it as its step's taps go, and only where one of its
// pixels has noise left to filter (s_wanted): a tap of each pixel's own was four images read, up to 24 times a pixel. Every value as
// the image holds it (halves in pairs, the material's byte a float): the direct reads' result bit for bit.
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;
static const int kTileMost = (kGroupSide + 8) * (kGroupSide + 8);  // two taps of two pixels each way
groupshared uint s_wanted;
groupshared uint2 s_value[kTileMost];   // g_in
groupshared uint2 s_guide[kTileMost];   // g_guide
groupshared uint s_normal[kTileMost];   // g_normals' shading normal
groupshared float s_rough[kTileMost];   // g_material's roughness
uint2 halves(float4 v) {
    return uint2(f32tof16(v.x) | f32tof16(v.y) << 16u, f32tof16(v.z) | f32tof16(v.w) << 16u);
}
float4 whole4(uint2 v) {
    return f16tof32(uint4(v.x, v.x >> 16u, v.y, v.y >> 16u));  // (f16tof32 reads the low sixteen bits)
}

[numthreads(kGroupSide, kGroupSide, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_wanted = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const int2 pixel = int2(id.xy);
    const bool inside = id.x < width && id.y < height;
    const bool whole = (g_pass.w & 2u) != 0u;
    const int step_ = int(g_pass.y);
    // The pixel alone: nothing here, a mirror, raw signals (the centre alone), or its noise settled: as it is.
    const float4 centre = g_in.Load(int3(pixel, 0));
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float bright = dot(centre.rgb, kLum);
    bool coated = false;
    float roughness = 0.0f;
    float widen = 1.0f, left = bright;  // left: the noise left in the average
    float held = 1.0f;                  // the frames it holds
    bool wanted = false;
    if (inside) {
        roughness = rt_lobe_blurred(pixel, g_material.Load(int3(pixel, 0)).r, coated);
        wanted = centre.a != 0.0f && guide.a != 0.0f && roughness >= 0.05f && (g_more.z & 2048u) == 0u;
        if (wanted && (g_pass.w & 4u) != 0u) {
            // rt_reflect_time.hlsl's frames at this roughness; an n past them (frames fell with the rate) is held to them.
            const float frames = lerp(8.0f, 32.0f, saturate((roughness - 0.05f) / 0.25f)) * rt_history_scale();
            const float4 behind = g_frames.Load(int3(pixel, 0));
            held = clamp(behind.r, 1.0f, frames);
            widen = sqrt(frames / held);
            left = max(behind.b, 0.0f) / sqrt(held * float(step_));  // the first step's taps have halved it by the second
            wanted = left > kSettled * bright;
        }
        if (wanted) {
            InterlockedOr(s_wanted, 1u);
        } else {
            g_out[id.xy] = rt_finite(centre);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const int margin = 2 * step_, side = kGroupSide + 2 * margin;
    if (s_wanted != 0u) {
        const int2 corner = int2(group.xy) * kGroupSide - margin;
        [loop] for (int e = int(flat); e < side * side; e += kGroupThreads) {
            const int2 at = clamp(corner + int2(e % side, e / side), int2(0, 0), int2(width, height) - 1);
            s_value[e] = halves(g_in.Load(int3(at, 0)));
            s_guide[e] = halves(g_guide.Load(int3(at, 0)));
            const float2 normal_there = g_normals.Load(int3(at, 0)).rg;
            s_normal[e] = f32tof16(normal_there.x) | f32tof16(normal_there.y) << 16u;
            s_rough[e] = g_material.Load(int3(at, 0)).r;
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (!wanted) {
        return;
    }
    const int here = (int(local.y) + margin) * side + int(local.x) + margin;
    static const float kTap[3] = {6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
    const float4 normals = whole ? g_normals.Load(int3(pixel, 0)) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const float3 normal = whole ? rt_unoct(normals.rg) : rt_unpack_normal(guide.a);
    const float3 plane = whole ? rt_unoct(normals.ba) : normal;
    const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
    const float off_plane = 1.5f * abs(g_ray.x) * guide.r + 0.002f * guide.r + 0.25f;
    const float m = roughness * roughness;
    const float lobe = max(0.5f / max(m, 0.001f), 4.0f);
    const float half_angle = 1.5707963f * m / (1.0f + m);
    // The length the footprint is set by: the pixel's own for a near mirror, the mean of its 3 x 3 on the same object for
    // a rough lobe (above).
    const float length_eased = saturate((roughness - 0.05f) / 0.2f);
    float reach = centre.a;
    if (length_eased > 0.0f) {
        float lengths = centre.a, count = 1.0f;
        for (int ny = -1; ny <= 1; ++ny) {
            for (int nx = -1; nx <= 1; ++nx) {
                const int2 at = pixel + int2(nx, ny);
                if ((nx == 0 && ny == 0) || at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
                    continue;
                }
                const int e = here + ny * side + nx;
                const float4 near = whole4(s_guide[e]);
                const float t = f16tof32(s_value[e].y >> 16u);
                if (near.a != 0.0f && t > 0.0f && near.g == guide.g && near.b == guide.b) {
                    lengths += t;
                    count += 1.0f;
                }
            }
        }
        reach = lerp(centre.a, lengths / count, length_eased);
    }
    float footprint = reach * tan(half_angle) / ((guide.r + reach) * abs(g_ray.x)) * widen;  // pixels
    if (centre.a >= kNoOccluder) {
        footprint = min(footprint, kMissFootprint * widen);
    }
    if (step_ == 1) {
        footprint = max(footprint, kLeastFootprint * length_eased);
    }
    // A tap weighs something only nearer than the footprint (`within`): as many of them each way as lie there, none for a
    // lobe narrower than the step, whose pixel stays its own.
    const int taps = int(min(ceil(footprint / float(step_)), 3.0f)) - 1;
    if (!(taps >= 1)) {
        g_out[id.xy] = rt_finite(centre);
        return;
    }
    const float length_room = lerp(0.1f, 1.0f, length_eased);
    const float rough_norm = roughness * roughness * 0.99f + 0.01f;
    float3 sum = centre.rgb * (kTap[0] * kTap[0]);
    float weight = kTap[0] * kTap[0], squares = weight * weight;
    float3 plain = float3(0.0f, 0.0f, 0.0f);  // its surface's taps, by their place alone
    float plain_weight = 0.0f;
    const float like = 1.0f / (kCoatEdge * left + 0.01f);
    [loop] for (int y = -taps; y <= taps; ++y) {
        [loop] for (int x = -taps; x <= taps; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            const int2 at = pixel + int2(x, y) * step_;
            const float within = saturate(1.0f - length(float2(x, y)) * float(step_) / footprint);
            if (at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height) || !(within > 0.0f)) {
                continue;
            }
            const int e = here + (y * side + x) * step_;
            const float4 near = whole4(s_guide[e]);
            const float4 value = whole4(s_value[e]);
            if (near.a == 0.0f || value.a == 0.0f || near.g != guide.g || near.b != guide.b) {
                continue;
            }
            const float3 there = rt_eye_ray(g_ray, float2(at) + 0.5f) * near.r;
            const float apart = abs(dot(plane, there - place));
            const float same = saturate(1.0f - apart / (off_plane * float(step_)));
            const float3 near_normal = whole ? rt_unoct(f16tof32(uint2(s_normal[e], s_normal[e] >> 16u))) : rt_unpack_normal(near.a);
            const float facing = pow(max(dot(normal, near_normal), 0.0f), lobe);
            const float length_like = exp(-abs(value.a - reach) / (length_room * reach + 10.0f));
            const float rough_like = saturate(1.0f - abs(s_rough[e] - roughness) / rough_norm);
            const float near_place = kTap[abs(x)] * kTap[abs(y)] * same * facing * rough_like;
            const float edge = coated ? exp(-abs(dot(value.rgb, kLum) - bright) * like) : 1.0f;
            const float w = near_place * length_like * within * edge;
            sum += value.rgb * w;
            weight += w;
            squares += w * w;
            plain += value.rgb * near_place;
            plain_weight += near_place;
        }
    }
    float3 now = sum / weight;
    const float samples = weight * weight / squares;
    if (samples < kFewTaps && held < 4.0f && plain_weight > 0.0f && !coated) {
        const float3 about = (plain + centre.rgb * (kTap[0] * kTap[0])) / (plain_weight + kTap[0] * kTap[0]);
        now = lerp(now, about, saturate(kFewTaps - samples) * saturate((4.0f - held) / 3.0f) * length_eased);
    }
    g_out[id.xy] = rt_finite(float4(now, centre.a));
}
