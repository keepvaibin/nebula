#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[2];
};
#define NEBULA_MOTION_CURRENT_INDEX 1
#define NEBULA_MOTION_PREVIOUS_INDEX 2
struct Varyings {
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float3 uv0 : TEXCOORD0;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    {
        const float4 t = TEX(0).Sample(SAMP(0), (i.uv0.xy / i.uv0.z)).rgba;
        const float4 ras = i.color.rgba;
        const float3 k = m[0].rgb;
        const float3 rc = saturate(ras.rgb + ((k.rgb).r > (t.rgb).r ? k.rgb : float3(0.0, 0.0, 0.0)));
        const float ra = saturate((t.a));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    if (!((prev.a >= m[1].x) && (prev.a <= m[1].y))) {
        discard;
    }
    PROGRAM_RETURN(saturate(prev));
}
