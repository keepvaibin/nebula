// SPDX-License-Identifier: GPL-3.0-only
// The sea as a ray meets it: the same waves, ripples, swell and bed that raise the water's mesh (water_displace_clipmap.hlsl,
// through water_common.hlsli), read where the ray stands. The surface's normals (rt_surface.hlsl), the bed's caustics
// (rt_transmit.hlsl, rt_common.hlsli) and the mesh are one sea. Included by rt_common.hlsli, after the rings' table.
#ifndef NEBULA_RT_SEA_HLSLI
#define NEBULA_RT_SEA_HLSLI

Texture2DArray<float4> g_sea_shift : register(t32);    // the wave sets' shift of the surface, every mip
Texture2DArray<float2> g_sea_slopes : register(t33);   // their slopes, every mip
Texture2DArray<float4> g_sea_ripples : register(t34);  // the ripples about the player: the fine grid, then the wake's
Texture2D<uint> g_sea_beds : register(t35);            // the stage's bed depths, kSeaBedsAcross texels a row, body after body

// The sea's words after the rings' table's head (water_gpu_pass.h SeaFieldC, SeaBodyC): what every body shares, and a body's own.
struct SeaField {
    float4 tile;
    float4 k_mean;
    float4 lost[9];       // xyz: the slope variance each wave set's mip 0 to 8 no longer shows
    RippleView ripple[2];
    float4 anchor[8];     // what the waves are held low about (Mario): the world
    uint anchors;
    float open_cap;
    uint2 pad;
};
struct SeaBody {
    float3 origin;
    uint kind;
    float3 side;
    float waves;
    float3 up;
    float rippled;        // 1: the ripples lie on this body
    float3 front;
    float rate;           // a ring of water: its points' share of its swell
    float4 swell;         // a bowl: its swell's clock and share (xy); a ring: theta1, theta2, height1, height2
    float2 bed_origin;    // frame plane: its bed's first texel's corner
    float bed_texel;
    uint bed_size;        // width | height << 16; 0: no bed
    uint bed_first;       // its first texel in g_sea_beds
    float radius;         // a bowl's rim, where its sea lies still (water_common.hlsli bowl_rate)
    uint2 pad;
};
static const uint kSeaBedsAcross = 4096u;
static const uint kSeaBowl = 0u, kSeaRing = 1u;
// How a pixel's width on the water counts for the waves it may hold: the shortest spans four of its pixels.
static const float kSeaFootprint = 2.0f;
// A grazing look stretches the footprint along itself: the waves are averaged at up to this many places along it.
static const float kSeaTaps = 4.0f;

// Water as the sea knows it: a ring's body (its words' first byte, 0: water the rings do not take), and for other water its
// item's share of the sea and the depth under the point.
struct SeaWater {
    uint body;
    float waves;
    float depth;
};

uint sea_words() {
    const uint table = asuint(g_sky_faces.z);
    const uint at = table != 0u ? g_items.Load(g_at.x + table + 8u) : 0u;
    return at != 0u ? g_at.x + table + at : 0u;
}
SeaWater sea_water(uint triangle_, uint word15, float depth) {
    SeaWater w;
    w.body = 0u;
    w.waves = sea_calm(word15);
    w.depth = depth;
    if (rt_ring_hit(triangle_)) {
        const uint table = g_at.x + asuint(g_sky_faces.z);
        const uint at = g_items.Load(table + 16u + (triangle_ & ~kRingHit) * 16u + 8u);
        w.body = at != 0u ? table + at : 0u;
    }
    return w;
}

float sea_bed_texel(SeaBody b, int2 at, uint2 size) {
    at = clamp(at, int2(0, 0), int2(size) - 1);
    const uint n = b.bed_first + uint(at.y) * size.x + uint(at.x);
    const uint v = g_sea_beds.Load(int3(n % kSeaBedsAcross, n / kSeaBedsAcross, 0));
    return v == kDepthDeep ? kDeepDepth : float(v) * 0.25f;
}
// The bed under plane place `p` (water_common.hlsli depth_at, over the stage's one image of beds).
float sea_bed(SeaBody b, float2 p) {
    const uint2 size = uint2(b.bed_size & 0xFFFFu, b.bed_size >> 16u);
    if (size.x == 0u || size.y == 0u) {
        return kNoBedDepth;
    }
    const float2 f = (p - b.bed_origin) / b.bed_texel - 0.5f;
    if (any(f < -0.5f) || any(f > float2(size) - 0.5f)) {
        return kNoBedDepth;
    }
    const int2 i0 = int2(floor(f));
    const float2 t = f - float2(i0);
    return lerp(lerp(sea_bed_texel(b, i0, size), sea_bed_texel(b, i0 + int2(1, 0), size), t.x),
                lerp(sea_bed_texel(b, i0 + int2(0, 1), size), sea_bed_texel(b, i0 + int2(1, 1), size), t.x), t.y);
}

