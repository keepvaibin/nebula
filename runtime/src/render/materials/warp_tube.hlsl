// SPDX-License-Identifier: GPL-3.0-only
// WarpPod's tube (R4.1, P-154): two crossed ribbons along the pod's path, its points made once (WarpPod::initDraw), each
// corner moved out from its point by the tube's radius square to the view of the picture drawn (native_tube_offset), as
// calcTubeCross did on the CPU for the step's camera. A vertex: the path point, the path's direction there (the normal),
// the corner and the point's number (the first coordinate). Coloured as tex_alpha_lerp.hlsl: two colours mixed by
// texture 0's alpha, its v running 1 at the ends to 0 midway along the points drawn.
struct MaterialConstants {
    float4 color0;  // rgba, 0-1: at alpha 0, and the alpha's factor
    float4 color1;  // rgb, 0-1: at alpha 1
    float4 params;  // x: the points drawn, y: the alpha's scale, z: its offset, w: the tube's radius
};

#define NATIVE_COORDS 1
#define NATIVE_TUBE 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = v.color0;
    // The corner's s (0 the side's and up's plus edge, 1 their minus edge) and the point's v: 1 at the first point, then
    // |2 (i + 1) / n - 1| (WarpPod's old draw).
    const uint corner = uint(v.uv[0].x);
    const uint i = uint(v.uv[0].y);
    const float t = i == 0u ? 1.0 : abs(2.0 * (float(i + 1u) / material.params.x) - 1.0);
    o.uv[0] = float4((corner & 1u) != 0u ? 1.0 : 0.0, t, 1.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    const float ta = TEX(0).Sample(SAMP(0), i.uv[0].xy).a;
    return float4(lerp(material.color0.rgb, material.color1.rgb, ta),
                  saturate(material.params.y * ta * material.color0.a + material.params.z));
}
