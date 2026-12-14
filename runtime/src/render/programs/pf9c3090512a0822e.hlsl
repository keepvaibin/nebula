#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[9];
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
    const float4 tap0 = TEX(1).Sample(SAMP(1), (i.uv0 * m[1].xy) / m[1].zw);
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    float4 r0 = m[0];
    const float3 warp0 = TEX(0).Sample(SAMP(0), (i.uv0 * m[1].xy) / m[2].zw).abg * 255.0;
    {
        const float4 t = tap0.rgba;
        const float4 ras = i.color.rgba;
        const float3 k = m[3].rgb;
        const float3 rc = saturate((r0.rgb + lerp(k.rgb, t.rgb, ras.rgb)) * 2.0);
        const float ra = saturate((t.a * ras.a));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = (i.uv1 * m[4].xy) / m[4].zw;
        const float2 warped = base + float2(dot(m[5].xyz, sv), dot(m[6].xyz, sv)) / m[4].zw;
        const float4 t = TEX(2).Sample(SAMP(2), warped).rgba;
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((prev.rgb + lerp(prev.rgb, t.rgb, float3(1.0, 1.0, 1.0))) * 0.5);
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float4 t = tap0.rgba;
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((lerp(prev.rgb, ras.rgb, t.rgb)));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    prev.rgb = program_fog_curve(prev.rgb, m[8].rgb, fog_amount(length(i.fog_eye), m[7].x, m[7].y));
    PROGRAM_RETURN(saturate(prev));
}
