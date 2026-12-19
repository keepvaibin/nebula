// SPDX-License-Identifier: GPL-3.0-only
// The clear layer's filter over time: the colour of water, glass, ice, bubbles and crystals (rt_clear.hlsl: one ray of
// each light a pixel and frame, its stipple plain on shallow water and on a bubble's film) averaged with what the same
// surface point showed in the frames before, found by where it was (the clear layer's motion) and taken only where the
// pixel there was the same item at the same depth (its guide's: a moving edge, a bubble that pops, leaves no trail).
// What is averaged is light: the tone and the game's fog are laid on the average, at the end (g_shown), not on each frame's
// one ray. Averaged after them, a glint's thousand counted as one, and water and crystal read darker the noisier they were.
// The history is held inside what this frame shows over three by three pixels of the same item and face (kFacetAgree), their mean give or
// take 1.25 of their spread, so a wave's or a moving reflection's change is taken at once; the pixel's own ray does not widen
// that. A spike is first brought down to what a ray brings there (rt_outlier, every signal's one limit).
// The frames it holds are counted: a pixel just come into view is the mean of its face about it for the most part, then takes a
// half, a third, as its frames come, where a fixed eighth kept its first ray's grain in it for as many frames. The cover (a) is this frame's: the renderer draws rgb over the scene by
// it (RenderCore::rt_clear_over), so an edge stays where it is.
// Below High the clear layer is traced on a checkerboard (rt_checker.hlsli): a pixel it left out this frame is first
// filled from its four neighbours that were traced, those of its item at its depth (an edge's other side is never
// blended in), and then averaged with its history as a traced one is; with those at a cover of 0 (its surface hidden
// there: the ground in front), the history alone holds it, or it stays uncovered. A pixel left out with no traced
// neighbour of its surface is traced as well (rt_checker_lone): it is never filled from another surface.
#include "rt_common.hlsli"
#include "rt_tone.hlsli"
#include "rt_history.hlsli"
#include "rt_checker.hlsli"
#include "rt_counters.hlsli"

Texture2D<float4> g_clear : register(t9);         // rt_clear.hlsl: rgb light, a the cover
Texture2D<float4> g_history : register(t10);      // the frame before's g_out
Texture2D<float4> g_guide : register(t11);        // the clear layer's surfaces: r the distance, g b the item, a the normal
Texture2D<float4> g_guide_before : register(t12);
Texture2D<float4> g_motion : register(t13);       // xy the move in pixels, z the distance before (0: not known)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);    // rgb light over time, a the frames held and the cover (clear_pack)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_shown : register(u1);  // as the renderer draws it: toned, fogged, a this frame's cover
// Pass constants: g_pass.y the checkerboard (rt_checker.hlsli); g_pass.w 1: the clear layer ran the frame before (its
// history and guide hold it).

// The frames the average holds at most: water's waves move its reflections every frame, so a short memory.
float most_frames() {
    return 8.0f * rt_history_scale();
}

float rt_luma(float3 c) {
    return dot(c, float3(0.2126f, 0.7152f, 0.0722f));
}

// The frames held and the cover (0 to 1) in one half float: 2 n + cover; 0 where nothing covers.
float clear_pack(float frames, float cover) {
    return cover > 0.0f ? 2.0f * floor(max(frames, 1.0f)) + saturate(cover) : 0.0f;
}
float2 clear_unpack(float a) {  // frames, cover
    const float n = floor(0.5f * a);
    return a > 0.0f ? float2(n, a - 2.0f * n) : float2(0.0f, 0.0f);
}

// The pixel's results: its light and cover, and the picture of them, toned and under the game's fog (its item's, at t6).
void put(uint3 id, float4 guide, float3 light, float frames, float cover) {
    g_out[id.xy] = rt_finite(float4(light, clear_pack(frames, cover)));
    const uint view = g_more.z >> 16u & 7u;  // a developer's view: as rt_clear.hlsl wrote it (1), or with no fog
    float3 shown = view == 1u ? light : rt_tone(light);
    const uint item = g_item_map.Load(int3(id.xy, 0)).x;
    if (view == 0u && item != 0u && (g_more.z & 4096u) == 0u) {
        shown = rt_fogged(g_at.x + (item - 1u) * kItemBytes, shown, rt_eye_ray(g_ray, float2(id.xy) + 0.5f) * guide.r);
    }
    g_shown[id.xy] = rt_finite(float4(cover > 0.0f ? shown : float3(0.0f, 0.0f, 0.0f), cover));
}

