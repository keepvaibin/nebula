// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The local lights pass: every emitter (the game's point lights, glowing meshes, each particle of a glowing effect) at
// each pixel's surface, by spatiotemporal reservoir resampling (ReSTIR DI: Bitterli et al. 2020; resampled importance
// sampling: Talbot et al. 2005). A pixel keeps ONE light, chosen in proportion to what each would add here unshadowed,
// out of:
//   this frame's candidates: every light of the tile's that reaches what its 8 x 8 pixels show (group_lamps), each weighed once and one drawn in
//   the same walk (lamp_drawn), so the sum of them all, unshadowed, is known without noise; at Medium four of them (lamp_tried);
//   the reservoirs of the frame before at the pixel's own point (found by its motion) and at one near it, where the surface
//   there is the pixel's own (lamp_was_here: its item, plane, facing and stuff): each stands for all the candidates it
//   was itself chosen among, so a pixel sees what hundreds of tries would find.
// What a light adds is what the pixel would SHOW of it: its light on the body and its highlight on the faces, both unshadowed
// (lamp_shows). Chosen by the light on the body alone, a smooth floor seldom drew the lamp whose highlight it shows.
// The reservoirs are shared by what each of the two could have kept of a light, shadow and all (rt_lights_reuse.hlsli), so on
// average a pixel gets the sum of every light with its shadow, by as many rays however many lights there are: one for this
// frame's sample, one from each neighbour that sample might have come from, one more where the kept light is another's. The denoiser
// takes what noise is left. Not on itself.
// Where all of them arrive whole it shows the sum of what they lay there, by the share that arrives (lamp_all_shown): the one it kept says how
// much, never which.
// The kept light also gives its highlight on every lit surface (the surface's own lobes, its coat's too, widened by the
// source's size as it is seen, Karis 2013), by the same weight: LightsSpec, over what the surface mirrors (pbr_mirrors), so it is
// one signal with the reflections' R, and rt_reflect_out.hlsl multiplies both by that once. By brightness, each lobe in the colour it
// mirrors (rt_in_its_colour): a dark channel is over no more than the others.
// The second layer (g_pass.x 1: the nearest blended surface a pixel) is done the same way, with its own reservoirs.
#include "rt_common.hlsli"
#include "rt_mirror.hlsli"  // mirror_surface: what the pixel is made of
#include "rt_history.hlsli"  // rt_penumbra
#include "rt_strand_shine.hlsli"  // rt_in_its_colour

Texture2D<float4> g_guide : register(t9);
Texture2D<float4> g_normals : register(t10);
Texture2D<float4> g_motion : register(t11);
Texture2D<float4> g_reservoirs_before : register(t12);  // the frame before's
Texture2D<float4> g_guide_before : register(t13);       // and its guide: what surface each of those pixels was
Texture2D<float4> g_material : register(t14);           // S.material: r roughness, g metal, b class and flags
Texture2D<float4> g_base : register(t15);               // S.base: a metal's F0 colour
Texture2D<float4> g_line_light : register(t16);         // what the glowing lines lay and show, and the segment to ask (rt_line_light.hlsl, rt_line_shine.hlsl)
Texture2D<float4> g_line_shine : register(t17);
Texture2D<uint4> g_line_pick : register(t18);
Texture2D<uint2> g_line_tiles : register(t19);
// rgb the light on the body; a how wide the light's shadows are, units (twice the lamp's radius: the denoiser blurs no wider;
// kNoOccluder where none reaches), -1 where no ray was cast this frame (the checkerboard).
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lights : register(u0);
// The pixel's reservoir: r, g the kept light's number in this frame's list, from 1, in two parts (each whole in a half
// float; 0: none), g the point of its disc too (kLampPoints, times 8); b its weight (what its unshadowed light is
// multiplied by; 0 where it was found in shadow); a how many candidates stand behind it and what its surface is made of (lamp_packed).
RT_FORMAT(rgba16f) RWTexture2D<float4> g_reservoirs : register(u1);
// The kept light's highlight, rgb, over what the surface mirrors; a how far off the lamp is.
RT_FORMAT(rgba16f) RWTexture2D<float4> g_lights_spec : register(u2);
// How bright the lamps and the lines would be on the pixel with nothing in their way, x on the body, y over what its faces mirror: sums in closed form, none of it
// drawn by chance, so that from one frame to the next they differ by what the lights did (rt_nrd_pack.hlsl). Under 0 at a pixel left out. Written with g_pass.z.
RT_FORMAT(rg16f) RWTexture2D<float2> g_lights_whole : register(u3);
static float2 g_whole;

