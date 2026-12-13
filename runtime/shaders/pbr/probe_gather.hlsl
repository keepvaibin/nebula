// SPDX-License-Identifier: GPL-3.0-only
// The stage's baked light about each place of the picture, once for four pixels: eight probes and their maps of distances
// are some sixty reads, and their light changes over hundreds of units. A place's whole light is kept, every bearing of it
// (irradiance_probes.hlsli PbrProbeKept), so each pixel takes it by its own normal and for its own mirror from the place
// beside it that is of its surface (enhanced_shade.hlsl). Half the picture's size, as its occlusion and of the same places.
#include "enhanced_core.hlsli"
#include "enhanced_io.hlsli"

ConstantBuffer<PbrFrame> frame_ : register(b0);
Texture2D<float2> near_mean_ : register(t0);
ByteAddressBuffer probes_ : register(t1);
RWStructuredBuffer<uint4> kept_ : register(u0);  // two a place, in rows

struct Probes {
    uint word(uint at) { return probes_.Load(at * 4u); }
    uint4 four(uint at) { return probes_.Load4(at * 4u); }
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (all(id.xy < frame_.size.zw)) {
        const PbrFrame f = frame_;
        const PbrHalfDepths d = pbr_half_depths(near_mean_, f);
        const float3 at = d.place(float2(id.xy) + 0.5f, 0.0f);
        PbrProbeKept k = (PbrProbeKept)0;
        [branch] if (-at.z < kPbrFarAway * 0.5f) {
            Probes store;
            const PbrProbeHeld h = pbr_probe_gather(store, pbr_probe_field(store), pbr_turn(f.stage[0], f.stage[1], f.stage[2], at) + f.probes.xyz,
                                                    pbr_turn(f.stage[0], f.stage[1], f.stage[2], d.face(int2(id.xy), at)),
                                                    pbr_turn(f.stage[0], f.stage[1], f.stage[2], -normalize(at)));
            k = pbr_probe_keep(h, pbr_phase(h, f.sky.z, f.bodies.xyz), pbr_turn_of(id.x, id.y));
        }
        const uint to = (id.y * f.size.z + id.x) * 2u;
        kept_[to] = k.a;
        kept_[to + 1u] = k.b;
    }
}