// The wave sets' slopes about plane place `p`, seen by a footprint `width` units across and `stretch` times as long along
// `look` (a unit vector, or 0), each set at its own height; `variance` the slope the footprint no longer shows (the roughness).
float2 sea_slopes_seen(SeaField f, float2 p, float3 heights, float2 look, float width, float stretch, out float variance) {
    float2 sum = float2(0.0f, 0.0f);
    variance = 0.0f;
    [loop] for (uint c = 0u; c < kCascades; ++c) {
        if (!(heights[c] > 0.0f)) {
            continue;
        }
        const float tile = f.tile[c], texel = tile / float(kFftSize);
        const float along = width * stretch;
        const float taps = clamp(ceil(along / max(width, texel)), 1.0f, kSeaTaps);
        const float lod = sea_lod(max(width, along / taps), tile);
        float2 s = float2(0.0f, 0.0f);
        [loop] for (float t = 0.0f; t < taps; t += 1.0f) {
            s += sea_slope(g_sea_slopes, g_wrap, tile, c, p + look * (((t + 0.5f) / taps - 0.5f) * along), lod);
        }
        sum += heights[c] * s / taps;
        const uint near_ = uint(lod);
        variance += heights[c] * heights[c] * lerp(f.lost[near_][c], f.lost[min(near_ + 1u, 8u)][c], lod - float(near_));
    }
    return sum;
}

// How far the waves are held down at a place of the surface (`d`: their shift there, the ripple's height added): the mesh's
// own rule about Mario (water_common.hlsli detail_cap, capped_detail).
float sea_held(SeaField f, float3 up, float3 at, float4 shift, float ripple, float depth, float slope_bound) {
    float nearest = 1.0e9f;
    for (uint i = 0u; i < min(f.anchors, 8u); ++i) {
        const float3 d = at - f.anchor[i].xyz;
        nearest = min(nearest, length(d - up * dot(d, up)));
    }
    const float cap = detail_cap(nearest, depth, f.open_cap);
    const float whole = shift.y + ripple;
    return abs(whole) > 1e-6f ? capped_detail(shift.xyz, ripple, cap, slope_bound).y / whole : 1.0f;
}

