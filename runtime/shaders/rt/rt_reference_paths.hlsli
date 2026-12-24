// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The reference path tracer's paths: every bounce traced, no cache, every surface whole: its record by the one closure
// (rt_hit_surface, pbr_look, pbr_light: the body, the mirror, the coat, the fuzz, the sheet's far side), as the real-time
// passes light what a ray meets, so a preset differs from it by its estimates alone. Shared by the reference
// (rt_reference.hlsl) and its T (rt_transmit.hlsl under RT_TRANSMIT_REFERENCE). Included after rt_shade.hlsli. C++ compiles it
// too: rt_reference_tests.cpp gives it scenes whose light is known in closed form, so a fault in what the references and the
// presets share is seen by numbers neither of them makes.
#ifndef NEBULA_RT_REFERENCE_PATHS_HLSLI
#define NEBULA_RT_REFERENCE_PATHS_HLSLI

#include "rt_sampling.hlsli"

static const float kRefReach = 4000000.0f;
static const uint kRefLobeDraws = 16u;  // rt_ggx_way_random: past these the one even draw (rt_ggx_way), under one path in ten thousand
// The most bounces a path takes: Russian roulette ends it, unbiased (its weight 1 / keep); this is the loop's bound.
// A bounce keeps at most kShadeBaseMost (0.85) of what it takes, so what lies past 64 bounces is under 0.85^64 = 0.003 %
// of the whole series.
static const uint kRefBounces = 64u;

