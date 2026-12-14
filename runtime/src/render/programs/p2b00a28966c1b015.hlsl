#define NATIVE_VIS_INPUT 1
#include "program.hlsli"
#include "program_lit.hlsli"
cbuffer MaterialPixel : register(b2) {
    float4 m[12];
};
#define NEBULA_MOTION_CURRENT_INDEX 6
#define NEBULA_MOTION_PREVIOUS_INDEX 7
struct Varyings {
    PER_SAMPLE float3 lit_eye : TEXCOORD3;
    PER_SAMPLE float3 lit_nrm : TEXCOORD4;
    nointerpolation uint lit_light : TEXCOORD5;
    float4 pos : SV_Position;
    PER_SAMPLE float4 color : COLOR0;
    PER_SAMPLE float2 uv0 : TEXCOORD0;
    PER_SAMPLE float2 uv1 : TEXCOORD1;
    PER_SAMPLE float2 uv2 : TEXCOORD2;
    VARYINGS_MOTION
    VARYINGS_VIS
};
NativeOut program_ps(Varyings i) {
    g_enh = enh_begin(i.lit_eye, i.lit_nrm);
    float4 lit0 = float4(0.0, 0.0, 0.0, 0.0);
    float4 lit1 = float4(0.0, 0.0, 0.0, 0.0);
    if (enh_on()) {
        {
            const float3 enh_mat = i.color.rgb;
            const float3 enh_amb = i.color.rgb;
            const float3 enh_amb_lin = enh_lin(enh_amb);
            float3 enh_acc = AMBIENT_TERM(enh_amb_lin * enh_sky(g_enh));
            enh_add_light(i.lit_light, 0u, true, 2u, true, true, i.lit_eye, enh_amb, enh_amb_lin, enh_acc);
            enh_add_light(i.lit_light, 1u, true, 2u, false, true, i.lit_eye, enh_amb, enh_amb_lin, enh_acc);
            enh_acc *= enh_sky_reflection(g_enh, enh_amb_lin);
            lit0.rgb = enh_mat * enh_srgb(enh_shoulder(max(enh_acc, 0.0)));
        }
        lit0.a = m[10].a * saturate((m[11].a * 255.0 + light_term(i.lit_light, 2u, 3u, 2u, i.lit_eye, g_enh.N).a) / 255.0);
    } else {
        lit0.rgb = i.color.rgb * saturate((AMBIENT_TERM(i.color.rgb) * 255.0 + light_term(i.lit_light, 0u, 3u, 2u, i.lit_eye, g_enh.N).rgb + light_term(i.lit_light, 1u, 3u, 2u, i.lit_eye, g_enh.N).rgb) / 255.0);
        lit0.a = m[10].a * saturate((AMBIENT_TERM(m[11].a) * 255.0 + light_term(i.lit_light, 2u, 3u, 2u, i.lit_eye, g_enh.N).a) / 255.0);
    }
    i.color = lit0;
    float4 prev = float4(1.0, 1.0, 1.0, 1.0);
    float4 r0 = m[0];
    float4 r1 = m[1];
    float4 r2 = m[2];
    const float3 warp0 = TEX(0).Sample(SAMP(0), (i.uv0 * m[3].xy) / m[4].zw).abg * 255.0;
    {
        const float4 ras = i.color.rgba;
        const float3 k = m[5].rgb;
        const float ka = m[5].a;
        const float3 rc = saturate((lerp(k.rgb, low8(r0.rgb), ras.rgb)));
        const float ra = saturate((lerp(ka, 0.0, ras.a)) * 2.0);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(0, float4(rc, ra))
    }
    {
        const float4 t = TEX(1).Sample(SAMP(1), (i.uv0 * m[3].xy) / m[3].zw).rgba;
        const float3 rc = (prev.aaa + lerp(r2.rgb, prev.rgb, t.rgb));
        const float ra = saturate((0.0));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(1, float4(rc, ra))
    }
    {
        const float3 sv = warp0 - float3(128.0, 128.0, 128.0);
        const float2 base = (i.uv1 * m[6].xy) / m[6].zw;
        const float2 warped = base + float2(dot(m[7].xyz, sv), dot(m[8].xyz, sv)) / m[6].zw;
        const float4 t = ENV_FETCH(enh_env(TEX(2).Sample(SAMP(2), warped).rgba));
        const float4 ras = i.color.rgba;
        const float3 rc = saturate((prev.rgb + lerp(ras.rgb, r1.rgb, t.rgb) - 128.0 / 255.0) * 2.0);
        const float ra = (ras.a);
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(2, float4(rc, ra))
    }
    {
        const float4 t = TEX(3).Sample(SAMP(3), i.uv2).rgba;
        const float3 k = m[9].rgb;
        const float3 rc = saturate((prev.rgb + t.rgb * k.rgb));
        const float ra = saturate((prev.a));
        prev.rgb = rc;
        prev.a = ra;
        NATIVE_STAGE(3, float4(rc, ra))
    }
    prev = float4(prev.rgb, prev.a);
    if (enh_on()) prev.rgb = enh_finish(prev.rgb, g_enh);
    PROGRAM_RETURN(float4(max(prev.rgb, 0.0), saturate(prev.a)));
}
