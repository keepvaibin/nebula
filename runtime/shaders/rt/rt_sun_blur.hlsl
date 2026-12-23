// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The sun filter's blur, run twice (g_pass.y 0, then 1: the disc turned a quarter and half as wide): V
// spread over a disc half as wide as the penumbra really is at the pixel. Each ray already goes to a point of the
// sun's disc (rt_sun.hlsl), so V's mean is the penumbra itself and the blur is there to take the noise out, not to
// make the edge: a disc as wide as the penumbra laid it twice, and an airborne Mario's thin shadow on Beach Bowl's
// grass came out at 78-80 where the path tracer's core is 66-67, a soft blob where the path tracer shows his head and
// arm (its broad shadows equal, RTQA-039; half the disc: 77, head and arm back). The sun's disc seen from the
// surface is 2 * tan(its half angle) wide a unit of way, so a shadow whose caster stands d away has a penumbra
// w = 2 * g_sun.w * d wide: sharp where the caster touches the ground, wide under a high branch (the method of
// NVIDIA's SIGMA, from its public descriptions). Eight taps on a Poisson disc laid in the surface's own plane (so it
// does not run off an edge at a grazing look), turned a pixel by the blue noise; a tap counts if it is the same
// object, within the penumbra's width of the pixel's plane, by how nearly it faces its way: round a glove or a cap the taps fall off
// smoothly to none at kTurnedFacing. By a single limit a character's curve had taps on some pixels and none on the next, and its own
// shadow there stayed each pixel's own few rays: a stipple that crawled as it moved. A pixel with few frames behind it takes a
// wider disc, up to twice, by the noise they leave (one over the root of their number, against eight frames). No disc is
// under a pixel wide, or every tap falls back on the pixel itself: the second run's, half the first's, did at every
// contact, and left its noise whole (a walking Koopa's feet). Outside the penumbra tiles V is copied through.
#include "rt_bindings.hlsli"
#include "rt_sample.hlsli"
#include "rt_same_surface.hlsli"
#include "rt_history.hlsli"

Texture2D<float4> g_in : register(t9);         // rgb V, a its age (rt_history.hlsli rt_age_with)
Texture2D<float> g_distance : register(t10);   // the occluder's distance, averaged (0: none)
Texture2D<float4> g_guide : register(t11);
Texture2D<float4> g_normals : register(t12);   // S.normal: rg the smooth normal (rt_oct)
Texture2D<float4> g_material : register(t13);  // b the flags (rt_common.hlsli kSurfaceTwoSided)
Texture2D<float> g_tiles : register(t14);
ByteAddressBuffer g_items : register(t1);
Texture2D<uint2> g_item_map : register(t6);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);

static const float2 kDisc[8] = {float2(-0.613f, 0.617f), float2(0.170f, -0.040f), float2(-0.299f, -0.792f), float2(0.645f, 0.493f),
                                float2(-0.651f, -0.111f), float2(0.418f, -0.766f), float2(0.034f, 0.915f), float2(0.873f, -0.137f)};

static const int kGroupSide = 16;  // a group is one tile of rt_sun_tiles.hlsl's (the walk's dispatch: RtGrid::Tiles)
groupshared uint s_penumbra;
// A disc of this many pixels at most is a hard shadow's: a tap counts by how near its V is to the pixel's, none from kHardStep apart
// once the history holds five frames; a young one's V is one toss or two, lit or not, and its neighbours stand a whole step from it
// as often as not: from a frame's history the bound is 1 (every tap), narrowing to kHardStep over four frames (a Koopa's shadow
// where it had just moved was each pixel's own toss, a speckle along its edge).
static const float kHardRadius = 2.0f, kHardStep = 0.25f;
static const float kTurnedFacing = 0.7f;  // 45 degrees

// Whether a tile or one beside it has a penumbra.
bool in_penumbra(int2 tile) {
    uint across, down;
    g_tiles.GetDimensions(across, down);
    float most = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const int2 at = clamp(tile + int2(x, y), int2(0, 0), int2(across, down) - 1);
            most = max(most, g_tiles.Load(int3(at, 0)));
        }
    }
    return most > 0.75f;
}

float3 unoct(float2 o) {
    float3 n = float3(o, 1.0f - abs(o.x) - abs(o.y));
    const float t = saturate(-n.z);
    n.xy += float2(n.x >= 0.0f ? -t : t, n.y >= 0.0f ? -t : t);
    return normalize(n);
}

// Whether the surface takes the sun from its far side too, as rt_sun.hlsl sun_ask has it: a sheet drawn from both sides, a crown of
// leaves or a cloud (item word 14 bits 26-31).
static const uint kTwoSided = 128u;
bool lit_through(int2 px) {
    if ((uint(g_material.Load(int3(px, 0)).b * 255.0f + 0.5f) & kTwoSided) != 0u) {
        return true;
    }
    const uint item = g_item_map.Load(int3(px, 0)).x;
    return item != 0u && g_items.Load(g_at.x + (item - 1u) * kItemBytes + 56u) >> 26u != 0u;
}

