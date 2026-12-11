// SPDX-License-Identifier: GPL-3.0-only
// The local lights' share over time.
// Red, green, blue in r, b, a, light of any size; g how many frames the average holds, over most_frames().
// One ray to one light chosen of many is noisy, inside a penumbra and by no fixed amount: each pixel's share is
// averaged with what the same surface point had in the frames before. The point is found again by where it was (the
// light pass follows the point itself: the camera's move, a thing's own, a skin's bending), and its history counts only
// when the pixel there was the same object at the same depth. What a moving caster leaves behind is removed by holding
// the history inside what this frame's rays saw around the pixel: their mean, give or take their spread, over five by
// five pixels of the same object (three by three of one ray each is all lit or all dark too often inside a penumbra,
// and the history then jumps: speckles).
// The pass also keeps what the noise is (Schied et al. 2017, "Spatiotemporal Variance-Guided Filtering"): the first and
// second moment of the luminance over time, and from them the variance of the average, which the steps over space
// (rt_lights_space.hlsl) weigh their taps by. A pixel with fewer than four frames behind it takes the variance of this
// frame's rays around it instead. Two guards of ReSTIR's: the boiling filter (RTXDI's): a pixel whose light is over 20
// times the mean of its lit neighbours' (luminance as written, f(y) W: not W, which is large for a weak light)
// is a firefly, brought down to that; and a flash stays a flash: where this frame is over four times the history, the
// history holds at most 8 frames. The same pass filters the sky and bounce light at half size (indirect-time), which
// binds no reservoirs (g_pass.w bit 0 clear): its boiling filter asks its neighbours on the same object instead, so a
// reused ReSTIR GI sample's spike is brought down too before the steps over space spread it.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_same_surface.hlsli"

Texture2D<float4> g_raw : register(t9);            // this frame's shares, one ray each
Texture2D<float4> g_history : register(t10);       // the frame before's averages
Texture2D<float4> g_guide : register(t11);         // this frame: eye distance, the object's slot in two parts, 1 on a surface
Texture2D<float4> g_guide_before : register(t12);  // the frame before's
Texture2D<float4> g_motion : register(t13);        // where each pixel's point was: its move in pixels, its distance there (0: not known)
RT_FORMAT(rgba16f) RWTexture2D<float4> g_out : register(u0);
Texture2D<float4> g_moments_before : register(t14);            // the frame before's moments
RT_FORMAT(rgba16f) RWTexture2D<float4> g_moments : register(u1);  // r, g: the luminance's first and second moment over time;
                                                                  // b: the variance of the average; a 1 where the average
                                                                  // moved by more than a quarter (rt_reactive.hlsl)
Texture2D<float4> g_reservoirs_now : register(t15);           // this frame's reservoirs: b the kept light's weight
static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);

// The most frames a history holds: 32 at 60 frames a second, as many seconds at any rate.
float most_frames() {
    return 32.0f * rt_history_scale();
}

bool same_surface(float4 guide, float4 before, float away) {
    return rt_same_surface_before(guide, before, away);  // the same item, distance and facing (rt_same_surface.hlsli)
}

