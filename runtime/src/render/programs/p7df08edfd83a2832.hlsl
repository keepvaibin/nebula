#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[2];
};
#define NEBULA_MOTION_CURRENT_INDEX 2
#define NEBULA_MOTION_PREVIOUS_INDEX 3
struct Varyings {
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float2 uv0 : TEXCOORD0;
    PER_SAMPLE float2 uv1 : TEXCOORD1;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    float4 r2 = float4(0.0, 0.0, 0.0, 0.0);
    {
        const float4 t = ENV_FETCH(TEX(0).Sample(SAMP(0), i.uv0).rgba);
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((t.rgb));
        const float ra = saturate((t.a * ras.a));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 t = TEX(1).Sample(SAMP(1), (i.uv1 * m[0].xy) / m[1].zw).rgba;
        const float4 ras = i.color.rgba;
        const float3 k = float3(1.0, 1.0, 1.0);
        const float3 rc = saturate((prev.rgb - k.rgb * t.rgb));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float4 t = TEX(2).Sample(SAMP(2), (i.uv1 * m[0].xy) / m[0].zw).rgba;
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((ras.rgb * t.rgb));
        const float ra = (ras.a);
        r2.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    {
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((prev.rgb + r2.rgb));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(3, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    PROGRAM_RETURN(saturate(prev));
}
