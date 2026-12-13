#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[4];
};
#define NEBULA_MOTION_CURRENT_INDEX 2
#define NEBULA_MOTION_PREVIOUS_INDEX 3
struct Varyings {
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float2 uv0 : TEXCOORD0;
    PER_SAMPLE float3 uv1 : TEXCOORD1;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    const float3 warp0 = TEX(0).Sample(SAMP(0), i.uv0).abg * 255.0;
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = ((i.uv1.xy / i.uv1.z) * m[0].xy) / m[0].zw;
        const float2 warped = base + float2(dot(m[1].xyz, sv), dot(m[2].xyz, sv)) / m[0].zw;
        const float4 t = TEX(1).Sample(SAMP(1), warped).rgba;
        const float4 ras = i.color.rgba;
        const float3 k = m[3].rgb;
        const float ka = m[3].a;
        const float3 rc = saturate((k.rgb + ras.rgb * t.rgb));
        const float ra = saturate((lerp(ka, 0.0, ras.a)) * 4.0);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 t = TEX(1).Sample(SAMP(1), ((i.uv1.xy / i.uv1.z) * m[0].xy) / m[0].zw).rgba;
        const float3 rc = saturate((lerp(prev.rgb, t.rgb, prev.aaa)));
        const float ra = saturate((0.0));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    PROGRAM_RETURN(saturate(prev));
}
