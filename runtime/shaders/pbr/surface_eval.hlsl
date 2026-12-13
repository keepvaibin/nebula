// SPDX-License-Identifier: GPL-3.0-only
// The shared shading run on the GPU over a list of cases, for the importer's contact sheets and the parity run: `surface`
// opens a cooked record and answers one look and one light; `display` takes a scene colour to the display's codes. What
// it answers is what galaxy/render/pbr's C++ answers for the same case (runtime/src/render/pbr/pbr_tests.cpp).
#include "display_transform.hlsli"
#include "surface_record.hlsli"

struct SurfaceCase {
    float3 v;          // in the surface's frame: z the normal, x the tangent
    uint record;
    float3 l;
    float thickness;
    float bend;
    float3 spare;
};
struct SurfaceAnswer {
    float3 light;      // pbr_light for a light of unit irradiance
    float coat;
    float3 even;       // what the surface sends back in an even white room
    float spare;
};
struct DisplayCase {
    float3 scene;
    float peak;
    float3 spare;
    float paper;
};
struct DisplayAnswer {
    float4 sdr;
    float4 pq;
};

ByteAddressBuffer records_ : register(t0);
StructuredBuffer<SurfaceCase> surfaces_ : register(t1);
StructuredBuffer<DisplayCase> displays_ : register(t2);
RWStructuredBuffer<SurfaceAnswer> surface_answers_ : register(u0);
RWStructuredBuffer<DisplayAnswer> display_answers_ : register(u1);

[numthreads(64, 1, 1)]
void surface(uint3 id : SV_DispatchThreadID) {
    uint count, stride;
    surfaces_.GetDimensions(count, stride);
    if (id.x >= count) {
        return;
    }
    const SurfaceCase c = surfaces_[id.x];
    const PbrSurface s = pbr_open(pbr_load_record(records_, c.record));
    const PbrLook look = pbr_look(s, c.v.z, c.thickness, c.bend);
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    SurfaceAnswer a;
    a.light = pbr_light(s, look, normalize(c.v), normalize(c.l));
    a.coat = look.coat;
    a.even = pbr_gather(s, look, one, one, one, one, one, float3(0.0f, 0.0f, 0.0f));
    a.spare = 0.0f;
    surface_answers_[id.x] = a;
}

[numthreads(64, 1, 1)]
void display(uint3 id : SV_DispatchThreadID) {
    uint count, stride;
    displays_.GetDimensions(count, stride);
    if (id.x >= count) {
        return;
    }
    const DisplayCase c = displays_[id.x];
    const float3 shown = pbr_display(c.scene, c.peak);
    DisplayAnswer a;
    a.sdr = float4(pbr_encode_sdr(shown), 1.0f);
    a.pq = float4(pbr_encode_pq(shown, c.paper), 1.0f);
    display_answers_[id.x] = a;
}
