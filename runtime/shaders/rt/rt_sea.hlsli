// SPDX-FileCopyrightText: 2026 keepvaibin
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
    float2 turns;         // a ring's waves (water_common.hlsli ring_height)
};
// What a lookup carries of SeaField: not its two tables and its ripples, which stay in the buffer and are read by the row. A whole
// SeaField passed about was a copy of them in every thread's memory at each lookup inlined, 40 in the sun's pass and 44 in
// transmit's: NVIDIA's driver kept 785 MB and 1.5 GB of it for those two on Vulkan.
struct SeaHead {
    uint words;
    uint anchors;
    float open_cap;
    float3 tile;
    float3 k_mean;
};
// Where SeaField's parts lie, bytes in (water_tests.cpp holds them to the struct).
static const uint kSeaLost = 32u;
static const uint kSeaRipple = 176u;
static const uint kSeaAnchor = 240u;
static const uint kSeaAnchors = 368u;   // then open_cap

static const uint kSeaBedsAcross = 4096u;
static const uint kSeaBowl = 0u, kSeaRing = 1u;   // water_types.h FluidBodyKind
bool sea_still_kind(uint kind) { return kind == 4u || kind == 6u || kind == 7u; }  // an area's box or cylinder, a pool: it lies level, no swell
// Whether a body's mesh there is laid on its own plane (water_displace_clipmap.hlsl displace_rings: a bowl, an area's box or
// cylinder, a pool). A ring's or a ball's stands on the world's three planes (displace_surface), level or not: read by its own
// plane wherever the rail ran level, Sea Slide's water was lit by other waves than it was raised by, with a seam where it tipped.
bool sea_on_plane(uint kind, float3 n, float3 up) {
    return (kind == kSeaBowl || kind == 4u || kind == 6u || kind == 7u) && dot(n, up) > 0.999f;
}
// How a pixel's width on the water counts for the waves it may hold: the shortest spans four of its pixels.
static const float kSeaFootprint = 2.0f;
// A grazing look stretches the footprint along itself: the waves are averaged at up to this many places along it.
static const float kSeaTaps = 4.0f;

// Water as the sea knows it: a ring's body (its words' first byte, 0: water the rings do not take), and for other water its
// item's share of the sea and the depth under the point.
struct SeaWater {
    uint body;
    uint ring;            // the ring a hit's triangle names (rt_hit_triangle), where the body is one the rings take
    float waves;
    float depth;
};

// What the waves are at a place besides their slope, all of it from what sea_rise reads for the slope (no texel more): the light
// through a crest and the white water on it (rt_surface.hlsl). Water no ring takes knows its depth and its share of the sea alone.
struct SeaMeta {
    float crest_height;  // units over the still surface (the swell left out)
    float jacobian;      // how much of the water's area is left (sea_shift's w): under 1 where a crest draws it together
    float depth;         // the bed under it, units (sea_bed's shore)
    float waves_scale;   // the body's share of the open sea's waves
    float ripple_curv;   // the ripples' curvature
};
SeaMeta sea_meta(float height, float jacobian, float depth, float waves, float curvature) {
    SeaMeta m;
    m.crest_height = height;
    m.jacobian = jacobian;
    m.depth = depth;
    m.waves_scale = waves;
    m.ripple_curv = curvature;
    return m;
}

uint sea_words() {
    const uint table = asuint(g_sky_faces.z);
    const uint at = table != 0u ? g_items.Load(g_at.x + table + 8u) : 0u;
    return at != 0u ? g_at.x + table + at : 0u;
}
SeaWater sea_water(uint triangle_, uint word15, float depth) {
    SeaWater w;
    w.body = 0u;
    w.ring = triangle_;
    w.waves = sea_calm(word15);
    w.depth = depth;
    if (rt_ring_hit(triangle_)) {
        const uint table = g_at.x + asuint(g_sky_faces.z);
        const uint at = g_items.Load(table + 16u + (triangle_ & ~kRingHit) * 16u + 8u);
        w.body = at != 0u ? table + at : 0u;
    }
    return w;
}
// How far apart in height two places of one ring's water may lie by the waves Mario swims on (water_common.hlsli ring_height), hollow to crest;
// 0 for all other water. Sea Slide's 360: by the gap of a sea's swell alone the next wave there was another water, a dark patch.
float ring_swing(uint ring) {
    const uint body = sea_water(ring, 0u, 0.0f).body;
    if (body == 0u) {
        return 0.0f;
    }
    const SeaBody b = g_items.Load<SeaBody>(body);
    return b.kind == kSeaRing ? 2.0f * abs(b.rate) * (abs(b.swell.z) + abs(b.swell.w)) : 0.0f;
}
// A still pool: water of the game's own sheets, or a body that lies level (an area's box or cylinder, a pool), never a sea or a ball of water
// with a swell. The game gives it its depth by paint: Freezeflame's cold pool and the Star Festival's paved moat are a few metres of clear
// water over a floor in the shade of night, and by the water's own way and a dark sky's mirror alone they were a dry floor. A still pool
// has its water's own light as over kThinWaterWay (rt_transmit.hlsl), and the net its waves gather lies on its floor and in its water
// whatever light it stands in.
bool still_pool(uint triangle_) {
    const SeaWater w = sea_water(triangle_, 0u, 0.0f);
    return triangle_ == 0u || (w.body != 0u && sea_still_kind(g_items.Load<SeaBody>(w.body).kind));
}
// A ball of water about a core (a sphere, an area's, a globe).
bool water_ball(uint triangle_) {
    const uint body = sea_water(triangle_, 0u, 0.0f).body;
    const uint kind = body != 0u ? g_items.Load<SeaBody>(body).kind : kSeaRing;
    return kind == 2u || kind == 5u || kind == 10u;
}
// How far a look from `at` on its face (the eye's space) goes along `dir` through it to its far side, by the still ball; 0: no ball of water.
float water_ball_way(uint triangle_, float3 at, float3 dir) {
    uint row;
    float share, along;
    return water_ball(triangle_) && !rt_ring_stretch(triangle_, at, row, share, along) ? max(-2.0f * dot(dir, at - asfloat(g_items.Load3(row))), 0.0f) : 0.0f;
}
// Where its sheet lies a unit or a few over a level floor it is no shore's last edge either: its surface stays whole there, its waves as over
// kPoolFloor units. Told from a shore by how level the floor lies (`level`: the floor's own face against the still water's). 0 to 1.
static const float kPoolFloor = 150.0f;        // the depth its waves and their net have at least
static const float kPoolLevelFrom = 0.978f;    // the floor within 12 degrees of the still water
static const float kPoolLevelWhole = 0.9976f;  // whole by 4
static const float kPoolFilm = 8.0f;           // units of water over it: whole to this
static const float kPoolFilmNone = 60.0f;      // none past this, where a shore's waves stand whole (kShoreCalm)
float painted_pool(uint triangle_, float level, float depth) {
    return still_pool(triangle_) ? smoothstep(kPoolLevelFrom, kPoolLevelWhole, level) * (1.0f - smoothstep(kPoolFilm, kPoolFilmNone, depth)) : 0.0f;
}