// ---- A sample: a light and one of kLampPoints points of its disc as a surface sees it (Roberts' R2 set over the disc).
static const uint kLampPoints = 256u;
float2 lamp_point(uint point_) {
    return frac(float2(0.5f, 0.5f) + float2(0.7548776662f, 0.5698402910f) * float(point_));
}
float4 lamp_kept(uint index, uint point_, float weight, uint behind) {  // `behind`: lamp_packed
    const uint n = index == 0xFFFFFFFFu ? 0u : index + 1u;
    return rt_finite(float4(float(n & 1023u), float((n >> 10u) + point_ * 8u), weight, f16tof32(behind)));
}
// The light a reservoir of the frame before kept, by this frame's number (0xFFFFFFFF: none, or its light is gone).
uint lamp_read(float4 kept, out uint point_) {
    const uint high = uint(kept.g), number = uint(kept.r) + (high & 7u) * 1024u;
    point_ = high >> 3u;
    const uint index = number != 0u && number <= g_kept.y ? g_drops.Load(g_kept.x + (number - 1u) * 4u) : 0xFFFFFFFFu;
    return index < g_glow.w ? index : 0xFFFFFFFFu;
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
    return (rt_in_its_colour(pbr_light_mirror(lit, wide, v, l), on.look.mirror) * shade_lamp_share(body, on.s.roughness) +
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
    const bool reaches = !(reach > 1.0f) || !shadow_walk(from, aim, reach, kMaskSolid | kMaskCutout, slot, true);
    [branch] if (!reaches && own) {
        const float across = rt_penumbra(place.w, s_shadow_at, far_);
        g_lamp_penumbra = g_lamp_penumbra > 0.0f ? min(g_lamp_penumbra, across) : across;
    }
    return reaches;
}

#include "rt_lights_reuse.hlsli"
#include "rt_lines.hlsli"

// ---- The group's lamps. A tile lists every lamp whose reach covers it in the picture, at any depth: hundreds in the Observatory, of which a few
// reach the wall behind. The lamps near the eye's way were its four strongest and laid nothing there, and the one that lit the wall was tried
// by chance. So the group's 64 threads hold each of them once against the ball about what its pixels show.
static const uint kLampsAsked = 8u;  // a tile's list up to this long is asked whole
groupshared uint s_reach[16];  // a bit for each of the tile's lamps (kRtMostEmitters at most)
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
// ---- The glowing lines (rt_lines.hlsli): all of them, as whole of them arrives as the one segment drawn finds open, at a point drawn by what it lays.
static const float kLineAsks = 0.02f;  // of the pixel's other lamps' light and highlight: under it all lines together ask no ray
// What they lay and show at a pixel, of one kind (line_own's `lobe`): its own, or taken from the four about it, and one of their picks by what each brings.
void lines_taken(int2 pixel, uint lobe, LineFour four, uint seed, out float4 light, out float4 shine, out uint pick) {
    int2 from[4];
    float share[4];
    const bool own = line_own(four, pixel, lobe, from, share);
    light = shine = float4(0.0f, 0.0f, 0.0f, 0.0f);
    pick = kLineNone;
    float u = rt_unit(seed), sum = 0.0f, about = 0.0f;
    [loop] for (uint k = 0u; k < (own ? 1u : 4u); ++k) {
        const int2 at = own ? pixel : from[k];
        const float part = own ? 1.0f : share[k], over = max(part, 0.0f);  // (past the outer ones of a patch's four the line through them goes on)
        if (part == 0.0f) {
            continue;
        }
        const uint4 theirs = g_line_pick.Load(int3(at, 0));
        const float4 lays = lobe == 0u ? g_line_light.Load(int3(at, 0)) : float4(0.0f, 0.0f, 0.0f, kNoOccluder);
        const float4 shows = lobe == 0u ? g_line_shine.Load(int3(at, 0)) : line_unpack(theirs.zw);
        light += float4(part * lays.rgb, over / max(lays.a, 1.0f));
        shine += float4(part * shows.rgb, over / max(shows.a, 1.0f));
        about += over;
        const uint named = lobe == 0u ? theirs.x : theirs.y;
        const float brings = named != kLineNone ? over * dot(lays.rgb + shows.rgb, kLuminance) : 0.0f;
        sum += brings;
        const float chance = brings / max(sum, 1e-20f);
        if (u < chance) {
            pick = named;
            u /= chance;
        } else {
            u = (u - chance) / max(1.0f - chance, 1e-6f);
        }
    }
    light = float4(max(light.rgb, 0.0f), light.a > 0.0f ? about / light.a : kNoOccluder);
    shine = float4(max(shine.rgb, 0.0f), shine.a > 0.0f ? about / shine.a : kNoOccluder);
}
// The segment a pixel's one ray asks for where four pixels of an 8 x 8 are worked out for all: another such pixel's about it, on its own face, drawn anew for each.
// By the four of its own patch alone 64 pixels asked for the same four segments, and where some lie in shadow the light stood in blotches a patch wide, which a
// denoiser takes for things of the scene.
uint line_about(int2 pixel, float4 guide, uint pick) {
    const int2 from = line_stander(pixel, rt_sample(uint2(pixel), s_lamps_frame, kSampleLightTry | kSampleSecond));
    uint across, high;
    g_guide.GetDimensions(across, high);
    if (any(from < 0) || any(from >= int2(across, high))) {
        return pick;
    }
    const float4 theirs = g_guide.Load(int3(from, 0));
    const float3 n = rt_unpack_normal(guide.a);
    const float off = dot(n, rt_eye_ray(g_ray, float2(from) + 0.5f) * theirs.r - rt_eye_ray(g_ray, float2(pixel) + 0.5f) * guide.r);
    if (theirs.a == 0.0f || theirs.g != guide.g || theirs.b != guide.b || dot(rt_unpack_normal(theirs.a), n) < kLineAlike || abs(off) > 0.02f * guide.r + 1.0f) {
        return pick;
    }
    const uint2 head = line_head(g_line_tiles, from);
    const uint there = head.x != 0u && (head.y >> (line_quarter_of(from) * 4u) & 3u) == 2u ? g_line_pick.Load(int3(from, 0)).x : kLineNone;
    return there != kLineNone ? there : pick;
}
// `added` its lamps' light, `shown` their highlight and its way (g_lights_spec's), `wide` g_lights' a.
void lines_at(int2 pixel, float4 guide, float4 material, uint item, inout float3 added, inout float4 shown, inout float wide) {
    const uint2 head = line_head(g_line_tiles, pixel);
    [branch] if (head.x == 0u) {
        return;  // (nothing is written for a tile that has none: rt_line_light.hlsl)
    }
    uint width, height;
    g_lights.GetDimensions(width, height);
    const LineFour four = line_four(pixel, head.y, g_line_tiles, g_guide, g_material, int2(width, height), guide, material);
    const uint seed = uint(pixel.x) + uint(pixel.y) * 8192u + g_more.y * 9781u;
    uint pick, shown_, named = kLineNone;  // (`named`: the line whose highlight the ray asks for, its segment not yet drawn)
    float4 light, shine;
    lines_taken(pixel, 0u, four, rt_hash(seed + 36887u), light, shine, pick);
    [branch] if ((four.rates & 3u) == 2u && pick != kLineNone) {
        pick = line_about(pixel, guide, pick);
    }
    // The sharp highlight, and whose shadow the one ray asks for: by what each shows the eye.
    [branch] if (line_marked(head.y, kLineFine, line_quarter_of(pixel)) && line_sharp(material, item)) {
        float4 fine, none;
        lines_taken(pixel, 1u, four, rt_hash(seed + 61441u), none, fine, shown_);
        [branch] if (shown_ != kLineNone) {
            const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), 0.0f);
            const PbrLook look = mirror_look(item, mirror_surface(item, material, g_base.Load(int3(pixel, 0)).rgb), abs(dot(s.smooth_, normalize(s.at))), 0.0f, kRtFlat);
            const float mirrors = dot(pbr_mirrors(look), kLuminance), faces = dot(fine.rgb, kLuminance) * mirrors;
            const float body = dot(light.rgb, kLuminance) * dot(look.diffuse + look.sheen, kLuminance) + dot(shine.rgb, kLuminance) * mirrors;
            if (pick == kLineNone || rt_unit(rt_hash(seed + 49157u)) * (body + faces) < faces) {
                named = shown_;
            }
            const float wide_ = dot(shine.rgb, kLuminance), sharp = dot(fine.rgb, kLuminance);
            shine = float4(shine.rgb + fine.rgb, (wide_ + sharp) / max(wide_ / max(shine.a, 1.0f) + sharp / max(fine.a, 1.0f), 1e-9f));
        }
    }
    g_whole += float2(dot(light.rgb, kLuminance), dot(shine.rgb, kLuminance));
    if (pick == kLineNone && named == kLineNone) {
        return;
    }
    float open_ = 1.0f;
    [branch] if (dot(light.rgb, kLuminance) > kLineAsks * dot(added, kLuminance) || dot(shine.rgb, kLuminance) > kLineAsks * dot(shown.rgb, kLuminance)) {
        const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), g_motion.Load(int3(pixel, 0)).w);
        pick = named != kLineNone ? line_shade(named, s.at, s.smooth_, rt_hash(seed + 24593u)) : pick;
        if (pick == kLineNone) {
            return;
        }
        const LampLine line_ = lamp_line(line_of(pick));
        const RtSeen seen = rt_segment_seen(pick & 0xFFFFu, s.at);
        const float2 u = rt_sample(uint2(pixel), s_lamps_frame, kSampleLightDisc | kSampleSecond);
        RtStrandDraw drawn = rt_strand_draw(u.y * line_lays(line_, seen, s.smooth_).share);
        rt_strand_pass(drawn, seen, s.smooth_, line_.r2, line_.reach2);
        const float3 to = drawn.to;
        const float before = g_lamp_penumbra;
        g_lamp_from = s.origin;
        g_lamp_facet = float4(s.normal, s.lift);
        g_lamp_penumbra = 0.0f;
        const bool reaches = lamp_reaches(s.origin, float4(s.at + to, rt_strand_thick(to, s.smooth_, sqrt(line_.r2))), line_.slot, min(uint(u.x * float(kLampPoints)), kLampPoints - 1u));
        open_ = reaches ? 1.0f : 0.0f;
        // Its shadow is as soft as the line is long (rt_diffuse_radius blurs by half of the penumbra).
        const float far_ = max(length(to), 1.0f), across = reaches ? 0.0f : rt_penumbra(min(line_.bound, far_), s_shadow_at, far_);
        wide = reaches ? wide : min(wide, max(across / 0.3f, 1.0f));
        g_lamp_penumbra = before;
    }
    wide = min(wide, light.a);
    added = min(added + light.rgb * open_, float3(32.0f, 32.0f, 32.0f));
    const float had = dot(shown.rgb, kLuminance), more = dot(shine.rgb, kLuminance) * open_;
    if (more > 0.0f) {
        shown = rt_finite(float4(shown.rgb + shine.rgb * open_, clamp((had + more) / (had / max(shown.a, 1.0f) + more / max(shine.a, 1.0f)), 1.0f, kNoOccluder)));
    }
}

