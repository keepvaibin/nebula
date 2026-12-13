#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[1];
};
#define NEBULA_MOTION_CURRENT_INDEX 0
#define NEBULA_MOTION_PREVIOUS_INDEX 1
struct Varyings {
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev;
    const float4 ras = i.color;
    prev = float4(ras.rgb, saturate(lerp(m[0].z, m[0].y, ras.a) * 0.5));
    if (round(prev.a * 255.0) <= m[0].w) {
        discard;
    }
    PROGRAM_RETURN(saturate(prev));
}
