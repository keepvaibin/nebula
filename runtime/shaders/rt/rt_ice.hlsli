// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Ice: one body for every ice of the game. A clear skin of index 1.31 with a fine frozen relief and frost on it; under it ice that
// takes the light as pure ice does (red first) and sends it back from its bubbles; and in it the planes it is cracked along, met
// by the bent look where they stand. All of it is only to the eye: no mesh, no collision and no ray structure is touched. Read by
// the surface pass (rt_surface.hlsl) and by a ray's hit (rt_shade.hlsli); one text for the shaders and C++ (ice_tests.cpp).
//
// The colour is made, not painted. What one metre of pure ice takes (Warren and Brandt 2008, table at
// atmos.uw.edu/ice_optical_constants: 4 pi k / wavelength of its imaginary index k at 610, 545 and 465 nm), and how much of the
// light its bubbles turn back a metre. Few bubbles: blue glacier ice; many: white. 100 units are a metre.
//
// Which ice a surface is: the upper half of its record's height word (surface_record.hlsli word 15), as a thick liquid's
// (rt_thick.hlsli), beside whose kinds these stand: bits 16-19 the kind, 20-24 and 25-29 how light its picture is where the ice is
// clear and where it is frosted, in 31 steps.
#ifndef NEBULA_RT_ICE_HLSLI
#define NEBULA_RT_ICE_HLSLI

static const uint kIceClear = 5u;  // glacier ice, a frozen lake, a slide: blue in its depth
static const uint kIceWhite = 6u;  // ice full of bubbles: blocks, boulders, creatures

inline uint ice_kind(uint height_word) {
    const uint kind = (height_word & 0xFFFFu) == 0xFFFFu ? (height_word >> 16u) & 15u : 0u;
    return kind == kIceClear || kind == kIceWhite ? kind : 0u;
}

static const float kIceIndex = 1.31f;
static const float3 kIceWanders = float3(4.0f, 7.0f, 9.0f);              // units light goes in it before it comes out again
static const float kIceMetre = 100.0f;                                   // units
static const float3 kIceTakes = float3(0.14193f, 0.04729f, 0.00443f);    // a metre: red, green, blue

// What a thick body of ice sends back of the light that enters it, its bubbles turning `back` of it a metre: the diffuse
// reflectance of a half space by similarity (van de Hulst 1980; Christensen and Burley 2015 start from the same number).
inline float3 ice_body(float back) {
    const float3 one = float3(1.0f, 1.0f, 1.0f);
    const float3 s2 = kIceTakes / (kIceTakes + one * max(back, 1e-3f));
    const float3 s = float3(sqrt(s2.x), sqrt(s2.y), sqrt(s2.z));
    return (one - s) * (one - s * 0.139f) / (one + s * 1.17f);
}
// What of that comes out through the skin: the skin turns back 1 - (1 - 0.061) / 1.31^2 of an even light from inside (0.061 what it
// turns back from outside), which goes round again.
static const float kIceKeeps = 0.453f;
inline float3 ice_out(float3 body) {
    return body * (1.0f - kIceKeeps) / (float3(1.0f, 1.0f, 1.0f) - body * kIceKeeps);
}
// Ice that is seen through (a lake's skin, a block, a frozen creature: rt_transmit.hlsl): how much its bubbles turn back a metre,
// for the light they send toward the eye.
static const float kIceSeenBack = 8.0f;
static const float kIcePainted = 0.45f;  // ice of this much body is a creature's: its paint shows in it, its skin has no rime
inline bool ice_by_index(float index) {
    return index >= 1.295f && index <= 1.325f;
}
// What is left of light after `way` units of clear ice.
inline float3 ice_through(float way) {
    const float m = max(way, 0.0f) / kIceMetre;
    return float3(exp(-kIceTakes.x * m), exp(-kIceTakes.y * m), exp(-kIceTakes.z * m));
}

