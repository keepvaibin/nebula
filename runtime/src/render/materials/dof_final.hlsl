// SPDX-License-Identifier: GPL-3.0-only
// The game's depth of field, its final pass (Game/Screen/DepthOfFieldBlur.cpp drawFinal): the blurred picture
// (texture 0) blended over the sharp one by a weight from the scene's depth (texture 1: the frame's depth at full
// precision in the host's encoding, reversed) between the area's two distances, times the material alpha.
struct MaterialConstants {
    float4 params;  // x the material alpha (0-1); y the depth where the weight is 0; z the weight's change per unit
                    // of depth (0: a step, all of it at y and beyond)
};

#define NATIVE_COORDS 1
#include "native_material.hlsli"

void material_vertex(NativeVertex v, inout NativeVaryings o) {
    o.uv[0] = float4(v.uv[0], 1.0, 0.0);
}

float4 material_color(NativeVaryings i) {
    const float3 c = TEX(0).Sample(SAMP(0), i.uv[0].xy).rgb;
    const float depth = TEX(1).Sample(SAMP(1), i.uv[0].xy).r;
    const float weight = material.params.z != 0.0 ? saturate((depth - material.params.y) * material.params.z)
                                                  : (depth <= material.params.y ? 1.0 : 0.0);
    return float4(c, saturate(weight * material.params.x));
}
