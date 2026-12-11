// SPDX-License-Identifier: GPL-3.0-only
// The guides an outside denoiser that takes the composited picture reads (DLSS Ray
// Reconstruction through Streamline), written only while the tracer hands its signals over raw (g_more.z bit 2048),
// from the surface pass's images of this frame, at the picture's size:
//   diffuse albedo: lobes.diffuse, the base the diffuse light is shown on (the composite's base x keep: S.base in
//     linear light, (1 - metal)(1 - lobes.mirror)); white where the sky is and on a surface that shows itself;
//   specular albedo: lobes.mirror, the split sum's F0 A + B with the multiple-scattering lobe (shade_core.hlsli
//     shade_lobes on the pixel's material, rt_mirror.hlsli mirror_material), the weight the composite puts on R
//     (rt_reflect_out.hlsl); 0 at the sky;
//   normal and roughness: the shading normal in the world (S.normal's, whole, where g_pass.w bit 1 says it is bound at
//     t13; else the guide's packed one; rows of the eye-to-world turn in g_pass_value), roughness in w (Streamline's
//     packed mode);
//   the reflection ray's length (R raw's a; 0 where nothing reflects or the reflections pass did not run: g_pass.w
//     bit 0 says it ran; 65504 where it met nothing and where no surface is, the guide's sky value);
//   the bounce ray's length (I raw's g at half size, rt_indirect.hlsl, where g_pass.w bit 2 says it ran and is bound at t14;
//     65504 where none and at the sky): DLSS-RR's diffuse hit distance;
//   the reflection's motion (rg: where the reflected point, seen at the surface's distance plus the reflection ray's
//     length along the eye's ray, stood in the picture before, less where it stands: the mirror's own image moves as
//     the camera does, not as the surface): DLSS-RR's specular motion vectors, so water and mirrors stay sharp.
// Where the clear layer covers (water, glass, ice in front of the opaque surface: g_pass.w bit 3, its guide's a), the
// picture the denoiser takes holds that layer drawn over the opaque one (RenderCore::rt_clear_over, before the
// upscaler), so the guides there are the layer's: its shading normal (the waves') and roughness, its specular albedo
// Fresnel's share at its index (Schlick, as rt_clear.hlsl weighs its mirror), the diffuse albedo the opaque surface's
// seen through the rest, and its reflection's length unknown (rt_clear.hlsl keeps none): the sky's value, its
// reflection's motion that of an image far off, so a calm sheet's mirror stays sharp as the camera turns. Over the
// open sky (a bubble, a dome or a globe with nothing opaque behind it) the layer's guides stand alone, the diffuse
// albedo the sky's white seen through the rest: the sky's guides there told the denoiser there was no surface, and it
// smeared the film and the glass with the sky behind.
// Built as rt_metalfx_guides.hlsl (RT_GUIDES_METALFX) for MetalFX's MTLFXTemporalDenoisedScaler: the normal (rgb) and
// the roughness (u6) apart, the rest the same.
// The albedos in linear light in a UNORM target (the DLSS-RR Integration Guide 3.4.1-3.4.2: sRGB formats unsupported).
#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_mirror.hlsli"  // mirror_material: the composite's own lobes