// ---- Noise in the ice's own space: it lies in the ice and moves with it.
inline uint ice_mix(uint h) {
    h = (h ^ (h >> 16u)) * 0x45D9F3Bu;
    h = (h ^ (h >> 16u)) * 0x45D9F3Bu;
    return h ^ (h >> 16u);
}
inline uint ice_seed(int x, int y, int z) {
    return ice_mix(uint(x) * 0x9E3779B1u + ice_mix(uint(y) * 0x85EBCA77u + ice_mix(uint(z) * 0xC2B2AE3Du + 0x27D4EB2Fu)));
}
inline float ice_unit(uint h) {
    return float(h & 0xFFFFFFu) / 16777216.0f;
}
inline float ice_ease(float from, float to, float x) {
    const float t = saturate((x - from) / (to - from));
    return t * t * (3.0f - 2.0f * t);
}
// A place turned against the lattice of the noise: fine grain cut along the lattice's own planes is squares.
inline float3 ice_turned(float3 p) {
    return float3(0.36f * p.x + 0.48f * p.y - 0.80f * p.z, -0.80f * p.x + 0.60f * p.y, 0.48f * p.x + 0.64f * p.y + 0.60f * p.z);
}
struct IceNoise {
    float value;    // 0 to 1
    float3 slope;   // its change a cell
};
inline IceNoise ice_noise(float3 p) {
    const float3 f0 = float3(floor(p.x), floor(p.y), floor(p.z)), t = p - f0;
    const int x = int(f0.x), y = int(f0.y), z = int(f0.z);
    float v[8];
    for (uint i = 0u; i < 8u; ++i) {
        v[i] = ice_unit(ice_seed(x + int(i & 1u), y + int((i >> 1u) & 1u), z + int(i >> 2u)));
    }
    const float ux = t.x * t.x * t.x * (t.x * (t.x * 6.0f - 15.0f) + 10.0f), uy = t.y * t.y * t.y * (t.y * (t.y * 6.0f - 15.0f) + 10.0f),
                uz = t.z * t.z * t.z * (t.z * (t.z * 6.0f - 15.0f) + 10.0f);
    const float dx = 30.0f * t.x * t.x * (t.x - 1.0f) * (t.x - 1.0f), dy = 30.0f * t.y * t.y * (t.y - 1.0f) * (t.y - 1.0f),
                dz = 30.0f * t.z * t.z * (t.z - 1.0f) * (t.z - 1.0f);
    const float a = v[0], b = v[1] - v[0], c = v[2] - v[0], d = v[4] - v[0], e = v[3] - v[2] - v[1] + v[0], g = v[6] - v[4] - v[2] + v[0],
                h = v[5] - v[4] - v[1] + v[0], k = v[7] - v[6] - v[5] + v[4] - v[3] + v[2] + v[1] - v[0];
    IceNoise n;
    n.value = a + b * ux + c * uy + d * uz + e * ux * uy + g * uy * uz + h * uz * ux + k * ux * uy * uz;
    n.slope = float3((b + e * uy + h * uz + k * uy * uz) * dx, (c + e * ux + g * uz + k * uz * ux) * dy, (d + g * uy + h * ux + k * ux * uy) * dz);
    return n;
}
// What a footprint `width` wide keeps of a noise of `cell` units.
inline float ice_kept(float width, float cell) {
    const float r = width / cell;
    return exp(-2.5f * r * r);
}