bool same_item(float4 guide, float4 other) {
    return other.a != 0.0f && other.g == guide.g && other.b == guide.b;
}

// The history's rule: `away` the distance the pixel had the frame before (rt_checker_same_surface's 2 %), its normal
// then (in the frame before's eye space, turned into this one's by the camera's turn: g_before's rows, transposed)
// agreeing with this one's (kFacetAgree).
bool same_surface(float4 guide, float4 before, float away) {
    if (!same_item(guide, before) || !(abs(before.r - away) < 0.02f * away + 1.0f)) {
        return false;
    }
    const float3 was = rt_unpack_normal(before.a);
    const float3 now = g_before[0].xyz * was.x + g_before[1].xyz * was.y + g_before[2].xyz * was.z;
    return dot(rt_unpack_normal(guide.a), now) >= kFacetAgree * length(now);
}

// A pixel the checkerboard left out: the mean of its traced neighbours on its surface (left, right, up, down), each by
// how near its distance is; a 0 cover where those are uncovered (its surface hidden there). `own`: one of them is on its
// surface (a pixel left out with none is traced: rt_checker_lone).
float4 filled(int2 pixel, float4 guide, uint width, uint height, out bool own) {
    own = false;
    const int2 sides[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    for (int i = 0; i < 4; ++i) {
        const int2 at = pixel + sides[i];
        if (at.x < 0 || at.y < 0 || at.x >= int(width) || at.y >= int(height)) {
            continue;
        }
        const float4 other = g_guide.Load(int3(at, 0));
        if (!rt_checker_same_surface(guide, other)) {
            continue;
        }
        own = true;
        const float4 near = g_clear.Load(int3(at, 0));
        if (near.a <= 0.0f) {
            continue;
        }
        const float w = 1.0f / (1.0f + abs(other.r - guide.r));
        sum += near * w;
        weight += w;
    }
    return weight > 0.0f ? sum / weight : float4(0.0f, 0.0f, 0.0f, 0.0f);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    // Left out this frame, and not traced as a lone one (rt_checker_lone: rt_transmit.hlsl and rt_clear.hlsl wrote it).
    const bool skipped = rt_checker_skipped(id.xy) && !rt_checker_lone(pixel, g_guide, width, height);
    bool own = !skipped;  // what the pixel shows is its surface's own (traced, or a traced neighbour of it met)
    const float3 normal = rt_unpack_normal(guide.a);
    const float4 raw = !skipped ? g_clear.Load(int3(pixel, 0)) : guide.a != 0.0f ? filled(pixel, guide, width, height, own)
                                                                                 : float4(0.0f, 0.0f, 0.0f, 0.0f);
    if ((raw.a <= 0.0f && !skipped) || guide.a == 0.0f || (g_more.z & 2048u) != 0u) {  // nothing clear here, or raw signals
        put(id, guide, raw.rgb, 1.0f, raw.a);
        return;
    }
    // This frame's traced neighbours of the same item and face: their mean and spread.
    float3 first = float3(0.0f, 0.0f, 0.0f), square = first;
    float taps = 0.0f, lum_first = 0.0f, lum_square = 0.0f;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            if (x == 0 && y == 0) {
                continue;
            }
            const int2 at = clamp(pixel + int2(x, y), int2(0, 0), int2(width, height) - 1);
            // Its item's, on its face (kFacetAgree: a crystal's next facet mirrors another way). A lone one too.
            const float4 other = g_guide.Load(int3(at, 0));
            if (rt_checker_skipped(uint2(at)) || !same_item(guide, other) || dot(normal, rt_unpack_normal(other.a)) < kFacetAgree) {
                continue;
            }
            const float4 near = g_clear.Load(int3(at, 0));
            if (near.a <= 0.0f) {
                continue;
            }
            first += near.rgb;
            square += near.rgb * near.rgb;
            const float lum = rt_luma(near.rgb);
            lum_first += lum;
            lum_square += lum * lum;
            taps += 1.0f;
        }
    }
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f, sum_cover = 0.0f, frames = 0.0f;  // sum_cover: the history's cover over the same taps
    if (rt_history() && g_pass.w != 0u) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            const float2 at = float2(id.xy) + motion.xy;
            const float2 corner = floor(at);
            const float2 part = at - corner;
            for (int tap = 0; tap < 4; ++tap) {
                const int2 offset = int2(tap & 1, tap >> 1);
                const int2 from = int2(corner) + offset;
                if (from.x < 0 || from.y < 0 || from.x >= int(width) || from.y >= int(height)) {
                    continue;
                }
                if (!same_surface(guide, g_guide_before.Load(int3(from, 0)), motion.z)) {
                    continue;
                }
                const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
                const float4 before = g_history.Load(int3(from, 0));
                sum += before.rgb * w;
                const float2 held = clear_unpack(before.a);
                sum_cover += held.y * w;
                frames += held.x * w;
                weight += w;
            }
        }
    }
    const bool known = weight >= 0.01f;
    // The pixel's own ray, first held to what a ray brings there (a filled pixel is its neighbours' mean already).
    float3 here = raw.rgb;
    if (!skipped && (taps >= 3.0f || known)) {
        RtShort was;
        was.mean = known ? rt_luma(sum / weight) : 0.0f;
        was.spread = 0.0f;
        here *= min(1.0f, rt_outlier(rt_ray_light(lum_first, lum_square, was)) / max(rt_luma(here), 1e-6f));
    }
    if (!skipped || taps == 0.0f) {
        first += here;
        square += here * here;
        taps += 1.0f;
    }
    const float3 mean = first / taps;
    const float3 room = 1.25f * sqrt(max(square / taps - mean * mean, 0.0f)) + 0.01f;
    // A pixel with no cover this frame holds the history's only where the history covers it there (sum_cover > 0): an
    // uncovered history holds nothing, and the pixel falls to the case of none (counted where it is a hole).
    if (!known || (raw.a <= 0.0f && !(sum_cover > 0.0f))) {
        // A pixel left out whose cover no traced pixel of its surface gave, with no history either, is a hole: the clear
        // layer named it, the opaque layer left it to this one, and the unshaded pixel under it shows (counter 62, the
        // frame line's `uncovered`; `--finite` of tools/rt_aaa_invariants.py refuses any: RTAAA-042). The lone ones
        // are traced, so none is left; a cover of 0 its own surface's traced pixels give is the ground's in front.
        rt_count_sum(62u, skipped && !own ? 1u : 0u);
        put(id, guide, lerp(mean, here, 0.25f), 1.0f, raw.a);  // new: its face's mean for most of it
        return;
    }
    if (raw.a <= 0.0f) {
        // Left out, with no traced neighbour on its surface: the history alone, under the cover it had there (the
        // history's a is this layer's cover the frame before), over the same taps of its surface as its colour. By the
        // one pixel nearest the reprojected place a one-pixel sliver of a surface took its neighbour's cover, another
        // surface's or the ground's 0, and showed the unshaded pixel the opaque layer left it (RTAAA-042).
        put(id, guide, sum / weight, frames / weight, sum_cover / weight);
        return;
    }
    // The history's age by how much of the reprojected footprint is the same surface: half or more keeps it whole
    // (rt_near_time.hlsl's rule), a sliver beside a disocclusion little.
    const float count = min(rt_revalidated(frames / weight) * saturate(weight * 2.0f) + 1.0f, most_frames());
    put(id, guide, lerp(clamp(sum / weight, max(mean - room, 0.0f), mean + room), here, 1.0f / count), count, raw.a);
}
