// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The opaque layer's specular picture (rt_apply.hlsl adds it to the light on the body): rgb what the surface's faces mirror, its own and its clear coat's: their
// shares of even light (pbr_mirrors) times what they see, and the sun's highlight; a what they leave of white light (1 where the surface has no such face).
//   What they see comes over what the surface mirrors, so it is multiplied by that here, once: the reflections, with the sky's and the bounce's light where no lobe
//   is traced, and the lamps' highlights, as the denoiser leaves them or, where another denoiser follows, as this frame's rays have them (rt_raw_hold.hlsl).
//   The sun's highlight: the closure's own lobes widened by the disc (pbr_lit_by), times the sun's light on a face square to it and its visibility V. It is the
//   sun's mirror image: no ray adds the disc.
// The surface is the pixel's whole one (rt_mirror.hlsli mirror_surface). One that shows itself (emissive, painted) has no face: 0. Glass and water on the second
// layer are rt_transmit.hlsl's and rt_clear.hlsl's.
// It is a pass of its own: the composite holds a whole hit's shading, and beside that these sums take the card a millisecond more at 4K.
// Pass constants: g_pass.w bit 1 the raw highlights are bound (t14), bit 2 the raw I (t16), bit 3 the raw R (t17), bit 4 the sun's V (t15; its part off: V estimated
// from the light about, rt_untraced_v), bit 5 the denoiser's two (t9, t18): the raw ones are not read, bit 6 V is in the denoiser's form (rt_nrd_words.hlsli), bit 7 the
// light on what the screen shows is written too (u1, LightSeen): the denoised light on the body, a word a pixel, which the next frame's rays that meet such a thing
// take from there (rt_shade.hlsli rt_screen_cache_before); kNoLight where no surface is and on one that shows itself.
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"

Texture2D<float4> g_specular : register(t9);  // SpecularOut (rt_nrd_words.hlsli): R (I where no lobe is traced) and the lamps' highlights over what the surface mirrors
Texture2D<float4> g_guide : register(t10);
Texture2D<float4> g_normals : register(t11);
Texture2D<float4> g_material : register(t12);
Texture2D<float4> g_base : register(t13);
Texture2D<uint> g_lights_spec : register(t14);  // the lamps' highlights raw (rt_lights.hlsl), over what the surface mirrors
Texture2D<float4> g_sun_v : register(t15);      // V as traced, or as the denoiser leaves it (SunOut): bit 6
Texture2D<uint> g_bounce : register(t16);       // I raw (rt_indirect.hlsl)
Texture2D<uint> g_reflect : register(t17);      // R raw (rt_reflect.hlsl)
Texture2D<float4> g_diffuse : register(t18);    // DiffuseOut: the lamps' and the bounce's light in one
RT_FORMAT(rgba16f) RWTexture2D<float4> g_mirror : register(u0);
RT_FORMAT(r32ui) RWTexture2D<uint> g_seen : register(u1);
ByteAddressBuffer g_items : register(t1);    // the item table (rt_common.hlsli's)
#include "rt_wide.hlsli"
Texture2D<uint2> g_item_map : register(t6);  // the pixel's item, from 1
#include "rt_ambient.hlsli"
#include "rt_mirror.hlsli"
#include "rt_denoise_common.hlsli"  // denoise_raw
#include "rt_nrd_words.hlsli"

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_mirror.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const int3 here = int3(pixel, 0);
    const float4 guide = g_guide.Load(here);
    const float4 material = g_material.Load(here);
    if ((g_pass.w & 128u) != 0u) {
        g_seen[id.xy] = guide.a == 0.0f || rt_takes_none(material.b) ? kNoLight : denoise_packed(nrd_light_of(g_diffuse.Load(here)));
    }
    if (guide.a == 0.0f || !mirror_lit(uint(material.b * 255.0f + 0.5f)) || (g_more.z & 128u) != 0u) {  // bit 7: the emitters alone
        g_mirror[id.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        return;
    }
    const float4 normals = g_normals.Load(here);
    const float3 look = normalize(rt_eye_ray(g_ray, float2(pixel) + 0.5f));
    const float3 smooth_ = rt_unoct(normals.rg);
    const float3 n = dot(smooth_, look) < 0.0f ? smooth_ : rt_unoct(normals.ba);  // toward the eye; else its flat face stands in
    const uint item = g_item_map.Load(here).x;
    const PbrSurface made = mirror_surface(item, material, g_base.Load(here).rgb);
    const PbrLook shares = mirror_look(item, made, -dot(n, look), 0.0f, kRtFlat);
    const float3 mirrors = pbr_mirrors(shares);
    // What the faces see, and the light from every side.
    float3 seen, about = max(g_sky_light.rgb, 0.0f);
    [branch] if ((g_pass.w & 32u) != 0u) {
        seen = nrd_light_of(g_specular.Load(here));
        about = nrd_light_of(g_diffuse.Load(here));
    } else {
        uint across, high;
        g_guide.GetDimensions(across, high);
        const int2 size = int2(across, high);
        [branch] if ((g_pass.w & 4u) != 0u) {
            const uint bounce = denoise_raw(g_bounce, g_guide, pixel, guide, size);
            about = bounce < kNoLobe ? denoise_light(bounce) : about;
        }
        seen = about;
        [branch] if ((g_pass.w & 8u) != 0u) {
            const uint mirror = denoise_raw(g_reflect, g_guide, pixel, guide, size);
            seen = mirror < kNoLobe ? denoise_light(mirror) : seen;
        }
        [branch] if ((g_pass.w & 2u) != 0u) {
            seen += denoise_light(denoise_raw(g_lights_spec, g_guide, pixel, guide, size));
        }
    }
    // The sun's, less what the surface's own relief keeps from it (the material's alpha: a height map's horizon, 0 for a
    // surface with none), as the body takes it (rt_apply.hlsl); the mirror's own light above is the sky's, not the sun's.
    const float4 kept = g_sun_v.Load(here);
    const float3 v = ((g_more.z & 1u) != 0u && (g_pass.w & 16u) != 0u ? ((g_pass.w & 64u) != 0u ? nrd_sun_of(kept) : saturate(kept.rgb)) : rt_untraced_v(about)) * (1.0f - material.a);
    float3 to_eye, to_sun;
    rt_in_frame(n, -look, rt_sun_about(n), to_eye, to_sun);
    const PbrTurn turn = mirror_turn(g_guide, g_normals, pixel, guide, n);
    to_eye = pbr_turned(to_eye, turn);
    to_sun = pbr_turned(to_sun, turn);
    const PbrSurface lit = pbr_lit_on(made, g_sun.w, turn.by);
    const PbrLook wide = pbr_look_lit(lit, shares);
    // The paint's own broad highlight is a veil too, and goes with what it mirrors; its coat's sharp one stays the sun's.
    // A planet that lights a stage is in the mirror's own picture, as bright as the eye sees it. Its light on top of that, a highlight as
    // wide as it is, lay as a grey veil over all paint and made black grey; metal, whose colour is its mirror, keeps it.
    const float shines = rt_body_wide(g_sun.w) ? made.metalness : 1.0f;
    const float3 sun = kPbrPi * g_sun_light.rgb * v * shines, broad = pbr_light_mirror(lit, wide, to_eye, to_sun) * sun;
    const float3 sharp = pbr_light_coat(lit, wide, to_eye, to_sun) * sun;
    g_mirror[id.xy] = rt_finite(float4(mirror_in_paint(made, shares, mirrors * seen + broad, about) + sharp, saturate(1.0f - pbr_luminance(mirrors))));
}