// ---- The planes the ice is cracked along: the walls between the cells of a scattered lattice, flat, at every angle, each with its
// own hand's breadth of open air or none at all. The bent look is followed from wall to wall, so a crack stands in the ice where
// it is: it slides under the surface as the eye moves, and where it comes up to the face it is a white line on it.
static const float kIceCell = 260.0f;      // units: how far apart the walls stand, about
static const float kIceCracked = 0.42f;    // the share of the walls that are cracks at all
static const uint kIceWalls = 3u;          // walls followed along a look
struct IceSite {
    float3 at;
    uint id;
};
inline IceSite ice_site(int x, int y, int z) {
    const uint h = ice_seed(x, y, z), h2 = ice_mix(h + 0x9E3779B9u), h3 = ice_mix(h2 + 0x9E3779B9u);
    IceSite s;
    s.at = float3(float(x) + 0.1f + 0.8f * ice_unit(h), float(y) + 0.1f + 0.8f * ice_unit(h2), float(z) + 0.1f + 0.8f * ice_unit(h3));
    s.id = h;
    return s;
}

struct IcePlace {
    float3 place;    // in the ice's own space, units of the world
    float3 normal;   // its round shape's, toward the eye, in that space
    float3 view;     // to the eye, in that space
    float width;     // a pixel's (or a ray cone's) width there, units
    float light;     // how frosted its picture says it is, 0 clear to 1 white; under 0: it has none
    float kept;      // what the footprint keeps of that picture
};
struct IceLook {
    float3 colour;   // the albedo of the body, linear
    float3 normal;   // the skin's, in the ice's own space
    float rough;     // the skin's
    float lost;      // the slope variance the footprint no longer shows
};

struct IceKind {
    float back;      // of the light its bubbles turn back a metre, about
    float clouds;    // how far that goes up and down, in powers of e
    float sight;     // how much of the straight look a metre of it takes: its upper ice is clearer than its heart
    float frost;     // the share of its skin that is frosted where nothing says so
    float cracks;    // how much its cracks show
    float relief;    // how rough its skin froze
    float deep;      // units of clear ice over its bubbles: the light goes through them twice, and comes back the bluer
};
inline IceKind ice_kind_of(uint kind) {
    IceKind k;
    k.back = 4.0f;
    k.deep = 210.0f;
    k.relief = 0.45f;
    k.clouds = 1.55f;
    k.sight = 0.45f;
    k.frost = 0.16f;
    k.cracks = 1.0f;
    if (kind == kIceWhite) {
        k.back = 12.0f;
        k.deep = 60.0f;
        k.relief = 1.0f;
        k.clouds = 1.4f;
        k.sight = 1.5f;
        k.frost = 0.30f;
        k.cracks = 0.8f;
    }
    return k;
}

// A cell of the lattice: its site and where that stands in the grid.
struct IceCell {
    IceSite site;
    int x, y, z;
};
// The cell a place (in cells) lies in: that of the nearest site.
inline IceCell ice_cell(float3 p) {
    const int cx = int(floor(p.x)), cy = int(floor(p.y)), cz = int(floor(p.z));
    IceCell c;
    c.x = cx;
    c.y = cy;
    c.z = cz;
    c.site = ice_site(cx, cy, cz);
    float near_ = 1e9f;
    for (uint i = 0u; i < 27u; ++i) {
        const int x = cx + int(i % 3u) - 1, y = cy + int((i / 3u) % 3u) - 1, z = cz + int(i / 9u) - 1;
        const IceSite s = ice_site(x, y, z);
        const float3 d = s.at - p;
        const float away = dot(d, d);
        if (away < near_) {
            near_ = away;
            c.site = s;
            c.x = x;
            c.y = y;
            c.z = z;
        }
    }
    return c;
}
// The wall by which a look from `from` along `way` (unit, in cells) leaves the cell it is in, past `gone`.
struct IceWall {
    float at, next;  // how far along the look it stands, and the next nearest wall's plane (1e9: none)
    float beside;    // the square of how far the nearest wall of all is, cells, and the site behind that one
    uint beside_id;
    float3 across;   // from the cell's site to the site behind it: square to the wall
    IceCell to;      // the cell behind it
};
inline IceWall ice_wall(IceCell own, float3 from, float3 way, float gone) {
    IceWall w;
    w.at = 1e9f;
    w.next = 1e9f;
    w.beside = 1e9f;
    w.beside_id = own.site.id;
    w.across = way;
    w.to = own;
    for (uint i = 0u; i < 27u; ++i) {
        if (i != 13u) {
            const int x = own.x + int(i % 3u) - 1, y = own.y + int((i / 3u) % 3u) - 1, z = own.z + int(i / 9u) - 1;
            const IceSite s = ice_site(x, y, z);
            const float3 across = s.at - own.site.at;
            const float toward = dot(across, way), out_ = dot((s.at + own.site.at) * 0.5f - from, across);
            const float beside = out_ * out_ / max(dot(across, across), 1e-6f);
            if (beside < w.beside) {
                w.beside = beside;
                w.beside_id = s.id;
            }
            if (toward > 1e-4f) {
                const float at = max(out_ / toward, gone);
                if (at < w.at) {
                    w.next = w.at;
                    w.at = at;
                    w.across = across;
                    w.to.site = s;
                    w.to.x = x;
                    w.to.y = y;
                    w.to.z = z;
                } else {
                    w.next = min(w.next, at);
                }
            }
        }
    }
    return w;
}

