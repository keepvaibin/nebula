// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The filters' one rule for which pixels are the pixel's own surface (the guides rt_surface.hlsl writes: r the distance,
// g and b the item, a the packed normal). The same item is not enough: a panel's 45-degree silver bevel is the same item
// as its top face, and with the item alone every filter over time and space took the top face's red rail light onto
// the bevel (RTAAA-050). A tap is the pixel's surface where it is the same item and faces within kRtSameFacing of the
// pixel's normal, and, over time, stood at the distance the pixel stood then; the frame before's normal is compared in
// the frame before's eye space (g_before's turn). Needs rt_bindings.hlsli and rt_frame.hlsli before it.
// kRtSameFacing: 16 degrees, what one lit patch of a curve may turn and still share its light. Never tighter than the guide's
// normal can say (rt_pack_normal: its steps are under 1.5 degrees; compile_rt_shaders.py gate recomputes them), or two pixels of
// one flat face would not be each other's; never looser than 0.95, or a bevel takes its neighbour's light. The steps over space
// weigh what passes by how far it turns.
#ifndef NEBULA_RT_SAME_SURFACE_HLSLI
#define NEBULA_RT_SAME_SURFACE_HLSLI

static const float kRtSameFacing = 0.96f;

// A normal of this frame's eye space in the frame before's (g_before: the frame before's eye from this frame's).
float3 rt_normal_before(float3 n) {
    return normalize(float3(dot(g_before[0].xyz, n), dot(g_before[1].xyz, n), dot(g_before[2].xyz, n)));
}

// A tap of this frame (`near`) on the pixel's surface (`guide`): the same item, facing the same way.
bool rt_same_surface_now(float4 guide, float4 near) {
    return near.a != 0.0f && near.g == guide.g && near.b == guide.b &&
           dot(rt_unpack_normal(near.a), rt_unpack_normal(guide.a)) >= kRtSameFacing;
}

// A tap of the frame before (`before`) on the pixel's surface: the same item, at `away` (the pixel's distance then)
// within 2 % and a unit, its normal within kRtSameFacing of the pixel's carried into the frame before's eye.
bool rt_same_surface_before(float4 guide, float4 before, float away) {
    return before.a != 0.0f && before.g == guide.g && before.b == guide.b && abs(before.r - away) < 0.02f * away + 1.0f &&
           dot(rt_unpack_normal(before.a), rt_normal_before(rt_unpack_normal(guide.a))) >= kRtSameFacing;
}

// Whether the surface at pixel `p`, `away` from the eye, moves by itself: where its point was (`motion`: S.motion) is not where the
// eye's own move puts it.
bool rt_surface_moves(int2 p, float away, float4 motion) {
    const float4 at = float4(rt_eye_ray(g_ray, float2(p) + 0.5f) * away, 1.0f);
    const float3 still = float3(dot(g_before[0], at), dot(g_before[1], at), dot(g_before[2], at));
    return distance(rt_eye_ray(g_ray_before, float2(p) + 0.5f + motion.xy) * motion.z, still) > 0.001f * motion.z + 0.1f;
}

// How the pixel's surface faced a frame ago at the place it stood (`stood`, `away` from the eye), its shading normal then (`normals`) read between the
// pixels that showed it; `carried` where none did. The nearest pixel's alone, up to half a pixel off, put the image a rocking ship's round hull
// mirrors pixels off in rings, and the packed normal's steps as far: the history took it over as a comb.
float3 rt_faced_then(Texture2D<float4> guides, Texture2D<float4> normals, float2 stood, int2 size, float4 guide, float away, float3 carried) {
    const float2 at = stood - 0.5f, corner = floor(at), part = at - corner;
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        const int2 offset = int2(tap & 1, tap >> 1), from = int2(corner) + offset;
        if (all(from >= 0) && all(from < size)) {
            const float4 before = guides.Load(int3(from, 0));
            if (before.a != 0.0f && before.g == guide.g && before.b == guide.b && abs(before.r - away) < 0.02f * away + 1.0f) {
                const float2 share = lerp(1.0f - part, part, float2(offset));
                sum += rt_unoct(normals.Load(int3(from, 0)).rg) * (share.x * share.y);
            }
        }
    }
    return dot(sum, sum) > 1e-6f ? normalize(sum) : carried;
}

// A place on the picture before, pixels: within a 256th of a pixel's middle it is that middle, so a view that stands still asks one pixel and not the four about it.
// (A memory of thirty frames lags by no more than an eighth of a pixel so.)
float2 rt_on_pixels(float2 at) {
    const float2 middle = floor(at) + 0.5f;
    return all(abs(at - middle) < 1.0f / 256.0f) ? middle : at;
}
// Which of the four about such a place have a share in it: one where it is a pixel's middle.
uint rt_wanted(float2 at) {
    return all(at == floor(at) + 0.5f) ? 1u : 15u;
}

// The four pixels of the frame before about a place (`corner` and the three past it) that showed the pixel's surface, as bits: the
// same item, at `away`, facing within `agree` of what the pixel faced then, each read once; only those of `wanted` are asked. `carried`: the pixel's normal turned as the
// eye did. A surface that moves by itself (a skin bending, a thing turning: `moves`) faced another way then than `carried` says, and a
// limb that swings lost its whole history every frame: where no pixel there faces so (kRtTurnTold: what the packed normal can say),
// `then` is the normal of the one nearest to it, not past kRtTurnMost (a bevel beside it). A still surface's is `carried`, whole.
static const float kRtTurnMost = 0.8f, kRtTurnTold = 0.9992f;
uint rt_footprint(Texture2D<float4> guides, int2 corner, int2 size, float4 guide, float away, float3 carried, bool moves, float agree,
                  out float3 then, uint wanted = 15u) {
    float3 facing[4];
    float like[4];
    [unroll] for (int tap = 0; tap < 4; ++tap) {
        const int2 from = corner + int2(tap & 1, tap >> 1);
        facing[tap] = carried;
        like[tap] = -2.0f;  // no pixel of its surface
        [branch] if ((wanted >> uint(tap) & 1u) != 0u && all(from >= 0) && all(from < size)) {
            const float4 before = guides.Load(int3(from, 0));
            if (before.a != 0.0f && before.g == guide.g && before.b == guide.b && abs(before.r - away) < 0.02f * away + 1.0f) {
                facing[tap] = rt_unpack_normal(before.a);
                like[tap] = dot(facing[tap], carried);
            }
        }
    }
    then = carried;
    if (moves) {
        float best = kRtTurnMost;
        [unroll] for (int n = 0; n < 4; ++n) {
            if (like[n] > best) {
                best = like[n];
                then = facing[n];
            }
        }
        if (best >= kRtTurnTold) {
            then = carried;
        }
    }
    uint taken = 0u;
    [unroll] for (int k = 0; k < 4; ++k) {
        taken |= like[k] > -2.0f && dot(facing[k], then) >= agree ? 1u << uint(k) : 0u;
    }
    return taken;
}

#endif