// The swell under a body's waves (a bowl's own, kSwell; a ring's the game's), as a rise along the world's axes at `at` (`n` the still surface's normal).
// A ring's runs by the place along its rail, which the rails' rows carry.
float3 sea_swell(SeaWater w, uint triangle_, float3 at) {
    if (w.body == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const SeaBody b = g_items.Load<SeaBody>(w.body);
    if (b.kind == kSeaBowl) {
        const float3 d = at - b.origin;
        const float2 here = float2(dot(d, b.side), dot(d, b.front));
        const float3 on = b.origin + b.side * here.x + b.front * here.y;
        float2 fade;
        const float rate = bowl_rate(here, b.radius, kBowlRimFade, fade);
        const float2 rise = rate * bowl_gradient(b.swell.x, b.swell.y, on.x, on.z) + bowl_height(b.swell.x, b.swell.y, on.x, on.z) * fade;
        return b.side * rise.x + b.front * rise.y;
    }
    if (b.kind == kSeaRing && b.rate != 0.0f) {
        float3 tangent, side;
        float along, across;
        if (rt_ring_rail(triangle_, at, tangent, side, along, across)) {
            const float a = b.rate * b.swell.z * cos(b.swell.x + 0.003f * across + 0.0003f * along);
            const float c = b.rate * b.swell.w * cos(b.swell.y + 0.0025f * along);
            return side * (0.003f * a) + tangent * (0.0003f * a + 0.0025f * c);
        }
    }
    return float3(0.0f, 0.0f, 0.0f);
}

// The waves over water that is not level, or that no ring takes: the mesh's three planes (water_common.hlsli sea_plane).
float3 sea_rise_round(SeaField f, SeaWater w, float3 at, float3 n, float3 look, float width, float stretch, float ripple, out float variance) {
    const float3 share = sea_weights(n);
    float3 rise = float3(0.0f, 0.0f, 0.0f);
    float height = 0.0f;
    variance = 0.0f;
    [loop] for (uint plane = 0u; plane < 3u; ++plane) {
        float weight;
        const float2 on = sea_plane(at, share, plane, weight);
        if (weight > 0.0f) {
            const float3 heights = sea_heights(on, w.waves, w.depth, f.k_mean.xyz);
            const float2 way = plane == 0u ? look.xz : plane == 1u ? look.zy : look.xy;
            const float long_ = length(way);
            float lost;
            const float2 s = sea_slopes_seen(f, on, heights, long_ > 1e-3f ? way / long_ : float2(0.0f, 0.0f), width, stretch, lost);
            rise += weight * sea_plane_back(s, plane);
            variance += weight * lost;
            if (w.body != 0u) {
                height += weight * sea_shift(g_sea_shift, g_wrap, f.tile.xyz, heights, on, width).y;
            }
        }
    }
    if (w.body != 0u) {
        const float held = sea_held(f, n, at, float4(0.0f, height, 0.0f, 1.0f), ripple, w.depth, 0.0f);
        rise *= held;
        variance *= held * held;
    }
    return rise;
}

// The waves and the ripples as a rise along the world's axes at `at` (the world), on a still surface of normal `n`: what the
// mesh there was raised by, with the waves too short for it. `look` the eye's way over the surface (0: none), `width` and
// `stretch` the footprint; `variance` the slope the footprint hides. Without the stage's waves (none made yet): still water.
float3 sea_rise(SeaWater w, float3 at, float3 n, float3 look, float width, float stretch, out float variance) {
    variance = 0.0f;
    const uint words = sea_words();
    if (words == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const SeaField f = g_items.Load<SeaField>(words);
    width = max(width * kSeaFootprint, 1e-3f);
    [branch] if (w.body != 0u) {
        const SeaBody b = g_items.Load<SeaBody>(w.body);
        const float3 d = at - b.origin;
        float4 ripple = float4(0.0f, 0.0f, 0.0f, 0.0f);
        const float2 here = float2(dot(d, b.side), dot(d, b.front));
        if (b.rippled > 0.0f) {
            ripple = ripples_shade_at(g_sea_ripples, f.ripple[0], f.ripple[1], here);
        }
        if (dot(n, b.up) > 0.999f) {
            // A level body: the mesh's vertex stands where the waves shifted it to, so the point's own water comes from a shift back.
            float depth = sea_bed(b, here);
            float3 heights = sea_heights(here, b.waves, depth, f.k_mean.xyz);
            float4 shift = sea_shift(g_sea_shift, g_wrap, f.tile.xyz, heights, here, width);
            const float bound = b.kind == kSeaBowl ? bowl_slope_bound(b.swell.x, b.swell.y, at.x, at.z, 0.0f) : 0.0f;
            float held = sea_held(f, b.up, at, shift, ripple.w, depth, bound);
            const float2 p = here - held * shift.xz;
            [branch] if (width < 16.0f) {
                shift = sea_shift(g_sea_shift, g_wrap, f.tile.xyz, heights, p, width);
                held = sea_held(f, b.up, at, shift, ripple.w, depth, bound);
            }
            float2 fade = float2(0.0f, 0.0f);
            const float whole = held * (shift.y + ripple.w);
            held *= b.kind == kSeaBowl ? bowl_rate(p, b.radius, kWavesRimFade, fade) : 1.0f;
            const float2 way = float2(dot(look, b.side), dot(look, b.front));
            const float long_ = length(way);
            float2 rise = sea_slopes_seen(f, p, heights, long_ > 1e-3f ? way / long_ : float2(0.0f, 0.0f), width, stretch, variance);
            rise = sea_drawn_together(held * (rise + ripple.xy), 1.0f + held * (shift.w - 1.0f)) + whole * fade;
            variance *= held * held;
            return b.side * rise.x + b.front * rise.y;
        }
        w.waves = b.waves;
        w.depth = kDeepDepth;
        float3 rise = sea_rise_round(f, w, at, n, look, width, stretch, ripple.w, variance);
        return rise + b.side * ripple.x + b.front * ripple.y;
    }
    return sea_rise_round(f, w, at, n, look, width, stretch, 0.0f, variance);
}

// sea_curvature on a level body, its ways the body's own (side, front). What changes slowly over `reach` is read once, at its
// middle: the bed's depth, the gusts and the waves' heights by them, the shift, and how far the waves are held down. The slopes and the
// ripples, whose change is the curvature, are read at all four ends. The ends stand where that shift brought them from, as far apart as
// the water there was before it was drawn together (the area's change, the same along both ways).
float3 sea_curvature_level(SeaField f, SeaBody b, float3 at, float reach) {
    const float3 d = at - b.origin;
    const float2 here = float2(dot(d, b.side), dot(d, b.front));
    const float width = max(reach, 1e-3f);  // half the reach a side, kSeaFootprint wide: as sea_rise sees it
    const float depth = sea_bed(b, here);
    const float3 heights = sea_heights(here, b.waves, depth, f.k_mean.xyz);
    float4 shift = sea_shift(g_sea_shift, g_wrap, f.tile.xyz, heights, here, width);
    float ripple = 0.0f;
    if (b.rippled > 0.0f) {
        ripple = ripples_shade_at(g_sea_ripples, f.ripple[0], f.ripple[1], here).w;
    }
    const float bound = b.kind == kSeaBowl ? bowl_slope_bound(b.swell.x, b.swell.y, at.x, at.z, 0.0f) : 0.0f;
    float held = sea_held(f, b.up, at, shift, ripple, depth, bound);
    const float2 p = here - held * shift.xz;
    [branch] if (width < 16.0f) {
        shift = sea_shift(g_sea_shift, g_wrap, f.tile.xyz, heights, p, width);
        held = sea_held(f, b.up, at, shift, ripple, depth, bound);
    }
    const float drawn = clamp(1.0f + held * (shift.w - 1.0f), 0.4f, 2.5f);
    float2 fade = float2(0.0f, 0.0f);
    held *= b.kind == kSeaBowl ? bowl_rate(p, b.radius, kWavesRimFade, fade) : 1.0f;
    const float off = 0.5f * reach, from = off / sqrt(drawn);
    float2 ends[4];
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const float2 way = (k & 1u) == 0u ? float2(1.0f, 0.0f) : float2(0.0f, 1.0f);
        const float turn = k < 2u ? 1.0f : -1.0f;
        float unseen;
        ends[k] = sea_slopes_seen(f, p + way * (turn * from), heights, float2(0.0f, 0.0f), width, 1.0f, unseen);
        if (b.rippled > 0.0f) {
            ends[k] += ripples_shade_at(g_sea_ripples, f.ripple[0], f.ripple[1], here + way * (turn * off)).xy;
        }
    }
    const float2 a = ends[0] - ends[2], c = ends[1] - ends[3];
    return float3(a.x, 0.5f * (a.y + c.x), c.y) * (held / (drawn * reach));
}

// The waves' curvature on the surface, of the same sea, for the caustics under it: the rise's own change along two ways
// across it (t1, t2: (t1.H.t1, t1.H.t2, t2.H.t2)); its determinant and trace, all the caustics read, are the same
// whichever two. Waves that focus nothing are left out: those under the sun's disc at the bed (`disc`, units), and those whose
// light has long crossed and spread even by the bed, shorter than the sea's slopes throw it aside over `depth`.
float3 sea_curvature(SeaWater w, float3 at, float3 n, float disc, float depth) {
    const uint words = sea_words();
    if (words == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float4 whole = asfloat(g_items.Load4(words + 32u + 8u * 16u));  // SeaField lost[8]: each set's whole variance
    const float waves = w.body != 0u ? asfloat(g_items.Load(w.body + 28u)) : w.waves;
    const float thrown = 0.25f * depth * waves * sqrt(whole.x + whole.y + whole.z);
    const float reach = max(max(disc, thrown), 1.0f);
    const float3 un = normalize(n);
    [branch] if (w.body != 0u) {
        const SeaBody b = g_items.Load<SeaBody>(w.body);
        if (dot(un, b.up) > 0.999f) {
            return sea_curvature_level(g_items.Load<SeaField>(words), b, at, reach);
        }
    }
    const float3 t1 = normalize(abs(un.y) < 0.9f ? cross(un, float3(0.0f, 1.0f, 0.0f)) : cross(un, float3(1.0f, 0.0f, 0.0f)));
    const float3 t2 = cross(un, t1);
    float unseen;
    const float3 none = float3(0.0f, 0.0f, 0.0f);
    const float3 a = sea_rise(w, at + t1 * (0.5f * reach), un, none, 0.5f * reach, 1.0f, unseen) -
                     sea_rise(w, at - t1 * (0.5f * reach), un, none, 0.5f * reach, 1.0f, unseen);
    const float3 b = sea_rise(w, at + t2 * (0.5f * reach), un, none, 0.5f * reach, 1.0f, unseen) -
                     sea_rise(w, at - t2 * (0.5f * reach), un, none, 0.5f * reach, 1.0f, unseen);
    return float3(dot(a, t1), 0.5f * (dot(a, t2) + dot(b, t1)), dot(b, t2)) / reach;
}

static const float kSlopeMost = 1.7320508f;  // tan 60 degrees: the steepest a wave tilts the normal
// A normal tilted against a surface's slope (`gradient`, the world's axes), a slope past kSlopeMost held to it on its own
// bearing: a steep crest never snaps to the flat normal.
float3 water_tilted(float3 smooth_, float3 gradient) {
    const float3 eye = rt_eye_dir(gradient);
    const float3 tilt = eye - smooth_ * dot(eye, smooth_);
    const float slope = length(tilt);
    return normalize(smooth_ - tilt * (slope > kSlopeMost ? kSlopeMost / max(slope, 1e-6f) : 1.0f));
}

#endif
