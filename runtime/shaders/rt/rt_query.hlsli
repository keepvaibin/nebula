// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer's one ray-query form for every back end, from one source (audit 02 §11.6, G-14):
//  - DXIL, shader model 6.9 (dxc -T cs_6_9 -D NEBULA_SM69): RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS, so a structure
//    built over an opacity micromap (rt_backend_d3d12.cpp, D3D12_RAYTRACING_TIER_1_2) decides its opaque and its
//    transparent micro-triangles in the hardware and asks only where the micromap says it cannot tell;
//  - DXIL, shader model 6.6 (dxc -T cs_6_6, today's profile): the same query without the flag. A device under 6.9
//    traces the same structures with every cutout candidate asked;
//  - SPIR-V (dxc -T cs_6_6 -spirv -fspv-target-env=vulkan1.2): Vulkan takes a micromap from the structure's build
//    (VK_EXT_opacity_micromap) and wants no flag in the shader, so the form is 6.6's whatever NEBULA_SM69 says;
//  - MSL: SPIRV-Cross's translation of that SPIR-V (intersection_query, Proceed as next()). Metal has no micromaps;
//    every candidate is asked.
// Never RAY_FLAG_FORCE_OMM_2_STATE: an unknown micro-triangle always reaches the caller's alpha test, so the four
// outputs make the same hits and only their speed differs. A micromap is baked conservatively (omm_bake.rs): a
// micro-triangle is opaque only where every texel of every level the hit can sample passes, transparent only where
// every one fails, else unknown; what a material's alpha cannot be known from its map alone (vertex alpha, lit alpha,
// an animated register) is unknown everywhere it varies.
//
// A pass that walks candidates includes this file after defining what a candidate is to it:
//     bool rt_query_candidate(RtQueryCandidate c) { ... }  // true: the candidate is a hit (commit it)
// and calls rt_query_nearest or rt_query_any. A pass that needs no candidate test (all opaque) uses NEBULA_RAY_QUERY
// directly.
#ifndef NEBULA_RT_QUERY_HLSLI
#define NEBULA_RT_QUERY_HLSLI

#if defined(NEBULA_SM69) && !defined(__spirv__)
#define NEBULA_RAY_QUERY(ray_flags) RayQuery<ray_flags, RAYQUERY_FLAG_ALLOW_OPACITY_MICROMAPS>
static const bool kRtQueryMicromaps = true;
#else
#define NEBULA_RAY_QUERY(ray_flags) RayQuery<ray_flags>
static const bool kRtQueryMicromaps = false;
#endif

// What a non-opaque candidate is: the instance's id (its item, rt_scene.h id_mask's low bits), the geometry and the
// triangle within its structure, where on it the ray met it, how far, and whether its front faces the ray.
struct RtQueryCandidate {
    uint instance_id;
    uint instance_index;
    uint geometry;
    uint primitive;
    float2 barycentrics;
    float t;
    bool front;
};

// What the walk met: its committed triangle, or none.
struct RtQueryHit {
    bool hit;
    uint instance_id;
    uint instance_index;
    uint geometry;
    uint primitive;
    float2 barycentrics;
    float t;
    bool front;
};

bool rt_query_candidate(RtQueryCandidate c);

// The candidate the walk stands at: the same reads in every output.
#define NEBULA_RT_QUERY_CANDIDATE(q, c)                         \
    (c).instance_id = (q).CandidateInstanceID();               \
    (c).instance_index = (q).CandidateInstanceIndex();         \
    (c).geometry = (q).CandidateGeometryIndex();               \
    (c).primitive = (q).CandidatePrimitiveIndex();             \
    (c).barycentrics = (q).CandidateTriangleBarycentrics();    \
    (c).t = (q).CandidateTriangleRayT();                       \
    (c).front = (q).CandidateTriangleFrontFace()

// The walk: each non-opaque candidate goes to rt_query_candidate, a hit committed. With a micromap only its unknown
// micro-triangles arrive here; without one (6.6, Metal, a structure without a micromap) every candidate of a
// non-opaque instance does. Procedural primitives are never in the tracer's structures.
#define NEBULA_RT_QUERY_WALK(q)                                                        \
    while ((q).Proceed()) {                                                            \
        if ((q).CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {                    \
            RtQueryCandidate rt_query_c;                                               \
            NEBULA_RT_QUERY_CANDIDATE(q, rt_query_c);                                  \
            if (rt_query_candidate(rt_query_c)) {                                      \
                (q).CommitNonOpaqueTriangleHit();                                      \
            }                                                                          \
        }                                                                              \
    }

#define NEBULA_RT_QUERY_RESULT(q, h)                                       \
    (h).hit = (q).CommittedStatus() == COMMITTED_TRIANGLE_HIT;             \
    (h).instance_id = (h).hit ? (q).CommittedInstanceID() : 0u;            \
    (h).instance_index = (h).hit ? (q).CommittedInstanceIndex() : 0u;      \
    (h).geometry = (h).hit ? (q).CommittedGeometryIndex() : 0u;            \
    (h).primitive = (h).hit ? (q).CommittedPrimitiveIndex() : 0u;          \
    (h).barycentrics = (h).hit ? (q).CommittedTriangleBarycentrics() : 0.0f.xx; \
    (h).t = (h).hit ? (q).CommittedRayT() : 0.0f;                          \
    (h).front = (h).hit ? (q).CommittedTriangleFrontFace() : false

// The nearest hit along `ray` among instances whose mask meets `mask`. `cull_back`: back faces as the views see them
// (rt_scene.h Faces) are passed over.
RtQueryHit rt_query_nearest(RaytracingAccelerationStructure scene, RayDesc ray, uint mask, bool cull_back) {
    RtQueryHit h;
    if (cull_back) {
        NEBULA_RAY_QUERY(RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_CULL_BACK_FACING_TRIANGLES) q;
        q.TraceRayInline(scene, RAY_FLAG_NONE, mask, ray);
        NEBULA_RT_QUERY_WALK(q);
        NEBULA_RT_QUERY_RESULT(q, h);
    } else {
        NEBULA_RAY_QUERY(RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES) q;
        q.TraceRayInline(scene, RAY_FLAG_NONE, mask, ray);
        NEBULA_RT_QUERY_WALK(q);
        NEBULA_RT_QUERY_RESULT(q, h);
    }
    return h;
}

// Whether anything stands along `ray` (a shadow ray: the first hit ends the walk).
bool rt_query_any(RaytracingAccelerationStructure scene, RayDesc ray, uint mask) {
    NEBULA_RAY_QUERY(RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES | RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH) q;
    q.TraceRayInline(scene, RAY_FLAG_NONE, mask, ray);
    NEBULA_RT_QUERY_WALK(q);
    return q.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

#endif  // NEBULA_RT_QUERY_HLSLI
