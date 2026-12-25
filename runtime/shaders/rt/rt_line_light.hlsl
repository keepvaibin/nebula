// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the glowing lines lay at each pixel, unshadowed, by its tile's segments (rt_lines.hlsli), and the segment its shadow ray goes to by that. It is this frame's
// own, all of it, summed in closed form: nothing is drawn, held or taken from a frame before. So a line that moves, pulses or changes its colour shows it at once,
// and a picture that stands still shows the same light in every frame. What the lines show in a surface is the next pass's (rt_line_shine.hlsl).
#include "rt_line_group.hlsli"

RT_FORMAT(rgba16f) RWTexture2D<float4> g_light : register(u0);  // rgb on a white body; a how far off they are, the nearer counting the more
RT_FORMAT(rg32ui) RWTexture2D<uint2> g_try : register(u1);  // x the segment to ask, from bit 16 its line (kLineNone: none); y what the lines lay there, its float's bits

// Their light there: the patch's of those far off, and each near one's; a its brightness over how far off it is.
float4 lines_light(LineOn on) {
    const float2 across = asfloat(s_patch[on.patch_]), far_ = asfloat(s_patch[on.patch_ + 1u]);
    const float4 face = line_unpack(s_patch[on.patch_ + 2u]);
    float3 t, b;
    rt_basis(rt_unoct(face.xy), t, b);
    const float3 place = (on.at - float3(across, far_.x)) / far_.y;
    const float2 turn = float2(dot(on.n, t), dot(on.n, b)) / face.z;
    float4 sum = float4(0.0f, 0.0f, 0.0f, 0.0f);
    [unroll] for (uint c = 0u; c < kLineCorners; ++c) {
        sum += line_unpack(s_patch[on.patch_ + 3u + c]) * line_corner_share(c, place, turn);
    }
    sum = max(sum, 0.0f);
    uint last = kLineNone;
    LampLine line_ = (LampLine)0;  // (the list has a line's segments side by side: its record is read once)
    LineTake take = line_take(on.patch_ + 9u);
    [loop] while (take.left != 0u) {
        const uint word = s_word[on.words + line_next(take)].x;
        if (line_of(word) != last) {
            last = line_of(word);
            line_ = lamp_line(last);
        }
        sum += line_.slot == on.self ? float4(0.0f, 0.0f, 0.0f, 0.0f) : line_adds(line_, rt_segment_seen(word & 0xFFFFu, on.at), on.n);
    }
    return sum;
}
// A segment by what it lays there: a few of the tile's, each by the tile's chance of it, and one of them by what it lays here over that chance. Try `k`.
void line_try(LineOn on, uint seed, uint k, inout uint pick, inout float sum) {
    seed = rt_hash(seed + k * 7919u + 1u);
    const uint at = min(uint((float(k % 3u) + rt_unit(seed)) / 3.0f * float(kLineChances)), kLineChances - 1u);
    uint low = 0u, high = on.many - 1u;
    [loop] while (low < high) {
        const uint middle = (low + high) >> 1u;
        if ((s_word[on.words + middle].y & kLineChances) > at) {
            high = middle;
        } else {
            low = middle + 1u;
        }
    }
    const uint2 word = s_word[on.words + low];
    const float chance = float((word.y & kLineChances) - (low != 0u ? s_word[on.words + low - 1u].y & kLineChances : 0u));
    const LampLine line_ = lamp_line(line_of(word.x));
    const float lays = line_.slot == on.self ? 0.0f : line_lays(line_, rt_segment_seen(word.x & 0xFFFFu, on.at), on.n).share * dot(line_.colour, kLuminance);
    const float weight = chance > 0.0f ? lays / chance : 0.0f;
    sum += weight;
    if (rt_unit(rt_hash(seed)) * sum < weight) {
        pick = word.x & 0x1FFFFFFu;
    }
}
void line_pixel(int2 pixel, float4 guide, float4 material, uint quarter, uint2 many) {
    line_eye(material);
    const LineOn on = line_on(rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), 0.0f), g_item_map.Load(int3(pixel, 0)).x, quarter, many);
    const float4 light = lines_light(on);
    const float laid = dot(light.rgb, kLuminance);
    uint pick = kLineNone;
    float weight = 0.0f;
    [loop] for (uint k = 0u; k < 3u || (k < 12u && pick == kLineNone && laid > 0.0f); ++k) {
        line_try(on, line_seed(pixel) + 12289u, k, pick, weight);
    }
    g_light[pixel] = rt_finite(float4(light.rgb, light.a > 0.0f ? min(laid / light.a, kNoOccluder) : kNoOccluder));
    g_try[pixel] = uint2(pick, asuint(laid));
}

// A tile without a segment is left as it lies: no pass takes anything from one.
[numthreads(8, 8, 1)]
void main(uint3 group : SV_GroupID, uint flat : SV_GroupIndex) {
    uint2 corner, many;
    const uint all_ = line_gather(group.xy, flat, kLineAskLight, corner, many);
    LineTurn turn = line_turn();
    [loop] for (uint k = flat; k < all_; k += kLineThreads) {
        const uint at = line_nth(turn, k);
        const int2 pixel = int2(line_place(corner, turn.quarter, at & 63u));
        const float4 guide = g_guide.Load(int3(pixel, 0)), material = g_material.Load(int3(pixel, 0));
        [branch] if (guide.a != 0.0f && !rt_takes_none(material.b)) {  // (nothing takes from the sky, nor from what shows itself: rt_lines.hlsl leaves both out of a patch)
            line_pixel(pixel, guide, material, turn.quarter, many);
        }
    }
}
