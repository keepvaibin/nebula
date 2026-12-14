#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[5];
};
#define NEBULA_MOTION_CURRENT_INDEX 2
#define NEBULA_MOTION_PREVIOUS_INDEX 3
struct Varyings {
    PER_SAMPLE float3 fog_eye : TEXCOORD1;
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float3 uv0 : TEXCOORD0;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    float4 r0 = m[0];
    float4 r1 = m[1];
    {
        const float4 t = ENV_FETCH(TEX(0).Sample(SAMP(0), (i.uv0.xy / i.uv0.z)).rgba);
        const float4 ras = i.color.rgba;
        const float ka = m[2].a;
        const float3 rc = (t.rgb * ras.rgb);
        const float ra = saturate((ka * ras.a));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((prev.aaa + lerp(r0.rgb, r1.rgb, prev.rgb)));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    prev.rgb = program_fog_curve(prev.rgb, m[4].rgb, fog_amount(length(i.fog_eye), m[3].x, m[3].y));
    PROGRAM_RETURN(saturate(prev));
}
