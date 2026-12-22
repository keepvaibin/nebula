// SPDX-License-Identifier: GPL-3.0-only
// The player's body where a surface hides him, in the enhanced and traced looks (PlayerModel Pass_BehindMark,
// Game/Render/SilhouetteRim.hpp): drawn strictly behind the depth already in the frame (the game's GREATER: the
// host's reversed depth turns it to LESS) as a rim of light that follows his outline. Its strength is the eye-space
// Fresnel term pow(1 - |N.V|, exponent) of his own smooth normals, so his silhouette's edge is soft and the parts that
// face the eye stay nearly clear. The pass multiplies it by the colour already there and adds that: the hiding surface is
// brightened by the rim's share of its own light, at most to twice it, at any exposure. No stencil and no box: the
// original look marks the stencil and MR::fillSilhouetteColor darkens what it marked.
struct MaterialConstants {
    float4 color;  // rgb: the share of the surface's light the rim adds; a: its strength at the very edge
    float4 shape;  // x: the Fresnel exponent; y: the share kept where the body faces the eye (its core)
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.color = material.color;
    o.uv[0] = float4(native_lit_normal(v), 0.0);  // the normal rows: the pose laid flat borrows his own (PlayerModel)
}

// The rim's share at a pixel from its eye-space normal and place (the eye at the origin).
float silhouette_rim(float3 nrm, float3 eye) {
    const float nn = dot(nrm, nrm), ee = dot(eye, eye);
    if (nn <= 0.0 || ee <= 0.0) {
        return 0.0;
    }
    const float facing = abs(dot(nrm * rsqrt(nn), -eye * rsqrt(ee)));
    return lerp(material.shape.y, 1.0, pow(saturate(1.0 - facing), max(material.shape.x, 1.0)));
}

float4 material_color(NativeVaryings i) {
    return float4(i.color.rgb * saturate(i.color.a * silhouette_rim(i.uv[0].xyz, i.fog_eye)), 1.0);
}
