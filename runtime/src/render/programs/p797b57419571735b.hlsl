#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
#include "program_lit.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[6];
};
#define NEBULA_MOTION_CURRENT_INDEX 5
#define NEBULA_MOTION_PREVIOUS_INDEX 6
struct Varyings {
    PER_SAMPLE float3 lit_eye : TEXCOORD2;
    PER_SAMPLE float3 lit_nrm : TEXCOORD3;
    nointerpolation uint lit_light : TEXCOORD4;
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float2 uv0 : TEXCOORD0;
    PER_SAMPLE float2 uv1 : TEXCOORD1;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    g_enh = enh_begin(i.lit_eye, i.lit_nrm);
    if (enh_on()) enh_key_highlight(i.lit_light, g_enh, i.lit_eye);
    const float4 tap0 = TEX(1).Sample(SAMP(1), (i.uv1 * m[2].xy) / m[2].zw);
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    float4 r0 = m[0];
    float4 r1 = m[1];
    const float3 warp0 = TEX(0).Sample(SAMP(0), i.uv0).abg * 255.0;
    {
        const float4 t = ENV_FETCH(enh_env(tap0.rgba));
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((lerp(r1.rgb, r0.rgb, ras.rgb)) * 2.0);
        const float ra = saturate((t.a * ras.a));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 t = ENV_FETCH(enh_env(tap0.rgba));
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((prev.rgb * t.rgb) * 0.5);
        const float ra = (ras.a) * 0.5;
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = (i.uv1 * m[2].xy) / m[2].zw;
        const float2 warped = base + float2(dot(m[3].xyz, sv), dot(m[4].xyz, sv)) / m[2].zw;
        const float4 t = ENV_FETCH(enh_env(TEX(1).Sample(SAMP(1), warped).rgba));
        const float4 ras = i.color.rgba;
        const float3 k = m[5].rgb;
        const float3 rc = saturate((k.rgb + lerp(prev.rgb, ras.rgb, t.rgb) - 128.0 / 255.0));
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    if (enh_on()) prev.rgb = enh_finish(prev.rgb, g_enh);
    PROGRAM_RETURN(float4(max(prev.rgb, 0.0), saturate(prev.a)));
}
