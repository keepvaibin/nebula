// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The one form of every ray query of the tracer's passes, for every back end, from one source (audit 02 §11.6, G-14):
//  - DXIL, shader model 6.6 (dxc -T cs_6_6), the Direct3D 12 back end's: every cutout candidate asked;
//  - DXIL, shader model 6.9 (dxc -T cs_6_9 -D NEBULA_SM69): RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS, by which a structure built over an opacity
//    micromap decides in the hardware. No build makes it (slower as a whole: rt_backend_d3d12.cpp's head); the checks keep it compiling;
//  - SPIR-V (dxc -T cs_6_6 -spirv -fspv-target-env=vulkan1.2): Vulkan takes a micromap from the structure's build
//    (VK_EXT_opacity_micromap) and wants no flag in the shader, so the form is 6.6's whatever NEBULA_SM69 says;
//  - MSL: SPIRV-Cross's translation of that SPIR-V (intersection_query, Proceed as next()). Metal has no micromaps;
//    every candidate is asked.
// The tracer's structures hold triangles alone: DXIL's queries say so (RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES), and a driver leaves the boxes'
// half out of the walk. In SPIR-V the word needs a feature of its own (rayTraversalPrimitiveCulling), which not every device has.
// Never RAY_FLAG_FORCE_OMM_2_STATE: an unknown micro-triangle always reaches the caller's alpha test, so the four
// outputs make the same hits and only their speed differs. A micromap is baked conservatively (omm_bake.rs): a
// micro-triangle is opaque only where every texel of every level the hit can sample passes, transparent only where
// every one fails, else unknown; what a material's alpha cannot be known from its map alone (vertex alpha, lit alpha,
// an animated register) is unknown everywhere it varies.
#ifndef NEBULA_RT_QUERY_HLSLI
#define NEBULA_RT_QUERY_HLSLI

#if defined(__spirv__)
#define NEBULA_RAY_QUERY(ray_flags) RayQuery<(ray_flags)>
#elif defined(NEBULA_SM69)
#define NEBULA_RAY_QUERY(ray_flags) RayQuery<(ray_flags) | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES, RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS>
#else
#define NEBULA_RAY_QUERY(ray_flags) RayQuery<(ray_flags) | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES>
#endif

#endif  // NEBULA_RT_QUERY_HLSLI
