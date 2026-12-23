// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The local lights pass: every emitter (the game's point lights, glowing meshes, each particle of a glowing effect) at
// each pixel's surface, by spatiotemporal reservoir resampling (ReSTIR DI: Bitterli et al. 2020; resampled importance
// sampling: Talbot et al. 2005). A pixel keeps ONE light, chosen in proportion to what each would add here unshadowed,
// out of:
//   this frame's candidates: of the tile's lights those that reach what its 8 x 8 pixels show (group_lamps); up to eight each for
//   certain, past eight as many drawn by what each shows at the pixel (lamp_weighs, lamp_tried);
//   the reservoirs of the frame before at the pixel's own point (found by its motion) and at two points near it, where
//   the surface there is the pixel's own kind (in its plane, facing its way): each stands for all the candidates it
//   was itself chosen among, so a pixel sees what hundreds of tries would find.
// What a light adds is what the pixel would SHOW of it: its light on the body and its highlight on the faces, both unshadowed
// (lamp_shows). Chosen by the light on the body alone, a smooth floor seldom drew the lamp whose highlight it shows.
// The reservoirs are shared by what each of the two could have kept of a light, shadow and all (rt_lights_reuse.hlsli), so on
// average a pixel gets the sum of every light with its shadow, at a cost that does not grow with the lights: a ray for this
// frame's sample, one from each neighbour that sample might have come from, one more where the kept light is another's. The denoiser
// (rt_denoise_preblur.hlsl) takes what noise is left. Not on itself.
// Where all of them arrive whole it shows the sum of what they lay there, by the share that arrives (lamp_all_shown): the one it kept says how
// much, never which.
// The kept light also gives its highlight on every lit surface (the surface's own lobes, its coat's too, widened by the
// source's size as it is seen, Karis 2013), by the same weight: LightsSpec, over what the surface mirrors (pbr_mirrors), so it is
// one signal with the reflections' R, and rt_reflect_out.hlsl multiplies both by that once.
// The second layer (g_pass.x 1: the nearest blended surface a pixel) is done the same way, with its own reservoirs.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"  // mirror_surface: what the pixel is made of
#include "rt_history.hlsli"  // rt_shuffled, rt_penumbra

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_reservoirs_before : register(t12);  // the frame before's
Texture2D<float4> g_guide_before : register(t13);       // and its guide: what surface each of those pixels was
Texture2D<float4> g_material : register(t14);           // S.material: r roughness, g metal, b class and flags
Texture2D<float4> g_base : register(t15);               // S.base: a metal's F0 colour
// rgb the light on the body; a how wide the light's shadows are, units (twice the lamp's radius: the denoiser blurs no wider;
// kNoOccluder where none reaches), -1 where no ray was cast this frame (Low's checkerboard).
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lights : register(u0);
// The pixel's reservoir: r, g the kept light's number in this frame's list, from 1, in two parts (each whole in a half
// float; 0: none), g the point of its disc too (kLampPoints, times 8); b its weight (what its unshadowed light is
// multiplied by; 0 where it was found in shadow); a how many candidates stand behind it (no more than 20).
RT_FORMAT(rgba16f) RWTexture2D<float4> g_reservoirs : register(u1);
// The kept light's highlight, rgb, over what the surface mirrors; a how far off the lamp is.
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lights_spec : register(u2);

// ---- A sample: a light and one of kLampPoints points of its disc as a surface sees it (Roberts' R2 set over the disc).
static const uint kLampPoints = 256u;
float2 lamp_point(uint point_) {
    return frac(float2(0.5f, 0.5f) + float2(0.7548776662f, 0.5698402910f) * float(point_));
}
float4 lamp_kept(uint index, uint point_, float weight, float counted) {
    const uint n = index == 0xFFFFFFFFu ? 0u : index + 1u;
    return rt_finite(float4(float(n & 1023u), float((n >> 10u) + point_ * 8u), weight, counted));
}
void lamp_read(float4 kept, out uint number, out uint point_) {
    const uint high = uint(kept.g);
    number = uint(kept.r) + (high & 7u) * 1024u;
    point_ = high >> 3u;
}