struct IcePlanes {
    float3 lit;      // the light the cracks along the bent look turn back: the albedo they add
    float left;      // what they leave of the ice behind them
    float grain;     // how clear the crystals along it are, 0.5 the mean: each cell froze by itself
    float edge;      // the frost that grew along a crack where it comes up to the skin
};
// Ice breaks along no ruler: the lattice is bent by a slow noise of its place, a look's whole way by the one bend of its middle,
// so a crack runs in a curve, and thins out where it closes. `reach`: how deep the ice is along the look, units.
static const float kIceBent = 0.30f;       // cells a unit of the noise's slope moves the lattice
static const float kIceSoft = 0.10f;       // how much of its depth a crack's edge is blurred over by the ice above it
inline float3 ice_bent(float3 at) {
    return ice_noise(at / 310.0f + float3(3.7f, 8.9f, 1.3f)).slope * kIceBent + ice_noise(at / 95.0f).slope * (0.18f * kIceBent);
}
// How far a crack stands open at a place of it, by the pair of cells it parts.
inline float ice_open(float3 at, uint pair) {
    return ice_ease(0.38f, 0.80f, ice_noise(at / 110.0f).value) * (0.25f + 0.75f * ice_unit(pair >> 8u));
}
static const float kIceFeather = 6.0f;     // units: how far the frost along a crack reaches, about
// A noise's value spread to the whole of 0 to 1.
inline float ice_unit_of(float value) {
    return ice_ease(0.25f, 0.75f, value);
}
inline IcePlanes ice_cracks(float3 from, float3 way, float width, float sight, float reach) {
    const float3 p0 = from / kIceCell + ice_bent(from + way * min(0.5f * reach, 90.0f));
    const float end = reach / kIceCell;
    const float foot = width / kIceCell;
    float3 lit = float3(0.0f, 0.0f, 0.0f);
    float left = 1.0f, gone = 0.0f, grain = 0.0f, weight = 1.0f;
    float edge = 0.0f;
    IceCell own = ice_cell(p0);
    for (uint n = 0u; n < kIceWalls; ++n) {
        const IceWall wall = ice_wall(own, p0, way, gone);
        const float edge_kept = ice_kept(width, kIceFeather);
        if (n == 0u && edge_kept > 0.02f) {
            const uint beside = ice_mix(own.site.id ^ wall.beside_id);
            const float away = sqrt(wall.beside) * kIceCell;
            if (ice_unit(beside) < kIceCracked && away < 3.0f * kIceFeather) {
                const float feather = kIceFeather * (0.25f + 2.5f * ice_unit_of(ice_noise(ice_turned(from) / kIceFeather).value));
                edge = edge_kept * ice_open(from, beside) * (1.0f - ice_ease(0.0f, feather, away));
            }
        }
        if (wall.at > end) {
            break;
        }
        const float in_here = weight * (1.0f - exp(-1.6f * (wall.at - gone)));
        grain += in_here * ice_unit(own.site.id >> 4u);
        weight -= in_here;
        const uint pair = ice_mix(own.site.id ^ wall.to.site.id);  // the same from either side
        if (ice_unit(pair) < kIceCracked) {
            // Open in part: a crack is a sheet of thin air here and closed there, and it catches the light where it is open.
            const float3 at = (p0 + way * wall.at) * kIceCell;
            const float open_ = ice_open(at, pair);
            const float facing = abs(dot(wall.across, way)) / sqrt(max(dot(wall.across, wall.across), 1e-8f));
            // Seen along its plane a sheet is whiter; the face of the next wall cuts it off evenly over the footprint.
            const float cover = saturate(open_ * min(0.30f / max(facing, 0.05f), 1.0f)) * saturate((min(wall.next, end) - wall.at) / max(foot + kIceSoft * wall.at, 1e-5f));
            const float deep = wall.at * kIceCell;
            const float seen = exp(-sight * deep / kIceMetre) * cover * left;
            lit = lit + ice_through(2.0f * deep) * (0.93f * seen);
            left -= seen;
        }
        gone = wall.at;
        own = wall.to;
    }
    // Where the footprint is no longer small against a cell, the cracks are their mean.
    const float kept = exp(-20.0f * foot * foot);
    grain += weight * ice_unit(own.site.id >> 4u);
    IcePlanes p;
    p.lit = lit * kept;
    p.left = 1.0f - (1.0f - left) * kept;
    p.grain = 0.5f + (grain - 0.5f) * kept;
    p.edge = edge;
    return p;
}