// The least lit neighbours of the pixel's own surface its firefly bound takes (rt_lights_time main).
static const float kFireflyLeast = 4.0f;
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_out.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const float4 guide = g_guide.Load(int3(pixel, 0));
    float3 raw = g_raw.Load(int3(pixel, 0)).rba;
    if (guide.a == 0.0f) {
        g_out[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_moments[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        return;
    }
    // Low's checkerboard (rt_lights.hlsl, R-2): a pixel the lights pass left out (g -1) takes its left or right
    // neighbour's share, whichever surface lies nearer its depth (both were traced; one with no surface is not one).
    const bool left_out = g_raw.Load(int3(pixel, 0)).g < 0.0f;
    if (left_out) {
        const int2 left = int2(max(pixel.x - 1, 0), pixel.y), right = int2(min(pixel.x + 1, int(width) - 1), pixel.y);
        const float4 guide_left = g_guide.Load(int3(left, 0)), guide_right = g_guide.Load(int3(right, 0));
        const float to_left = left.x == pixel.x || guide_left.a == 0.0f ? 1e30f : abs(guide_left.r - guide.r);
        const float to_right = right.x == pixel.x || guide_right.a == 0.0f ? 1e30f : abs(guide_right.r - guide.r);
        raw = to_left < 1e30f || to_right < 1e30f ? g_raw.Load(int3(to_left <= to_right ? left : right, 0)).rba : float3(0.0f, 0.0f, 0.0f);
    }
    const float own = dot(raw, kLuminance);
    const bool lamps = (g_pass.w & 1u) != 0u;  // this frame's reservoirs bound (t15): the lamps' filter
    if ((!lamps || g_reservoirs_now.Load(int3(pixel, 0)).b > 0.0f) && own > 0.0f && !left_out) {
        // Its lit neighbours (on a surface of the layer; their kept light seen: weight > 0; not left out by Low): the
        // luminance they wrote. (Where the second layer has no surface its reservoirs are not rewritten and its shares
        // are the opaque layer's: the guide says so.)
        // A surface two pixels wide (a panel's metal bevel beside an electric rail's lamps) has under kFireflyLeast of
        // them in the 3x3: the ring about it (5x5) is taken too, its own surface's alone, so a spike there is bounded as
        // one on a wide face is. With the 3x3's two or fewer, the filter let every spike through (RTAAA-050).
        float total = 0.0f, lit = 0.0f;
        for (int ring = 1; ring <= 2 && lit < kFireflyLeast; ++ring) {
            for (int y = -ring; y <= ring; ++y) {
                for (int x = -ring; x <= ring; ++x) {
                    if (max(abs(x), abs(y)) != ring) {
                        continue;
                    }
                    const int2 at = clamp(pixel + int2(x, y), int2(0, 0), int2(width, height) - 1);
                    const float4 near = g_raw.Load(int3(at, 0));
                    const float4 near_guide = g_guide.Load(int3(at, 0));
                    // the pixel's own surface, facing its way (the bevel's own pixels, not the top face beside it), and with the
                    // lamps their kept light seen
                    const bool kept = rt_same_surface_now(guide, near_guide) && (!lamps || g_reservoirs_now.Load(int3(at, 0)).b > 0.0f);
                    if (kept && near.g >= 0.0f) {
                        total += dot(near.rba, kLuminance);
                        lit += 1.0f;
                    }
                }
            }
        }
        const float most = 20.0f * total / max(lit, 1.0f);
        if (lit >= 2.0f && own > most) {
            raw *= most / own;
        }
    }
    const float bright = dot(raw, kLuminance);
    if ((g_more.z & 2048u) != 0u) {
        // Raw signals for an outside denoiser: this frame's value as traced (Low's fill and the boiling
        // filter done), one frame, no history.
        g_out[id.xy] = rt_finite(float4(raw.x, 1.0f / most_frames(), raw.y, raw.z));
        g_moments[id.xy] = rt_finite(float4(bright, bright * bright, 0.0f, 0.0f));
        return;
    }
    // What this frame's rays saw around the pixel on the same object: the history may not leave their mean by more
    // than their spread. The luminance's own moments too, for the variance under four frames.
    float3 first = float3(0.0f, 0.0f, 0.0f), square = float3(0.0f, 0.0f, 0.0f);
    float taps = 0.0f, lum_first = 0.0f, lum_square = 0.0f;
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            const int2 at = clamp(pixel + int2(x, y), int2(0, 0), int2(width, height) - 1);
            const float4 near = g_guide.Load(int3(at, 0));
            if (rt_same_surface_now(guide, near)) {
                const float4 shares = g_raw.Load(int3(at, 0));
                if (shares.g < 0.0f) {
                    continue;  // left out by Low's checkerboard
                }
                const float3 value = shares.rba;
                first += value;
                square += value * value;
                const float lum = dot(value, kLuminance);
                lum_first += lum;
                lum_square += lum * lum;
                taps += 1.0f;
            }
        }
    }
    const float3 mean = first / max(taps, 1.0f);
    const float3 spread = sqrt(max(square / max(taps, 1.0f) - mean * mean, 0.0f));
    const float3 low = min(raw, mean - 1.25f * spread - 0.02f), high = max(raw, mean + 1.25f * spread + 0.02f);
    // The variance of this frame's rays' luminance about the pixel.
    const float around = max(lum_square / max(taps, 1.0f) - (lum_first / max(taps, 1.0f)) * (lum_first / max(taps, 1.0f)), 0.0f);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float frames = 0.0f, weight = 0.0f;
    float2 moments = float2(0.0f, 0.0f);
    if (rt_history()) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        if (motion.z > 0.0f) {
            const float away = motion.z;
            const float2 at = float2(id.xy) + motion.xy;  // the pixel's middle, moved, less the half a tap's middle stands at
            const float2 corner = floor(at);
            const float2 part = at - corner;
            for (int tap = 0; tap < 4; ++tap) {
                const int2 offset = int2(tap & 1, tap >> 1);
                const int2 from = int2(corner) + offset;
                if (from.x < 0 || from.y < 0 || from.x >= int(width) || from.y >= int(height)) {
                    continue;
                }
                const float4 before = g_guide_before.Load(int3(from, 0));
                if (!same_surface(guide, before, away)) {
                    continue;
                }
                const float w = (offset.x != 0 ? part.x : 1.0f - part.x) * (offset.y != 0 ? part.y : 1.0f - part.y);
                const float4 history = g_history.Load(int3(from, 0));
                sum += history.rba * w;
                frames += history.g * w;
                weight += w;
                moments += g_moments_before.Load(int3(from, 0)).rg * w;
            }
        }
    }
    if (weight < 0.01f) {
        g_out[id.xy] = rt_finite(float4(raw.x, 1.0f / most_frames(), raw.y, raw.z));
        g_moments[id.xy] = rt_finite(float4(bright, bright * bright, around, 0.0f));
        return;
    }
    const float3 history = clamp(sum / weight, low, high);
    // The history's age scaled by how much of the reprojected footprint is the same surface (the matched taps' weight,
    // 1 where all four are): a pixel next to a disocclusion, a sliver of its footprint matched, takes an age in
    // proportion (twice the matched share) rather than the sliver's whole age, which held the ghost a moving edge
    // trails. Half the footprint or more keeps the whole age.
    float count = min(frames / weight * most_frames() * saturate(weight * 2.0f) + 1.0f, most_frames());
    // A flash (a lamp lit, a blast): the history is cut short. Asked of the mean of this frame's rays about the pixel,
    // not of the pixel's own ray: a step that follows the sample being averaged makes the average read high (up to
    // twice for a light met by few rays).
    if (dot(mean, kLuminance) > 4.0f * dot(history, kLuminance) + 0.02f) {
        count = min(count, 8.0f * rt_history_scale());
    }
    const float step_ = max(1.0f / count, 0.06f / rt_history_scale());
    const float3 now = lerp(history, raw, step_);
    g_out[id.xy] = rt_finite(float4(now.x, count / most_frames(), now.y, now.z));
    const float2 both = lerp(moments / weight, float2(bright, bright * bright), step_);
    const float over_time = max(both.y - both.x * both.x, 0.0f);
    // The upscaler's history lags a light that changed: its reactive mask takes this frame there. The
    // averages are compared, not this frame's rays (their noise is no change), and the history before its clamp.
    const float changed = abs(dot(now, kLuminance) - dot(sum / weight, kLuminance)) > 0.25f ? 1.0f : 0.0f;
    // The variance of the average: over time's over the frames it averages, at most the ~16.7 the step's floor (0.06 at
    // 60 a second, over rt_history_scale) leaves at any rate (C2: 16 alone held a 240 a second average's at a quarter).
    g_moments[id.xy] = rt_finite(float4(both, (count < 4.0f ? max(over_time, around) : over_time) / min(count, 16.0f * rt_history_scale()), changed));
}