// ---- The pixel's point as the frame before saw it, and whether a pixel of that frame showed the pixel's own surface: the same item, in its plane, facing
// its way, made of the same stuff. What a reservoir is taken over by, whichever pixel it comes from: the own point's, the one beside it, and the one a
// pixel left out of the checkerboard carries on. Carried on unasked, the wall a runner had just uncovered was lit by what the runner had kept.
struct LampThen {
    float2 was;    // its place in that picture
    float3 at, n;  // from that frame's eye
    float away;    // 0: not seen then
    float4 guide;
    uint stuff;
    int2 size;
};
LampThen lamp_then(int2 pixel, float4 guide, float4 motion, float4 material) {
    LampThen then;
    then.was = float2(pixel) + 0.5f + motion.xy;
    then.away = guide.a != 0.0f && rt_history() && motion.z > 1.0f ? motion.z : 0.0f;
    then.at = rt_eye_ray(g_ray_before, then.was) * then.away;
    then.n = guide.a != 0.0f ? rt_normal_before(rt_unpack_normal(guide.a)) : float3(0.0f, 0.0f, 1.0f);
    then.guide = guide;
    then.stuff = lamp_stuff(material.r, material.g);
    uint across, high;
    g_reservoirs_before.GetDimensions(across, high);
    then.size = int2(int(across), int(high));
    return then;
}
bool lamp_was_here(LampThen then, int2 from, out float4 there, out float4 kept) {
    there = kept = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (then.away == 0.0f || any(from < 0) || any(from >= then.size)) {
        return false;
    }
    there = g_guide_before.Load(int3(from, 0));
    if (there.a == 0.0f || there.g != then.guide.g || there.b != then.guide.b || dot(then.n, rt_unpack_normal(there.a)) < 0.85f ||
        abs(dot(then.n, rt_eye_ray(g_ray_before, float2(from) + 0.5f) * there.r - then.at)) > 0.02f * then.away + 2.0f) {
        return false;
    }
    kept = g_reservoirs_before.Load(int3(from, 0));
    const uint bits = f32tof16(kept.a);
    return bits >= 1024u && lamp_same_stuff(then.stuff, bits & 255u);
}