Texture2D<float4> g_material : register(t9);   // S.material: r roughness, b the class and its flags (bytes)
Texture2D<float4> g_base : register(t10);      // S.base
Texture2D<float4> g_guide : register(t11);     // eye distance, the object's slot, the normal packed (a 0: no surface)
Texture2D<float4> g_reflect_raw : register(t12);  // R raw: a the ray's length (0 none, -1 not traced)
Texture2D<float4> g_normals : register(t13);     // S.normal: rg the shading normal (rt_oct), where g_pass.w bit 1
RT_FORMAT(rgba8) RWTexture2D<float4> g_diffuse : register(u0);
RT_FORMAT(rgba8) RWTexture2D<float4> g_specular : register(u1);
RT_FORMAT(rgba16f) RWTexture2D<float4> g_normal_roughness : register(u2);
RT_FORMAT(r16f) RWTexture2D<float> g_hit : register(u3);
Texture2D<float4> g_indirect_raw : register(t14);  // I raw: g the bounce ray's length, where g_pass.w bit 2
RT_FORMAT(r16f) RWTexture2D<float> g_diffuse_hit : register(u4);
RT_FORMAT(rg16f) RWTexture2D<float2> g_specular_motion : register(u5);
#if RT_GUIDES_METALFX
RT_FORMAT(r16f) RWTexture2D<float> g_roughness : register(u6);
#endif
ByteAddressBuffer g_items : register(t1);      // the item table (rt_common.hlsli's): word 15 bits 12-19 the index
Texture2D<uint2> g_item_map : register(t6);    // the pixel's item, from 1
Texture2D<float4> g_guide2 : register(t15);    // the clear layer's guide (a 0: none), where g_pass.w bit 3
Texture2D<float4> g_normals2 : register(t16);  // its shading normal (rg rt_oct, the waves')
Texture2D<float4> g_material2 : register(t17); // its material: r roughness
Texture2D<float2> g_layer_item2 : register(t18);  // its item from 1, in two halves (rt_surface.hlsl g_layer_item)

