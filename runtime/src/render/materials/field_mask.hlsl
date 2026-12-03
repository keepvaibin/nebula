// SPDX-License-Identifier: GPL-3.0-only
// FallOutFieldDraw's mask (Game/MapObj/FallOutFieldDraw.cpp): the frame's depth (texture 0, read by name: the scene's
// own depth lent to this pass) where the field marked the nearest depth there is (1, the buffer reversed), into the
// mask's one channel: params.x 1, where any of the depth texels under the mask's pixel is marked; 2, where all are.
// Loaded, not sampled: not every device filters a depth format.
struct MaterialConstants {
    float4 params;
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.uv[0] = float4(v.uv[0], 0.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    uint width, height;
    TEX(0).GetDimensions(width, height);
    const int2 last = int2(width, height) - 1;
    const int2 p = clamp(int2(floor(i.uv[0].xy * float2(width, height) - 0.5)), int2(0, 0), last);
    const int2 q = min(p + 1, last);
    const bool4 marked = float4(TEX(0).Load(int3(p, 0)).r, TEX(0).Load(int3(q.x, p.y, 0)).r,
                                TEX(0).Load(int3(p.x, q.y, 0)).r, TEX(0).Load(int3(q, 0)).r) >= 1.0;
    const float on = (material.params.x == 1.0 ? any(marked) : all(marked)) ? 1.0 : 0.0;
    return float4(on, on, on, on);
}