// One pixel's lamps (main): its light and highlight written, its reservoir `held` for main to write.
void lights_at(uint3 id, out float4 held) {
    held = float4(0.0f, 0.0f, 0.0f, 0.0f);  // none, until the lights say otherwise
    g_whole = float2(0.0f, 0.0f);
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
    const uint level = rt_part(kPartLights);  // off: none
    if (level == 0u) {
        g_lights[id.xy] = float4(0.0f, 0.0f, 0.0f, kNoOccluder);
        return;
    }
    const float4 guide = g_guide.Load(int3(pixel, 0)), motion = g_motion.Load(int3(pixel, 0)), material = g_material.Load(int3(pixel, 0));
    [branch] if (rt_eye_halves()) {
        rt_eye_side((uint(material.b * 255.0f + 0.5f) & kSurfaceUnder) != 0u);
    }
    // A thing that shows itself is asked nothing: no ray, and no share in what its neighbours take.
    [branch] if (!second && guide.a != 0.0f && rt_takes_none(material.b)) {
        g_lights_spec[id.xy] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        g_lights[id.xy] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        return;
    }
    const uint here = g_item_map.Load(int3(pixel, 0)).x;
    const LampThen then = lamp_then(pixel, guide, motion, material);
    // The checkerboard on the opaque layer, the other half each frame. A pixel left out carries on the reservoir its point had a frame ago, its light
    // renumbered into this frame's list, and marks its share (a -1): the denoiser's first pass takes its neighbours'.
    s_lamps_frame = g_more.y;
    if (!second && lamps_left_out(pixel, g_guide, int2(width, height), guide)) {
        g_whole = float2(-1.0f, -1.0f);
        g_lights_spec[id.xy] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        g_lights[id.xy] = float4(0.0f, 0.0f, 0.0f, -1.0f);
        float4 there, theirs;
        if (lamp_was_here(then, int2(floor(then.was)), there, theirs)) {
            uint point_;
            const uint index = lamp_read(theirs, point_);
            if (index != 0xFFFFFFFFu) {
                held = lamp_kept(index, point_, theirs.b, f32tof16(theirs.a));
            }
        }
        return;
    }
    float3 added = float3(0.0f, 0.0f, 0.0f);
    float wide = kNoOccluder;
    float4 shown = float4(0.0f, 0.0f, 0.0f, 0.0f);
    // A tile no light reaches (the host bins each light into every tile its reach covers) keeps no reservoir: nothing
    // the frame before kept could light it, and a reservoir with candidates but no light would only stand in Z below.
    const uint2 run = guide.a != 0.0f ? lamp_run(id.xy) : uint2(0u, 0u);
    if (run.y != 0u) {
        const RtSurface s = rt_surface(pixel, guide, g_normals.Load(int3(pixel, 0)), motion.w);
        const uint lights = run.y;
        // Not on itself: a light adds nothing to its own body, the parts of its model that glow this frame (item word 14
        // bit 25); the model's other parts take its light. A pixel whose item is not known keeps its slot's rule.
        // Its other parts are lit by those lamps but one inside its body (a being's own glow: kSelfOnlyOwnBody).
        const uint self = here == 0u || (g_items.Load(g_at.x + (here - 1u) * kItemBytes + 56u) >> 25u & 1u) != 0u ? s.slot
                                                                                                                   : s.slot | kSelfOnlyOwnBody;
        // What the pixel shows of a light. From Medium up its highlight counts too: below, the lamps light bodies alone.
        LampSurface on;
        on.s = mirror_surface(here, material, g_base.Load(int3(pixel, 0)).rgb);
        // (Its shares as rt_reflect_out.hlsl finds them: the highlight is divided by what that multiplies it by.)
        const float3 look = rt_safe_normalize(s.at, float3(0.0f, 0.0f, -1.0f));
        on.look = mirror_look(here, on.s, -dot(dot(s.smooth_, look) < 0.0f ? s.smooth_ : s.normal, look), 0.0f, kRtFlat);
        on.turn = mirror_turn(g_guide, g_normals, pixel, guide, s.smooth_);
        on.body = max(dot(on.look.diffuse + on.look.sheen, kLuminance), 0.02f);  // (a hit in a mirror reads a metal's light too)
        on.shines = level >= 2u && mirror_lit(uint(material.b * 255.0f + 0.5f));
        uint seed = rt_hash(id.x + id.y * 8192u + g_more.y * 9781u + 4099u);
        // This frame's sample, the canonical one: its weight is what all of them show here over what it does.
        g_lamp_self = self;
        float sum = 0.0f, u = lamp_first(rt_sample(id.xy, s_lamps_frame, kSampleLightTry).x, rt_hash(seed ^ 0x9E3779B9u));
        LampSample canon;
        canon.index = 0xFFFFFFFFu;
        canon.point_ = min(uint(rt_sample(id.xy, s_lamps_frame, kSampleLightDisc).x * float(kLampPoints)), kLampPoints - 1u);
        canon.weight = canon.shows = 0.0f;
        // How many of the group's lamps are candidates: sixteen at High and Ultra, four below.
        const uint words = min((lights + 31u) >> 5u, 16u);
        uint reaching = 0u;
        [loop] for (uint w = 0u; w < words; ++w) {
            reaching += countbits(s_reach[w]);
        }
        const uint most_tries = level >= 3u ? kLampTries : kLampTriesFew;
        const bool some = reaching > most_tries;
        const uint tries = some ? most_tries : reaching;
        canon.count = min(float(some ? tries : lights), kLampsStand);
        canon.light = float3(0.0f, 0.0f, 0.0f);
        canon.place = float4(0.0f, 0.0f, 0.0f, 0.0f);
        canon.slot = 0u;
        g_lamp_on = on;
        // What the candidates would lay on the body and show on the faces, unshadowed (lamp_all_shown); the highlight's way by nearness.
        const bool under = rt_eye_under();
        float3 all_light = float3(0.0f, 0.0f, 0.0f), all_shine = float3(0.0f, 0.0f, 0.0f);
        float shine_near = 0.0f;
        const float start = some ? lamp_first(rt_sample(id.xy, s_lamps_frame, kSampleLightTry).y, rt_hash(seed ^ 0x7F4A7C15u)) : 0.0f;
        uint passed = 0u, tried = 0u;
        [loop] for (uint word = 0u; word < words; ++word) {
            uint bits = s_reach[word];
            [loop] while (bits != 0u && tried < tries) {
                const uint bit = firstbitlow(bits);
                bits &= bits - 1u;
                if (some && passed++ != lamp_tried(tried, tries, reaching, start)) {
                    continue;
                }
                ++tried;
                const uint index = g_tiles.Load(g_glow.z + (run.x + word * 32u + bit) * 4u);
                float4 place;
                uint slot;
                float3 light;
                const float mine = lamp_shows(index, s.at, s.smooth_, light, place, slot);
                if (!(mine > 0.0f)) {
                    continue;
                }
                const float way = max(length(place.xyz - s.at), 1.0f);
                const float3 through = under ? rt_water_absorb(way) : float3(1.0f, 1.0f, 1.0f), shine = g_lamp_shine * through;
                all_light += light * through;
                all_shine += shine;
                shine_near += dot(shine, kLuminance) / way;
                if (lamp_drawn(mine, sum, u)) {
                    canon.index = index;
                    canon.light = light;
                    canon.shows = mine;
                    canon.place = place;
                    canon.slot = slot;
                }
            }
        }
        sum *= some ? float(reaching) / float(tries) : 1.0f;  // (each stands for as many)
        // (Of more lamps than are asked, which are is chance: they say nothing.)
        g_whole = some ? g_whole : float2(dot(all_light, kLuminance), dot(all_shine / max(pbr_mirrors(on.look), 1e-3f), kLuminance));
        canon.weight = canon.index != 0xFFFFFFFFu ? sum / canon.shows : 0.0f;
        // The frame before's reservoirs at the pixel's point and near it, where the surface there is the pixel's own: each its light (this frame's
        // number; none where it kept none, its light is gone, or it found it in shadow), its contribution weight, its confidence (the candidates
        // behind it) and its surface, taken into this frame's eye space (the frame before's from this one's is the camera's move: its inverse is
        // its rotation's transpose).
        const float rate = rt_history_scale(), most_light = rt_lasts(kMostLightM, rate);
        LampOther others[kLampOthers];
        uint count = 0u;
        [unroll] for (uint o = 0u; o < kLampOthers; ++o) {
            others[o].index = 0xFFFFFFFFu;
            others[o].point_ = 0u;
            others[o].weight = others[o].count = 0.0f;
            others[o].at = others[o].n = others[o].from = float3(0.0f, 0.0f, 0.0f);
            others[o].own = false;
        }
        // The frame before's own reservoir and one beside it. Low too: by its own alone, asked at half the pixels, every stone of a street of lamps
        // flickered.
        [loop] for (uint j = 0u; j < kLampOthers; ++j) {
            // Its own memory is enough once it is long; the one beside it is for what has just come into sight.
            if (j != 0u && level >= 2u && count != 0u && others[0].count >= rt_lasts(kLampsSure, rate)) {
                break;
            }
            float2 from_at = then.was;
            if (j != 0u) {
                const float2 near_ = rt_sample(id.xy, s_lamps_frame, kSampleLightNear);
                const float turn = near_.x * 6.2831853f;
                from_at += float2(cos(turn), sin(turn)) * (sqrt(near_.y) * 12.0f);
            }
            const int2 from = int2(floor(from_at));
            float4 there, theirs;
            if (!lamp_was_here(then, from, there, theirs)) {
                continue;
            }
            float behind;
            uint stuff;
            lamp_unpacked(f32tof16(theirs.a), behind, stuff);
            behind = min(behind, most_light);
            if (!(behind > 0.0f)) {
                continue;
            }
            const float3 normal_before = rt_unpack_normal(there.a);
            const float3 b = rt_eye_ray(g_ray_before, float2(from) + 0.5f) * there.r - float3(g_before[0].w, g_before[1].w, g_before[2].w);
            const float3 there_at = g_before[0].xyz * b.x + g_before[1].xyz * b.y + g_before[2].xyz * b.z;
            const float3 there_n = normalize(g_before[0].xyz * normal_before.x + g_before[1].xyz * normal_before.y + g_before[2].xyz * normal_before.z);
            others[count].at = there_at;
            others[count].n = there_n;
            others[count].from = there_at + there_n * max(0.003f * length(there_at), 0.5f);
            others[count].count = behind;
            others[count].own = j == 0u;
            others[count].index = theirs.b > 0.0f ? lamp_read(theirs, others[count].point_) : 0xFFFFFFFFu;
            others[count].weight = others[count].index != 0xFFFFFFFFu ? theirs.b : 0.0f;
            ++count;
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
            const float arrives = kept.weight * kept.shows / max(sum, 1e-20f), all_shown = some ? 0.0f : lamp_all_shown(arrives);
            // Far over what a picture shows is cut.
            added = min(lerp(kept.light * kept.weight, all_light * arrives, all_shown), float3(32.0f, 32.0f, 32.0f));
            wide = clamp(length(kept.place.xyz - s.at), 1.0f, kNoOccluder);
            const float3 whole = lamp_highlight(on, kept.index, kept.light, kept.place, s.at, s.smooth_, true);
            const float rough_ = dot(lamp_highlight(on, kept.index, kept.light, kept.place, s.at, s.smooth_, false), kLuminance);
            // (The candidates' highlights are without what a wide light's lobe loses: made good as the kept one's is.)
            const float good = rough_ > 1e-6f ? clamp(dot(whole, kLuminance) / rough_, 0.5f, 2.0f) : 1.0f;
            const float3 spec = lerp(whole * kept.weight, all_shine * (arrives * good), all_shown);
            const float shine_way = shine_near > 0.0f ? dot(all_shine, kLuminance) / shine_near : kNoOccluder;
            // (No floor of a visible size: rt_reflect_out.hlsl multiplies by the share itself, and what stands under a floor would be dimmed by it.)
            shown = rt_finite(float4(rt_radiance(spec, 32.0f) / max(pbr_mirrors(on.look), 1e-3f),
                                     clamp(lerp(length(kept.place.xyz - s.at), shine_way, all_shown), 1.0f, kNoOccluder)));
        }
        held = lamp_kept(kept.index, kept.point_, kept.weight, lamp_packed(kept.count, then.stuff));
        wide = g_lamp_penumbra > 0.0f ? min(wide, max(g_lamp_penumbra / 0.3f, 1.0f)) : wide;  // (rt_diffuse_radius then blurs by half of the penumbra)
    }
    [branch] if (g_grid.w != 0u && guide.a != 0.0f) {
        lines_at(pixel, guide, material, here, added, shown, wide);
    }
    g_lights_spec[id.xy] = shown;
    g_lights[id.xy] = rt_finite(float4(added, wide));
}

