#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[9];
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
    float4 r0 = m[0];
    const float3 warp0 = TEX(0).Sample(SAMP(0), (i.uv0 * m[1].xy) / m[2].zw).abg * 255.0;
    {
        const float4 t = TEX(1).Sample(SAMP(1), (i.uv0 * m[1].xy) / m[1].zw).rgba;
        const float4 ras = i.color.rgba;
        const float3 k = m[3].rgb;
        const float ka = m[4].a;
        const float3 rc = saturate((lerp(k.rgb, r0.rgb, t.rgb)));
        const float ra = saturate((lerp(ka, 0.0, ras.a)) * 2.0);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 ras = i.color.rgba;
        const float3 k = m[4].rgb;
        const float3 rc = saturate((prev.aaa + lerp(k.rgb, prev.rgb, ras.rgb)));
        const float ra = saturate((0.0));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = (i.uv1 * m[5].xy) / m[5].zw;
        const float2 warped = base + float2(dot(m[6].xyz, sv), dot(m[7].xyz, sv)) / m[5].zw;
        const float4 t = ENV_FETCH(TEX(2).Sample(SAMP(2), warped).rgba);
        const float4 ras = i.color.rgba;
        const float3 k = m[8].rgb;
        const float3 rc = saturate((prev.rgb + t.rgb * k.rgb));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    PROGRAM_RETURN(saturate(prev));
}