float sea_bed_texel(SeaBody b, int2 at, uint2 size) {
    at = clamp(at, int2(0, 0), int2(size) - 1);
    const uint n = b.bed_first + uint(at.y) * size.x + uint(at.x);
    const uint v = g_sea_beds.Load(int3(n % kSeaBedsAcross, n / kSeaBedsAcross, 0));
    return v == kDepthDeep ? kDeepDepth : float(v) * 0.25f;
}
// The bed under plane place `p` (water_common.hlsli depth_at, over the stage's one image of beds). `shore` the same of the
// shallowest texels alone: along a beach the ones under the dry sand hold what lies far under it (4,300 units at Beach Bowl), and
// blended in they made the last strip before the sand the deep, cell by cell.
static const float kShoreWall = 100.0f;  // units: a bed that falls away by more within a texel (25) is no beach
// And no shore where the bed comes up from deeper than this to none within a texel: a fountain's rim or a rock's side. There the texels
// without water (0) stood for a shore of no depth, and the swash filled each such cell: white squares along a basin's rim and foot.
static const float kShoreSteep = 28.0f;
// Nor on the top edge of a wall a hand under water, one texel wide with the basin's floor beside it (Buoy Base's rim): a beach's shallowest
// texel has shallow water on two sides of it at least. Asked only where a bed within reach (kShoreUnder) was left out.
static const float kShoreUnder = 1000.0f;
static const float kShoreNear = 60.0f;
float sea_bed(SeaBody b, float2 p, out float shore) {
    shore = kDeepDepth;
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
    const float4 beds = float4(sea_bed_texel(b, i0, size), sea_bed_texel(b, i0 + int2(1, 0), size), sea_bed_texel(b, i0 + int2(0, 1), size),
                               sea_bed_texel(b, i0 + int2(1, 1), size));
    const float4 shares = float4((1.0f - t.x) * (1.0f - t.y), t.x * (1.0f - t.y), (1.0f - t.x) * t.y, t.x * t.y);
    const float4 wet = beds + step(beds, 0.0f) * kDeepDepth;
    const float least = min(min(wet.x, wet.y), min(wet.z, wet.w));
    const float4 kept = step(beds, min(min(beds.x, beds.y), min(beds.z, beds.w)) + kShoreWall);
    const float4 beach = shares * kept;
    shore = least > kShoreSteep && any(beds > 0.0f) ? least : dot(beach, beds) / max(dot(beach, float4(1.0f, 1.0f, 1.0f, 1.0f)), 1e-4f);
    [branch] if (least <= kShoreSteep && any((1.0f - kept) * step(beds, kShoreUnder) > 0.0f)) {
        const int2 at = i0 + (wet.x == least ? int2(0, 0) : wet.y == least ? int2(1, 0) : wet.z == least ? int2(0, 1) : int2(1, 1));
        const float4 round_ = float4(sea_bed_texel(b, at - int2(1, 0), size), sea_bed_texel(b, at + int2(1, 0), size), sea_bed_texel(b, at - int2(0, 1), size),
                                     sea_bed_texel(b, at + int2(0, 1), size));
        shore = dot(step(round_, kShoreNear) * (1.0f - step(round_, 0.0f)), float4(1.0f, 1.0f, 1.0f, 1.0f)) > 1.5f ? shore : kShoreSteep;
    }
    return dot(shares, beds);
}
float sea_bed(SeaBody b, float2 p) {
    float shore;
    return sea_bed(b, p, shore);
}

// The sea's words at byte `words` (sea_words).
SeaHead sea_head(uint words) {
    SeaHead f;
    f.words = words;
    f.tile = asfloat(g_items.Load3(words));
    f.k_mean = asfloat(g_items.Load3(words + 16u));
    f.anchors = g_items.Load(words + kSeaAnchors);
    f.open_cap = asfloat(g_items.Load(words + kSeaAnchors + 4u));
    return f;
}
// The slope variance wave set `cascade` no longer shows at mip `mip`.
float sea_lost(SeaHead f, uint mip, uint cascade) { return asfloat(g_items.Load(f.words + kSeaLost + mip * 16u + cascade * 4u)); }

// The whole slope variance of each wave set, all of it lost at the last mip.
float3 sea_whole(uint words) { return asfloat(g_items.Load3(words + kSeaLost + 8u * 16u)); }