static const float kIceDeepest = 600.0f;  // units: past it no light comes back that is not from bubbles nearer: never navy
static const float3 kIceRime = float3(0.80f, 0.85f, 0.90f);  // rime: small crystals in air, white with their own shade's blue
static const float kIceRimeRough = 0.55f, kIceSkinRough = 0.07f;
static const float kIceRimeHides = 0.75f;  // of what lies under it, where it is whole

// The skin alone: one for ice that is looked into here and for ice that is looked through (rt_surface.hlsl's clear layer).
// Water freezes level: the normal of a lake's skin whose mesh is a little off level (Freezeflame's, whose uneven triangles tore
// what it mirrored) is up, in its own space; one that slopes is as it is.
inline float3 ice_level(float3 n) {
    const float flat_ = ice_ease(0.93f, 0.98f, abs(n.y));
    return normalize(float3(n.x * (1.0f - flat_), n.y, n.z * (1.0f - flat_)));
}
// Its relief: smoother than a wall's by this.
static const float kIceSeenRelief = 0.5f;
// Scratches in it, hair-thin and long: three ways over it, each line broken where a slow noise of its own says so. `a` that of the
// skin's long waves, which bends them.
static const float kIceScratch = 1.1f;     // units: half as wide as one is
static const float kIceScratchCell = 85.0f;
inline float ice_scratches(float3 place, float3 normal, float width, float bend) {
    const float seen = 1.0f - ice_ease(kIceScratch, 2.0f * kIceScratch, width);  // gone before it is thinner than a pixel
    if (seen <= 0.0f) {
        return 0.0f;
    }
    const float3 ways[3] = {float3(0.80f, 0.28f, -0.53f), float3(0.36f, -0.42f, 0.83f), float3(-0.59f, 0.62f, 0.52f)};
    const float slow = ice_noise(place / 75.0f + float3(2.1f, 7.7f, 4.9f)).value;
    float most = 0.0f;
    for (uint i = 0u; i < 3u; ++i) {
        const float up = dot(ways[i], normal);
        const float over = sqrt(max(1.0f - up * up, 0.0f));
        const float u = dot(place, ways[i]) / kIceScratchCell + 0.3f * bend + float(i) * 0.37f;
        const float line_ = floor(u);
        const uint h = ice_seed(int(line_), int(i), 71);
        const float away = abs(u - line_ - 0.15f - 0.7f * ice_unit(h)) * kIceScratchCell / max(over, 0.2f);
        const float drawn = ice_ease(0.52f, 0.62f, slow + 0.35f * (ice_unit(h >> 6u) - 0.5f));
        most = max(most, drawn * ice_ease(0.3f, 0.6f, over) * saturate((kIceScratch - away) / max(width, 0.5f) + 0.5f));
    }
    return most * seen;
}
struct IceSkin {
    float3 normal;   // in the ice's own space
    float rough;
    float lost;      // the slope variance the footprint no longer shows
    float frost;     // the share of it that is rime
};
static const float kIceFrosted = 0.66f;    // how light the picture is where frost begins to lie, about
static const float kIceScratched = 0.45f;  // the share of a scratch that is white
inline IceSkin ice_skin(IceKind k, IcePlace p) {
    IceSkin l;
    // Ice that froze and thawed is never flat. Long soft waves and a finer grain, by the footprint.
    const float long_ = 160.0f, fine = 34.0f;
    const IceNoise a = ice_noise(p.place / long_), b = ice_noise(p.place / fine + float3(17.3f, 5.1f, 9.7f));
    const float keep_a = ice_kept(p.width, long_), keep_b = ice_kept(p.width, fine);
    // Frost lies where the picture is light, or in patches of its own. Its edge is crystals, not the picture's blur: between its
    // patches the skin is bare and smooth.
    const float crystal = 13.0f, keep_c = ice_kept(p.width, crystal), keep_d = ice_kept(p.width, 0.38f * crystal);
    float grains = 0.0f;
    if (keep_c > 0.02f) {
        const IceNoise c = ice_noise(ice_turned(p.place) / crystal + b.slope * 0.5f);
        const IceNoise d = ice_noise((p.place + ice_turned(p.place)) / (0.54f * crystal) + c.slope * 0.4f);
        grains = 0.62f * (c.value - 0.5f) * keep_c + 0.38f * (d.value - 0.5f) * keep_d;
    }
    const float lies = p.light >= 0.0f ? lerp(k.frost, p.light, p.kept) : k.frost + 0.75f * (a.value - 0.5f) * keep_a;
    const float soft = 0.20f + 0.10f * (1.0f - keep_b) + 0.05f * (1.0f - keep_c);
    l.frost = ice_ease(kIceFrosted - soft, kIceFrosted + soft, lies + 0.38f * (b.value - 0.5f) * keep_b + 0.55f * grains);
    l.frost = p.light == 0.0f ? 0.0f : max(l.frost, kIceScratched * ice_scratches(p.place, p.normal, p.width / sqrt(max(dot(p.view, p.normal), 0.05f)), a.value));
    const float3 rise = (a.slope * (0.10f * keep_a) + b.slope * ((0.05f + 0.10f * l.frost) * keep_b)) * k.relief;
    const float3 along = rise - p.normal * dot(rise, p.normal);
    l.normal = normalize(p.normal - along);
    l.lost = (0.0012f * (1.0f - keep_a * keep_a) + (0.0004f + 0.0030f * l.frost) * (1.0f - keep_b * keep_b)) * k.relief * k.relief;
    l.rough = lerp(kIceSkinRough, kIceRimeRough, l.frost * (1.0f - 0.25f * keep_b * (1.0f - b.value)));
    return l;
}

