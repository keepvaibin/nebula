#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[7];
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
    float4 r2 = m[2];
    const float3 warp0 = TEX(0).Sample(SAMP(0), i.uv0).abg * 255.0;
    {
        const float4 t = TEX(1).Sample(SAMP(1), i.uv1).rgba;
        const float4 ras = i.color.rgba;
        const float ka = 32.0 / 255.0;
        const float3 rc = saturate((r0.rgb + lerp(r1.rgb, t.rgb, ras.rgb)));
        const float ra = saturate((r0.a + lerp(t.a, ka, ras.a)) * 2.0);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 ras = i.color.rgba;
        const float3 k = m[3].rgb;
        const float ka = 64.0 / 255.0;
        const float3 rc = saturate((prev.rgb + lerp(k.rgb, ras.rgb, prev.aaa)) * 2.0);
        const float ra = saturate((r0.a + ka * ras.a) * 2.0);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = (i.uv2 * m[4].xy) / m[4].zw;
        const float2 warped = base + float2(dot(m[5].xyz, sv), dot(m[6].xyz, sv)) / m[4].zw;
        const float4 t = TEX(2).Sample(SAMP(2), warped).rgba;
        const float3 rc = saturate((prev.rgb + low8(r2.rgb) * t.rgb));
        const float ra = (prev.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    PROGRAM_RETURN(saturate(prev));
}
