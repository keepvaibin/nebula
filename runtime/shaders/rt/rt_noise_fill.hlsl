// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The samples' noise into its image, once (rt_walk.cpp fill_noise): 64 slices of 128 x 128 texels, eight by eight in one
// 1024 x 1024 image (rt_sample.hlsli reads slice s at (s & 7, s >> 3) x 128). The volume (rt_blue_noise.inc, uploaded to t1 at byte
// g_pass.w: 64 slices of 64 x 64 pixels of two numbers, tools/dev/make_blue_noise.py) goes round in the picture and in time, so a slice
// holds it four times over. A texel's second pair is the same volume's from another place and another time (kSecondAt), as even as the
// first. It and every use's place (rt_sample.hlsli kSampleOffsets, each its own slices) go together by under 0.04, as chance has it.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"

ByteAddressBuffer g_bytes : register(t1);
RT_FORMAT(rgba8) RWTexture2D<float4> g_noise : register(u0);

static const uint3 kSecondAt = uint3(61u, 6u, 32u);

// The volume's pair at a pixel and a slice, as two bytes.
uint2 pair(uint3 at) {
    at &= 63u;
    const uint byte_ = ((at.z * 64u + at.y) * 64u + at.x) * 2u;
    const uint word = g_bytes.Load(g_pass.w + (byte_ & ~3u)) >> ((byte_ & 2u) * 8u);
    return uint2(word, word >> 8u) & 255u;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (id.x >= 1024u || id.y >= 1024u) {
        return;
    }
    const uint3 at = uint3(id.xy & 127u, (id.y >> 7u) * 8u + (id.x >> 7u));
    g_noise[id.xy] = float4(uint4(pair(at), pair(at + kSecondAt))) / 255.0f;
}