// The way the look goes on in the ice (Snell), and how steeply down it goes.
struct IceWay {
    float3 dir;
    float down;
    float facing;
};
inline IceWay ice_way(float3 view, float3 normal) {
    const float over = 1.0f / kIceIndex;
    const float3 slant = view - normal * dot(view, normal);
    IceWay w;
    w.facing = max(dot(view, normal), 0.02f);
    w.down = sqrt(max(1.0f - dot(slant, slant) * over * over, 0.05f));
    w.dir = normalize(slant * -over - normal * w.down);
    return w;
}
// Clouds of bubbles along it, about 0: soft where they are wide, and torn into wisps by the slow turn of the wide ones.
inline float ice_clouds(float3 place, IceWay w, float width, float reach) {
    const float depths[3] = {10.0f, 45.0f, 120.0f}, share[3] = {0.42f, 0.34f, 0.24f}, cells[3] = {64.0f, 120.0f, 250.0f};
    float cloud = 0.0f;
    for (uint i = 0u; i < 3u; ++i) {
        const float3 at = place + w.dir * min(depths[i] / max(w.down, 0.3f), reach);
        const IceNoise wide = ice_noise(at / cells[i]);
        const float wisps = cells[i] * 0.23f;
        cloud += share[i] * ((wide.value - 0.5f) * ice_kept(width, cells[i]) + 0.5f * (ice_noise(at / wisps + wide.slope * 1.1f).value - 0.5f) * ice_kept(width, 0.6f * wisps));
    }
    return cloud;
}
// The bubbles near its skin, one by one: round, of a few units, hung in rows as they froze in, at three depths, so that they go
// past each other as the eye moves. Each is a lattice cell's own, cut by the depth; gone before it is under two pixels.
struct IceBubbles {
    float3 lit;
    float left;
};
inline IceBubbles ice_bubbles(float3 place, IceWay w, float width, float reach) {
    const float depths[3] = {5.0f, 17.0f, 40.0f}, cells[3] = {11.0f, 17.0f, 27.0f};
    IceBubbles r;
    r.lit = float3(0.0f, 0.0f, 0.0f);
    r.left = 1.0f;
    for (uint i = 0u; i < 3u; ++i) {
        const float way = depths[i] / max(w.down, 0.3f);
        if (width < 0.27f * cells[i] && way < reach) {
            const float3 p = (place + w.dir * way) / cells[i];
            const float3 c = float3(floor(p.x), floor(p.y), floor(p.z));
            const uint h = ice_seed(int(c.x), int(c.y), int(c.z) + int(i) * 977);
            const float size = 0.09f + 0.18f * ice_unit(h) * ice_unit(h);
            const float3 off = p - c - float3(0.3f + 0.4f * ice_unit(h >> 3u), 0.3f + 0.4f * ice_unit(h >> 5u), 0.3f + 0.4f * ice_unit(h >> 8u));
            const float away = sqrt(dot(off, off));
            const float foot = width / cells[i];
            if (away < size + foot) {
                // In rows: along the lines in which a slow noise's middle cuts the depth.
                const float row = abs(ice_noise(c / 8.0f + float3(5.3f, 1.9f, 8.7f)).value - 0.5f);
                const float there = ice_ease(0.07f, 0.03f, row) * (1.0f - ice_ease(0.5f * size, size, foot));
                const float rim = saturate(away / size);
                const float cover = there * saturate((size - away) / max(foot, 0.12f * size) + 0.5f) * (0.25f + 0.60f * rim * rim * rim) * r.left;
                r.lit = r.lit + ice_through(2.0f * way) * (0.95f * cover);
                r.left -= cover;
            }
        }
    }
    return r;
}
// What stands in ice that is looked through (a lake's, a slab's, a cube's), from its skin down over `reach` units: its cracks and
// its clouds of bubbles, the light they turn back and how much of the look they take.
static const float kIceShade = 0.45f;      // of the sun, in the ice under a shadow: it comes in from beside it
static const float kIceVeil = 0.20f;       // the share of a look the clouds take, about
static const float kIceVeilSwing = 4.2f;   // how far that goes up and down, in powers of e
// The heart of it, past what is seen in it: the colour deep ice has by its own bubbles.
static const float kIceSeenDeep = 150.0f;  // units of the look over which it covers what stands in it, about
inline float3 ice_seen_deep() {
    return ice_out(ice_body(4.0f)) * ice_through(560.0f);
}
// The light in ice under its skin: the sun by what reaches it there, softly about the face, and the sky.
inline float3 ice_light(float3 seen, float3 sun, float3 sky, float toward) {
    return sun * (float3(kIceShade, kIceShade, kIceShade) + seen * (1.0f - kIceShade)) * (0.5f + 0.5f * saturate(toward)) + sky;
}
struct IceWithin {
    float3 colour;
    float cover;
    float edge;      // frost along its cracks, for its skin
};
inline IceWithin ice_within(IceKind k, IcePlace p, float reach) {
    const IceWay w = ice_way(p.view, p.normal);
    const float width = p.width / w.facing;
    const IcePlanes planes = ice_cracks(p.place, w.dir, width, k.sight, reach);
    const float veil = 1.0f - exp(-kIceVeil * exp(kIceVeilSwing * ice_clouds(p.place, w, width, reach)) * min(reach / 120.0f, 1.0f));
    const float3 bubbles = ice_out(ice_body(k.back * 4.0f)) * ice_through(60.0f);
    IceWithin r;
    const IceBubbles one = ice_bubbles(p.place, w, width, reach);
    r.cover = 1.0f - planes.left * one.left * (1.0f - veil);
    r.colour = (planes.lit + (one.lit + bubbles * (one.left * veil)) * planes.left) / max(r.cover, 1e-4f);
    r.edge = planes.edge;
    return r;
}