// The checkerboard (lights_at) on the opaque layer: a thread a pair of pixels side by side in a row, the one lit and then the one
// that carries its reservoir from the frame before, on a grid half the width (the walk's dispatch), so every wave traces whole;
// a thread a pixel left half of each wave's lanes waiting on the others' rays. Else, and on the second layer, a thread a pixel.
// (One call of lights_at in every case: the pass's code once.)
[numthreads(8, 8, 1)]
void main(uint3 thread : SV_DispatchThreadID, uint flat : SV_GroupIndex) {
    const uint every = rt_second_layer() || g_pass.y == 0u ? 1u : 2u;
    const uint2 across = uint2(8u * every, 8u), first = thread.xy / 8u * across, corner = uint2(thread.x * every, thread.y);
    const uint2 run = lamp_run(first);
    const bool crowded = run.y > kLampsAsked;
    if (flat < 16u) {
        s_reach[flat] = !crowded && flat == 0u ? (1u << run.y) - 1u : 0u;
    }
    if (flat == 0u) {
        s_nearest = 0x7F7FFFFFu;
        s_farthest = 0u;
    }
    GroupMemoryBarrierWithGroupSync();
    if (crowded) {
        [loop] for (uint p = 0u; p < every; ++p) {
            const float4 shows = g_guide.Load(int3(corner + uint2(p, 0u), 0));
            if (shows.a != 0.0f) {
                InterlockedMin(s_nearest, asuint(max(shows.r, 0.0f)));
                InterlockedMax(s_farthest, asuint(max(shows.r, 0.0f)));
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if (crowded && s_farthest >= s_nearest) {
        group_lamps(flat, first, across, run.y, run);
    }
    GroupMemoryBarrierWithGroupSync();
    uint width, height;
    g_lights.GetDimensions(width, height);
    // The one lit first.
    const uint lit = every == 2u ? (thread.y ^ g_more.y) & 1u : 0u;
    [loop] for (uint k = 0u; k < every; ++k) {
        const uint2 at = corner + uint2(lit ^ k, 0u);
        float4 held;
        lights_at(uint3(at, thread.z), held);
        if (at.x < width && at.y < height) {
            g_reservoirs[at] = held;
            if (g_pass.z != 0u) {
                g_lights_whole[at] = min(g_whole, float2(60000.0f, 60000.0f));
            }
        }
    }
}
