// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Thick liquids: swamp, goo, tar, mud and lava. Their own picture is their relief (its lines are ridges, the flats between
// them hollows), and a slow swell, always calmer than the water's, lifts it and carries it a little. All of it is only to the
// eye: no mesh, no collision and no ray structure moves. Read by the surface pass (rt_surface.hlsl) and by a ray's hit
// (rt_shade.hlsli); one text for the shaders and C++ (thick_tests.cpp).
//
// Which liquid a surface is: the upper half of its record's height word (surface_record.hlsli word 15) where the lower half
// names no height map. The kind 0 there is any other surface, for which nothing here is read or run.
//   bits 16-19  the kind (kThick*)
//   bits 20-24  how light its picture is in its hollows, in 31 steps; bits 25-29 the same on its ridges (either may be the lighter)
//   bits 30-31  the kind's own
// Everything is in one space, the waves' world (rt_wave_world), where the swell stands still while the eye moves.
#ifndef NEBULA_RT_THICK_HLSLI
#define NEBULA_RT_THICK_HLSLI

static const uint kThickNone = 0u;
static const uint kThickSlime = 1u;       // swamp and goo: a wet skin, a soft mirror
static const uint kThickMud = 2u;         // mud, tar, ink: the same, stiffer
static const uint kThickDarkMatter = 3u;  // Bowser's: slime that hangs on walls, its swell slower
static const uint kThickHoney = 4u;       // clear amber in a cell or on a wall: long soft humps, its colour by how deep it is
static const uint kThickLava = 8u;        // the melt itself: falls, flows
static const uint kThickLavaCrust = 9u;   // plates of crust with the melt between them

// The kind a record's height word names (kThickNone: no thick liquid).
inline uint thick_kind(uint height_word) {
    return (height_word & 0xFFFFu) == 0xFFFFu ? (height_word >> 16u) & 15u : kThickNone;
}

// What a kind is. From the physics (D:/NebulaWork/g7/notes/THICK-RESEARCH.md): in a thick liquid a hump shorter than
// 2 pi (0.58 nu^2 / g)^(1/3) does not run as a wave but sinks where it stands, so the swell here has no short waves and rises
// and sinks in place. How long its waves are, how slow and how high is chosen for the eye: slower the thicker, and slight.
// The swamp's ridges stand 42 units over a picture laid 2,011 a repeat; the others' as steep, by how their own pictures are laid.
struct ThickKind {
    float relief;    // units from its hollows to its ridges
    float grows;     // the share of a repeat its relief is at least, to kThickGrown: a picture laid wide has as much shape
    float finest;    // the finest level of its picture the relief is read at: how round its ridges are
    float slopes;    // its picture's squared slope at that level, the mean over it (heights of 0 to 1 a repeat)
    float2 fades;    // how its levels past the finest lose that slope (thick_slopes_kept)
    float swell;     // units: the height of each of the swell's seven waves over its own wave number (thick_swell)
    float length_;   // units: the longest wave
    float seconds;   // the slowest wave's time up and down
    float repeat;    // units: a picture laid finer than this has its relief and its swell lowered with it (a miniature)
    float carry;     // how far the swell carries the picture along, times its height
};
static const float kThickGrown = 70.0f;  // units
inline ThickKind thick_kind_of(uint kind) {
    ThickKind k;
    k.relief = 42.0f;
    k.grows = 0.0f;
    k.finest = 2.0f;
    k.slopes = 190.0f;
    k.fades = float2(1.9f, 0.45f);  // measured on the swamp's picture
    k.swell = 9.0f;
    k.length_ = 1500.0f;
    k.seconds = 20.0f;
    k.repeat = 800.0f;
    k.carry = 2.5f;
    if (kind == kThickMud) {
        k.relief = 32.0f;
        k.finest = 1.0f;
        k.slopes = 60.0f;
        k.swell = 6.0f;
        k.length_ = 1300.0f;
        k.seconds = 26.0f;
        k.carry = 2.0f;
    }
    if (kind == kThickDarkMatter) {
        k.relief = 26.0f;
        k.swell = 8.0f;
        k.length_ = 1300.0f;
        k.seconds = 23.0f;
    }
    if (kind == kThickHoney) {
        // Its picture is faint soft clouds, laid 470 units a cell: read round, and a swell short enough to be seen in one cell.
        k.relief = 40.0f;
        k.finest = 3.0f;
        k.slopes = 2.1f;
        k.fades = float2(2.9f, 0.3f);  // measured on the honey's picture
        k.swell = 5.0f;
        k.length_ = 520.0f;
        k.seconds = 16.0f;
        k.repeat = 400.0f;
        k.carry = 2.0f;
    }
    if (kind == kThickLava) {
        k.relief = 16.0f;
        k.grows = 0.016f;
        k.finest = 1.0f;
        k.slopes = 150.0f;
        k.fades = float2(0.3f, 0.25f);  // both on LavaSun's height
        k.swell = 4.8f;
        k.length_ = 1700.0f;
        k.seconds = 30.0f;
        k.carry = 2.0f;
    }
    if (kind == kThickLavaCrust) {
        k.relief = 18.0f;
        k.grows = 0.016f;
        k.finest = 1.0f;
        k.slopes = 150.0f;
        k.fades = float2(0.3f, 0.25f);
        k.swell = 2.0f;
        k.length_ = 2400.0f;
        k.seconds = 48.0f;
        k.carry = 2.0f;
    }
    return k;
}

