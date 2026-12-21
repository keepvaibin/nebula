// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The reflections over space: an a-trous step (the twelve taps of the 5 by 5 within two steps of the pixel, `step` pixels apart; its
// outer corners are under a twentieth of the kernel; run with steps 1 and 2). A mirror (roughness under 0.05) stays as it is: it must stay sharp. Otherwise a neighbour counts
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
// The noise left is the light's spread about the pixel over the root of a quarter of the frames it holds (rt_reflect_time.hlsl):
// a mirror's rays are reused and its history follows the image as it slides, so the frames are not that many draws apart; at each
// step alike, for the first step's taps were few on a rough lobe's edge and the second, told half the noise, read none (Beach Bowl's
// wet sand and Buoy Base's hull shimmered as the eye moved). Under kSettled of the light the pixel keeps its own value and reads no
// taps; over it a rough lobe always has the taps beside it,
// for rays that end close by (a chin over a collar, a wheel in its arch) made the footprint less than a pixel, and left them
// one ray each. Taps that came to less than kFewTaps samples' worth, (sum w)^2 / sum w^2, are no mean of anything: a young
// pixel takes its surface's plain mean there instead, and one with no such tap stays its own.
// Channels: rgb the radiance seen, a the length the footprint goes by (0: no reflection here): the ray's as it comes in, and from the
// first step on the neighbours' mean (above), so the second reads it and does not make it again: below 0 where the pixel's own ray
// met nothing, which the mean of it and eight near hits no longer says. The last step's is above 0. Pass constants: g_pass.y the step.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_lobe.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_tile.hlsli"

Texture2D<float4> g_in : register(t9);
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_normals : register(t13);  // S.normal: rg the shading normal, ba the geometric one (rt_oct)
Texture2D<float4> g_frames : register(t14);  // this frame's (rt_reflect_time.hlsl): r n, b the light's spread about the pixel, a the sharpest lobe's roughness
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

// A sky miss's footprint at most, pixels (before the widening): the kernel's reach at step 2 (2 taps of 2, 4 to 5.7).
static const float kMissFootprint = 4.0f;
static const float kCoatEdge = 3.0f;
static const float kSettled = 0.004f;
// The least footprint of a rough lobe whose noise is not settled, pixels: the eight beside it at step 1.
static const float kLeastFootprint = 2.5f;
static const float kFewTaps = 2.5f;
static const float kNoisyShare = 0.1f;  // the noise left, of the light, from which an old pixel with few taps takes its plain mean
static const float3 kLum = float3(0.2126f, 0.7152f, 0.0722f);

// What the taps read, once for a group of 16 x 16 pixels and as far about it as its widest taps go (s_most: none where no pixel of it
// has noise left to filter, one step's reach where no lobe is wider), packed (rt_tile.hlsli: 16 bytes a pixel).
static const int kGroupSide = 16, kGroupThreads = kGroupSide * kGroupSide;
static const int kTileMost = (kGroupSide + 8) * (kGroupSide + 8);  // two taps of two pixels each way
groupshared uint s_most;                // the most taps each way of a pixel of the group
groupshared uint s_light[kTileMost];    // g_in's light
groupshared uint s_away[kTileMost];     // its length (0: no surface or no reflection there), the distance
groupshared uint s_slot[kTileMost];     // the object's slot
groupshared uint s_face[kTileMost];     // the shading normal and the roughness