// The pixel's surface as the lamps find it.
struct LampSurface {
    PbrSurface s;
    PbrLook look;
    PbrTurn turn;  // within the pixel
    float body;   // how bright its body shows light
    bool shines;  // it has faces that mirror, and the preset gives them the lamps' highlights
};
// A light's highlight on the pixel's faces at `at`, `n`: `light` what it lays on the body there. `whole`: with what a wide
// light's lobe loses made good (pbr_look_lit); without, near enough to choose by. A rough face's too: chosen by its body's light
// alone, a lamp whose wide highlight lay where its light on the body was weak was seldom drawn, and shown over that small chance
// when it was: the street's stones under Star Festival's lamps sparkled in every frame.
float3 lamp_highlight(LampSurface on, uint index, float3 light, float4 place, float3 at, float3 n, bool whole) {
    const float3 to = place.xyz - at;
    const float far_ = max(length(to), 1e-3f);
    const float facing = dot(n, to) / far_;
    if (!on.shines || facing <= 1e-3f) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const bool body = (g_drops.Load(g_glow.x + index * 48u + 36u) & 0xFFFFu) == 1u;  // RtEmitter kind 1: a glowing mesh (a glowing line: lines_at)
    const PbrSurface lit = pbr_lit_on(on.s, place.w / far_, on.turn.by);
    float3 v, l;
    rt_in_frame(n, -rt_safe_normalize(at, float3(0.0f, 0.0f, -1.0f)), to / far_, v, l);
    v = pbr_turned(v, on.turn);
    l = pbr_turned(l, on.turn);
    PbrLook wide = on.look;
    if (whole) {
        wide = pbr_look_lit(lit, on.look);
    }
    return (pbr_light_mirror(lit, wide, v, l) * shade_lamp_share(body, on.s.roughness) +
            pbr_light_coat(lit, wide, v, l) * shade_lamp_share(body, on.s.coat_roughness)) *
           (light * (kPbrPi / facing));
}
// How bright the pixel would show a light at `at`, `n` (its own place, or a neighbour's, as if made of the same stuff); `light`
// what it lays on a body there.
// (A chance to draw by, never the light shown: each kept light is shown whole, over the chance it was drawn with.)
static LampSurface g_lamp_on;
static uint g_lamp_self = 0xFFFFFFFFu;
static float3 g_lamp_shine;  // the highlight of the light lamp_shows was asked last
float lamp_shows(uint index, float3 at, float3 n, out float3 light, out float4 place, out uint slot) {
    light = emitter_light(g_glow.x + index * 48u, at, n, g_lamp_self, place, slot);
    const float lays = dot(light, kLuminance);
    g_lamp_shine = lays > 0.0f ? lamp_highlight(g_lamp_on, index, light, place, at, n, false) : float3(0.0f, 0.0f, 0.0f);
    return lays > 0.0f ? lays * g_lamp_on.body + dot(g_lamp_shine, kLuminance) : 0.0f;
}
// Whether the light's point reaches a surface from `from` (just off it): one ray, stopping short of the source's own body.
// Cutouts too: a railing, a card, leaves cast the lamp's shadow, their holes not. The light's own body (its model's glowing
// parts) is passed over, the model's other parts shadow beyond the light's radius (inside it they are the source itself).
static float3 g_lamp_from = float3(0.0f, 0.0f, 0.0f);  // where the pixel's own rays leave, its whole lift taken
static float4 g_lamp_facet = float4(0.0f, 0.0f, 0.0f, 0.0f);  // its facet's normal, and that lift (rt_offset.hlsli lift_toward)
static float g_lamp_penumbra = 0.0f;                  // the narrowest penumbra they found, its width at the surface; 0: none
bool lamp_reaches(float3 leaves, float4 place, uint slot, uint point_) {
    float3 from = leaves;
    const bool own = all(leaves == g_lamp_from);
    [branch] if (own && g_lamp_facet.w > kLiftLeast) {
        const float3 facet = leaves - g_lamp_facet.xyz * g_lamp_facet.w;
        const float facing = dot(g_lamp_facet.xyz, rt_safe_normalize(place.xyz - facet, g_lamp_facet.xyz));
        from = facet + g_lamp_facet.xyz * lift_toward(g_lamp_facet.w, facing, length(facet));
    }
    const float3 to = place.xyz - from;
    const float far_ = length(to);
    const float3 aim = rt_within(to / max(far_, 1e-3f), place.w / max(far_, max(place.w, 1e-3f)), lamp_point(point_));
    const float reach = rt_short_of_light(from, aim, far_, place);
    // A light of no body (an effect's, the stage's) has no part to pass over: the plain walk, which ends at its first hit.
    const bool reaches = !(reach > 1.0f) || !shadow_walk(from, aim, reach, kMaskSolid | kMaskCutout | kMaskShadowOnly, slot, true, place, slot == 0xFFFFFFFFu);
    [branch] if (!reaches && own) {
        const float across = rt_penumbra(place.w, s_shadow_at, far_);
        g_lamp_penumbra = g_lamp_penumbra > 0.0f ? min(g_lamp_penumbra, across) : across;
    }
    return reaches;
}

#include "rt_lights_reuse.hlsli"
#include "rt_strand_shine.hlsli"