// What a surface knows of itself at the point looked at. All ways unit, in the waves' world.
struct ThickPlace {
    uint word;       // the record's height word
    float2 uv;       // the place on its colour map, as the draw moves it (rt_moved)
    float4 steps;    // the pixel's (or the ray cone's) two steps there
    float3 over_u;   // how the map's coordinate grows along the surface, a unit of the way (its gradient): u, then v
    float3 over_v;
    float3 place;
    float3 facet;    // the geometric and the smooth normal, both toward the eye
    float3 smooth_;
    float3 view;     // to the eye and to the sun
    float3 sun;
    float width;     // a pixel's (or the cone's) width at the point, units
    float seconds;   // the game's time, wrapped at an hour (g_stage.z)
    float rim;       // honey's: how dark the art's corners are there, 0 to 1: it is painted so where the cell's wall meets it
};

// How it looks there. For a surface that is no thick liquid: the place's own uv and smooth normal, 0, 1 and 0.
struct ThickLook {
    float2 uv;         // where the look meets the relief: the maps are read there
    float3 normal;     // the shading normal: relief and swell
    float height;      // the picture's height there, 0 its hollows to 1 its ridges
    float shade;       // what its own ridges leave of the sun, 1 all
    float open_;       // what they leave of the light from all about, 1 all: less at a ridge's foot
    float slope_lost;  // the slope variance the footprint no longer shows: into the roughness (Toksvig)
    float sheen;       // the soft light its wet skin shows from over the eye's shoulder, 0 to 1 (kThickDarkMatter, kThickHoney; else 0)
    float deep;        // how much honey the look goes through, 0 none to 1 (kThickHoney; else 0)
    float flow;        // how much of a bright line that runs over it stands here, 0 to 1 (kThickHoney), or how brightly a fold shines (kThickDarkMatter; else 0)
};

inline ThickLook thick_flat(ThickPlace p) {
    ThickLook l;
    l.uv = p.uv;
    l.normal = p.smooth_;
    l.height = 0.0f;
    l.shade = 1.0f;
    l.open_ = 1.0f;
    l.slope_lost = 0.0f;
    l.sheen = 0.0f;
    l.deep = 0.0f;
    l.flow = 0.0f;
    return l;
}

static const float kThickHoneyBends = 1.49f;  // honey's index: 1.474 to 1.504 by its water (Wikipedia, Honey)
static const float kThickHoneyHalf = 50.0f;  // units: half as deep as the comb's cells (their floor lies 107 under the skin)