// How ice looks at a place. `whole`: a pixel's look; else a ray's hit (a mirror, a bounce): the same body with no cracks followed.
inline IceLook ice_look(uint kind, IcePlace p, bool whole) {
    // Ice whose picture says where its frost lies has its white from there: under it, it is the one clear body.
    const IceKind k = ice_kind_of(p.light >= 0.0f ? kIceClear : kind);
    const IceSkin skin = ice_skin(k, p);
    IceLook l;
    l.normal = skin.normal;
    l.rough = skin.rough;
    l.lost = skin.lost;

    // The body: the bent look through clouds of bubbles at five depths, the near ones counting the most.
    const IceWay w = ice_way(p.view, l.normal);
    const float width = p.width / w.facing;
    const float cloud = whole ? ice_clouds(p.place, w, width, 1e6f) : 0.0f;
    // Clouds of bubbles stand high in the ice where they are thick; between them the look goes deep.
    IcePlanes planes;
    planes.lit = float3(0.0f, 0.0f, 0.0f);
    planes.left = 1.0f;
    planes.grain = 0.5f;
    planes.edge = 0.0f;
    IceBubbles bubbles;
    bubbles.lit = float3(0.0f, 0.0f, 0.0f);
    bubbles.left = 1.0f;
    if (whole) {
        planes = ice_cracks(p.place, w.dir, width, k.sight, 1e6f);
        bubbles = ice_bubbles(p.place, w, width, 1e6f);
    }
    const float thick_ = k.clouds * 2.0f * cloud;
    const float clear_ = k.deep * exp(-1.2f * thick_ + 1.3f * (planes.grain - 0.5f));
    const float deep = clear_ / (1.0f + clear_ / kIceDeepest);
    float3 body = ice_out(ice_body(k.back * exp(thick_))) * ice_through(deep * (1.0f + 1.0f / max(w.down, 0.3f)));
    body = body * bubbles.left + bubbles.lit;
    body = lerp(body, body * planes.left + planes.lit, k.cracks);
    // Rime hides the ice under it by its share.
    const float frost = max(skin.frost, planes.edge);
    l.rough = lerp(l.rough, kIceRimeRough, saturate(planes.edge - skin.frost));
    l.colour = lerp(body, kIceRime, kIceRimeHides * frost);
    return l;
}

#endif