// The pixel a point of eye space falls on (rt_eye_ray undone).
float2 pixel_of(float3 q) {
    const float2 slope = q.xy / max(-q.z, 1e-4f);
    return float2((slope.x - g_ray.y) / g_ray.x, (slope.y - g_ray.w) / g_ray.z);
}

[numthreads(16, 16, 1)]
void main(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (flat == 0u) {
        s_penumbra = (g_more.z & 2048u) == 0u && in_penumbra(int2(group.xy)) ? 1u : 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 centre = g_in.Load(int3(pixel, 0));
    const float4 guide = g_guide.Load(int3(pixel, 0));
    if (guide.a == 0.0f || centre.a == 0.0f || s_penumbra == 0u) {  // raw signals: copied through
        g_out[id.xy] = rt_finite(centre);
        return;
    }
    const float away = guide.r;
    const float pixel_wide = abs(g_ray.x) * away;  // a pixel's width at the surface
    const float3 n = unoct(g_normals.Load(int3(pixel, 0)).rg);
    // The penumbra on the surface: 2 tan(d) x the caster's distance, over how squarely the sun meets the surface (B4). None where the
    // face is turned from the sun (skin takes light past the turn): what shades it there is its own curve, and a disc widened five
    // times by the grazing sun carried the lit side's V round into it. A sheet lit from behind has its penumbra as from before.
    float nl_sun = dot(n, rt_sun_about(n));
    [branch] if (nl_sun < 0.0f && lit_through(pixel)) {
        nl_sun = -nl_sun;
    }
    const float penumbra = nl_sun > 0.0f ? 2.0f * g_sun.w * g_distance.Load(int3(pixel, 0)) / max(nl_sun, 0.35f) : 0.0f;
    float radius = clamp(penumbra / (4.0f * pixel_wide), 1.0f, 24.0f);
    const float frames = rt_age_of(centre.a) * rt_lasts(kRtSunFrames, rt_history_scale());
    radius *= clamp(sqrt(8.0f / max(frames, 1.0f)), 1.0f, 2.0f);
    const bool second = g_pass.y != 0u, hard = radius <= kHardRadius;
    const float settled = saturate((frames - 1.0f) / 4.0f);
    const float step_limit = lerp(1.0f, kHardStep, settled);
    if (second) {
        radius = max(radius * 0.5f, 1.0f);
    }
    // The disc in the surface's plane, turned by the noise (a quarter more on the second run).
    const float3 side = normalize(abs(n.y) < 0.9f ? cross(n, float3(0.0f, 1.0f, 0.0f)) : cross(n, float3(1.0f, 0.0f, 0.0f)));
    const float3 up = cross(n, side);
    const float turn = 6.2831853f * rt_sample(id.xy, g_more.y, kSampleBlur).x + (second ? 1.5707963f : 0.0f);
    const float2 cs = float2(cos(turn), sin(turn));
    const float3 place = rt_eye_ray(g_ray, float2(pixel) + 0.5f) * away;
    const float3 normal = rt_unpack_normal(guide.a);
    const float off_plane = 0.5f * penumbra + (1.5f + 0.25f * radius) * pixel_wide + 0.002f * away + 0.25f;
    float3 sum = centre.rgb;
    float weight = 1.0f;
    for (uint k = 0u; k < 8u; ++k) {
        const float2 d = float2(kDisc[k].x * cs.x - kDisc[k].y * cs.y, kDisc[k].x * cs.y + kDisc[k].y * cs.x);
        const float3 q = place + (side * d.x + up * d.y) * (radius * pixel_wide);
        const int2 at = int2(floor(pixel_of(q)));
        if (at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height) || all(at == pixel)) {
            continue;  // (the pixel itself counts once)
        }
        const float4 near = g_guide.Load(int3(at, 0));
        if (near.a == 0.0f || near.g != guide.g || near.b != guide.b) {
            continue;
        }
        const float3 there = rt_eye_ray(g_ray, float2(at) + 0.5f) * near.r;
        const float facing = saturate((dot(normal, rt_unpack_normal(near.a)) - kTurnedFacing) / (kRtSameFacing - kTurnedFacing));
        if (abs(dot(normal, there - place)) > off_plane || facing <= 0.0f) {
            continue;
        }
        const float4 theirs = g_in.Load(int3(at, 0));
        if (theirs.a == 0.0f) {
            continue;  // turned from the sun (rt_sun_time.hlsl): no sample of V
        }
        // Across a hard shadow's edge no light is spread: a fiftieth of the lit side's on skin in full shade shows (pbr_scattered_shadow).
        const float3 off = abs(theirs.rgb - centre.rgb);
        const float apart = max(off.r, max(off.g, off.b));  // in any colour: a tinted shade's edge is one
        const float w = facing * exp(-2.0f * dot(kDisc[k], kDisc[k])) * (hard ? saturate(1.0f - apart / step_limit) : 1.0f);
        sum += theirs.rgb * w;
        weight += w;
    }
    g_out[id.xy] = rt_finite(float4(sum / weight, centre.a));
}