// What the look does to the surface's own paint, after its maps are read at `l.uv`: colour linear. No ray meets this relief, so
// the little shade at the foot of its ridges is laid on the colour. Dark matter's lines the game draws on flat layers over a
// black body; here they are the body's ridges, and it is as wet as slime.
// Its stage gives it an even, dark sky and no sun, so a clear film over black showed nothing of its shape: lines painted on a
// box (as a dark mirror too, 12-22). Its skin therefore shows a broad soft light of its own, from above and behind the eye: each
// ridge is lit on its upper side and dark under it, and the swell moves that light. It is paint, not a glow: a shadow dims it.
static const float3 kThickDarkBody = float3(0.010f, 0.006f, 0.020f);
// Its folds are blue-violet and few shine at a time: the game lays a bright band over them by the way they face, so one is brilliant and the
// next nearly black. Here the swell under them turns them toward that band (thick_fold). A thin magenta line runs along each one's edge.
static const float3 kThickDarkFold = float3(0.26f, 0.17f, 1.0f), kThickDarkEdge = float3(0.16f, 0.0f, 0.16f);
static const float3 kThickFoldWay = float3(0.48f, 0.64f, 0.60f);
static const float kThickFoldTurn = 11.0f, kThickFoldLeast = 0.08f;
inline float thick_fold(float3 rise) {
    const float at = saturate(0.35f + kThickFoldTurn * dot(rise, kThickFoldWay));
    return kThickFoldLeast + (1.0f - kThickFoldLeast) * at * at;
}
// Honey is no painted card: the deeper it is the darker and redder its amber (its blue goes first, then its green: Beer and
// Lambert's law on the picture's colour), the picture's own gold where it runs thin at the rim, with a soft
// light on its humps, of its own gold: a cream one (blue 0.52) laid blue on a body that has none, and the whole honey was pale.
static const float3 kThickHoneyTakes = float3(0.01f, 0.14f, 1.5f);
static const float3 kThickHoneySheen = float3(1.0f, 0.66f, 0.05f);
static const float kThickHoneySheenMost = 0.10f;
// Its shine is its own gold, not a white skin over it (the game's honey keeps a pure gold, blue 25 of 255, under every light): so much of the
// light it sends back it sends back as a mirror of its colour. White alone, the bright sky lay on it as a pale veil.
static const float kThickHoneyGold = 0.35f;
// How deep it is from the shape the art gives it: a cell's honey is a pillow, its normals upright in the middle and leaning
// out toward the wall. A flat sheet is deep all over.
inline float thick_crown(ThickPlace p) {
    const float upright = saturate(dot(p.smooth_, p.facet));
    return saturate(1.0f - (1.0f - upright * upright) * 4.0f) * (1.0f - p.rim);
}
// How far the honey itself leans there, 0 on the level to 1 from 24 degrees on: a cell is a pillow and leans a little almost everywhere.
inline float thick_leans(ThickPlace p) {
    const float upright = saturate(dot(p.smooth_, p.facet));
    return saturate((1.0f - upright * upright) * 6.0f);
}
static const float3 kThickDarkSheen = float3(0.170f, 0.140f, 0.340f);
inline float thick_sheen(float3 n, float3 view) {
    const float3 key = view + float3(0.0f, 1.2f, 0.0f);
    const float3 back = n * (2.0f * dot(n, view)) - view;
    const float at = saturate(dot(back, key) / sqrt(max(dot(key, key), 1e-6f))), two = at * at;
    return two * two * two;
}
// The bright lines that run over honey: the game lays four round lights over it by its normal as the eye sees it (HighLightSample) and
// bends them by small waves (IndBendSmple, 110 to 180 units each): what shows is their edge, a thin line that runs from wave to wave.
// Its two large ones here, x and y where, z how wide, and within the first the edge of a smaller one: they crowd at one side. The waves alone hardly lean as far as a light's edge (0.22 off the level), so a
// line runs where the honey itself leans, at a cell's sides, and the waves bend it the more the more it leans there (thick_leans): counted
// in full near the middle, each crest that reached an edge closed a small pale ring.
static const float3 kThickFlowKey = float3(0.46f, 0.44f, 0.42f), kThickFlowSide = float3(-0.52f, -0.30f, 0.34f);
static const float3 kThickFlowLight = float3(1.0f, 0.83f, 0.07f);
static const float kThickFlowLength = 150.0f, kThickFlowSwell = 2.8f, kThickFlowSeconds = 9.0f, kThickFlowEdge = 0.025f, kThickFlowWithin = 0.11f;
inline float thick_flow_edge(float right, float over, float3 spot) {
    const float a = right - spot.x, b = over - spot.y;
    const float off = saturate(1.0f - abs(sqrt(a * a + b * b) - spot.z) / kThickFlowEdge);
    return off * off * (3.0f - 2.0f * off);
}
inline float thick_flow(float3 n, float3 view) {
    const float3 across = float3(view.z, 0.0f, -view.x);
    const float wide = sqrt(max(dot(across, across), 1e-6f));
    const float3 right = across * (1.0f / wide);
    const float3 over = cross(view, right);
    const float x = dot(n, right), y = dot(n, over);
    const float3 within = float3(kThickFlowKey.x, kThickFlowKey.y, kThickFlowKey.z - kThickFlowWithin);
    return saturate(thick_flow_edge(x, y, kThickFlowKey) + thick_flow_edge(x, y, within) + thick_flow_edge(x, y, kThickFlowSide));
}
struct ThickPaint {
    float3 colour;
    float rough;
    float gold;  // how much of its light it sends back as a mirror of its own colour (kThickHoney; else 0)
};
inline ThickPaint thick_paint(uint word, ThickLook l, float3 colour, float rough) {
    ThickPaint p;
    p.colour = colour;
    p.rough = rough;
    p.gold = 0.0f;
    if (thick_kind(word) == kThickDarkMatter) {
        const float fold = saturate((l.height - 0.30f) * 5.0f), top = saturate((l.height - 0.50f) * 5.0f);
        p.colour = lerp(kThickDarkBody + kThickDarkSheen * l.sheen, kThickDarkFold * l.flow, fold) + kThickDarkEdge * (fold - top);
        p.rough = 0.16f;
    }
    if (thick_kind(word) == kThickHoney) {
        const float3 through = float3(exp(-kThickHoneyTakes.x * l.deep), exp(-kThickHoneyTakes.y * l.deep), exp(-kThickHoneyTakes.z * l.deep));
        const float3 amber = colour * through;
        p.colour = lerp(float3(saturate(amber.x), saturate(amber.y), saturate(amber.z)), kThickHoneySheen, kThickHoneySheenMost * l.sheen);
        p.colour = lerp(p.colour, kThickFlowLight, l.flow);
        p.gold = kThickHoneyGold;
        p.rough = 0.28f;  // its shine is broad and soft: at 0.12 the sun stood in each ripple as a hard white spot
    }
    p.colour = p.colour * l.open_;
    return p;
}

