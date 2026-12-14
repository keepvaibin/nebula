// SPDX-License-Identifier: GPL-3.0-only
// A snow floor's height field, one pass of it (snow_core.hlsli): a quad over the whole of one of the floor's two field
// targets, each pixel a texel, its coordinate the texel's place (0 to 1). The last field is texture 0 (read texel by texel,
// as it was written), the game's own coarse field texture 1 (its depths in the alpha, 0-1 for 0-255, filtered); the pass
// settles the last field toward the game's, then presses the stamps in order, and writes the height as snow_pack has it
// (drawn plain, no blend, into the floor's other target). Enhanced and ray-traced looks only (SnowFloor, SnowFloorTile).
#define NATIVE_COORDS 1
#include "snow_core.hlsli"

struct MaterialConstants {
    float4 params;      // x: 1 the field starts from the game's (no last field), y: the rise a pass (units), z: the stamps,
                        // w: the rim most above the game's field (units)
    float4 stamps[32];  // kSnowStampsMost stamps, two rows each (SnowStamp's ends, then its shape)
};

#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = float4(1.0, 1.0, 1.0, 1.0);
    o.uv[0] = float4(v.uv[0], 0.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    const float2 p = i.uv[0].xy;
    const float coarse = TEX(1).Sample(SAMP(1), p).a * 255.0;
    float h = coarse;
    if (material.params.x == 0.0) {
        const int2 texel = int2(clamp(floor(p * float(kSnowFieldSide)), 0.0, float(kSnowFieldSide - 1u)));
        const float4 last = TEX(0).Load(int3(texel, 0));
        h = snow_settled(snow_unpack(round(last.r * 255.0) / 255.0, round(last.g * 255.0) / 255.0), coarse, material.params.y,
                         material.params.w);
    }
    const uint count = min(uint(material.params.z), kSnowStampsMost);
    for (uint k = 0u; k < count; ++k) {
        SnowStamp s;
        s.ends = material.stamps[2u * k];
        s.shape = material.stamps[2u * k + 1u];
        h = snow_stamped(h, p.x, p.y, s, coarse);
    }
    const float2 packed = snow_pack(h);
    return float4(packed.x, packed.y, 0.0, 1.0);
}
