// SPDX-License-Identifier: GPL-3.0-only
// The particle material's vertex stage for instanced draws (NEBULA_ITEM_INSTANCES): each instance is a particle
// (NebulaParticleInstance, ten rows from the instance table's z), each six vertices a quad of it (twelve for a crossed
// shape). A corner's place in the particle and its coordinates come from the quad tables (the game's jpa_pos and jpa_crd,
// computed) at the draw's first entries (params.w, test.w); the particle's matrices now and a game frame ago take it into the world,
// where it stands at the presented frame's time. The pixel stage is particle.hlsl's.
#define NATIVE_OWN_VERTEX 1
#include "particle.hlsl"

#include "particle_quads.hlsli"

struct ParticleVertexIn {
    uint vertex : SV_VertexID;
    uint instance : SV_InstanceID;
};

NativeVaryings native_vs(ParticleVertexIn input) {
    const uint at = instances[draw_first_instance].z + input.instance * 10u;
    const uint quad = input.vertex / 6u;
    const uint corner = quad_corner(input.vertex - quad * 6u);
    const float4 p = float4(quad_place(uint(material.params.w) + quad * 72u + corner), 1.0);
    const float2 st = quad_coord(uint(material.test.w) + corner);
    const uint4 words = asuint(rows[at + 9u]);
    float2 uv = st;
    float q = 1.0;
    if (words.z == 1u) {
        const float4 c = float4(st, 1.0, 1.0);
        uv = float2(dot(rows[at + 6u], c), dot(rows[at + 7u], c));
    } else if (words.z == 2u) {
        uv = float2(dot(rows[at + 6u], p), dot(rows[at + 7u], p));
        q = dot(rows[at + 8u], p);
    }
    const float3 now = particle_times(at, p);
    const float3 was = particle_times(at + 3u, p);
    const Place place = native_place_moved(lerp(was, now, view_scale.y), lerp(was, now, view_scale.z), 0u, 0u);
    NativeVaryings o = (NativeVaryings)0;
    PLACE_OUT(o, place);
    particle_out(uv, q, st, particle_color(words.x), particle_color(words.y), o);
    return o;
}