// ---- The swell: seven waves that stand, each along a way of its own through the world, so that a floor, a wall and a ball
// all take it and no seam shows between them. The ways are picked so that on any plane their slopes point every way alike.
static const uint kThickWaves = 7u;
static const float4 kThickWave[7] = {
    float4(-0.2606f, 0.9453f, 0.1960f, 1.00f),  float4(0.8174f, -0.1126f, 0.5650f, 1.16f),  float4(0.1190f, -0.3901f, -0.9131f, 1.31f),
    float4(-0.6885f, -0.6429f, 0.3357f, 1.47f), float4(-0.3950f, 0.3185f, -0.8617f, 1.68f), float4(0.7426f, 0.5234f, -0.4179f, 1.90f),
    float4(-0.5776f, 0.7609f, 0.2957f, 2.20f)};
static const float kThickHour = 3600.0f;    // the clock's wrap: every wave comes round whole times in it
static const float kThickTurn = 6.2831853f;

struct ThickSwell {
    float height;   // units over the still surface
    float3 rise;    // its slope along the surface
    float3 shift;   // how far the liquid there was carried along the surface, units
    float lost;     // the slope variance the footprint no longer shows
};
// The swell at `place` on a surface of normal `n`, as a footprint of the two steps `a` and `b` (units) sees it.
inline ThickSwell thick_swell(ThickKind kind, float3 place, float3 n, float3 a, float3 b, float seconds) {
    ThickSwell s;
    s.height = 0.0f;
    s.rise = float3(0.0f, 0.0f, 0.0f);
    s.shift = float3(0.0f, 0.0f, 0.0f);
    s.lost = 0.0f;
    const float number = kThickTurn / kind.length_;
    for (uint i = 0u; i < kThickWaves; ++i) {
        const float4 w = kThickWave[i];
        const float3 way = float3(w.x, w.y, w.z);
        const float3 along = way - n * dot(way, n);
        const float k = number * w.w;
        const float rounds = floor(kThickHour * sqrt(w.w) / kind.seconds + 0.5f);
        const float turns = rounds * seconds / kThickHour + 0.37f * float(i);
        const float beat = sin(kThickTurn * (turns - floor(turns)));
        const float at = k * dot(way, place) + 2.4f * float(i);
        // A box as wide as the footprint takes this much of a wave's height.
        const float ka = k * dot(along, a), kb = k * dot(along, b);
        const float kept = exp(-(ka * ka + kb * kb) / 24.0f);
        const float high = kind.swell / w.w * beat;
        const float slope = high * k;
        s.height += high * kept * cos(at);
        s.rise = s.rise - along * (slope * kept * sin(at));
        // Under a crest the liquid has come together, as in any wave of deep liquid: toward it from both sides.
        s.shift = s.shift - along * (high * kind.carry * kept * sin(at));
        s.lost += 0.5f * slope * slope * dot(along, along) * (1.0f - kept * kept);
    }
    return s;
}