// ---- The group's lamps. A tile lists every lamp whose reach covers it in the picture, at any depth: hundreds in the Observatory, of which a few
// reach the wall behind. The lamps near the eye's way were its four strongest and laid nothing there, and the one that lit the wall was tried
// by chance. So the group's 64 threads hold each of them once against the ball about what its pixels show, and the glowing lines too.
static const uint kMostTries = 16u;
uint lamp_tries(uint lights, uint level) {
    return min(lights, level >= 2u ? (rt_part_ultra(kPartLights) ? 16u : 8u) : 4u);
}
groupshared uint s_reach[16];  // a bit for each of the tile's lamps (kRtMostEmitters at most)
groupshared uint s_lines[16];  // and for each glowing line (lines_at)
// Each such line as finely as any pixel of the group needs it: its segments one after another in s_pieces, or the list's own where these are full
// (kLineWhole). s_runs: the first and, from bit 16, how many.
static const uint kLinePieces = 4096u, kLineWhole = 1u << 31u;
groupshared uint s_pieces[kLinePieces], s_runs[512], s_full;
static const float kLineLeast = 0.0005f;  // of a white face's light: under it a line's light is none
groupshared uint s_nearest, s_farthest;  // the eye's distances of what the group shows, a float's bits
uint2 lamp_run(uint2 pixel) {
    const uint2 tile = pixel / max(g_grid.z, 1u);
    return g_glow.w != 0u && tile.x < g_grid.x && tile.y < g_grid.y ? g_tiles.Load2(g_glow.y + (tile.y * g_grid.x + tile.x) * 8u) : uint2(0u, 0u);
}
void group_lamps(uint thread, uint2 first, uint2 across, uint lamps, uint2 run) {
    // The ball about the piece of the eye's view between the nearest and the farthest: its eight corners'.
    const float near_ = asfloat(s_nearest), far_ = asfloat(s_farthest);
    const float3 low = rt_eye_ray(g_ray, float2(first)), high = rt_eye_ray(g_ray, float2(first + across));
    const float3 middle = 0.5f * (low + high) * (0.5f * (near_ + far_));
    const float room = max(length(high * far_ - middle), length(high * near_ - middle));
    const float ball = max(room, max(length(low * far_ - middle), length(low * near_ - middle))) * 1.02f + 0.01f * far_ + 4.0f;
    [loop] for (uint n = thread; n < min(g_grid.w, 512u); n += 64u) {
        const uint at = g_glow.x + n * 48u;
        const float4 place = asfloat(RT_WIDE(g_drops, at)), colour = asfloat(RT_WIDE(g_drops, at + 16u));
        const float way = length(place.xyz - middle) - ball, r2 = place.w * place.w;
        const float clear_ = max(way - float(g_drops.Load(at + 40u) >> 16u) * kRtStrandBoundStep, 0.0f);
        if (way < colour.w && dot(colour.rgb, kLuminance) * r2 > kLineLeast * (clear_ * clear_ + r2)) {
            InterlockedOr(s_lines[n >> 5u], 1u << (n & 31u));
            const uint4 words = RT_WIDE(g_drops, at + 32u);
            const uint first = words.z & 0xFFFFu, count = rt_strand_count(words.y);
            uint many = 0u, from = 0u;
            const float reach = max(colour.w - float(words.z >> 16u) * kRtStrandBoundStep, 0.0f);
            [loop] for (uint k = 0u; k < 2u; ++k) {  // counted, then laid down
                RtStrandWalk walk = rt_strand_walk(first, count, middle, kRtStrandDull, kRtStrandFine);
                walk.room = ball;
                uint next = from;
                [loop] while (walk.piece < count) {
                    rt_strand_next(walk, middle, r2, reach * reach);
                    if (k != 0u) {
                        s_pieces[next++] = walk.at;
                    } else {
                        ++many;
                    }
                }
                if (k == 0u) {
                    InterlockedAdd(s_full, many, from);
                    if (from + many > kLinePieces) {
                        from = first;
                        many = count | kLineWhole >> 16u;
                        k = 1u;
                    }
                }
            }
            s_runs[n] = from | many << 16u;
        }
    }
    [loop] for (uint k = thread; k < min(lamps, 512u); k += 64u) {
        const uint at = g_glow.x + g_tiles.Load(g_glow.z + (run.x + k) * 4u) * 48u;
        const float4 place = asfloat(RT_WIDE(g_drops, at));
        const float reach = place.w + asfloat(g_drops.Load(at + 28u)) + ball;
        const float3 to = place.xyz - middle;
        if (dot(to, to) < reach * reach) {
            InterlockedOr(s_reach[k >> 5u], 1u << (k & 31u));
        }
    }
}
// About how much brighter the pixel's faces show a lamp than its body does, a chance to draw by: `l` the way to it, `spread` its radius over
// how far it is.
float lamp_gloss(float roughness, float3 n, float3 v, float3 l, float spread) {
    const float alpha = min(roughness * roughness + 0.5f * spread + 0.002f, 1.0f), a2 = alpha * alpha;
    const float nh = saturate(dot(n, rt_safe_normalize(l + v, n))), d = nh * nh * (a2 - 1.0f) + 1.0f;
    return 0.25f * a2 / max(d * d, 1e-9f);
}

// How bright the pixel shows the lamp of `record`: what it lays there (emitter_light, none on its own body, behind a disc, beside a beam: a lamp
// that brings nothing takes no try from those that do), and about its highlight. `v` the way to the eye; `faces` how much the pixel's face
// mirrors (x) and how much of a glowing body's highlight the lamps bring to it (y; the rays bring the rest), and its coat's two (z, w).
float lamp_weighs(LampSurface on, uint record, float3 at, float3 n, float3 v, float4 faces) {
    float4 place;
    uint slot;
    const float lays = dot(emitter_light(record, at, n, g_lamp_self, place, slot), kLuminance);
    float shows = on.body;
    [branch] if (faces.x + faces.z > 0.0f && lays > 0.0f) {
        const float3 to = place.xyz - at;
        const float far_ = max(length(to), 1e-3f);
        const float2 share = min(faces.y, faces.w) < 1.0f && (g_drops.Load(record + 36u) & 0xFFFFu) == 1u ? faces.yw : float2(1.0f, 1.0f);
        shows += faces.x * share.x * lamp_gloss(on.s.roughness, n, v, to / far_, place.w / far_);
        // (A coat is the sharper of the two: by the body's lobe its small bright highlight was a rare find.)
        [branch] if (faces.z > 0.0f) {
            shows += faces.z * share.y * lamp_gloss(on.s.coat_roughness, n, v, to / far_, place.w / far_);
        }
    }
    return lays * shows;
}