// A rough lobe's footprint, pixels, at the length `reach` from a surface `away` from the eye. `miss`: the pixel's own ray met nothing.
float footprint_of(float reach, float away, float half_angle, float widen, bool miss) {
    const float wide = reach * tan(half_angle) / ((away + reach) * abs(g_ray.x)) * widen;
    return miss ? min(wide, kMissFootprint * widen) : wide;
}
// A tap weighs something only nearer than the footprint (`within`): as many of them each way as lie there, none for a
// lobe narrower than the step, whose pixel stays its own.
int taps_of(float footprint, int step_) {
    return int(min(ceil(footprint / float(step_)), 3.0f)) - 1;
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint3 local : SV_GroupThreadID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_most = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const int2 pixel = int2(id.xy);
    const int step_ = int(g_pass.y);
    // The pixel alone: nothing here, a mirror, raw signals (the centre alone), or its noise settled: as it is.
    const float4 centre = g_in.Load(int3(pixel, 0));
    const float4 guide = g_guide.Load(int3(pixel, 0));
    const float bright = dot(centre.rgb, kLum);
    const bool missed = centre.a < 0.0f || centre.a >= kNoOccluder;  // its own ray met nothing
    const float own_length = abs(centre.a);
    bool coated = false;
    float roughness = 0.0f;
    float widen = 1.0f, left = bright;  // left: the noise left in the average
    float held = 1.0f;                  // the frames it holds
    float half_angle = 0.0f, length_eased = 0.0f, footprint = 0.0f;
    bool wanted = false;
    if (id.x < width && id.y < height) {
        // The frames, and the sharpest lobe they were counted by, are rt_reflect_time.hlsl's: by the body's own roughness here a coated
        // body's few frames read as a history half grown for ever, and its blur stayed twice as wide as its noise.
        const float4 behind = g_frames.Load(int3(pixel, 0));
        roughness = rt_lobe_blurred_by(g_material.Load(int3(pixel, 0)).r, behind.a, coated);
        wanted = centre.a != 0.0f && guide.a != 0.0f && roughness >= 0.05f && (g_more.z & 2048u) == 0u;
        if (wanted) {
            // rt_reflect_time.hlsl's frames at this roughness; an n past them (frames fell with the rate) is held to them.
            const float frames = lerp(8.0f, 32.0f, saturate((behind.a - 0.05f) / 0.25f)) * rt_history_scale();
            held = clamp(behind.r, 1.0f, frames);
            widen = sqrt(frames / held);
            left = max(behind.b, 0.0f) * rsqrt(max(held * 0.25f, 1.0f));  // (above)
            wanted = left > kSettled * bright;
        }
        uint most = 2u;
        if (wanted) {
            const float m = roughness * roughness;
            half_angle = 1.5707963f * m / (1.0f + m);
            length_eased = saturate((roughness - 0.05f) / 0.2f);
            if (step_ != 1) {  // the length is the first step's: its reach is known before anything is read
                // The least footprint as at the first step: without it a rough lobe whose rays end close by (a wall, a corner) read
                // no tap at the second and kept the first's few.
                footprint = max(footprint_of(own_length, guide.r, half_angle, widen, missed), kLeastFootprint * length_eased);
                const int reached = taps_of(footprint, step_);
                wanted = reached >= 1;
                most = uint(max(reached, 0));
            }
        }
        if (wanted) {
            InterlockedMax(s_most, most);
        } else {
            g_out[id.xy] = rt_finite(float4(centre.rgb, step_ == 1 ? centre.a : own_length));
        }
    }
    GroupMemoryBarrierWithGroupSync();
    const int margin = int(s_most) * step_, side = kGroupSide + 2 * margin;
    if (s_most != 0u) {
        const int2 corner = int2(group.xy) * kGroupSide - margin;
        [loop] for (int e = int(flat); e < side * side; e += kGroupThreads) {
            const int2 at = clamp(corner + int2(e % side, e / side), int2(0, 0), int2(width, height) - 1);
            const float4 value = g_in.Load(int3(at, 0));
            const float4 near = g_guide.Load(int3(at, 0));
            s_light[e] = rt_pack_light(value.rgb);
            s_away[e] = rt_halves(near.a != 0.0f ? abs(value.a) : 0.0f, near.r);
            s_slot[e] = rt_halves(near.g, near.b);
            s_face[e] = rt_pack_face(g_normals.Load(int3(at, 0)).rg, g_material.Load(int3(at, 0)).r);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (!wanted) {
        return;
    }
    const int here = (int(local.y) + margin) * side + int(local.x) + margin;
    static const float kTap[3] = {6.0f / 16.0f, 4.0f / 16.0f, 1.0f / 16.0f};
    const float4 normals = g_normals.Load(int3(pixel, 0));
    const float3 normal = rt_unoct(normals.rg), plane = rt_unoct(normals.ba);
    const uint slot = rt_halves(guide.g, guide.b);
    const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r;
    const float off_plane = 1.5f * abs(g_ray.x) * guide.r + 0.002f * guide.r + 0.25f;
    const float lobe = max(0.5f / max(roughness * roughness, 0.001f), 4.0f);
    // The length the footprint is set by: the pixel's own for a near mirror, the mean of its 3 x 3 on the same object for
    // a rough lobe (above); the second step has it from the first.
    float reach = own_length;
    if (step_ == 1) {
        [branch] if (length_eased > 0.0f) {
            float lengths = own_length, count = 1.0f;
            for (int ny = -1; ny <= 1; ++ny) {
                for (int nx = -1; nx <= 1; ++nx) {
                    const int2 at = pixel + int2(nx, ny);
                    if ((nx == 0 && ny == 0) || at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
                        continue;
                    }
                    const int e = here + ny * side + nx;
                    const float t = f16tof32(s_away[e]);
                    if (t > 0.0f && s_slot[e] == slot) {
                        lengths += t;
                        count += 1.0f;
                    }
                }
            }
            reach = lerp(own_length, lengths / count, length_eased);
        }
        footprint = max(footprint_of(reach, guide.r, half_angle, widen, missed), kLeastFootprint * length_eased);
    }
    const int taps = taps_of(footprint, step_);
    const float handed = step_ == 1 && missed ? -reach : reach;  // (the header's channel a)
    if (!(taps >= 1)) {
        g_out[id.xy] = rt_finite(float4(centre.rgb, handed));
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
            const float2 away = rt_whole2(s_away[e]);  // its length, its distance
            if (away.x == 0.0f || s_slot[e] != slot) {
                continue;
            }
            const float3 value = rt_light_of(s_light[e]);
            const float3 there = rt_eye_ray(g_ray, float2(at) + 0.5f) * away.y;
            const float apart = abs(dot(plane, there - place));
            const float same = saturate(1.0f - apart / (off_plane * float(step_)));
            const float facing = pow(max(dot(normal, rt_face_of(s_face[e])), 0.0f), lobe);
            const float length_like = exp(-abs(away.x - reach) / (length_room * reach + 10.0f));
            const float rough_like = saturate(1.0f - abs(rt_share_of(s_face[e]) - roughness) / rough_norm);
            const float near_place = kTap[abs(x)] * kTap[abs(y)] * same * facing * rough_like;
            const float edge = coated ? exp(-abs(dot(value, kLum) - bright) * like) : 1.0f;
            const float w = near_place * length_like * within * edge;
            sum += value * w;
            weight += w;
            squares += w * w;
            plain += value * near_place;
            plain_weight += near_place;
        }
    }
    float3 now = sum / weight;
    const float samples = weight * weight / squares;
    // A young pixel with few taps takes its surface's plain mean; an old one too while its noise left is a large share of its light
    // (kNoisyShare): on curved polished metal the facing and length tests leave few taps for good, and its speckle stayed once it
    // held four frames. A mirror (under roughness 0.05) is never here; the plain mean is of its own surface's taps (the same plane,
    // facing and roughness).
    if (samples < kFewTaps && plain_weight > 0.0f && !coated) {
        const float3 about = (plain + centre.rgb * (kTap[0] * kTap[0])) / (plain_weight + kTap[0] * kTap[0]);
        const float unsettled = max(saturate((4.0f - held) / 3.0f), saturate(left / (kNoisyShare * bright + 1e-4f) - 1.0f));
        now = lerp(now, about, saturate(kFewTaps - samples) * unsettled * length_eased);
    }
    g_out[id.xy] = rt_finite(float4(now, handed));
}
