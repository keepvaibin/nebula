// SPDX-License-Identifier: GPL-3.0-only
// The reference path tracer's paths: every bounce traced, no cache, on the shared model the real-time
// passes shade with (shade_core.hlsli through rt_shade.hlsli: rt_hit_material, shade_lobes, shade_highlight, the sun's
// light and the two skies), so a preset differs from it by its estimates alone. Shared by the reference
// (rt_reference.hlsl) and its T (rt_transmit.hlsl under RT_TRANSMIT_REFERENCE). Included after rt_shade.hlsli. C++ compiles it
// too: rt_reference_tests.cpp gives it scenes whose light is known in closed form, so a fault in what the references and the
// presets share is seen by numbers neither of them makes.
#ifndef NEBULA_RT_REFERENCE_PATHS_HLSLI
#define NEBULA_RT_REFERENCE_PATHS_HLSLI

#include "rt_sampling.hlsli"

static const float kRefReach = 4000000.0f;
// The most bounces a path takes: Russian roulette ends it, unbiased (its weight 1 / keep); this is the loop's bound.
// A bounce keeps at most kShadeBaseMost (0.85) of what it takes, so what lies past 64 bounces is under 0.85^64 = 0.003 %
// of the whole series.
static const uint kRefBounces = 64u;

// The light a pixel's surface does not take from itself (rt_lights.hlsl's rule): a light adds nothing to its own body,
// the parts of its model that glow this frame (item word 14 bit 25); the model's other parts take its light. A pixel
// whose item is not known keeps its slot's rule.
uint ref_self(int2 pixel, uint slot) {
    const uint here = g_item_map.Load(int3(pixel, 0)).x;
    return here == 0u || (g_items.Load(g_at.x + (here - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? slot : 0xFFFFFFFFu;
}

ShadeMaterial ref_no_material() {
    return shade_material(float3(0.0f, 0.0f, 0.0f), 1.0f, 0.0f, 1.0f, float3(0.0f, 0.0f, 0.0f), kShadeBehindOpaque);
}
ShadeLobes ref_no_lobes() {
    ShadeLobes l;
    l.mirror = l.diffuse = l.boost = float3(0.0f, 0.0f, 0.0f);
    return l;
}

// One local light, chosen uniformly from all of the frame's, with its shadow: on average the sum of every light. Where
// `glinting`, `glint` is that light's highlight on the lobe of `m` (`lobes` at `n`, the eye along `v`): shade_highlight by
// its light on a face square to it, through the same shadow ray, as rt_lights.hlsl gives the real time's (a glowing
// mesh's by the share of roughness 0.05 to 0.2: on a smoother surface a mirror's path meets its body and shows it).
float3 ref_light_glint(float3 at, float3 from, float3 n, uint self, bool glinting, ShadeMaterial m, ShadeLobes lobes, float3 v,
                       RT_OUT(float3) glint, RT_INOUT(uint) seed) {
    glint = float3(0.0f, 0.0f, 0.0f);
    const uint count = g_glow.w;
    if (count == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const uint index = min(uint(rt_random(seed) * float(count)), count - 1u);
    float4 place;
    uint slot;
    const float3 light = rt_emitter_light(index, at, n, self, place, slot);
    if (!(rt_lum(light) > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    float reach;
    const float3 toward = rt_toward_light(place, from, rt_random2(seed), reach);
    const float3 through = reach > 1.0f ? rt_through(from, toward, reach, slot, place) :float3(1.0f, 1.0f, 1.0f);
    const float3 lit = light * through * float(count);
    if (glinting) {
        const float3 to = float3(place.x, place.y, place.z) - at;
        const float far_ = max(length(to), 1e-3f);
        const float3 l = to / far_;
        const float facing_l = dot(n, l);
        const bool mesh_lamp = g_drops.Load(g_glow.x + index * 48u + 36u) == 1u;
        const float share = mesh_lamp ? smoothstep(0.05f, 0.2f, m.rough) : 1.0f;
        if (facing_l > 1e-3f && share > 0.0f) {
            glint = shade_highlight(m, lobes, n, v, l, place.w / far_) * (lit / facing_l) * share;
        }
    }
    return lit;
}
float3 ref_light(float3 at, float3 from, float3 n, uint self, RT_INOUT(uint) seed) {
    float3 glint;
    return ref_light_glint(at, from, n, self, false, ref_no_material(), ref_no_lobes(), n, glint, seed);
}

// A hit as a point rays leave from, as the surface pass leaves a pixel's (rt_surface): its geometric normal lifts it
// by the skin, its smooth normal shades (rt_ray_origin, rt_room_near take it).
RtSurface ref_point(RtHit h) {
    RtSurface p;
    p.away = length(h.at);
    p.at = h.at;
    p.smooth_ = h.ns;
    p.normal = h.ng;
    p.lift = 0.0f;
    p.slot = h.slot;
    p.skin = max(0.003f * p.away, 0.5f);  // rt_off's
    p.origin = h.at + h.ng * p.skin;
    return p;
}

// The first opaque surface a looking path meets (through glass and water, in a mirror) is one the eye sees, and it
// takes the sky and bounce light the real time gives it there (rt_shade.hlsli rt_hit_radiance_with, as rt_apply.hlsl
// a surface seen first): I by its draw's own ambient and the art's fill above the sky (rt_item_sky), at least the floors
// (rt_ambient_floor: the art's fill, the sun's shade share). Its I is what the rest of the path brings by the diffuse
// way (`i`, 0 where it took the mirror's: on average I); the path returns its linear part, coef x (scale x i + more),
// and the floor, a max over I's mean, is laid once over the paths that met one (RefEyeSum: ref_eye_add, ref_eye_floor).
// Without the floors the reference showed Bubble Blast's generator face through the bubble at 88 where seen bare it
// reads 163, and graded the film against that (RTQA-053, RTAAA-020).
struct RefEye {
    float3 coef;    // the path's weight there times its diffuse lobe
    float3 more;    // rt_item_sky's fill above the sky (held 0)
    float3 floor_;  // rt_ambient_floor's least sky and bounce light (seen 0)
    float3 i;       // I as this path drew it
    float3 scale;   // min(own.sky, 1): I by its draw's own ambient
    bool met;
};
RefEye ref_no_eye() {
    RefEye e;
    e.coef = e.more = e.floor_ = e.i = e.scale = float3(0.0f, 0.0f, 0.0f);
    e.met = false;
    return e;
}
// Adds `x` to what the path brings: past the eye-seen surface's diffuse way, to its I (`cont`).
void ref_put(RT_INOUT(float3) result, RT_INOUT(float3) cont, bool in_cont, float3 x) {
    if (in_cont) {
        cont += x;
    } else {
        result += x;
    }
}

// The radiance arriving at `from` along `dir`, by path tracing (the shared model at every vertex). `lighting`: the path
// lights something (the sky and bounce light I), so a miss shows the lighting sky and a listed glow lights through
// the emitter list alone (next-event estimation, ref_light), never again by being met; a path that looks (a mirror's)
// shows the drawn dome and every glow as it shines, until its first opaque bounce, after which it lights that
// surface (`eye`: that surface, RefEye). At each surface: its emission, the sun by a ray to a uniform point of its disc
// and the sun's highlight, one local light of all, and the next direction drawn from its lobes by their albedos (the
// diffuse lobe by the cosine, the specular by GGX), weighed by the lobe's albedo over its chance: the split sum's own
// weights, the real-time hit's. A clear thing (glass-class, not glowing) chooses by its exact Fresnel to mirror or to
// let the ray through (half its body's through-colour a face), each way unweighed. A path that lights takes the water
// on its way (rt_water_way), as the gather's rays.
float3 ref_path_eye(float3 from, float3 dir, float roughness, bool lighting, RT_INOUT(uint) seed, RT_OUT(RefEye) eye) {
    eye = ref_no_eye();
    float3 result = float3(0.0f, 0.0f, 0.0f), weight = float3(1.0f, 1.0f, 1.0f);
    float3 cont = float3(0.0f, 0.0f, 0.0f), carried = float3(1.0f, 1.0f, 1.0f);  // past the eye's surface: its I, and its weight
    bool in_cont = false;
    for (uint bounce = 0u; bounce < kRefBounces; ++bounce) {
        const float cone = abs(g_ray.x) + 0.35f * roughness;
        const RtLook l = rt_look(from, dir, kRefReach, cone, 0u, true);
        if (lighting) {
            weight *= rt_water_way(from, dir, l.far_);
        }
        if (!l.hit) {
            const float3 shown = lighting ? rt_sky_lighting(l.shown) : l.shown;
            ref_put(result, cont, in_cont, weight * shown);
            break;
        }
        const RtHit h = l.h;
        if (h.klass == kRtGlass && !h.glows && !h.glow_body) {
            const float f = shade_fresnel_exact(abs(dot(dir, h.ns)), h.ior);
            if (rt_random(seed) < f) {
                const float3 n = dot(h.ns, dir) < 0.0f ? h.ns : -h.ns;
                const float3 ng = dot(h.ng, dir) < 0.0f ? h.ng : -h.ng;
                dir = h.roughness < 0.03f ? reflect(dir, n) : rt_ggx_reflect(n, -dir, h.roughness * h.roughness, rt_random2(seed));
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
        }
        const ShadeMaterial m = rt_hit_material(h, lighting);
        if (h.glows && !h.glow_body) {  // a glowing solid body is shaded whole, its glow added (rt_shade.hlsli)
            ref_put(result, cont, in_cont, weight * m.emit);
            break;
        }
        const float facing = rt_hit_facing(h);
        const float3 v = facing > 0.0f ? rt_hit_sun(h, true, rt_random2(seed)) : float3(0.0f, 0.0f, 0.0f);
        const float3 sun = rt_sun_light() * v;
        const float3 d = ref_light(h.at, rt_off(h.at, h.ng), h.ns, h.glow_body ? h.slot : 0xFFFFFFFFu, seed);
        const ShadeLobes lobes = shade_lobes(m, dot(h.ns, h.view));
        const float3 highlight = facing > 0.0f ? shade_highlight(m, lobes, h.ns, h.view, rt_sun_about(h.ns), g_sun.w) * sun : float3(0.0f, 0.0f, 0.0f);
        const RtItemLight own = rt_item_light(g_at.x + h.item * kItemBytes);
        ref_put(result, cont, in_cont, weight * (lobes.diffuse * (rt_sun_facing(facing) * own.sun * v + d) + highlight + m.emit));
        const bool eye_seen = !lighting;
        if (eye_seen) {
            eye.met = true;
            eye.coef = weight * lobes.diffuse;
            eye.scale = min(own.sky, float3(1.0f, 1.0f, 1.0f));
            eye.more = rt_item_sky(own, float3(0.0f, 0.0f, 0.0f), rt_sky_mean(), 1.0f);
            eye.floor_ = rt_ambient_floor(own, float3(0.0f, 0.0f, 0.0f), rt_sky_mean(), 1.0f, dot(h.ns, rt_sun_about(h.ns)), rt_sun_traced());
        }
        // The next direction, by the lobes' albedos.
        const float pd = rt_lum(lobes.diffuse), ps = rt_lum(lobes.mirror);
        if (!(pd + ps > 0.0f)) {
            break;
        }
        const float p_mirror = ps / (pd + ps);
        if (rt_random(seed) < p_mirror) {
            dir = h.roughness < 0.03f ? reflect(-h.view, h.ns) : rt_ggx_reflect(h.ns, h.view, h.roughness * h.roughness, rt_random2(seed));
            if (dot(dir, h.ng) <= 0.0f) {
                dir = reflect(dir, h.ng);
            }
            weight *= lobes.mirror / p_mirror;
            roughness = max(roughness, h.roughness);
        } else {
            dir = rt_cosine(dot(h.ns, h.ng) > 0.0f ? h.ns : h.ng, rt_random2(seed));
            if (eye_seen) {
                // What the rest of the path brings is the eye's surface's I, by the diffuse way's chance alone.
                in_cont = true;
                carried = eye.coef * eye.scale;
                weight = float3(1.0f, 1.0f, 1.0f) * (1.0f / (1.0f - p_mirror));
            } else {
                weight *= lobes.diffuse / (1.0f - p_mirror);
            }
            roughness = 1.0f;
        }
        from = rt_off(h.at, h.ng);
        lighting = true;  // past its first opaque bounce a path lights that surface
        const float most = max(carried.x * weight.x, max(carried.y * weight.y, carried.z * weight.z));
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
    if (eye.met) {
        eye.i = cont;
        result += eye.coef * (eye.scale * cont + eye.more);
    }
    return result;
}
float3 ref_path(float3 from, float3 dir, float roughness, bool lighting, RT_INOUT(uint) seed) {
    RefEye eye;
    return ref_path_eye(from, dir, roughness, lighting, seed, eye);
}

// The eye-seen surfaces a walk's looking paths met (RefEye), summed: their floors over their mean I.
struct RefEyeSum {
    float3 coef_floor, coef_scale, coef_more, i;
    float count;
};
void ref_eye_add(RT_INOUT(RefEyeSum) s, RefEye e) {
    if (e.met) {
        s.coef_floor += e.coef * e.floor_;
        s.coef_scale += e.coef * e.scale;
        s.coef_more += e.coef * e.more;
        s.i += e.i;
        s.count += 1.0f;
    }
}
// What the floors add over the paths' sum (each path returned coef x (scale x its i + more)): the share of
// coef x floor above coef x (scale x the walk's mean I + more), as rt_apply.hlsl's max over I's mean. One surface a
// pixel's paths meet (a few take a pane's mirror way), so the sums stand for each path's.
float3 ref_eye_floor(RefEyeSum s) {
    if (!(s.count > 0.0f)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return max(s.coef_floor - (s.coef_scale * (s.i / s.count) + s.coef_more), float3(0.0f, 0.0f, 0.0f));
}
// I at a point, by path tracing: the radiance arriving along a cosine-drawn direction about `n` (its mean is the
// irradiance over pi, light units), each ray from the side it leaves by (rt_ray_origin), as the gather's.
float3 ref_irradiance(RtSurface p, float3 n, RT_INOUT(uint) seed) {
    const float3 dir = rt_cosine(n, rt_random2(seed));
    return ref_path(rt_ray_origin(p, dir), dir, 1.0f, true, seed);
}

// What a mirror ray sees from `from` along `dir`: the path that looks first; `eye` the surface the eye sees there
// (its floors laid over the walk's paths: ref_eye_add, ref_eye_floor).
float3 ref_mirror_eye(float3 from, float3 dir, float roughness, RT_INOUT(uint) seed, RT_OUT(RefEye) eye) {
    return ref_path_eye(from, dir, roughness, false, seed, eye);
}

#endif  // NEBULA_RT_REFERENCE_PATHS_HLSLI