// ---- The glowing lines (rt_strand.hlsli): the list's first g_grid.w emitters. No tile lists them and no reservoir holds one: each that reaches a
// pixel is added whole, its light and its highlight in closed form, so nothing of a ring's light is a matter of chance but its shadow, the share
// of all of it one ray finds open: to a line drawn by what it shows there and a point of it drawn by what it lays (rt_strand_point).
static const float kLineAsks = 0.02f;     // of the pixel's other lamps' light: under it all lines together ask no ray
struct LampLine {
    uint first, count, slot;
    uint pieces, many;  // the group's of it (s_pieces)
    float3 colour;
    float r2, reach2, bound;
    bool reaches;  // near enough to light `at`
    bool met;      // a mirror's ray meets its body
};
LampLine lamp_line(uint index, float3 at) {
    const uint record = g_glow.x + index * 48u;
    const float4 middle = asfloat(RT_WIDE(g_drops, record)), colour = asfloat(RT_WIDE(g_drops, record + 16u));
    const float3 to = middle.xyz - at;
    LampLine line_ = (LampLine)0;
    line_.reaches = dot(to, to) < colour.w * colour.w;
    [branch] if (line_.reaches) {
        const uint4 words = RT_WIDE(g_drops, record + 32u);
        line_.slot = words.x;
        line_.count = rt_strand_count(words.y);
        line_.met = (words.y & kRtStrandBare) == 0u;
        line_.first = words.z & 0xFFFFu;
        line_.pieces = s_runs[index];
        line_.many = line_.pieces >> 16u & 0x7FFFu;
        line_.bound = float(words.z >> 16u) * kRtStrandBoundStep;
        line_.colour = colour.rgb;
        line_.r2 = middle.w * middle.w;
        const float reach = max(colour.w - line_.bound, 0.0f);
        line_.reach2 = reach * reach;
    }
    return line_;
}
// Piece `k` of a line's `many`, its place in the list.
uint line_piece(LampLine line_, uint k) {
    const uint from = (line_.pieces & 0xFFFFu) + k;
    return (line_.pieces & kLineWhole) != 0u ? from : s_pieces[from & (kLinePieces - 1u)];
}
bool lines_reach() {
    uint any_ = 0u;
    [unroll] for (uint word = 0u; word < 16u; ++word) {
        any_ |= s_lines[word];
    }
    return any_ != 0u;
}
// What the lines add at a pixel: `added` its lamps' light, `shown` their highlight and its way (g_lights_spec's), `wide` g_lights' a.
void lines_at(int2 pixel, float4 guide, uint level, inout float3 added, inout float4 shown, inout float wide) {
    const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), g_motion.Load(int3(pixel, 0)).w);
    const uint here = g_item_map.Load(int3(pixel, 0)).x;
    const uint self = here == 0u || (g_items.Load(g_at.x + (here - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? s.slot : 0xFFFFFFFFu;
    const float4 material = g_material.Load(int3(pixel, 0));
    LampSurface on;
    on.s = mirror_surface(here, material, g_base.Load(int3(pixel, 0)).rgb);
    const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
    on.look = mirror_look(here, on.s, -dot(dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal, look), 0.0f, kRtFlat);
    on.turn = mirror_turn(g_guide, g_normals, pixel, guide, s.smooth_);
    on.body = max(dot(on.look.diffuse + on.look.sheen, kLuminance), 0.02f);
    on.shines = level >= 2u && mirror_lit(uint(material.b * 255.0f + 0.5f));
    const bool under = (g_more.z & 4096u) != 0u;
    float2 u = rt_sample(uint2(pixel), g_more.y, kSampleLightDisc | kSampleSecond);
    float3 light = float3(0.0f, 0.0f, 0.0f), shine = light;
    float sum = 0.0f, near_ = 0.0f, shine_near = 0.0f, kept_share = 0.0f, kept_shows = 1.0f;
    float3 kept_light = light, kept_shine = light;
    uint kept = 0u;
    [loop] for (uint word = 0u, bits = s_lines[0]; word < 16u; bits = ++word < 16u ? s_lines[word] : 0u)
    [loop] while (bits != 0u) {
        const uint n = word * 32u + firstbitlow(bits);
        bits &= bits - 1u;
        const LampLine line_ = lamp_line(n, s.at);
        if (!line_.reaches || line_.slot == self) {  // (not on itself)
            continue;
        }
        RtStrandLight lays = rt_strand_none();
        [loop] for (uint k = 0u; k < line_.many; ++k) {
            rt_strand_lay(lays, rt_segment_seen(line_piece(line_, k), s.at), s.smooth_, line_.r2, line_.reach2);
        }
        if (!(lays.share * dot(line_.colour, kLuminance) > kLineLeast)) {
            continue;
        }
        const float way = max(length(lays.to), 1.0f);
        const float3 colour = line_.colour * (under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f));
        float3 mirrors = float3(0.0f, 0.0f, 0.0f);
        [branch] if (on.shines) {
            const float2 shares = float2(shade_lamp_share(line_.met, on.s.roughness), shade_lamp_share(line_.met, on.s.coat_roughness));
            const PbrLook lobes = pbr_look_lit(pbr_lit_on(on.s, sqrt(line_.r2) / way, on.turn.by), on.look);
            const RtStrandFace face = rt_strand_face(s.smooth_, -look, on.s, lobes, on.turn, shares);
            [loop] for (uint j = 0u; j < line_.many; ++j) {
                mirrors += rt_strand_shine_under(line_.first, line_.count, line_piece(line_, j), s.at, face, line_.r2, line_.reach2);
            }
            mirrors *= colour;
        }
        const float body = dot(colour, kLuminance) * lays.share * on.body, faces = dot(mirrors, kLuminance), shows = body + faces;
        light += colour * lays.share;
        shine += mirrors;
        near_ += shows / way;
        shine_near += faces / way;
        sum += shows;
        // One of them by what it shows, with one number: what is left of it draws the next.
        const float chance = shows / max(sum, 1e-20f);
        if (u.x < chance) {
            kept = n;
            kept_share = lays.share;
            kept_shows = shows;
            kept_light = colour * lays.share;
            kept_shine = mirrors;
            u.x /= chance;
        } else {
            u.x = (u.x - chance) / max(1.0f - chance, 1e-6f);
        }
    }
    if (!(sum > 0.0f)) {
        return;
    }
    [branch] if (sum > kLineAsks * dot(added, kLuminance) * on.body) {
        const LampLine line_ = lamp_line(kept, s.at);
        RtStrandDraw drawn = rt_strand_draw(u.y * kept_share);
        [loop] for (uint k = 0u; k < line_.many && drawn.left > 0.0f; ++k) {
            rt_strand_pass(drawn, rt_segment_seen(line_piece(line_, k), s.at), s.smooth_, line_.r2, line_.reach2);
        }
        const float3 to = drawn.to;
        const float before = g_lamp_penumbra;
        g_lamp_from = s.origin;
        g_lamp_facet = float4(s.normal, s.lift);
        g_lamp_penumbra = 0.0f;
        const bool reaches = lamp_reaches(s.origin, float4(s.at + to, rt_strand_thick(to, s.smooth_, sqrt(line_.r2))), line_.slot, min(uint(rt_unit(rt_hash(uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u)) * float(kLampPoints)), kLampPoints - 1u));
        // Shadowed: the kept line's own light goes, by as much as it was seldom drawn, and the others' stays.
        if (!reaches) {
            light = max(light - kept_light * (sum / kept_shows), float3(0.0f, 0.0f, 0.0f));
            shine = max(shine - kept_shine * (sum / kept_shows), float3(0.0f, 0.0f, 0.0f));
        }
        // Its shadow is as soft as the line is long (rt_diffuse_radius blurs by half of the penumbra).
        const float far_ = max(length(to), 1.0f), across = reaches ? 0.0f : rt_penumbra(min(line_.bound, far_), s_shadow_at, far_);
        wide = reaches ? wide : min(wide, max(across / 0.3f, 1.0f));
        g_lamp_penumbra = before;
    }
    wide = min(wide, clamp(sum / near_, 1.0f, kNoOccluder));
    added = min(added + light, float3(32.0f, 32.0f, 32.0f));
    const float3 mine = rt_radiance(shine, 32.0f) / max(pbr_mirrors(on.look), 1e-3f);
    const float had = dot(shown.rgb, kLuminance), more = dot(mine, kLuminance);
    if (more > 0.0f && shine_near > 0.0f) {
        shown = rt_finite(float4(shown.rgb + mine, clamp((had + more) / (had / max(shown.a, 1.0f) + more * shine_near / max(dot(shine, kLuminance), 1e-20f)), 1.0f, kNoOccluder)));
    }
}

// One pixel's lamps (main): its light and highlight written, its reservoir `held` for main to write.
void lights_at(uint3 id, out float4 held) {
    held = float4(0.0f, 0.0f, 0.0f, 0.0f);  // none, until the lights say otherwise
    uint width, height;
    g_lights.GetDimensions(width, height);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const int2 pixel = int2(id.xy);
    const bool second = rt_second_layer();
    if (second && g_item_map.Load(int3(pixel, 0)).x == 0u) {
        return;
    }
    g_lights_spec[id.xy] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    const uint level = rt_part(kPartLights);  // off: none; low: four candidates, the frame before's and one beside it
    if (level == 0u) {
        g_lights[id.xy] = float4(0.0f, 0.0f, 0.0f, kNoOccluder);
        return;
    }
    // Low (R-2): a checkerboard of rays on the opaque layer, the other half each frame. A pixel left out carries the frame
    // before's reservoir at its point, its light renumbered into this frame's list, and marks its share (a -1): the
    // denoiser's first pass takes its neighbours'.
    if (level == 1u && !second && ((id.x + id.y + g_more.y) & 1u) != 0u) {
        if (rt_history()) {
            const float4 motion = g_motion.Load(int3(pixel, 0));
            uint across, high;
            g_reservoirs_before.GetDimensions(across, high);
            const int2 from = int2(floor(float2(id.xy) + 0.5f + motion.xy));
            if (motion.z > 1.0f && from.x >= 0 && from.y >= 0 && from.x < int(across) && from.y < int(high)) {
                const float4 theirs = g_reservoirs_before.Load(int3(from, 0));
                uint was_index, point_;
                lamp_read(theirs, was_index, point_);
                if (was_index != 0u && was_index <= g_kept.y) {
                    const uint index = g_drops.Load(g_kept.x + (was_index - 1u) * 4u);
                    if (index < g_glow.w) {
                        held = lamp_kept(index, point_, theirs.b, theirs.a);
                    }
                }
            }
        }
        g_lights[id.xy] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }
    const float4 guide = g_guide.Load(int3(pixel, 0));
    float3 added = float3(0.0f, 0.0f, 0.0f);
    float wide = kNoOccluder;
    float4 shown = float4(0.0f, 0.0f, 0.0f, 0.0f);
    // A tile no light reaches (the host bins each light into every tile its reach covers) keeps no reservoir: nothing
    // the frame before kept could light it, and a reservoir with candidates but no light would only stand in Z below.
    const uint2 run = guide.a != 0.0f ? lamp_run(id.xy) : uint2(0u, 0u);
    if (run.y != 0u) {
        const float4 motion = g_motion.Load(int3(pixel, 0));
        const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), motion.w);
        const uint lights = run.y;
        // Not on itself: a light adds nothing to its own body, the parts of its model that glow this frame (item word 14
        // bit 25); the model's other parts take its light. A pixel whose item is not known keeps its slot's rule.
        const uint here = g_item_map.Load(int3(pixel, 0)).x;
        // Its other parts are lit by those lamps but one inside its body (a being's own glow: kSelfOnlyOwnBody).
        const uint self = here == 0u || (g_items.Load(g_at.x + (here - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? s.slot
                                                                                                                   : s.slot | kSelfOnlyOwnBody;
        // What the pixel shows of a light. From Medium up its highlight counts too: below, the lamps light bodies alone.
        LampSurface on;
        const float4 material = g_material.Load(int3(pixel, 0));
        on.s = mirror_surface(here, material, g_base.Load(int3(pixel, 0)).rgb);
        // (Its shares as rt_reflect_out.hlsl finds them: the highlight is divided by what that multiplies it by.)
        const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
        on.look = mirror_look(here, on.s, -dot(dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal, look), 0.0f, kRtFlat);
        on.turn = mirror_turn(g_guide, g_normals, pixel, guide, s.smooth_);
        on.body = max(dot(on.look.diffuse + on.look.sheen, kLuminance), 0.02f);  // (a hit in a mirror reads a metal's light too)
        on.shines = level >= 2u && mirror_lit(uint(material.b * 255.0f + 0.5f));
        uint seed = rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 4099u);
        // This frame's candidates: the canonical reservoir (RIS: its contribution weight W, the sum of the candidates'
        // weights over their count and its light's target here).
        g_lamp_self = self;
        const uint tries = lamp_tries(lights, level);
        uint picked[kMostTries];  // each candidate's place in the tile's list
        float stands_[kMostTries];  // and what it stands for
        uint picks = tries;
        [unroll] for (uint m = 0u; m < kMostTries; ++m) {
            picked[m] = m;
            stands_[m] = 1.0f;
        }
        [branch] if (lights > tries) {
            uint reaching = 0u;
            [unroll] for (uint c = 0u; c < 16u; ++c) {
                reaching += countbits(s_reach[c]);
            }
            picks = 0u;
            [branch] if (reaching <= tries) {
                [loop] for (uint word = 0u; word < 16u; ++word) {
                    uint bits = s_reach[word];
                    [loop] while (bits != 0u) {
                        picked[picks++] = word * 32u + firstbitlow(bits);
                        bits &= bits - 1u;
                    }
                }
            } else {
                const float4 faces = on.shines ? float4(dot(on.look.mirror, kLuminance), shade_lamp_share(true, on.s.roughness), on.look.coat, shade_lamp_share(true, on.s.coat_roughness)) :
                                                 float4(0.0f, 1.0f, 0.0f, 1.0f);
                float until[16], all = 0.0f;  // what the lamps lay, added up to each word's end
                [loop] for (uint word = 0u; word < 16u; ++word) {
                    uint bits = s_reach[word];
                    [loop] while (bits != 0u) {
                        const uint k = word * 32u + firstbitlow(bits);
                        bits &= bits - 1u;
                        all += lamp_weighs(on, g_glow.x + g_tiles.Load(g_glow.z + (run.x + k) * 4u) * 48u, s.at, s.smooth_, -look, faces);
                    }
                    until[word] = all;
                }
                const float step_ = all / float(tries), first = lamp_first(rt_sample(id.xy, g_more.y, kSampleLightTry).x, rt_hash(seed ^ 0x9E3779B9u));
                uint taken = 0u;
                [loop] for (uint again = 0u; again < 16u && all > 0.0f && taken < tries; ++again) {
                    if (lamp_tried(until[again], step_, first, tries) <= taken) {
                        continue;
                    }
                    uint bits = s_reach[again];
                    float so_far = again != 0u ? until[again - 1u] : 0.0f;
                    [loop] while (bits != 0u && taken < tries) {
                        const uint k = again * 32u + firstbitlow(bits);
                        bits &= bits - 1u;
                        const float w = lamp_weighs(on, g_glow.x + g_tiles.Load(g_glow.z + (run.x + k) * 4u) * 48u, s.at, s.smooth_, -look, faces);
                        so_far += w;
                        const uint before = lamp_tried(so_far, step_, first, tries);
                        if (before > taken && w > 0.0f) {
                            picked[picks] = k;
                            stands_[picks] = float(before - taken) * step_ / w;
                            ++picks;
                            taken = before;
                        }
                    }
                }
            }
        }
        float sum = 0.0f;
        LampSample canon;
        canon.index = 0xFFFFFFFFu;
        canon.point_ = min(uint(rt_sample(id.xy, g_more.y, kSampleLightDisc).x * float(kLampPoints)), kLampPoints - 1u);
        canon.weight = canon.shows = 0.0f;
        canon.count = float(tries);
        canon.light = float3(0.0f, 0.0f, 0.0f);
        canon.place = float4(0.0f, 0.0f, 0.0f, 0.0f);
        canon.slot = 0u;
        g_lamp_on = on;
        // What all the lamps would lay on the body and show on the faces, unshadowed, by the candidates (lamp_all_shown); the highlight's
        // way by nearness.
        const bool under = (g_more.z & 4096u) != 0u;
        float3 all_light = float3(0.0f, 0.0f, 0.0f), all_shine = float3(0.0f, 0.0f, 0.0f);
        float shine_near = 0.0f;
        [loop] for (uint k = 0u; k < picks; ++k) {
            const float stands = stands_[k];
            const uint index = g_tiles.Load(g_glow.z + (run.x + picked[k]) * 4u);
            float4 place;
            uint slot;
            float3 light;
            const float mine = lamp_shows(index, s.at, s.smooth_, light, place, slot);
            if (!(mine > 0.0f)) {
                continue;
            }
            {
                const float way = max(length(place.xyz - s.at), 1.0f);
                const float3 through = under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f);
                const float3 shine = g_lamp_shine * through * stands;
                all_light += light * through * stands;
                all_shine += shine;
                shine_near += dot(shine, kLuminance) / way;
            }
            // Its weight: what it shows here by how many of the list it stands for, as a share of the candidates.
            const float w = mine * stands * canon.count;
            sum += w;
            seed = rt_hash(seed + k * 7919u + 1u);
            if (rt_unit(seed) * sum < w) {
                canon.index = index;
                canon.light = light;
                canon.shows = mine;
                canon.place = place;
                canon.slot = slot;
            }
        }
        canon.weight = canon.index != 0xFFFFFFFFu ? sum / (canon.count * canon.shows) : 0.0f;
        // The frame before's reservoirs at the pixel's point and near it, where the surface there is the pixel's own kind:
        // each its light (this frame's number; none where it kept none, its light is gone, or it found it in shadow), its
        // contribution weight, its confidence (the candidates behind it) and its surface, taken into this frame's eye space
        // (the frame before's from this one's is the camera's move: its inverse is its rotation's transpose).
        const float rate = rt_history_scale(), most_light = rt_lasts(kMostLightM, rate);
        LampOther others[kLampOthers];
        uint count = 0u;
        for (uint k = 0u; k < kLampOthers; ++k) {
            others[k].index = 0xFFFFFFFFu;
            others[k].point_ = 0u;
            others[k].weight = others[k].count = 0.0f;
            others[k].at = others[k].n = others[k].from = float3(0.0f, 0.0f, 0.0f);
            others[k].own = false;
        }
        if (rt_history() && motion.z > 1.0f) {
            uint across, high;
            g_reservoirs_before.GetDimensions(across, high);
            const float away_before = motion.z;
            const float2 was = float2(id.xy) + 0.5f + motion.xy;
            const float3 before = rt_eye_ray(g_ray_before, was) * away_before;
            const float3 facing_before = float3(dot(g_before[0].xyz, s.smooth_), dot(g_before[1].xyz, s.smooth_), dot(g_before[2].xyz, s.smooth_));
            const float3 move = float3(g_before[0].w, g_before[1].w, g_before[2].w);
            // The frame before's own reservoir and one beside it (two beside it at Ultra). Low too: with its own alone its few
            // candidates (four a frame, half the pixels) reached a street of lamps one by one, and every stone flickered.
            const uint asked = rt_part_ultra(kPartLights) ? 3u : 2u;
            for (uint j = 0u; j < asked; ++j) {
                // High's own memory is enough once it is long; the one beside it is for what has just come into sight. (Ultra asks both always.)
                if (j != 0u && level >= 2u && asked == 2u && count != 0u && others[0].count >= rt_lasts(kLampsSure, rate)) {
                    break;
                }
                float2 from_at = was;
                if (j != 0u) {
                    const float2 near_ = rt_sample(id.xy, g_more.y, kSampleLightNear + (j == 2u ? kSampleSecond : 0u));
                    const float turn = near_.x * 6.2831853f;
                    from_at += float2(cos(turn), sin(turn)) * (sqrt(near_.y) * 12.0f);
                }
                int2 from = int2(floor(from_at));
                if (from.x < 0 || from.y < 0 || from.x >= int(across) || from.y >= int(high)) {
                    continue;
                }
                float4 there = g_guide_before.Load(int3(from, 0));
                [branch] if (j == 0u && (g_more.z & 2048u) != 0u) {  // raw signals: rt_shuffled
                    const int2 beside = clamp(rt_shuffled(from, rt_hash(g_more.y)), int2(0, 0), int2(int(across), int(high)) - 1);
                    const float4 other = g_guide_before.Load(int3(beside, 0));
                    if (other.a != 0.0f && other.g == there.g && other.b == there.b &&
                        rt_same_piece(dot(rt_unpack_normal(other.a), rt_unpack_normal(there.a)), there.r, other.r)) {
                        from = beside;
                        there = other;
                    }
                }
                if (there.a == 0.0f) {
                    continue;
                }
                const float3 place_before = rt_eye_ray(g_ray_before, float2(from) + 0.5f) * there.r;
                const float3 normal_before = rt_unpack_normal(there.a);
                if (abs(dot(facing_before, place_before - before)) > 0.02f * away_before + 2.0f ||
                    dot(facing_before, normal_before) < 0.85f) {
                    continue;
                }
                const float4 theirs = g_reservoirs_before.Load(int3(from, 0));
                const float behind = min(theirs.a, most_light);
                if (!(behind > 0.0f)) {
                    continue;
                }
                const float3 b = place_before - move;
                const float3 there_at = g_before[0].xyz * b.x + g_before[1].xyz * b.y + g_before[2].xyz * b.z;
                const float3 there_n = normalize(g_before[0].xyz * normal_before.x + g_before[1].xyz * normal_before.y +
                                                 g_before[2].xyz * normal_before.z);
                others[count].at = there_at;
                others[count].n = there_n;
                others[count].from = there_at + there_n * max(0.003f * length(there_at), 0.5f);
                others[count].count = behind;
                others[count].own = j == 0u;
                uint was_index;
                lamp_read(theirs, was_index, others[count].point_);
                if (was_index != 0u && was_index <= g_kept.y && theirs.b > 0.0f) {
                    const uint index = g_drops.Load(g_kept.x + (was_index - 1u) * 4u);
                    if (index < g_glow.w) {
                        others[count].index = index;
                        others[count].weight = theirs.b;
                    }
                }
                ++count;
            }
        }
        // (A light new this frame was none of the others' tries: its light a frame ago is 0.)
        const bool known = canon.index != 0xFFFFFFFFu && asfloat(g_drops.Load(g_kept.x + max(g_kept.y, 1u) * 4u + canon.index * 16u + 12u)) > 0.0f;
        g_lamp_from = s.origin;
        g_lamp_facet = float4(s.normal, s.lift);
        LampSample kept = lamp_share(canon, known, others, count, s.at, s.smooth_, s.origin, most_light, seed);
        kept.weight = min(rt_finite(kept.weight), 60000.0f);
        if (kept.weight > 0.0f) {
            // The camera under water (g_more.z bit 12): what it sees lies in the water, and a lamp's light reaches it
            // through as much water as the way from the lamp (rt_water_absorb, as the sun's rays under water take).
            if (under) {
                kept.light *= rt_water_absorb(length(kept.place.xyz - s.at));
            }
            const float arrives = kept.weight * kept.shows * canon.count / max(sum, 1e-20f), all_shown = lamp_all_shown(arrives);
            // Far over what a picture shows is cut.
            added = min(lerp(kept.light * kept.weight, all_light * arrives, all_shown), float3(32.0f, 32.0f, 32.0f));
            wide = clamp(length(kept.place.xyz - s.at), 1.0f, kNoOccluder);
            const float3 whole = lamp_highlight(on, kept.index, kept.light, kept.place, s.at, s.smooth_, true);
            const float rough_ = dot(lamp_highlight(on, kept.index, kept.light, kept.place, s.at, s.smooth_, false), kLuminance);
            // (The candidates' highlights are without what a wide light's lobe loses: made good as the kept one's is.)
            const float good = rough_ > 1e-6f ? clamp(dot(whole, kLuminance) / rough_, 0.5f, 2.0f) : 1.0f;
            const float3 spec = lerp(whole * kept.weight, all_shine * (arrives * good), all_shown);
            const float shine_way = shine_near > 0.0f ? dot(all_shine, kLuminance) / shine_near : kNoOccluder;
            shown = rt_finite(float4(rt_radiance(spec, 32.0f) / max(pbr_mirrors(on.look), 1e-3f),
                                     clamp(lerp(length(kept.place.xyz - s.at), shine_way, all_shown), 1.0f, kNoOccluder)));
        }
        held = lamp_kept(kept.index, kept.point_, kept.weight, kept.count);
        wide = g_lamp_penumbra > 0.0f ? min(wide, max(g_lamp_penumbra / 0.3f, 1.0f)) : wide;  // (rt_diffuse_radius then blurs by half of the penumbra)
    }
    [branch] if (g_grid.w != 0u && guide.a != 0.0f && lines_reach()) {
        lines_at(pixel, guide, level, added, shown, wide);
    }
    g_lights_spec[id.xy] = shown;
    g_lights[id.xy] = rt_finite(float4(added, wide));
}