// ---- The relief: the picture read as a height, by a cubic B-spline, so that its normal turns evenly however large a texel is
// on the screen (a bilinear read's slope jumps at each texel's edge).
struct ThickRelief {
    float height;   // 0 to 1
    float2 slope;   // its change a repeat of the coordinate
};
inline float thick_level_of(uint word, float light) {
    const float hollow = float((word >> 20u) & 31u) / 31.0f, ridge = float((word >> 25u) & 31u) / 31.0f;
    const float span = ridge - hollow;
    return abs(span) < 0.01f ? 0.0f : saturate((light - hollow) / span);
}
// `Field`: size(level) the picture's size there, texel(x, y, level) its light at a texel (its edges as its wraps say),
// light(uv, lod) the same read smoothly by the sampler, levels() how many it has.
template <typename Field>
inline ThickRelief thick_relief_at(Field field, uint word, float2 uv, uint level) {
    const float2 size = field.size(level);
    const float x = uv.x * size.x - 0.5f, y = uv.y * size.y - 0.5f;
    const float x0 = floor(x), y0 = floor(y), u = x - x0, v = y - y0;
    const float wu[4] = {(1.0f - u) * (1.0f - u) * (1.0f - u) / 6.0f, (3.0f * u * u * u - 6.0f * u * u + 4.0f) / 6.0f,
                         (-3.0f * u * u * u + 3.0f * u * u + 3.0f * u + 1.0f) / 6.0f, u * u * u / 6.0f};
    const float wv[4] = {(1.0f - v) * (1.0f - v) * (1.0f - v) / 6.0f, (3.0f * v * v * v - 6.0f * v * v + 4.0f) / 6.0f,
                         (-3.0f * v * v * v + 3.0f * v * v + 3.0f * v + 1.0f) / 6.0f, v * v * v / 6.0f};
    const float du[4] = {-0.5f * (1.0f - u) * (1.0f - u), 1.5f * u * u - 2.0f * u, -1.5f * u * u + u + 0.5f, 0.5f * u * u};
    const float dv[4] = {-0.5f * (1.0f - v) * (1.0f - v), 1.5f * v * v - 2.0f * v, -1.5f * v * v + v + 0.5f, 0.5f * v * v};
    float h = 0.0f, hx = 0.0f, hy = 0.0f;
    for (uint k = 0u; k < 16u; ++k) {
        const uint i = k & 3u, j = k >> 2u;
        const float t = thick_level_of(word, field.texel(int(x0) + int(i) - 1, int(y0) + int(j) - 1, level));
        h += wu[i] * wv[j] * t;
        hx += du[i] * wv[j] * t;
        hy += wu[i] * dv[j] * t;
    }
    ThickRelief r;
    r.height = h;
    r.slope = float2(hx * size.x, hy * size.y);
    return r;
}
template <typename Field>
inline ThickRelief thick_relief(Field field, uint word, float2 uv, float lod) {
    const float most = float(field.levels() - 1u);
    const float held = clamp(lod, 0.0f, most);
    const float near_ = floor(held), part = held - near_;
    ThickRelief r = thick_relief_at(field, word, uv, uint(near_));
    if (part > 0.0f) {
        const ThickRelief next = thick_relief_at(field, word, uv, uint(near_) + 1u);
        r.height = lerp(r.height, next.height, part);
        r.slope = lerp(r.slope, next.slope, part);
    }
    return r;
}
// A picture that lies on its surface twice (the word's bit 30): the game draws its lavas so, one layer sliding over the other.
// The second is turned an eighth and laid finer by the root of two: whole numbers, so that it meets itself wherever the first
// does, on a ball too. Height and slope are the two layers' mean, and so is the light (rt_thick_lava.hlsli).
static const uint kThickTwice = 1u << 30u;
inline float2 thick_second(float2 uv) {
    return float2(uv.x + uv.y + 0.31f, uv.y - uv.x + 0.17f);
}
inline float4 thick_second_steps(float4 s) {
    return float4(s.x + s.y, s.y - s.x, s.z + s.w, s.w - s.z);
}
template <typename Field>
inline ThickRelief thick_relief_whole(Field field, uint word, float2 uv, float lod) {
    ThickRelief r = thick_relief(field, word, uv, lod);
    if ((word & kThickTwice) != 0u) {
        const ThickRelief s = thick_relief(field, word, thick_second(uv), lod + 0.5f);
        r.height = 0.5f * (r.height + s.height);
        r.slope = float2(0.5f * (r.slope.x + s.slope.x - s.slope.y), 0.5f * (r.slope.y + s.slope.x + s.slope.y));
    }
    return r;
}
template <typename Field>
inline float thick_height_at(Field field, uint word, float2 uv, float lod) {
    const float h = thick_level_of(word, field.light(uv, lod));
    return (word & kThickTwice) == 0u ? h : 0.5f * (h + thick_level_of(word, field.light(thick_second(uv), lod + 0.5f)));
}
// What a level `over` steps past the finest keeps of the relief's squared slope.
inline float thick_slopes_kept(float2 fades, float over) {
    return exp2(-(fades.x + fades.y * over) * over);
}