// How wide the finest wave is that water the eye looks at is drawn by, over its distance: a kWaveLinesEach-th of the picture's height
// (3 pixels at 1440 lines), a pixel at the least. What is shorter goes into the slope's variance, the mirror's and the glint's
// roughness (Bruneton, Neyret and Holzschuch 2010: waves under a few pixels as a normal distribution, longer ones drawn). By one
// pixel every pixel bent its look and turned its mirror its own way: Beach Bowl's shallows lay under a gold and white grain; by 5 the
// small waves that cross each other were gone and the sea was glass (the owner, 12-22). As an angle, so the water is as lively at every size of picture.
static const float kWaveLinesEach = 480.0f;
// How steep the drawn waves are shown, over the wave sets' own: the crossing of small waves is what a sea is known by (the owner, 12-22).
static const float kWavesShown = 1.35f;
float sea_drawn_angle() { return max(abs(g_ray.x), 2.0f * abs(g_ray.w) / kWaveLinesEach); }
// The slopes read by a quadratic B-spline (a texel's box over the bilinear tent, the box by two-point Gauss: four reads 1 / (2 sqrt 3) of a
// texel off), not by straight lines between the texels alone, whose kinks a mirror and a bent look draw as a lattice of small squares.
static bool g_sea_smooth = false;
// The share of the ripples (a swimmer's, a fall's foot) a read takes: whole, but where the look is bent (rt_transmit.hlsl).
static float g_sea_ripples_kept = 1.0f;

// The wave sets' slopes about `place`, seen by a footprint `width` units across and `stretch` times as long along
// `look` (a unit vector, or 0), each set at its own height; `variance` the slope the footprint no longer shows (the roughness).
float2 sea_slopes_seen(SeaHead f, SeaPlace place, float3 heights, float2 look, float width, float stretch, out float variance) {
    const float2 way = look.x * place.by_x + look.y * place.by_z;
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
            const float2 on = place.at + way * (((t + 0.5f) / taps - 0.5f) * along);
            [branch] if (g_sea_smooth) {
                const float fine = max(lod - 0.5f, 0.0f), off = 0.28867513f * texel * exp2(fine);
                s += 0.25f * (sea_slope(g_sea_slopes, g_wrap, tile, c, on + float2(off, off), fine) +
                              sea_slope(g_sea_slopes, g_wrap, tile, c, on + float2(-off, off), fine) +
                              sea_slope(g_sea_slopes, g_wrap, tile, c, on + float2(off, -off), fine) +
                              sea_slope(g_sea_slopes, g_wrap, tile, c, on - float2(off, off), fine));
            } else {
                s += sea_slope(g_sea_slopes, g_wrap, tile, c, on, lod);
            }
        }
        sum += (g_sea_smooth ? kWavesShown : 1.0f) * heights[c] * s / taps;
        const uint near_ = uint(lod);
        variance += kSeaSteep * heights[c] * heights[c] * lerp(sea_lost(f, near_, c), sea_lost(f, min(near_ + 1u, 8u), c), lod - float(near_));
    }
    return sea_by_place(place, sum);
}

// How far the waves are held down at a place of the surface (`d`: their shift there, the ripple's height added): the mesh's
// own rule about Mario (water_common.hlsli detail_cap, capped_detail).
float sea_held(SeaHead f, float3 up, float3 at, float4 shift, float ripple, float depth, float slope_bound) {
    float nearest = 1.0e9f;
    for (uint i = 0u; i < min(f.anchors, 8u); ++i) {
        const float3 d = at - asfloat(g_items.Load3(f.words + kSeaAnchor + i * 16u));
        nearest = min(nearest, length(d - up * dot(d, up)));
    }
    const float cap = detail_cap(nearest, depth, f.open_cap);
    const float whole = shift.y + ripple;
    return abs(whole) > 1e-6f ? capped_detail(shift.xyz, ripple, cap, slope_bound).y / whole : 1.0f;
}

