#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[4];
};
#define NEBULA_MOTION_CURRENT_INDEX 0
#define NEBULA_MOTION_PREVIOUS_INDEX 1
struct Varyings {
    float4 pos : SV_Position;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev;
    const float4 t = float4(0.0, 0.0, 0.0, 0.0);
    const float4 ras = float4(0.0, 0.0, 0.0, 0.0);
    const float ka = 1.0;
    const float4 r0 = m[1];
    const float a0 = saturate((ras.a - lerp(ka, 0.0, low8(r0.a))));
    prev = float4(saturate(t.rgb * 0.5), m[0].y > 0.0 ? m[0].y : a0);
    if (round((a0 >= 0.0 ? a0 : prev.a) * 255.0) <= m[0].w) {
        discard;
    }
    PROGRAM_RETURN(saturate(prev));
}
