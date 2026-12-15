// SPDX-License-Identifier: GPL-3.0-only
// Where a ray that leaves a surface starts (audit 02 4.3; the CPU's form, which the tests hold this to:
// galaxy/render/rt/rt_offset.h).
//  - offset_ray: Wachter and Binder 2019 (Ray Tracing Gems ch. 6): the hit moved along the geometric normal by integer
//    float steps of each coordinate (correct at every distance: the move scales with the coordinate's exponent), a fixed
//    small move near the origin. With it a ray starts at TMin 0: no distance-scaled skin, no lift constants.
//  - offset_ray_toward: the geometric normal turned to the side the new ray travels (reflection or transmission); the
//    shading normal decides shading, never the side a ray leaves from.
//  - terminator_lift: Hanika 2021 (Ray Tracing Gems II ch. 4): a shadow ray's start lifted off the flat facet toward the
//    round surface the vertex normals describe, outward only, for rays on the shading normal's front side; nothing where
//    the vertex normals are the facet's (a crease or a flat face: no leak across it).
//  - chiang_factor: Chiang, Li and Burley 2019: the shading normal's light faded smoothly to nothing where the
//    geometric surface turns away from the light.
//  - rt_record_thin: the THIN flag from the cooked material record's transport (pbr surface word 0 bits 30-31), never
//    from the draw's cull state.
#ifndef NEBULA_RT_OFFSET_HLSLI
#define NEBULA_RT_OFFSET_HLSLI

static const float kOffsetOrigin = 1.0f / 32.0f;
static const float kOffsetFloatScale = 1.0f / 65536.0f;
static const float kOffsetIntScale = 256.0f;

float3 offset_ray(float3 p, float3 n) {
    const int3 of_i = int3(kOffsetIntScale * n);
    const float3 p_i = asfloat(asint(p) + select(p < 0.0f, -of_i, of_i));
    return select(abs(p) < kOffsetOrigin, p + kOffsetFloatScale * n, p_i);
}

// The start of a ray of direction `dir` leaving hit `p` of geometric normal `ng` (unit), on the side it travels to.
float3 offset_ray_toward(float3 p, float3 ng, float3 dir) {
    return offset_ray(p, dot(ng, dir) >= 0.0f ? ng : -ng);
}

// Hanika's lift of `p` (barycentrics `b`) among corners `a` with unit vertex normals `n`.
float3 terminator_lift(float3 p, float3 a[3], float3 n[3], float3 b) {
    float3 lifted = p;
    [unroll] for (uint i = 0u; i < 3u; ++i) {
        const float under = min(0.0f, dot(p - a[i], n[i]));
        lifted -= b[i] * under * n[i];
    }
    return lifted;
}

// A shadow ray's start toward `wi`: lifted (Hanika) where the light is on the shading normal's front side, then moved
// off the surface along the geometric normal on the ray's side (Wachter-Binder).
float3 shadow_ray_start(float3 p, float3 ng, float3 ns, float3 wi, float3 a[3], float3 n[3], float3 b) {
    const float3 start = dot(ns, wi) > 0.0f ? terminator_lift(p, a, n, b) : p;
    return offset_ray_toward(start, ng, wi);
}

float chiang_factor(float3 ng, float3 ns, float3 wi) {
    const float ng_wi = dot(ng, wi), ns_wi = dot(ns, wi), ng_ns = dot(ng, ns);
    if (!(ng_wi > 0.0f) || !(ns_wi > 0.0f) || !(ng_ns > 0.0f)) {
        return ng_wi > 0.0f && ns_wi > 0.0f ? 1.0f : 0.0f;
    }
    const float g = min(1.0f, ng_wi / (ns_wi * ng_ns));
    return -g * g * g + g * g + g;
}

// An item's word 18 (byte 72) names its record: this bit, and the record's number under it.
static const uint kRtRecordFlag = 1u << 31u;
// A record's scatter (surface_record.hlsli pbr_open: c.y), its byte in the 64; its low 27 bits 0 where none wanders.
static const uint kRtRecordScatter = 36u;
bool rt_record_scatters(uint word) { return (word & 0x7FFFFFFu) != 0u; }

bool rt_record_thin(uint word0) { return (word0 >> 30u) == 1u; }

#endif