// Whether a body's ring is a slide's track (rt_water_scene.h rt_water_slide).
bool ring_is_slide(uint ring) {
    return ring != 0u && (g_items.Load(g_at.x + asuint(g_sky_faces.z) + 28u + (ring & ~kRingHit) * 16u) & 1u) != 0u;
}
// Whether a ring's triangles face down into its water (rt_water_scene.h wound_under), and not out of it.
bool ring_wound_under(uint ring) {
    return ring != 0u && (g_items.Load(g_at.x + asuint(g_sky_faces.z) + 28u + (ring & ~kRingHit) * 16u) & 2u) != 0u;
}
// The still surface of the pixel's ring as the eye meets it. A slide's rows are too few for its bends: at the head of Loopdeeswoop's drop their normal
// faced away from the eye on a stretch the eye sees from above, and what is seen through the water and mirrored in it jumped there along an edge. The
// eye never meets the track flatter than kSlideFacing, from whichever side.
static const float kSlideFacing = 0.35f;
float3 ring_still(uint ring, float3 at) {
    const float3 still = rt_ring_normal(ring, at);
    if (!ring_is_slide(ring)) {
        return still;
    }
    const float3 view = -normalize(at);
    const float facing = dot(still, view);
    return normalize(still + view * ((facing < 0.0f ? -1.0f : 1.0f) * max(kSlideFacing - abs(facing), 0.0f)));
}
// Whether a hit's ring is a channel's, laid along a rail (a row a stretch of it).
bool sea_on_rail(uint triangle_) {
    return g_items.Load(g_at.x + asuint(g_sky_faces.z) + 20u + (triangle_ & ~kRingHit) * 16u) > 1u;
}
// Where a place of a channel's water lies by its rail: the rail's ways, how far along and across it, and what the bank there leaves of
// its waves (ring_bank; `fade` how that share changes along the world's axes). By one search of the rail's rows.
struct SeaRail {
    float3 tangent, side, fade;
    float along, across, bank;
    float half_;          // from the rail to its bank there
};
// Read as the curve through the rows (water_common.hlsli rail_curve): 64 rows are all a channel has, up to 2,500 units apart on the
// surf courses, and by the straight lines between them the light took mid water for a bank, up to 500 units to the side of it.
bool sea_rail(uint triangle_, float3 at_world, out SeaRail r) {
    r.tangent = r.side = r.fade = float3(0.0f, 0.0f, 0.0f);
    r.across = r.half_ = 0.0f;
    r.bank = 1.0f;
    const float3 at = rt_eye_place(at_world);
    uint row;
    float share;
    if (!rt_ring_stretch(triangle_, at, row, share, r.along)) {
        return false;
    }
    const float4 from = asfloat(g_items.Load4(row)), to = asfloat(g_items.Load4(row + 32u));
    const uint table = g_at.x + asuint(g_sky_faces.z);
    const uint2 body = g_items.Load2(table + 16u + (triangle_ & ~kRingHit) * 16u);
    const uint first = table + body.x, last = first + (body.y - 1u) * 32u;
    uint before = row - 32u, after = row + 64u;
    [branch] if (row == first || row + 32u == last) {
        const float3 apart = asfloat(g_items.Load3(first)) - asfloat(g_items.Load3(last));
        const bool closed = dot(apart, apart) < 1.0f;   // the last row is the first again
        before = row != first ? before : closed ? last - 32u : row;
        after = row + 32u != last ? after : closed ? first + 32u : last;
    }
    const float3 way_from = rail_way(from.xyz - asfloat(g_items.Load3(before)), to.xyz - from.xyz);
    const float3 way_to = rail_way(to.xyz - from.xyz, asfloat(g_items.Load3(after)) - to.xyz);
    float3 way;
    float3 on = rail_curve(from.xyz, to.xyz, way_from, way_to, share, way);
    // Past a row by a little too: outside a bend a place stands by neither of the two lines, and both name the row between them.
    share = clamp(share + dot(at - on, way) / max(dot(way, way), 1e-6f), -0.25f, 1.25f);
    on = rail_curve(from.xyz, to.xyz, way_from, way_to, share, way);
    way = normalize(way);
    const float3 up0 = asfloat(g_items.Load3(row + 16u)), up1 = asfloat(g_items.Load3(row + 48u));
    const float3 side = normalize(cross(lerp(up0, up1, share), way));  // as the channel's mesh is swept (build_channel)
    r.along = lerp(from.w, to.w, share);
    r.across = dot(at - on, side);
    r.tangent = rt_world_dir(way);
    r.side = rt_world_dir(side);
    // Each row's own length says how far off its bank is; the two mixed are shorter than either where the rail turns between them.
    r.half_ = lerp(ring_bank_of(up0), ring_bank_of(up1), share);
    float slope;
    r.bank = ring_bank(r.across, r.half_, slope);
    r.fade = r.side * slope;
    return true;
}
// A channel's waves as its bank leaves them: their rise, the slope they hide and what else was read.
void sea_banked(SeaWater w, uint kind, float3 at, inout float3 rise, inout float variance, inout SeaMeta m) {
    SeaRail r;
    [branch] if (kind == kSeaRing && sea_rail(w.ring, at, r)) {
        rise = rise * r.bank + r.fade * m.crest_height;
        variance *= r.bank * r.bank;
        m.crest_height *= r.bank;
        m.jacobian = 1.0f + r.bank * (m.jacobian - 1.0f);
        m.ripple_curv *= r.bank;
    }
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
        SeaRail r;
        if (sea_rail(triangle_, at, r)) {
            const uint words = sea_words();
            const float away = g_items.Load(words + kSeaAnchors) != 0u ? length(at - asfloat(g_items.Load3(words + kSeaAnchor))) : kRingFar;
            const float share = ring_share(r.half_, dot(cross(r.tangent, r.side), b.up), away);
            const float a = b.rate * b.swell.z * cos(b.swell.x + 0.003f * ring_across(r.across) + b.turns.x * r.along);
            const float c = b.rate * b.swell.w * cos(b.swell.y + b.turns.y * r.along);
            const float h = ring_height(b.swell.x, b.swell.y, b.swell.z, b.swell.w, ring_across(r.across), r.along, b.rate, b.turns);
            // ring_across falls as `across` rises.
            return share * (r.bank * (r.side * (-0.003f * a) + r.tangent * (b.turns.x * a + b.turns.y * c)) + r.fade * h);
        }
    }
    return float3(0.0f, 0.0f, 0.0f);
}

// The waves over water that is not level, or that no ring takes: the mesh's three planes (water_common.hlsli sea_plane).
float3 sea_rise_round(SeaHead f, SeaWater w, float3 at, float3 n, float3 look, float width, float stretch, float ripple, out float variance, out SeaMeta meta) {
    const float3 share = sea_weights(n);
    float3 rise = float3(0.0f, 0.0f, 0.0f);
    float height = 0.0f, drawn = 0.0f;
    variance = 0.0f;
    [loop] for (uint plane = 0u; plane < 3u; ++plane) {
        float weight;
        const float2 on = sea_plane(at, share, plane, weight);
        if (weight > 0.0f) {
            const float3 heights = sea_heights(on, w.waves, w.depth, f.k_mean);
            const float2 way = plane == 0u ? look.xz : plane == 1u ? look.zy : look.xy;
            const float long_ = length(way);
            const SeaPlace place = sea_place(on);
            float lost;
            const float2 s = sea_slopes_seen(f, place, heights, long_ > 1e-3f ? way / long_ : float2(0.0f, 0.0f), width, stretch, lost);
            rise += weight * sea_plane_back(s, plane);
            variance += weight * lost;
            if (w.body != 0u) {
                const float4 shift = sea_shift(g_sea_shift, g_wrap, f.tile, heights, place, width);
                height += weight * shift.y;
                drawn += weight * (shift.w - 1.0f);
            }
        }
    }
    float held = 1.0f;
    if (w.body != 0u) {
        held = sea_held(f, n, at, float4(0.0f, height, 0.0f, 1.0f), ripple, w.depth, 0.0f);
        rise *= held;
        variance *= held * held;
    }
    meta = sea_meta(held * (height + ripple), 1.0f + held * drawn, w.depth, w.waves, 0.0f);
    return rise;
}

