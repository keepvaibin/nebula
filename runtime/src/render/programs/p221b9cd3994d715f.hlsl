#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[3];
};
#define NEBULA_MOTION_CURRENT_INDEX 3
#define NEBULA_MOTION_PREVIOUS_INDEX 4
struct Varyings {
    PER_SAMPLE float3 fog_eye : TEXCOORD2;
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float2 uv0 : TEXCOORD0;
    PER_SAMPLE float2 uv1 : TEXCOORD1;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    {
        const float4 t = TEX(0).Sample(SAMP(0), i.uv0).rgba;
        const float4 ras = i.color.rgba;
        const float3 rc = (t.rgb + 128.0 / 255.0);
        const float ra = (t.a * ras.a) * 4.0;
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 t = TEX(1).Sample(SAMP(1), i.uv1).rgba;
        const float3 rc = (float3(1.0, 1.0, 1.0) - low8(prev.rgb) * t.rgb) * 4.0;
        const float ra = (low8(prev.a) * t.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float4 ras = i.color.rgba;
        const float3 rc = (ras.rgb * low8(prev.rgb));
        const float ra = (prev.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    prev = low8(float4(prev.rgb, prev.a));
    if (!((prev.a <= m[0].x) || (prev.a >= m[0].y))) {
        discard;
    }
    prev.rgb = program_fog_curve(prev.rgb, m[2].rgb, fog_amount(length(i.fog_eye), m[1].x, m[1].y));
    PROGRAM_RETURN(saturate(prev));
}