// The light a pixel's surface does not take from itself (rt_lights.hlsl's rule): a light adds nothing to its own body,
// the parts of its model that glow this frame (item word 14 bit 25); the model's other parts take its light. A pixel
// whose item is not known keeps its slot's rule.
uint ref_self(int2 pixel, uint slot) {
    const uint here = g_item_map.Load(int3(pixel, 0)).x;
    return here == 0u || (g_items.Load(g_at.x + (here - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? slot : slot | kSelfOnlyOwnBody;
}

// What a light adds at a surface: on its body, and on its faces (`mirrors`, seen along h.view). Every lamp is chosen by one
// chance, with its shadow; on average the sum of them all. A glowing body of the list gives its highlight by the share
// shade_lamp_share names; the rest is the body itself, where a mirror's way meets it (RefPath::shows).
struct RefLit {
    float3 light;  // what it lays on a white body there
    float3 body, mirrors;
};
// Of a glowing line (rt_emitters.h kRtEmitterStrand) one place, any as often as the next, as a lamp of all its light: what rt_strand.hlsli and
// rt_strand_shine.hlsli have in closed form, by nothing of theirs.
RefLit ref_line(PbrSurface s, PbrLook o, uint index, float3 at, float3 from, float3 n, float3 to_eye, uint self, uint count, float2 u, float along) {
    RefLit r;
    r.light = r.body = r.mirrors = float3(0.0f, 0.0f, 0.0f);
    const uint record = g_glow.x + index * 48u, slot = g_drops.Load(record + 32u), shape = g_drops.Load(record + 40u), pieces = g_drops.Load(record + 36u) >> 16u & 0x7FFFu;
    const bool met = (g_drops.Load(record + 36u) >> 31u) == 0u;  // a ray meets its body: rt_strand.hlsli kRtStrandBare
    if (slot == self) {
        return r;
    }
    const float thick = asfloat(g_drops.Load(record + 12u)), reach = asfloat(g_drops.Load(record + 28u)) - float(shape >> 16u) * 0.5f;
    const float3 colour = float3(asfloat(g_drops.Load(record + 16u)), asfloat(g_drops.Load(record + 20u)), asfloat(g_drops.Load(record + 24u)));
    uint piece = g_glow.x + g_glow.w * 48u + (shape & 0xFFFFu) * 32u;
    for (uint k = 1u; k < pieces && along >= asfloat(g_drops.Load(piece + 28u)); ++k) {
        along -= asfloat(g_drops.Load(piece + 28u));
        piece += 32u;
    }
    const float t = (2.0f * saturate(along / max(asfloat(g_drops.Load(piece + 28u)), 1e-9f)) - 1.0f) * asfloat(g_drops.Load(piece + 12u));
    const float3 place = float3(asfloat(g_drops.Load(piece)), asfloat(g_drops.Load(piece + 4u)), asfloat(g_drops.Load(piece + 8u))) +
                         float3(asfloat(g_drops.Load(piece + 16u)), asfloat(g_drops.Load(piece + 20u)), asfloat(g_drops.Load(piece + 24u))) * t;
    // The line is a body `thick` about it: where the face cuts it, it lights the face as if it lay on it, from the middle of what stands over the
    // face, and fades with its last eighth (rt_strand.hlsli's rule for a thick line).
    const float over = dot(n, place - at), top = over + thick;
    const bool sunk = abs(over) < thick;
    const float3 to = place - at + n * (sunk ? 0.5f * (thick - over) : 0.0f);
    const float far2 = max(dot(place - at, place - at), 1e-6f), far_ = sqrt(far2), ends = saturate(1.0f - far2 * far2 / (reach * reach * reach * reach));
    const float facing = (sunk ? min(4.0f * top, thick) : over) / far_, shown = sunk ? 0.5f * top / max(thick, 1e-3f) : 1.0f;
    const bool far_side = facing < 0.0f && rt_lum(o.behind) > 0.0f;
    if (!(reach > 0.0f) || !(ends > 0.0f) || (facing <= 0.0f && !far_side)) {
        return r;
    }
    const float3 start = far_side ? at - (from - at) : from;
    float open_;
    const float3 middle = at + to;
    const float4 body = float4(middle.x, middle.y, middle.z, max(thick * shown, 1.0f));
    const float3 toward = rt_toward_light(body, start, u, open_);
    const float3 light = colour * (thick * thick / (far2 + thick * thick) * ends * ends * abs(facing) * float(count)) *
                         (open_ > 1.0f ? rt_through(start, toward, open_, slot) : float3(1.0f, 1.0f, 1.0f));
    if (far_side) {
        r.body = o.behind * light;
        return r;
    }
    r.light = light;
    r.body = (o.diffuse + o.sheen) * light;
    if (facing > 1e-3f) {
        const PbrSurface lit = pbr_lit_by(s, thick / far_);
        float3 v, l;
        rt_in_frame(n, to_eye, normalize(to), v, l);
        const PbrLook wide = pbr_look_lit(lit, o);
        r.mirrors = (pbr_light_mirror(lit, wide, v, l) * shade_lamp_share(met, s.roughness) + pbr_light_coat(lit, wide, v, l) * shade_lamp_share(met, s.coat_roughness)) *
                    (light * (kPbrPi * shown / facing));
    }
    return r;
}
RefLit ref_lamp(PbrSurface s, PbrLook o, float3 at, float3 from, float3 n, float3 to_eye, uint self, RT_INOUT(uint) seed) {
    RefLit r;
    r.light = r.body = r.mirrors = float3(0.0f, 0.0f, 0.0f);
    const uint count = g_glow.w;
    if (count == 0u) {
        return r;
    }
    const uint index = min(uint(rt_random(seed) * float(count)), count - 1u);
    const float2 u = rt_random2(seed);
    float4 place;
    uint slot;
    if ((g_drops.Load(g_glow.x + index * 48u + 36u) & 0xFFFFu) == 5u) {
        return ref_line(s, o, index, at, from, n, to_eye, self, count, u, rt_random(seed));
    }
    float3 light = rt_emitter_light(index, at, n, self, place, slot);
    // Behind a thin sheet it lights the far side, and what passes is the body's (PbrLook::behind).
    const bool far_side = !(rt_lum(light) > 0.0f) && rt_lum(o.behind) > 0.0f;
    if (far_side) {
        light = rt_emitter_light(index, at, -n, self, place, slot);
    }
    if (!(rt_lum(light) > 0.0f)) {
        return r;
    }
    const float3 start = far_side ? at - (from - at) : from;
    float reach;
    const float3 toward = rt_toward_light(place, start, u, reach);
    light *= (reach > 1.0f ? rt_through(start, toward, reach, slot) : float3(1.0f, 1.0f, 1.0f)) * float(count);
    if (far_side) {
        r.body = o.behind * light;
        return r;
    }
    r.light = light;
    r.body = (o.diffuse + o.sheen) * light;
    const float3 to = float3(place.x, place.y, place.z) - at;
    const float far_ = max(length(to), 1e-3f);
    const float facing = dot(n, to) / far_;
    if (facing > 1e-3f) {
        const bool body = (g_drops.Load(g_glow.x + index * 48u + 36u) & 0xFFFFu) == 1u;  // RtEmitter kind 1: a glowing body
        const PbrSurface lit = pbr_lit_by(s, place.w / far_);
        float3 v, l;
        rt_in_frame(n, to_eye, to / far_, v, l);
        const PbrLook wide = pbr_look_lit(lit, o);
        r.mirrors = (pbr_light_mirror(lit, wide, v, l) * shade_lamp_share(body, s.roughness) +
                     pbr_light_coat(lit, wide, v, l) * shade_lamp_share(body, s.coat_roughness)) * (light * (kPbrPi / facing));
    }
    return r;
}

// ---- The ways on from a surface: its body (its fuzz with it), its own mirror, its coat's, the sheet's far side, straight on.
static const uint kRefBody = 0u, kRefMirror = 1u, kRefCoat = 2u, kRefBehind = 3u, kRefStraight = 4u, kRefNone = 5u;
// One of them by what each sends back of even light; `weight` what the light along it is times.
uint ref_way(PbrLook o, float u, RT_OUT(float3) weight) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    const float3 share[5] = {o.diffuse + o.sheen, o.mirror, one * o.coat, o.behind, o.straight};
    const float all = rt_lum(share[0]) + rt_lum(share[1]) + rt_lum(share[2]) + rt_lum(share[3]) + rt_lum(share[4]);
    weight = float3(0.0f, 0.0f, 0.0f);
    uint way = kRefNone;
    float left = u * all;
    for (uint k = 0u; k < 5u; ++k) {
        const float mine = rt_lum(share[k]);
        if (way == kRefNone && mine > 0.0f && (left < mine || k == 4u)) {
            way = k;
            weight = share[k] * (all / mine);
        }
        left -= mine;
    }
    return way;
}

// A closed room's own light on a way that met `h` (rt_room.hlsli rt_room_light): there where each of six ways on from
// there meets a thing and no sky, each asked by a ray, so on average the share the cache's count gives.
float3 ref_room(RtHit h, float3 dir, float far_, RT_INOUT(uint) seed) {
    if (!rt_room_lit()) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float3 from = rt_off(h.at, h.ng);
    for (uint k = 0u; k < kRtRoomAsks; ++k) {
        const RtLook on = rt_look(from, rt_cosine(h.ns, rt_random2(seed)), kRefReach, 1.0f, 0u, true);
        if (!on.hit) {
            return float3(0.0f, 0.0f, 0.0f);
        }
    }
    return rt_room_light(dir, far_, 1.0f);
}

// The radiance arriving at `from` along `dir`, by path tracing. `lighting`: the path lights something (it has left a body:
// the sky and bounce light I), so a miss shows the lighting sky; a path that only looks (an eye's, a mirror's, a mirror in a
// mirror's) the dome as drawn. `shows`: what a glowing body of the lamps' list still shows of itself if this way meets it: 1 to
// the eye or in a smooth mirror, 1 - shade_lamp_share after a rougher lobe, 0 after a body, whose lamps were asked by name
// (next-event estimation, ref_lamp). So each lamp is counted once, whatever the surfaces between. At each surface: its own light,
// the sun by a ray to a uniform point of its disc, one lamp of all, and one way on (ref_way), weighed by what that way sends
// back over its chance. A clear thing (glass-class, not glowing) chooses by its exact Fresnel to mirror or to let the ray through
// (half its body's through-colour a face), each way unweighed. A path that lights takes the water on its way
// (rt_water_way), as the gather's rays.
float3 ref_path(float3 from, float3 dir, float roughness, bool lighting, float shows, RT_INOUT(uint) seed) {
    float3 result = float3(0.0f, 0.0f, 0.0f), weight = float3(1.0f, 1.0f, 1.0f);
    for (uint bounce = 0u; bounce < kRefBounces; ++bounce) {
        const float cone = abs(g_ray.x) + 0.35f * roughness;
        const RtLook l = rt_look(from, dir, kRefReach, cone, 0u, true);
        if (lighting) {
            weight *= rt_water_way(from, dir, l.far_);
            if (l.hit) {
                result += weight * ref_room(l.h, dir, l.far_, seed);
            }
        }
        float3 sent = float3(0.0f, 0.0f, 0.0f);  // what this surface (or the sky) adds
        bool ends = false;
        const RtHit h = l.h;
        if (!l.hit) {
            sent = lighting ? rt_sky_lighting(l.shown) : rt_sky_mirrored(l.shown, roughness, 1.0f);
            ends = true;
        } else if (h.klass == kRtGlass && !h.glows && !h.glow_body) {
            const float f = shade_fresnel_exact(abs(dot(dir, h.ns)), h.ior);
            if (rt_random(seed) < f) {
                const float3 n = dot(h.ns, dir) < 0.0f ? h.ns : -h.ns;
                const float3 ng = dot(h.ng, dir) < 0.0f ? h.ng : -h.ng;
                dir = h.roughness < 0.03f ? reflect(dir, n) : rt_ggx_way_random(n, -dir, ng, h.roughness * h.roughness, kRefLobeDraws, seed);
                if (dot(dir, ng) <= 0.0f) {
                    dir = reflect(dir, ng);
                }
                from = rt_off(h.at, ng);
            } else {
                weight *= sqrt(rt_clear_through(g_at.x + h.item * kItemBytes));
                from = h.at + dir * max(0.003f * length(h.at), 0.5f);
            }
            roughness = max(roughness, h.roughness);
            continue;
        } else if (h.glows && !h.glow_body) {  // a glowing solid body is shaded whole, its glow added (rt_shade.hlsli)
            sent = lighting && !h.listed ? rt_hit_emission(h, true) : h.emission * (h.listed ? shows : 1.0f);
            ends = true;
        }
        float3 on = float3(0.0f, 0.0f, 0.0f);
        uint way = kRefNone;
        float rough = 1.0f;  // of the way's lobe
        if (!ends) {
            const PbrSurface s = rt_hit_surface(h, false);
            const PbrLook look = rt_item_look(g_at.x + h.item * kItemBytes, s, dot(h.ns, h.view), h.thickness, h.bend);
            sent = lighting && !h.listed ? rt_hit_emission(h, true) : s.emission * (h.listed ? shows : 1.0f);
            const float3 sun_way = rt_sun_about(h.ns);
            float3 v, to_sun;
            rt_in_frame(h.ns, h.view, sun_way, v, to_sun);
            const PbrSurface lit = pbr_lit_by(s, g_sun.w);
            const PbrLook wide = pbr_look_lit(lit, look);
            const float3 sun_body = pbr_light_body(lit, look, to_sun);
            const float2 disc = rt_random2(seed);
            if (rt_lum(sun_body) > 0.0f || to_sun.z > 0.0f) {
                const float3 square = rt_hit_sun(h, true, disc) * rt_sun_light() * (kPbrPi * rt_hit_sun_soft(h, sun_way));
                sent += sun_body * square +
                        (pbr_light_mirror(lit, wide, v, to_sun) + pbr_light_coat(lit, wide, v, to_sun)) * square;
            }
            const RefLit lamp = ref_lamp(s, look, h.at, rt_off(h.at, h.ng), h.ns, h.view, rt_hit_self(h), seed);
            sent += lamp.body + lamp.mirrors;
            way = ref_way(look, rt_random(seed), on);
            rough = way == kRefCoat ? s.coat_roughness : s.roughness;
        }
        result += weight * sent;
        if (way == kRefNone) {
            break;
        }
        weight *= on;
        from = rt_off(h.at, h.ng);
        if (way == kRefMirror || way == kRefCoat) {
            dir = rough < 0.03f ? reflect(-h.view, h.ns) : rt_ggx_way_random(h.ns, h.view, h.ng, rough * rough, kRefLobeDraws, seed);
            if (dot(dir, h.ng) <= 0.0f) {
                dir = reflect(dir, h.ng);
            }
            roughness = max(roughness, rough);
            shows = 1.0f - shade_lamp_share(true, rough);
        } else if (way == kRefStraight) {
            from = h.at + dir * max(0.003f * length(h.at), 0.5f);
        } else {
            const float3 n = dot(h.ns, h.ng) > 0.0f ? h.ns : h.ng;
            const float side = way == kRefBehind ? -1.0f : 1.0f;
            dir = rt_cosine(n * side, rt_random2(seed));
            from = rt_off(h.at, h.ng * side);
            roughness = 1.0f;
            lighting = true;
            shows = 0.0f;
        }
        const float most = max(weight.x, max(weight.y, weight.z));
        if (!(most > 0.0f)) {
            break;
        }
        if (bounce >= 1u) {
            const float keep = clamp(most, 0.05f, 0.95f);
            if (rt_random(seed) >= keep) {
                break;
            }
            weight /= keep;
        }
    }
    return result;
}

// I at a point, by path tracing: the radiance arriving along a cosine-drawn direction about `n` (its mean is the
// irradiance over pi, light units), each ray from the side it leaves by (rt_ray_origin), as the gather's.
float3 ref_irradiance(RtSurface p, float3 n, RT_INOUT(uint) seed) {
    const float3 dir = rt_cosine(n, rt_random2(seed));
    return ref_path(rt_ray_origin(p, dir), dir, 1.0f, true, 0.0f, seed);
}

#endif  // NEBULA_RT_REFERENCE_PATHS_HLSLI