// The water of a level body at `here` as a footprint `width` across sees it: where the point's own water came from (the mesh's vertex
// stands where the waves shifted it to, so a shift back), that water's shift, and how far the waves are held down there.
struct SeaLevel {
    float2 p;
    SeaPlace place;
    float4 shift;
    float held;
};
SeaLevel sea_level_at(SeaHead f, SeaBody b, float3 at, float2 here, float depth, float3 heights, float ripple, float width) {
    SeaLevel l;
    const SeaPlace seen = sea_place(here);
    l.shift = sea_shift(g_sea_shift, g_wrap, f.tile, heights, seen, width);
    const float bound = b.kind == kSeaBowl ? bowl_slope_bound(b.swell.x, b.swell.y, at.x, at.z, 0.0f) : 0.0f;
    l.held = sea_held(f, b.up, at, l.shift, ripple, depth, bound);
    l.p = here - l.held * l.shift.xz;
    l.place = sea_beside(seen, l.p - here);
    [branch] if (width < 16.0f) {
        l.shift = sea_shift(g_sea_shift, g_wrap, f.tile, heights, l.place, width);
        l.held = sea_held(f, b.up, at, l.shift, ripple, depth, bound);
    }
    return l;
}
// Its rise along the body's own ways (side, front); `way` the eye's over the surface (0: none).
float2 sea_level_rise(SeaHead f, SeaBody b, SeaLevel l, float3 heights, float4 ripple, float2 way, float width, float stretch, float depth,
                      out float variance, out SeaMeta meta) {
    float2 fade = float2(0.0f, 0.0f);
    const float whole = l.held * (l.shift.y + ripple.w);
    const float held = l.held * (b.kind == kSeaBowl ? bowl_rate(l.p, b.radius, kWavesRimFade, fade) : 1.0f);
    const float long_ = length(way);
    const float2 rise = sea_slopes_seen(f, l.place, heights, long_ > 1e-3f ? way / long_ : float2(0.0f, 0.0f), width, stretch, variance);
    variance *= held * held;
    const float jacobian = 1.0f + held * (l.shift.w - 1.0f);
    meta = sea_meta(held * (l.shift.y + ripple.w), jacobian, depth, b.waves, ripple.z);
    return sea_drawn_together(held * (rise + ripple.xy), jacobian) + whole * fade;
}