// The surface's footprint on it: a step across the look and one along it, units.
struct ThickSteps {
    float3 across, along;
};
inline ThickSteps thick_steps(ThickPlace p) {
    const float facing = dot(p.view, p.facet);
    const float3 slant = p.view - p.facet * facing;
    const float size = dot(slant, slant);
    const float3 any_way = abs(p.facet.y) < 0.9f ? cross(p.facet, float3(0.0f, 1.0f, 0.0f)) : cross(p.facet, float3(1.0f, 0.0f, 0.0f));
    const float3 along = normalize(size > 1e-10f ? slant : any_way);
    ThickSteps s;
    s.across = cross(p.facet, along) * p.width;
    s.along = along * (p.width / max(abs(facing), 0.02f));
    return s;
}

static const uint kThickLooks = 3u;       // how often the look is taken to the relief under it
// The look's slant is never taken as less than this: a grazing look moves over the relief no farther, and each of its steps comes
// nearer to the place. That holds while the relief's slope over this is under 1, so the steps read it a level softer than its
// normal: on the swamp's picture they then end within 2.2 units of the place, and hardly a pixel's place runs back behind its
// neighbour's; at the normal's own level they ended up to 24 away, ragged specks behind the ridges (12-22).
static const float kThickSlant = 0.8f;
static const float kThickSofter = 1.0f;   // levels
static const float kThickRise = 0.6f;     // the steepest the height is taken to rise along a look, of the look's own fall
static const float kThickLeast = 0.4f;    // a mirror's way off the surface, of the flat surface's: never less, so never into it
static const float kThickFoot = 0.35f;    // how much of the light about the foot of a ridge loses, for a ridge all round it
static const float kThickWide = 3.0f;     // levels up: what stands about a point
static const uint kThickShadeSteps = 5u;