static const float kRrFarImage = 100000.0f;  // a reflection of unknown length: its image this far along the eye's ray

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    uint width, height;
    g_diffuse.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int3 here = int3(id.xy, 0);
    const float4 guide = g_guide.Load(here);
    const float4 guide2 = (g_pass.w & 8u) != 0u ? g_guide2.Load(here) : float4(0.0f, 0.0f, 0.0f, 0.0f);
    const bool layer = guide2.a != 0.0f && (guide.a == 0.0f || guide2.r < guide.r);
    if (guide.a == 0.0f && !layer) {
        g_diffuse[id.xy] = float4(1.0f, 1.0f, 1.0f, 1.0f);
        g_specular[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
        g_normal_roughness[id.xy] = float4(0.0f, 0.0f, 0.0f, 1.0f);
        g_hit[id.xy] = kNoOccluder;  // the sky: FP16_MAX (DLSS-RR Integration Guide 3.4.9)
        g_diffuse_hit[id.xy] = kNoOccluder;
        g_specular_motion[id.xy] = float2(0.0f, 0.0f);
#if RT_GUIDES_METALFX
        g_roughness[id.xy] = 1.0f;
#endif
        return;
    }
    const float3 look = normalize(rt_eye_ray(g_ray, float2(id.xy) + 0.5f));
    // The opaque surface's guides; over the sky (the clear layer alone covers) the sky's white seen through it.
    float3 diffuse = float3(1.0f, 1.0f, 1.0f);
    float3 specular = float3(0.0f, 0.0f, 0.0f);
    float3 guide_normal = float3(0.0f, 0.0f, 0.0f);
    float guide_roughness = 1.0f;
    float hit = kNoOccluder;
    float image_at = 0.0f;  // the reflected image's distance past the surface, for its motion
    float surface_at = guide.r;
    if (guide.a != 0.0f) {
        const float4 material = g_material.Load(here);
        const float3 base = g_base.Load(here).rgb;
        const float roughness = material.r;
        // The shading normal whole (the water's ripple too), else the guide's packed one.
        const float3 eye_normal = (g_pass.w & 2u) != 0u ? rt_unoct(g_normals.Load(here).rg) : rt_unpack_normal(guide.a);
        const uint bits = uint(material.b * 255.0f + 0.5f);
        const uint item = g_item_map.Load(here).x;
        const uint word15 = item != 0u ? g_items.Load(g_at.x + (item - 1u) * kItemBytes + 60u) : 0u;
        const ShadeMaterial m = mirror_material(bits, roughness, material.g, base, word15);
        const ShadeLobes lobes = shade_lobes(m, max(dot(eye_normal, -look), kShadeNvLeast));
        const bool lit = mirror_lit(bits);
        hit = (g_pass.w & 1u) != 0u ? max(g_reflect_raw.Load(here).a, 0.0f) : 0.0f;
        diffuse = lit ? saturate(lobes.diffuse) : float3(1.0f, 1.0f, 1.0f);
        specular = lit ? saturate(lobes.mirror) : float3(0.0f, 0.0f, 0.0f);
        guide_normal = normalize(float3(dot(g_pass_value[0].xyz, eye_normal), dot(g_pass_value[1].xyz, eye_normal),
                                        dot(g_pass_value[2].xyz, eye_normal)));
        guide_roughness = roughness;
        image_at = hit;
    }
    if (layer) {
        const float3 n2 = rt_unoct(g_normals2.Load(here).rg);
        const float2 halves = g_layer_item2.Load(here);
        const uint item2 = uint(halves.x + 0.5f) | uint(halves.y + 0.5f) << 10u;
        const uint ior_bits = item2 != 0u ? g_items.Load(g_at.x + (item2 - 1u) * kItemBytes + 60u) >> 12u & 255u : 0u;
        const float ior = ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : 1.333f;
        const float f0 = ((ior - 1.0f) / (ior + 1.0f)) * ((ior - 1.0f) / (ior + 1.0f));
        const float c = saturate(abs(dot(n2, look)));
        const float f = f0 + (1.0f - f0) * pow(1.0f - c, 5.0f);
        diffuse *= 1.0f - f;
        specular = float3(f, f, f);
        guide_normal = normalize(float3(dot(g_pass_value[0].xyz, n2), dot(g_pass_value[1].xyz, n2), dot(g_pass_value[2].xyz, n2)));
        guide_roughness = saturate(g_material2.Load(here).r);
        hit = kNoOccluder;
        image_at = kRrFarImage;
        surface_at = guide2.r;
    }
    // In linear light, as the specular guide and the radiance they divide (S.base holds the colour encoded).
    g_diffuse[id.xy] = rt_finite(float4(diffuse, 1.0f));
    g_specular[id.xy] = rt_finite(float4(specular, 1.0f));
#if RT_GUIDES_METALFX
    g_normal_roughness[id.xy] = rt_finite(float4(guide_normal, 0.0f));
    g_roughness[id.xy] = rt_finite(guide_roughness);
#else
    g_normal_roughness[id.xy] = rt_finite(float4(guide_normal, guide_roughness));
#endif
    // A miss is kNoOccluder in R raw (rt_reflect.hlsl), FP16_MAX: the guide's own sky value (DLSS-RR 3.4.9).
    g_hit[id.xy] = rt_finite(min(hit, kNoOccluder));
    // I raw is at half size (rt_indirect.hlsl): the pixel's own half-size pixel.
    g_diffuse_hit[id.xy] =
        rt_finite((g_pass.w & 4u) != 0u && guide.a != 0.0f ? min(max(g_indirect_raw.Load(int3(id.xy / 2u, 0)).g, 0.0f), kNoOccluder) : kNoOccluder);
    // The reflected point's motion: the virtual image of what the mirror shows stands along the eye's ray at the
    // surface's distance plus the ray's length; where it stood the frame before (the camera's move, g_before), less
    // where it stands. None where nothing reflects or the reflection met nothing.
    // The surface's point is the eye's ray times its distance along -z (guide r, as rt_surface.hlsl S.at), the image
    // `image_at` past it along the unit ray. By the unit ray times the depth the point stood short by the ray's length
    // off the axis (C3). kRrFarImage (the clear layer's mirror, past kNoOccluder) moves as the far scene does: with the
    // test against kNoOccluder alone water, glass and ice gave DLSS-RR no specular motion at all.
    float2 specular_motion = float2(0.0f, 0.0f);
    if (image_at > 0.0f && (image_at < kNoOccluder || image_at == kRrFarImage)) {
        const float3 seen_at = rt_eye_ray(g_ray, float2(id.xy) + 0.5f) * surface_at + look * image_at;
        const float4 h = float4(seen_at, 1.0f);
        const float3 before = float3(dot(g_before[0], h), dot(g_before[1], h), dot(g_before[2], h));
        if (before.z < -1.0f) {
            const float away_before = -before.z;
            const float2 was = float2((before.x / away_before - g_ray_before.y) / g_ray_before.x,
                                      (before.y / away_before - g_ray_before.w) / g_ray_before.z);
            specular_motion = was - (float2(id.xy) + 0.5f);
        }
    }
    g_specular_motion[id.xy] = rt_finite(specular_motion);
}