// The waves and the ripples as a rise along the world's axes at `at` (the world), on a still surface of normal `n`: what the
// mesh there was raised by, with the waves too short for it. `look` the eye's way over the surface (0: none), `width` and
// `stretch` the footprint; `variance` the slope the footprint hides; `meta` the rest of what was read. Without the stage's waves
// (none made yet): still water.
float3 sea_rise_waves(SeaWater w, float3 at, float3 n, float3 look, float width, float stretch, out float variance, out SeaMeta meta) {
    variance = 0.0f;
    meta = sea_meta(0.0f, 1.0f, w.depth, w.waves, 0.0f);
    const uint words = sea_words();
    if (words == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const SeaHead f = sea_head(words);
    width = max(width * kSeaFootprint, 1e-3f);
    [branch] if (w.body != 0u) {
        const SeaBody b = g_items.Load<SeaBody>(w.body);
        const float3 d = at - b.origin;
        float4 ripple = float4(0.0f, 0.0f, 0.0f, 0.0f);
        const float2 here = float2(dot(d, b.side), dot(d, b.front));
        if (b.rippled > 0.0f) {
            ripple = ripples_shade_at(g_sea_ripples, g_items.Load<RippleView>(words + kSeaRipple),
                                      g_items.Load<RippleView>(words + kSeaRipple + 32u), here) * g_sea_ripples_kept;
        }
        if (sea_on_plane(b.kind, n, b.up)) {
            float shore;
            const float depth = sea_bed(b, here, shore);
            const float3 heights = sea_heights(here, b.waves, depth, f.k_mean);
            const SeaLevel l = sea_level_at(f, b, at, here, depth, heights, ripple.w, width);
            const float2 rise = sea_level_rise(f, b, l, heights, ripple, float2(dot(look, b.side), dot(look, b.front)), width, stretch, shore, variance, meta);
            return b.side * rise.x + b.front * rise.y;
        }
        w.waves = b.waves;
        w.depth = kDeepDepth;
        float3 rise = sea_rise_round(f, w, at, n, look, width, stretch, ripple.w, variance, meta) + b.side * ripple.x + b.front * ripple.y;
        meta.ripple_curv = ripple.z;
        sea_banked(w, b.kind, at, rise, variance, meta);
        return rise;
    }
    return sea_rise_round(f, w, at, n, look, width, stretch, 0.0f, variance, meta);
}
// Rings where water falls in (rt_glue's fall places, g_water_falls: a fountain's or a splash's drops): waves 90 units long run out from
// below each place and die within four times its reach; g_fall.w their phase. A footprint wider than half a wave shows none.
float3 sea_falls(float3 at, float3 n, float width) {
    float3 rise = float3(0.0f, 0.0f, 0.0f);
    const float shown = saturate(2.0f - width / 30.0f);
    if (!(shown > 0.0f) || !(g_water_falls[0].w > 0.0f)) {
        return rise;
    }
    [loop] for (uint k = 0u; k < 8u && g_water_falls[k].w > 0.0f; ++k) {
        float3 d = at - g_water_falls[k].xyz;
        const float h = dot(d, n);
        d -= n * h;
        const float r = length(d), reach = g_water_falls[k].w;
        if (h < 40.0f && h > -(2.0f * reach + 200.0f) && r > 1.0f && r < 4.0f * reach) {
            const float left = 1.0f - r / (4.0f * reach);
            rise += d / r * (0.14f * shown * left * left * saturate(r / 40.0f) * cos(r * (6.2831853f / 90.0f) - g_fall.w));
        }
    }
    return rise;
}
float3 sea_rise(SeaWater w, float3 at, float3 n, float3 look, float width, float stretch, out float variance, out SeaMeta meta) {
    const float3 rise = sea_rise_waves(w, at, n, look, width, stretch, variance, meta);
    return rise + sea_falls(at, n, width);
}
// sea_rise where the water is known not to lie on its body's own plane (a ring, a ball, water no ring takes): no copy of the level read.
float3 sea_rise_off_plane(uint words, SeaWater w, float3 at, float3 n, float width) {
    const SeaHead f = sea_head(words);
    width = max(width * kSeaFootprint, 1e-3f);
    const float3 none = float3(0.0f, 0.0f, 0.0f);
    float4 ripple = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float3 side = none, front = none;
    uint kind = kSeaBowl;
    [branch] if (w.body != 0u) {
        const SeaBody b = g_items.Load<SeaBody>(w.body);
        const float3 d = at - b.origin;
        if (b.rippled > 0.0f) {
            ripple = ripples_shade_at(g_sea_ripples, g_items.Load<RippleView>(words + kSeaRipple),
                                      g_items.Load<RippleView>(words + kSeaRipple + 32u), float2(dot(d, b.side), dot(d, b.front)));
        }
        side = b.side;
        front = b.front;
        kind = b.kind;
        w.waves = b.waves;
        w.depth = kDeepDepth;
    }
    float variance;
    SeaMeta meta;
    float3 rise = sea_rise_round(f, w, at, n, none, width, 1.0f, ripple.w, variance, meta) + side * ripple.x + front * ripple.y;
    sea_banked(w, kind, at, rise, variance, meta);
    return rise;
}
float3 sea_rise(SeaWater w, float3 at, float3 n, float3 look, float width, float stretch, out float variance) {
    SeaMeta unread;
    return sea_rise(w, at, n, look, width, stretch, variance, unread);
}

// sea_rise at one place by three widths with no way to it, each with its own share of the ripples (`kept`): the three faces the
// look from under water is turned by (rt_transmit.hlsl water_under_faces). The sea's words, the body, the ripples and, on a
// level body, the bed and the waves' heights are read once; each rise is what sea_rise returns for its width.
void sea_rise_three(SeaWater w, float3 at, float3 n, float3 width, float3 kept, out float3 rises[3], out float3 variance) {
    const float3 none = float3(0.0f, 0.0f, 0.0f);
    rises[0] = none;
    rises[1] = none;
    rises[2] = none;
    variance = none;
    const uint words = sea_words();
    if (words == 0u) {
        [unroll] for (uint k = 0u; k < 3u; ++k) {
            rises[k] = sea_falls(at, n, width[k]);
        }
        return;
    }
    const SeaHead f = sea_head(words);
    float4 ripple = float4(0.0f, 0.0f, 0.0f, 0.0f);
    float depth = kDeepDepth, shore = kDeepDepth;
    float3 heights = none;
    bool level = false;
    const bool bodied = w.body != 0u;
    const SeaBody b = g_items.Load<SeaBody>(w.body);  // read only where `bodied`
    const float3 d = at - b.origin;
    const float2 here = float2(dot(d, b.side), dot(d, b.front));
    if (bodied) {
        if (b.rippled > 0.0f) {
            ripple = ripples_shade_at(g_sea_ripples, g_items.Load<RippleView>(words + kSeaRipple),
                                      g_items.Load<RippleView>(words + kSeaRipple + 32u), here);
        }
        level = sea_on_plane(b.kind, n, b.up);
        if (level) {
            depth = sea_bed(b, here, shore);
            heights = sea_heights(here, b.waves, depth, f.k_mean);
        } else {
            w.waves = b.waves;
            w.depth = kDeepDepth;
        }
    }
    [loop] for (uint k = 0u; k < 3u; ++k) {  // in a loop: one reading of the waves in the shader, not three
        const float across = max(width[k] * kSeaFootprint, 1e-3f);
        const float4 r = ripple * kept[k];
        float unseen;
        SeaMeta meta;
        float3 rise;
        [branch] if (level) {
            const SeaLevel l = sea_level_at(f, b, at, here, depth, heights, r.w, across);
            const float2 along = sea_level_rise(f, b, l, heights, r, float2(0.0f, 0.0f), across, 1.0f, shore, unseen, meta);
            rise = b.side * along.x + b.front * along.y;
        } else {
            rise = sea_rise_round(f, w, at, n, none, across, 1.0f, r.w, unseen, meta);
            if (bodied) {
                rise += b.side * r.x + b.front * r.y;
                meta.ripple_curv = r.z;
                sea_banked(w, b.kind, at, rise, unseen, meta);
            }
        }
        variance[k] = unseen;
        rises[k] = rise + sea_falls(at, n, width[k]);
    }
}

// sea_rise twice at one place on a body the rings take: by the pixel's own footprint (returned, with `look`, `stretch` and `variance`),
// and by one `wide` across with no way to it (`whole`), the body's shape without the waves too short to turn it. The two share all that
// the width does not change: the sea's words, the ripples, and on a level body the bed and the waves' heights. `meta` by the pixel's own.
float3 sea_rise_pair(SeaWater w, float3 at, float3 n, float3 look, float width, float stretch, float wide, out float3 whole, out float variance,
                     out SeaMeta meta) {
    float3 rises[2];
    rises[0] = float3(0.0f, 0.0f, 0.0f);
    rises[1] = rises[0];
    whole = rises[0];
    variance = 0.0f;
    meta = sea_meta(0.0f, 1.0f, kDeepDepth, 0.0f, 0.0f);
    const uint words = sea_words();
    if (words == 0u || w.body == 0u) {
        return rises[0];
    }
    const SeaBody b = g_items.Load<SeaBody>(w.body);
    const SeaHead f = sea_head(words);
    const bool level = sea_on_plane(b.kind, n, b.up);
    const float3 d = at - b.origin;
    const float2 here = float2(dot(d, b.side), dot(d, b.front));
    float4 ripple = float4(0.0f, 0.0f, 0.0f, 0.0f);
    if (b.rippled > 0.0f) {
        ripple = ripples_shade_at(g_sea_ripples, g_items.Load<RippleView>(words + kSeaRipple), g_items.Load<RippleView>(words + kSeaRipple + 32u), here);
    }
    float depth = kDeepDepth, shore = kDeepDepth;
    float3 heights = float3(0.0f, 0.0f, 0.0f);
    if (level) {
        depth = sea_bed(b, here, shore);
        heights = sea_heights(here, b.waves, depth, f.k_mean);
    }
    w.waves = b.waves;
    w.depth = kDeepDepth;
    [loop] for (uint k = 0u; k < 2u; ++k) {  // in a loop: one reading of the waves in the shader, not two
        const float across = max((k == 0u ? width : wide) * kSeaFootprint, 1e-3f);
        const float3 way = k == 0u ? look : float3(0.0f, 0.0f, 0.0f);
        const float long_ = k == 0u ? stretch : 1.0f;
        float unseen;
        SeaMeta seen;
        [branch] if (level) {
            const SeaLevel l = sea_level_at(f, b, at, here, depth, heights, ripple.w, across);
            const float2 rise = sea_level_rise(f, b, l, heights, ripple, float2(dot(way, b.side), dot(way, b.front)), across, long_, shore, unseen, seen);
            rises[k] = b.side * rise.x + b.front * rise.y;
        } else {
            rises[k] = sea_rise_round(f, w, at, n, way, across, long_, ripple.w, unseen, seen) + b.side * ripple.x + b.front * ripple.y;
            seen.ripple_curv = ripple.z;
            sea_banked(w, b.kind, at, rises[k], unseen, seen);
        }
        if (k == 0u) {
            variance = unseen;
            meta = seen;
        }
    }
    whole = rises[1];
    return rises[0];
}

// The slopes at one end of sea_curvature_level: two readings `across` the way they change in, where sea_slopes_seen's spline takes four. With the
// ends kCurveEnds of the reach apart the net on the bed has the spline's contrast and lies within a tenth of it, for half the readings.
static const float kCurveEnds = 1.16f, kCurveAcross = 0.36f;
float2 sea_slopes_across(SeaHead f, SeaPlace place, float3 heights, float2 across, float width) {
    const float2 way = across.x * place.by_x + across.y * place.by_z;
    float2 sum = float2(0.0f, 0.0f);
    [loop] for (uint c = 0u; c < kCascades; ++c) {
        if (!(heights[c] > 0.0f)) {
            continue;
        }
        const float tile = f.tile[c], fine = max(sea_lod(width, tile) - 0.5f, 0.0f);
        const float2 off = way * (kCurveAcross * tile / float(kFftSize) * exp2(fine));
        sum += heights[c] * (sea_slope(g_sea_slopes, g_wrap, tile, c, place.at + off, fine) + sea_slope(g_sea_slopes, g_wrap, tile, c, place.at - off, fine));
    }
    return sea_by_place(place, 0.5f * kWavesShown * sum);
}

// sea_curvature on a level body, its ways the body's own (side, front). What changes slowly over `reach` is read once, at its
// middle: the bed's depth, the gusts and the waves' heights by them, the shift, and how far the waves are held down. The slopes and the
// ripples, whose change is the curvature, are read at all four ends. The ends stand where that shift brought them from, as far apart as
// the water there was before it was drawn together (the area's change, the same along both ways).
float3 sea_curvature_level(SeaHead f, SeaBody b, float3 at, float reach) {
    const float3 d = at - b.origin;
    const float2 here = float2(dot(d, b.side), dot(d, b.front));
    const float width = max(reach, 1e-3f);  // half the reach a side, kSeaFootprint wide: as sea_rise sees it
    const float depth = sea_bed(b, here);
    const float3 heights = sea_heights(here, b.waves, depth, f.k_mean);
    const SeaPlace seen = sea_place(here);
    float4 shift = sea_shift(g_sea_shift, g_wrap, f.tile, heights, seen, width);
    const RippleView fine = g_items.Load<RippleView>(f.words + kSeaRipple), wake = g_items.Load<RippleView>(f.words + kSeaRipple + 32u);
    float ripple = 0.0f;
    if (b.rippled > 0.0f) {
        ripple = ripples_shade_at(g_sea_ripples, fine, wake, here).w;
    }
    const float bound = b.kind == kSeaBowl ? bowl_slope_bound(b.swell.x, b.swell.y, at.x, at.z, 0.0f) : 0.0f;
    float held = sea_held(f, b.up, at, shift, ripple, depth, bound);
    const float2 p = here - held * shift.xz;
    const SeaPlace place = sea_beside(seen, p - here);
    [branch] if (width < 16.0f) {
        shift = sea_shift(g_sea_shift, g_wrap, f.tile, heights, place, width);
        held = sea_held(f, b.up, at, shift, ripple, depth, bound);
    }
    const float drawn = clamp(1.0f + held * (shift.w - 1.0f), 0.4f, 2.5f);
    float2 fade = float2(0.0f, 0.0f);
    held *= b.kind == kSeaBowl ? bowl_rate(p, b.radius, kWavesRimFade, fade) : 1.0f;
    const float off = 0.5f * reach, from = kCurveEnds * off / sqrt(drawn);
    float2 ends[4];
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        const float2 way = (k & 1u) == 0u ? float2(1.0f, 0.0f) : float2(0.0f, 1.0f);
        const float turn = k < 2u ? 1.0f : -1.0f;
        ends[k] = sea_slopes_across(f, sea_beside(place, way * (turn * from)), heights, way.yx, width) / kCurveEnds;
        if (b.rippled > 0.0f) {
            ends[k] += ripples_shade_at(g_sea_ripples, fine, wake, here + way * (turn * off)).xy;
        }
    }
    const float2 a = ends[0] - ends[2], c = ends[1] - ends[3];
    return float3(a.x, 0.5f * (a.y + c.x), c.y) * (held / (drawn * reach));
}