// The normal `n` as the eye may meet it: the far side of a ridge turns away from a low eye, which would then see it, and its
// mirror would look into the liquid, where nothing is: a black edge. Its mirror is held a little over the surface, evenly.
inline float3 thick_faced(float3 n, float3 view, float3 still) {
    const float3 mirror = n * (2.0f * dot(n, view)) - view;
    const float up = dot(mirror, still), least = kThickLeast * max(dot(view, still), 0.0f);
    if (up >= 2.0f * least) {
        return n;
    }
    const float held = up <= 0.0f ? least : least + up * up / (4.0f * max(least, 1e-6f));
    const float3 along = mirror - still * up;
    const float size = dot(along, along);
    if (size < 1e-8f) {
        return still;
    }
    return normalize(view + along * sqrt((1.0f - held * held) / size) + still * held);
}

template <typename Field>
inline ThickLook thick_seen(Field field, ThickPlace p, bool whole) {
    ThickLook l = thick_flat(p);
    const uint named = thick_kind(p.word);
    if (named != kThickNone) {
        ThickKind kind = thick_kind_of(named);
        const float density = 0.5f * (dot(p.over_u, p.over_u) + dot(p.over_v, p.over_v));
        const float fit = saturate(1.0f / (kind.repeat * sqrt(max(density, 1e-20f))));
        kind.relief = max(kind.relief * fit, min(kind.grows / sqrt(max(density, 1e-20f)), kThickGrown));
        kind.swell *= fit;
        const ThickSteps foot = thick_steps(p);
        const ThickSwell swell = thick_swell(kind, p.place, p.smooth_, foot.across, foot.along, p.seconds);
        // The picture came from where the swell carried it.
        const float2 still = p.uv - float2(dot(swell.shift, p.over_u), dot(swell.shift, p.over_v));
        const float2 size = field.size(0u);
        const float ax = p.steps.x * size.x, ay = p.steps.y * size.y, bx = p.steps.z * size.x, by = p.steps.w * size.y;
        const float2 a = float2(ax, ay), b = float2(bx, by);
        const float seen = 0.5f * log2(max(max(dot(a, a), dot(b, b)), 1e-12f));
        const float lod = max(seen, kind.finest);
        l.uv = still;
        if (whole) {
            // Where the look meets the relief: how far along it the height under a place is the look's own there. From the swell's
            // height a plain step, then two along the line through the last two reads: plain steps alone came only 0.55 nearer
            // each at the steepest, 5 units off after three (12-22); these end 0.05 off in 99 of 100 looks, for the same reads.
            const float facing = max(dot(p.view, p.facet), 0.0f);
            const float slant = 1.0f / sqrt(facing * facing + kThickSlant * kThickSlant);
            const float2 way = float2(dot(p.view, p.over_u), dot(p.view, p.over_v)) * slant;
            float at = swell.height, before = 0.0f, found = 0.0f;
            for (uint i = 0u; i < kThickLooks; ++i) {
                const float h = thick_height_at(field, p.word, still + way * at, lod + kThickSofter);
                const float here = (h - 0.5f) * kind.relief + swell.height, moved = at - before;
                const float rise = i > 0u && abs(moved) > 1e-3f ? clamp((here - found) / moved, -1.0f, kThickRise) : 0.0f;
                before = at;
                found = here;
                at += (here - at) / (1.0f - rise);
            }
            l.uv = still + way * at;
        }
        const ThickRelief r = thick_relief_whole(field, p.word, l.uv, lod);
        l.height = r.height;
        const float3 rise = (p.over_u * r.slope.x + p.over_v * r.slope.y) * kind.relief + swell.rise;
        l.normal = thick_faced(normalize(p.smooth_ - (rise - p.smooth_ * dot(rise, p.smooth_))), p.view, p.smooth_);
        if (named == kThickDarkMatter || named == kThickHoney) l.sheen = thick_sheen(l.normal, p.view);
        if (named == kThickDarkMatter) l.flow = thick_fold(swell.rise);
        if (named == kThickHoney) {
            // Clouds stand in the body under the skin: the picture again, read where the look, bent into the honey, is half way
            // down. They slide under the skin as the eye moves, and the humps bend them.
            const float crown = thick_crown(p);
            const float into = dot(p.view, l.normal);
            const float3 bent = (l.normal * into - p.view) * (1.0f / kThickHoneyBends);
            const float3 down = bent * (kThickHoneyHalf * fit * crown / sqrt(max(1.0f - dot(bent, bent), 0.2f)));
            const float cloud = thick_level_of(p.word, field.light(l.uv + float2(dot(down, p.over_u) + 0.37f, dot(down, p.over_v) + 0.21f), max(lod, 2.0f)));
            l.deep = saturate(crown * (0.35f + 1.0f * cloud));
            ThickKind ripples = kind;
            ripples.length_ = kThickFlowLength;
            ripples.swell = kThickFlowSwell;
            ripples.seconds = kThickFlowSeconds;
            const ThickSwell ripple = thick_swell(ripples, p.place, p.smooth_, foot.across, foot.along, p.seconds);
            l.flow = thick_flow(normalize(p.smooth_ - ripple.rise * thick_leans(p)), p.view);
        }
        const float about = thick_height_at(field, p.word, l.uv, lod + kThickWide);
        l.open_ = 1.0f - kThickFoot * fit * saturate(about - r.height);
        // Slopes a repeat to slopes a unit, each way of the map by its own.
        const float unit = density * kind.relief * kind.relief * ((p.word & kThickTwice) != 0u ? 0.75f : 1.0f);  // two layers' mean
        l.slope_lost = swell.lost + kind.slopes * unit * (1.0f - thick_slopes_kept(kind.fades, lod - kind.finest));
        const float up = dot(p.sun, p.facet);
        if (whole && up > 0.0f) {
            // The ridges between here and the sun: how far the highest stands over the way to it.
            const float2 toward = float2(dot(p.sun, p.over_u), dot(p.sun, p.over_v));
            const float reach = (1.0f - r.height) * kind.relief / max(up, 0.12f);
            float over = 0.0f;
            for (uint i = 1u; i <= kThickShadeSteps; ++i) {
                const float at = reach * float(i) / float(kThickShadeSteps);
                const float h = thick_height_at(field, p.word, l.uv + toward * at, lod);
                over = max(over, (h - r.height) * kind.relief - at * up);
            }
            l.shade = 1.0f - saturate(over / (0.25f * kind.relief));
        }
    }
    return l;
}

// At a pixel of the screen.
template <typename Field>
inline ThickLook thick_look(Field field, ThickPlace p) {
    return thick_seen(field, p, true);
}
// At a ray's hit (a mirror, a bounce): the same surface by the cone's footprint, with no search along the look and no shadow
// of its own.
template <typename Field>
inline ThickLook thick_hit(Field field, ThickPlace p) {
    return thick_seen(field, p, false);
}

#endif
