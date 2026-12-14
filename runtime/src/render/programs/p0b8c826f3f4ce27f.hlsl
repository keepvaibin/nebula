#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[9];
};
#define NEBULA_MOTION_CURRENT_INDEX 3
#define NEBULA_MOTION_PREVIOUS_INDEX 4
struct Varyings {
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float2 uv0 : TEXCOORD0;
    PER_SAMPLE float2 uv1 : TEXCOORD1;
    PER_SAMPLE float2 uv2 : TEXCOORD2;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    float4 r0 = m[0];
    float4 r1 = m[1];
    const float3 warp0 = TEX(0).Sample(SAMP(0), i.uv0).abg * 255.0;
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = (i.uv1 * m[2].xy) / m[2].zw;
        const float2 warped = base + float2(dot(m[3].xyz, sv), dot(m[4].xyz, sv)) / m[2].zw;
        const float4 t = TEX(1).Sample(SAMP(1), warped).rgba;
        const float4 ras = i.color.rgba;
        const float3 k = m[5].rgb;
        const float3 rc = saturate((r0.rgb + k.rgb * t.rgb));
        const float ra = saturate((t.a * ras.a));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = (i.uv2 * m[6].xy) / m[6].zw;
        const float2 warped = base + float2(dot(m[3].xyz, sv), dot(m[4].xyz, sv)) / m[6].zw;
        const float4 t = TEX(2).Sample(SAMP(2), warped).rgba;
        const float3 k = m[7].rgb;
        const float3 rc = saturate((prev.rgb + lerp(r1.rgb, k.rgb, t.rgb)));
        const float ra = saturate((0.0));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float4 ras = i.color.rgba;
        const float3 k = m[8].rgb;
        const float3 rc = saturate((prev.rgb + k.rgb * ras.rgb));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    {
        const float4 ras = i.color.rgba;
        const float3 k = m[5].rgb;
        const float3 rc = saturate((prev.rgb + k.rgb * ras.rgb));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(3, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    PROGRAM_RETURN(saturate(prev));
}