// The waves' curvature on the surface, of the same sea, for the caustics under it: the rise's own change along two ways
// across it (t1, t2: (t1.H.t1, t1.H.t2, t2.H.t2)); its determinant and trace, all the caustics read, are the same
// whichever two. Waves that focus nothing are left out: those under the sun's disc at the bed (`disc`, units; or as wide as the pixel
// that sees the bed), and those whose
// light has long crossed and spread even by the bed. A wave bends its light together at depth x (1 - 1 / 1.333) x its curvature = 1; the
// ends stand half a wave apart where the sea's slopes on that wave just reach it (kCausticFold of depth x slope: pi x 0.25). By a quarter
// of it the waves let through had crossed three times over, and the lines were a field of hard-edged flakes.
static const float kCausticFold = 0.785f;
float3 sea_curvature(SeaWater w, float3 at, float3 n, float disc, float depth) {
    const uint words = sea_words();
    if (words == 0u) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float4 whole = asfloat(g_items.Load4(words + 32u + 8u * 16u));  // SeaField lost[8]: each set's whole variance
    const float waves = w.body != 0u ? asfloat(g_items.Load(w.body + 28u)) : w.waves;
    const float3 share = sea_share(waves, depth);  // each set by its own: a pool's ripples stand higher than its share of the sea
    const float thrown = kCausticFold * depth * sqrt(kSeaSteep * dot(share * share, whole.xyz));
    const float reach = max(max(disc, thrown), 1.0f);
    const float3 un = normalize(n);
    [branch] if (w.body != 0u) {
        const SeaBody b = g_items.Load<SeaBody>(w.body);
        if (sea_on_plane(b.kind, un, b.up)) {
            return sea_curvature_level(sea_head(words), b, at, reach);
        }
    }
    const float3 t1 = normalize(abs(un.y) < 0.9f ? cross(un, float3(0.0f, 1.0f, 0.0f)) : cross(un, float3(1.0f, 0.0f, 0.0f)));
    const float3 t2 = cross(un, t1);
    // The four ends in turn, one copy of the read: every pass that shades a hit holds this function (four copies were 20 to 60 KB each).
    float3 a = float3(0.0f, 0.0f, 0.0f), b = a;
    [loop] for (uint k = 0u; k < 4u; ++k) {
        const float turn = k < 2u ? 0.5f : -0.5f;
        const bool first = (k & 1u) == 0u;
        const float3 rise = sea_rise_off_plane(words, w, at + (first ? t1 : t2) * (turn * reach), un, 0.5f * reach);
        a += first ? 2.0f * turn * rise : float3(0.0f, 0.0f, 0.0f);
        b += first ? float3(0.0f, 0.0f, 0.0f) : 2.0f * turn * rise;
    }
    // Water no ring takes is drawn with what its shore leaves of its waves (rt_surface.hlsl water_normal), and lights its bed by those.
    const float kept = w.body != 0u ? 1.0f : sea_kept(waves, depth);
    return float3(dot(a, t1), 0.5f * (dot(a, t2) + dot(b, t1)), dot(b, t2)) * (kept / reach);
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

// The sun seen up through the waves, over a face's own light: the share of the slopes about `n` that bend `look` to it (Walter et al. 2007, the
// transmitted lobe), spread by the slopes the face hides (`hidden`, their variance) and by the sun's own disc. A wave turns a look by `ior` - 1 of
// its slope, so the disc is that much wider among slopes.
float under_sun_seen(float3 look, float3 n, float ior, float hidden) {
    const float3 h = normalize(g_sun.xyz - ior * look);
    const float nh = dot(n, h), up_h = -dot(g_sun.xyz, h), eye_h = -dot(look, h);
    if (!(nh > 0.0f && up_h > 0.0f && eye_h > 0.0f)) {
        return 0.0f;
    }
    const float disc = g_sun.w / (ior - 1.0f);
    const float spread = max(hidden, 0.0f) + 0.5f * disc * disc, slope = (1.0f - nh * nh) / (nh * nh);
    const float lobe = exp(-slope / spread) / (spread * nh * nh * nh * nh), across = ior * eye_h - up_h;
    return lobe * (1.0f - fresnel_dielectric(eye_h, ior, 1.0f)) * eye_h * up_h * ior * ior / (max(-dot(look, n), 0.05f) * across * across);
}

#endif
