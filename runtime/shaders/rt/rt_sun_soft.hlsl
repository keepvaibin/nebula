// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's sun visibility as it is shown (rt_transmit.hlsl, rt_clear.hlsl): the sun pass's second layer is its raw ray a pixel
// (rt_sun.hlsl), which over water and falls drew a salt-and-pepper of lit and shadowed pixels across every penumbra. Averaged over the
// penumbra's own width on the screen as rt_common.hlsli rt_sun_soft does it (the reference's still), in two steps, along the rows and then
// down the columns: 7 taps each where that takes 49, once for both passes that show it.
// Pass constants: g_pass.y the step, 1 along the rows, 2 down the columns.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_clear_tiles.hlsli"

Texture2D<uint2> g_item_map : register(t6);
Texture2D<float4> g_in : register(t9);     // step 1 the sun's V as traced (a the caster's distance); step 2 step 1's
Texture2D<float4> g_guide : register(t10);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);  // rgb V, a the nearest caster's distance about it (kNoOccluder: none)

static const int kTaps = 3;                   // -3 to 3
static const int kSeek = 2, kSeekStep = 4;    // the caster sought on taps 4 pixels apart
static const float kDepth = 0.02f;            // the share of the eye distance a tap may differ by

[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint3 within : SV_GroupThreadID) {
    const uint3 id = clear_tile_thread(kTilesAny, group.xy, within.xy, false);
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 p = int2(id.xy), last = int2(width, height) - 1;
    const float4 centre = g_in.Load(int3(p, 0));
    const uint item = g_item_map.Load(int3(p, 0)).x;
    const float away = item != 0u ? g_guide.Load(int3(p, 0)).r : 0.0f;
    if (!(away > 0.0f)) {
        g_out[id.xy] = float4(centre.rgb, kNoOccluder);
        return;
    }
    const bool rows = g_pass.y == 1u;
    const int2 way = rows ? int2(1, 0) : int2(0, 1);
    // The nearest caster about it: along this step's way for the next step (the two find the square's), across it too for this step's width.
    float caster = centre.a < kNoOccluder * 0.5f ? centre.a : kNoOccluder, across = caster;
    [loop] for (int k = -kSeek; k <= kSeek; ++k) {
        if (k == 0) {
            continue;
        }
        const int2 q = clamp(p + way * (k * kSeekStep), int2(0, 0), last);
        const float a = g_in.Load(int3(q, 0)).a;
        if (a < caster && g_item_map.Load(int3(q, 0)).x == item) {
            caster = a;
        }
        if (rows) {
            const int2 r = clamp(p + way.yx * (k * kSeekStep), int2(0, 0), last);
            const float b = g_in.Load(int3(r, 0)).a;
            if (b < across && g_item_map.Load(int3(r, 0)).x == item) {
                across = b;
            }
        }
    }
    const float nearest = min(caster, across);
    if (!(nearest < kNoOccluder * 0.5f)) {
        g_out[id.xy] = float4(centre.rgb, kNoOccluder);  // no edge near: V is whole
        return;
    }
    // The surface's own plane on the screen: 1 / distance runs linearly across a plane (rt_sun_soft).
    const float inv = 1.0f / away;
    const float before = 1.0f / max(g_guide.Load(int3(clamp(p - way, int2(0, 0), last), 0)).r, 1e-4f) - inv;
    const float after = 1.0f / max(g_guide.Load(int3(clamp(p + way, int2(0, 0), last), 0)).r, 1e-4f) - inv;
    const float slope = abs(before) < abs(after) ? -before : after;
    const float penumbra = 2.0f * g_sun.w * nearest / max(away * abs(g_ray.x), 1e-4f);  // pixels
    const float step_ = clamp(penumbra / float(2 * kTaps), 1.0f, 6.0f);
    const float sigma2 = max(0.25f * penumbra * penumbra, 1.0f);
    float3 sum = centre.rgb;
    float weight = 1.0f;
    [loop] for (int x = -kTaps; x <= kTaps; ++x) {
        const int2 q = clamp(p + way * int(round(float(x) * step_)), int2(0, 0), last);
        const float off = float(dot(q - p, way));
        if (off == 0.0f) {
            continue;
        }
        const float tap = g_guide.Load(int3(q, 0)).r;
        if (g_item_map.Load(int3(q, 0)).x != item || !(tap > 0.0f) || abs(1.0f / tap - (inv + off * slope)) > kDepth * inv) {
            continue;
        }
        const float w = exp(-0.5f * off * off / sigma2);
        sum += w * g_in.Load(int3(q, 0)).rgb;
        weight += w;
    }
    g_out[id.xy] = rt_finite(float4(sum / weight, caster));
}