// Low's checkerboard (R-2, lights_at) on the opaque layer: a thread a pair of pixels side by side in a row, the board's
// two colours (one traced, one that carries its reservoir from the frame before), on a grid half the width (the walk's
// dispatch), so every wave traces whole; a thread a pixel left half of each wave's lanes waiting on the others' rays.
// Every other level, and the second layer, a thread a pixel. (One call of lights_at either way: the pass's code once.)
[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID, uint flat : SV_GroupIndex) {
    const bool pairs = rt_part(kPartLights) == 1u && !rt_second_layer();
    // The group's lamps, where the tile lists more than a pixel tries.
    if (flat < 16u) {
        s_reach[flat] = 0u;
        s_lines[flat] = 0u;
    }
    if (flat == 0u) {
        s_nearest = 0x7F7FFFFFu;
        s_farthest = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    const uint2 across = uint2(pairs ? 16u : 8u, 8u), first = thread.xy / 8u * across;
    const uint2 run = lamp_run(first);
    const bool crowded = run.y > lamp_tries(run.y, rt_part(kPartLights));
    if (crowded || g_grid.w != 0u) {
        [loop] for (uint p = 0u; p < (pairs ? 2u : 1u); ++p) {
            const float4 shows = g_guide.Load(int3(pairs ? int2(thread.x * 2u + p, thread.y) : int2(thread.xy), 0));
            if (shows.a != 0.0f) {
                InterlockedMin(s_nearest, asuint(max(shows.r, 0.0f)));
                InterlockedMax(s_farthest, asuint(max(shows.r, 0.0f)));
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if ((crowded || g_grid.w != 0u) && s_farthest >= s_nearest) {
        group_lamps(flat, first, across, crowded ? run.y : 0u, run);
    }
    GroupMemoryBarrierWithGroupSync();
    uint width, height;
    g_lights.GetDimensions(width, height);
    [loop] for (uint k = 0u; k < (pairs ? 2u : 1u); ++k) {
        const uint2 at = pairs ? uint2(thread.x * 2u + k, thread.y) : thread.xy;
        float4 held;
        lights_at(uint3(at, thread.z), held);
        if (at.x < width && at.y < height) {
            g_reservoirs[at] = held;
        }
    }
}
