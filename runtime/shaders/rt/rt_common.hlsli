// SPDX-License-Identifier: GPL-3.0-only
// What the passes of a frame's traced light share (rt_surface, rt_sun, rt_lights, rt_light, and the passes of the
// sky, reflections, the light volume and the reference): the frame's bindings by register, the mesh memory and how a
// pixel or a ray finds its triangle there, rays, and the surface images' encodings. A pass declares its own images
// (t9-t20 read, u0-u7 written); what it does not use the compiler leaves out of it.
#ifndef NEBULA_RT_COMMON_HLSLI
#define NEBULA_RT_COMMON_HLSLI
#include "rt_waves.hlsli"

#include "rt_bindings.hlsli"
#include "rt_frame.hlsli"
#include "rt_sample.hlsli"
#include "rt_sky.hlsli"

RaytracingAccelerationStructure g_scene : register(t0);
// Twenty uints an item (rt_walk.cpp rt_tables, kItemBytes; words 14-19 rt_frame.hlsli and rt_shade.hlsli read): its slot; its flags and light set; its mesh for a pixel that wants its
// triangle: the arena bound (8 up: none), its attributes' and indices' first bytes there, an index's bytes, its
// positions' first byte, its matrix's first row; for an alpha-tested material its first map among the textures (all
// ones: none) and the alpha from which it is there; its matrix stream's first byte from 1 (0: the one row places every
// vertex; else a uint a vertex names the matrix, six rows each from the item's first row); what a ray that meets it
// shows: its material's class, flags, roughness and metal, a byte each; its colour under full light, a byte a channel,
// and the share of its look a painted reflection carries; the first row its matrix had the frame before; two spare.
ByteAddressBuffer g_items : register(t1);
ByteAddressBuffer g_sets : register(t2);   // 16 bytes a set: its lamp's place and radius (0: none)
ByteAddressBuffer g_drops : register(t3);  // the emitters (48 bytes each, from g_glow.x) and the reservoirs' remap (g_kept.x)
ByteAddressBuffer g_tiles : register(t4);  // the emitters' tiles (two uints a tile: first entry, how many) and entries
Texture2D<float> g_depth_map : register(t5);
Texture2D<uint2> g_item_map : register(t6);  // the pixel's item, from 1, and its triangle
// The mesh memory: the arenas the frame's meshes lie in, and the frame's rows (six a matrix: three of its place, three
// of its normal).
ByteAddressBuffer g_arena0 : register(t21);
ByteAddressBuffer g_arena1 : register(t22);
ByteAddressBuffer g_arena2 : register(t23);
ByteAddressBuffer g_arena3 : register(t24);
ByteAddressBuffer g_arena4 : register(t25);
ByteAddressBuffer g_arena5 : register(t26);
ByteAddressBuffer g_arena6 : register(t27);
ByteAddressBuffer g_arena7 : register(t28);
ByteAddressBuffer g_rows : register(t29);
// An item's mesh slot (item word 2): 0 to 7 the arenas, 8 the rows buffer (code-drawn water's meshes are made in the
// matrix ring, rt_walk.cpp rt_scene), kMeshNone and over no mesh.
static const uint kMeshNone = 9u;
// Every texture of the renderer's, by the numbers the draws' programs use, and one sampler (linear, repeating).
Texture2D<float4> g_textures[] : register(t0, space1);
SamplerState g_wrap : register(s0);
#include "rt_counters.hlsli"
// The sun's occluder bins after the counters (rt_backend.h kOccluderBins; g_more.z bit 15, rt_dev sun_occluders): a sun
// ray's blocker by its item's index, the second layer's water first, then every other surface. The last six bins of
// each run: kOccluderLayerTwo a second layer pixel the pass takes, kOccluderNoSurface one of them it leaves at 1 (no
// surface in the guide, or no traced sun), kOccluderReached the ray reached the sun (blended things on it letting 5% or more through),
// kOccluderTurned the surface turned from the sun (no ray), kOccluderBlended no solid blocker but the blended things on
// the ray let through under 5%, kOccluderPast an item past the bins.
static const uint kOccluderFirst = 64u, kOccluderBins = 4096u;
static const uint kOccluderLayerTwo = kOccluderBins - 6u, kOccluderNoSurface = kOccluderBins - 5u;
static const uint kOccluderReached = kOccluderBins - 4u, kOccluderTurned = kOccluderBins - 3u;
static const uint kOccluderBlended = kOccluderBins - 2u, kOccluderPast = kOccluderBins - 1u;
// rt_dev sun_occluders 2 (g_more.z bit 17): the second layer's pixels binned by their own item instead.
void rt_count_layer_item(bool water, uint item) {
    if ((g_more.z & 131072u) != 0u) {
        InterlockedAdd(g_counters[kOccluderFirst + (water ? 0u : kOccluderBins) + min(item, kOccluderPast)], 1u);
    }
}
void rt_count_occluder(bool water, uint bin) {
    if ((g_more.z & 32768u) != 0u) {
        InterlockedAdd(g_counters[kOccluderFirst + (water ? 0u : kOccluderBins) + min(bin, kOccluderPast)], 1u);
    }
}

static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);
// sRGB's decode (the pictures the programs read are linear). Unclamped above 1, as traced_lin.
float3 rt_lin(float3 c) {
    c = max(c, 0.0f);
    return lerp(pow((c + 0.055f) / 1.055f, 2.4f), c / 12.92f, step(c, 0.04045f));
}

// What multiplies the vertex's colour on a hit record's base: the cooker read the material with the vertex's colour mid
// grey (hit_record.rs raster_colour) and undoes only the colour map's grey (`read`: twice where a stage samples a
// colour map, once where none does), so the vertex's grey is undone here, map or none. Both the hit (rt_hit_read) and
// the surface (rt_surface.hlsl S.base).
static const float kVertexGrey = 2.0f;

// sRGB's encode, unclamped above 1 (rt_lin's inverse).
float3 rt_enc(float3 c) {
    c = max(c, 0.0f);
    return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

// A de-baking gain word (RTGN, debake.rs encode): a signed log2 byte a channel, red low, kRtGainSteps an octave;
// a gain of linear light. 0: 1.
static const float kRtGainSteps = 63.0f;  // debake.rs GAIN_STEPS
float3 rt_gain(uint word) {
    const int3 steps = int3(word << 24u, word << 16u, word << 8u) >> 24;
    return exp2(float3(steps) / kRtGainSteps);
}

// An encoded colour with the light painted into it taken out: its linear light by the gain, held under 1 by its
// largest channel (its hue kept), encoded again.
float3 rt_gained(float3 c, float3 gain) {
    const float3 l = rt_lin(c) * gain;
    return rt_enc(l / max(max(max(l.r, l.g), l.b), 1.0f));
}

// A ray cone's width (Akenine-Moller et al., ray cones): where the ray starts, the eye's own cone (a pixel's angle,
// |g_ray.x|, times the start's distance from the eye: what a pixel covers there), then `spread` a unit of the way.
float rt_cone_width(float3 origin, float far_, float spread) {
    return max(length(origin) * abs(g_ray.x) + far_ * spread, 1e-4f);
}

float rt_unit(uint seed) {
    return float(seed & 0xFFFFFFu) / 16777216.0f;
}

// The pixel lies in the scene's viewport.
bool in_viewport(float2 centre) {
    return centre.x >= g_viewport.x && centre.y >= g_viewport.y && centre.x < g_viewport.x + g_viewport.z &&
           centre.y < g_viewport.y + g_viewport.w;
}

// The eye-space place of a pixel of the depth map, or z = 0 where there is none.
float3 place_at(int2 pixel) {
    const float depth = g_depth_map.Load(int3(pixel, 0));
    if (rt_far(g_depth, depth)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    return rt_eye_ray(g_ray, float2(pixel) + 0.5f) * -rt_eye_z(g_depth, depth);
}

uint3 arena_words(uint arena, uint at) {
    switch (arena) {
    case 0u: return g_arena0.Load3(at);
    case 1u: return g_arena1.Load3(at);
    case 2u: return g_arena2.Load3(at);
    case 3u: return g_arena3.Load3(at);
    case 4u: return g_arena4.Load3(at);
    case 5u: return g_arena5.Load3(at);
    case 6u: return g_arena6.Load3(at);
    case 7u: return g_arena7.Load3(at);
    default: return g_rows.Load3(at);
    }
}

uint arena_word(uint arena, uint at) {
    switch (arena) {
    case 0u: return g_arena0.Load(at);
    case 1u: return g_arena1.Load(at);
    case 2u: return g_arena2.Load(at);
    case 3u: return g_arena3.Load(at);
    case 4u: return g_arena4.Load(at);
    case 5u: return g_arena5.Load(at);
    case 6u: return g_arena6.Load(at);
    case 7u: return g_arena7.Load(at);
    default: return g_rows.Load(at);
    }
}

uint mesh_at(uint n) {
    return n < 4u ? g_mesh_at[0][n] : n < 8u ? g_mesh_at[1][n - 4u] : g_mesh_at[2][n - 8u];
}

// The first byte of the six rows that place vertex `vertex` of a mesh: the item's row, or the matrix the vertex names
// in the mesh's matrix stream (`stream`: its first byte from 1, 0 when one row places the mesh).
uint vertex_rows(uint arena, uint base, uint first_row, uint stream, uint vertex) {
    const uint row = mesh_at(8u) + first_row * 16u;
    return stream == 0u ? row : row + arena_word(arena, base + (stream - 1u) + vertex * 4u) * 96u;
}

// Corner `n`'s vertex of a triangle list with 16-bit indices starting at byte `at` (a load starts on a 4-byte word).
uint index16(uint arena, uint at, uint n) {
    const uint byte_ = at + n * 2u;
    const uint word = arena_words(arena, byte_ & ~3u).x;
    return (byte_ & 2u) != 0u ? word >> 16u : word & 0xFFFFu;
}

// The three vertices of triangle `triangle_` of the item whose words `first`, `second` are.
uint3 triangle_corners(uint4 first, uint4 second, uint triangle_) {
    const uint arena = first.z;
    const uint indices = mesh_at(arena) + second.x;
    if (second.y == 2u) {
        return uint3(index16(arena, indices, triangle_ * 3u), index16(arena, indices, triangle_ * 3u + 1u), index16(arena, indices, triangle_ * 3u + 2u));
    }
    return arena_words(arena, indices + triangle_ * 12u);
}

// A direction within `spread` (a tangent) of `toward`, by two numbers in 0-1.
float3 within(float3 toward, float spread, float2 noise) {
    const float turn = 6.2831853f * noise.x;
    const float out_ = sqrt(noise.y) * spread;
    const float3 side = normalize(abs(toward.y) < 0.9f ? cross(toward, float3(0.0f, 1.0f, 0.0f)) : cross(toward, float3(1.0f, 0.0f, 0.0f)));
    const float3 up = cross(side, toward);
    return normalize(toward + (side * cos(turn) + up * sin(turn)) * out_);
}

// The alpha of item `item`'s first map where a ray meets its triangle `triangle_` at `where_` (1: no map to read).
float alpha_there(uint item, uint triangle_, float2 where_) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = g_items.Load4(at), second = g_items.Load4(at + 16u);
    const uint map = g_items.Load(at + 32u);
    if (first.z >= kMeshNone || map == 0xFFFFFFFFu) {
        return 1.0f;
    }
    const uint base = mesh_at(first.z);
    const uint3 corner = triangle_corners(first, second, triangle_);
    const float2 c0 = asfloat(arena_words(first.z, base + first.w + corner.x * 24u + 12u).yz);
    const float2 c1 = asfloat(arena_words(first.z, base + first.w + corner.y * 24u + 12u).yz);
    const float2 c2 = asfloat(arena_words(first.z, base + first.w + corner.z * 24u + 12u).yz);
    const float2 coordinate = c0 * (1.0f - where_.x - where_.y) + c1 * where_.x + c2 * where_.y;
    return g_textures[NonUniformResourceIndex(map)].SampleLevel(g_wrap, coordinate, 0.0f).a;
}

// Whether the clip areas show a clipped map part's point `at` (the eye's space): the game draws the
// part whole and paints it over where its volumes say (FallOutFieldDraw), so what shows is its points inside some
// volume (g_clip.z 1) or outside every one (2). The volumes' unit shapes: nebula_frame_list.h NEBULA_CLIP_*.
bool clip_shows(float3 at) {
    const float4 p = float4(at, 1.0f);
    bool inside = false;
    for (uint v = 0u; v < g_clip.y && !inside; ++v) {
        const uint base = g_at.x + g_clip.x + v * 64u;
        const float3 u = float3(dot(asfloat(g_items.Load4(base)), p), dot(asfloat(g_items.Load4(base + 16u)), p),
                                dot(asfloat(g_items.Load4(base + 32u)), p));
        const uint shape = g_items.Load(base + 48u);
        if (shape == 0u) {
            inside = dot(u, u) < 1.0f;
        } else if (shape == 1u) {
            inside = all(abs(u) <= 1.0f);
        } else if (shape == 2u) {
            inside = abs(u.x) <= 1.0f && abs(u.z) <= 1.0f && u.y >= 0.0f && u.y <= 2.0f;
        } else {
            const float rate = shape == 3u ? u.y : 1.0f - u.y;
            inside = u.y >= 0.0f && u.y <= 1.0f && u.x * u.x + u.z * u.z < rate * rate;
        }
    }
    return g_clip.z == 2u ? !inside : inside;
}

// Whether an alpha-tested surface is there where a ray meets it: item `item`'s triangle `triangle_`, at `where_`
// among its corners (the second and third's weights), `at_eye` the place met. Its first map's alpha at the vertices'
// first coordinates, against the material's threshold: what the cutout of a leaf, a fence or a flower is drawn by.
// Where the item gives no mesh or no map (a skinned or frame-made mesh), it is not there: a sheet whose holes the
// pass cannot read casts no shadow rather than a solid one (counted). A clipped map part (kItemClipped) is there
// where its clip areas show it (and its map, if it has one and its program alpha-tests, says so).
bool cutout_there(uint item, uint triangle_, float2 where_, float3 at_eye) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = g_items.Load4(at), second = g_items.Load4(at + 16u);
    const uint2 map = g_items.Load2(at + 32u);
    const uint arena = first.z;
    const bool clipped = (first.y & kItemClipped) != 0u;
    if (clipped && !clip_shows(at_eye)) {
        return false;
    }
    if (clipped && (first.y & kItemAlphaTested) == 0u) {
        return true;  // its program discards nothing: its map's alpha is no test of it
    }
    if (arena >= kMeshNone || map.x == 0xFFFFFFFFu) {
        if (clipped) {
            return true;
        }
        rt_count(22u);
        return false;
    }
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    // A vertex's colour word and first coordinate: the 12 bytes from its 12th.
    const float2 c0 = asfloat(arena_words(arena, base + first.w + corner.x * 24u + 12u).yz);
    const float2 c1 = asfloat(arena_words(arena, base + first.w + corner.y * 24u + 12u).yz);
    const float2 c2 = asfloat(arena_words(arena, base + first.w + corner.z * 24u + 12u).yz);
    const float2 coordinate = c0 * (1.0f - where_.x - where_.y) + c1 * where_.x + c2 * where_.y;
    rt_count(21u);
    return g_textures[NonUniformResourceIndex(map.x)].SampleLevel(g_wrap, coordinate, 0.0f).a >= asfloat(map.y);
}

// A character's own body near the ray's start (set by the caller for one ray, then cleared): a skinned body is traced
// in one pose and form while the draw shows it in its own (the curved or the plain mesh, a pass's pose), a few units
// apart, so a ray leaving the drawn skin starts inside the traced one and meets it at once (Mario read as in shadow
// whole, his cap's top too). Hits on that slot nearer than g_ray_own_reach are passed over; past it the body shadows
// itself (an arm over the chest).
static uint g_ray_own_slot = 0xFFFFFFFFu;
static float g_ray_own_reach = 0.0f;
static const float kCharacterSkin = 12.0f;
// The one walk of every ray that wants what it meets (occluder_at_but here, rt_closest in rt_shade.hlsli): the item,
// triangle, the weights of its second and third corners and the distance of the hit it keeps; false where none.
bool nearest_on_ray(float3 origin, float3 direction, float reach, uint mask, bool any, uint own, out uint item, out uint triangle_,
                    out float2 where_, out float far_) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    const bool own_whole = (own != 0xFFFFFFFFu && (own & kOwnWhole) != 0u) || g_ray_own_slot != 0xFFFFFFFFu;
    const uint own_id = own & ~kOwnWhole;
    const uint flags = (own_whole ? RAY_FLAG_FORCE_NON_OPAQUE
                        : (mask & kMaskCutout) != 0u || own != 0xFFFFFFFFu ? RAY_FLAG_NONE : RAY_FLAG_FORCE_OPAQUE) |
                       (any ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH : RAY_FLAG_NONE);
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(g_scene, flags, mask, ray);
    while (query.Proceed()) {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) {
            continue;
        }
        const uint id = query.CandidateInstanceID();
        const uint kind = rt_hit_kind(id);
        if (own != 0xFFFFFFFFu && rt_hit_item(id) == own_id && ((own & kOwnWhole) != 0u || (kind & kKindCard) != 0u)) {
            continue;  // the billboard's own sun card; its own clump
        }
        if (g_ray_own_slot != 0xFFFFFFFFu && query.CandidateTriangleRayT() < g_ray_own_reach &&
            g_items.Load(g_at.x + rt_hit_item(id) * kItemBytes) == g_ray_own_slot) {
            continue;  // a character's own body at the ray's start
        }
        if ((kind & kKindCutout) == 0u ||
            cutout_there(rt_hit_item(id), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                         ray.Origin + ray.Direction * query.CandidateTriangleRayT())) {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    item = 0u;
    triangle_ = 0u;
    where_ = float2(0.0f, 0.0f);
    far_ = reach;
    if (query.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        return false;
    }
    item = rt_hit_item(query.CommittedInstanceID());
    triangle_ = query.CommittedPrimitiveIndex();
    where_ = query.CommittedTriangleBarycentrics();
    far_ = query.CommittedRayT();
    return true;
}

// How far along the ray something of `mask` stands, or -1 where nothing does; `met`: the item of what does (the
// nearest, unless `any` takes the first the walk meets). With kMaskCutout in the mask, alpha-tested surfaces stand
// there where their map says they are.
// `own`: the item whose sun card (kKindCard) the ray passes over, the billboard it starts from (0xFFFFFFFF none);
// with kOwnWhole every triangle of that item, opaque ones too (a clump of leaves, a crown, a cloud).
float occluder_at_but(float3 origin, float3 direction, float reach, uint mask, bool any, uint own, out uint met) {
    uint triangle_;
    float2 where_;
    float far_;
    const bool hit = nearest_on_ray(origin, direction, reach, mask, any, own, met, triangle_, where_, far_);
    rt_count(17u);
    return hit ? far_ : -1.0f;
}

float occluder_at(float3 origin, float3 direction, float reach, uint mask, bool any, out uint met) {
    return occluder_at_but(origin, direction, reach, mask, any, 0xFFFFFFFFu, met);
}

// Water's clear way: green's 1/e way in units, the stage's (rt_stages.tsv water clear, g_look.w; default 1770:
// pure water's 0.0565 per metre at 550 nm with a unit a centimetre, Mario 160 units tall).
float rt_water_clear() {
    return g_look.w > 0.0f ? g_look.w : 1770.0f;
}
static const float kWaterLayer = 2.0f;  // water hits this near one another are one sheet of it drawn twice
// Pure water's absorption against green's (Pope and Fry 1997: 0.340, 0.0565, 0.0092 per metre at 650, 550, 450 nm):
// the way is in units of the stage's water clear, green's 1/e way.
static const float3 kWaterAbsorb = float3(0.340f, 0.0565f, 0.0092f) / 0.0565f;
// Water's colour, every body of it alike: kWaterHue of its hue (what its way absorbs, the view from under it) with
// its brightness whole: water reads as water, a slight blue, never the game's full cyan (program.hlsli
// traced_water_tint, traced_water_hue, water_camera.hlsl alike).
static const float kWaterHue = 0.5f;
float3 rt_water_hue(float3 c) {
    const float l = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    return lerp(float3(l, l, l), c, kWaterHue);
}
// What `way` units under water let through.
float3 rt_water_absorb(float way) {
    return rt_water_hue(exp(-way / rt_water_clear() * kWaterAbsorb));
}
// What the water itself scatters back over `way` units of it (what it takes from the light that passes is what it sends
// back in its own colour), as a share of its own colour: 1 - luminance(T); 1 where it has no bed (way infinite).
float rt_water_cover(float way) {
    return 1.0f - dot(rt_water_absorb(way), float3(0.2126f, 0.7152f, 0.0722f));
}
// The colour every body of water scatters back where it is deep (its scattering colour, as HDRP's water and Unreal's
// single layer water take one with an absorption distance), one for all of them so no two waters meet at a seam: the
// game's own water colour (OceanRing's cWaterColor, 0x76D7FF) in linear light at kWaterHue of its hue, at luminance
// 0.3. program.hlsli kWaterBody is the same (the camera under water).
static const float3 kWaterBody = float3(0.1955f, 0.3208f, 0.4014f);
// The light a body of water scatters at the place `at` of its surface, in light units: the lighting sky and the sun by
// its visibility there `v`, with no facing (water scatters what enters it the same every way: by the surface's n.l a
// ball of water showed its facets), over `way` units of it.
float3 rt_water_scattered(float way, float3 v) {
    return rt_water_cover(way) * kWaterBody * (g_sky_light.rgb + g_sun_light.rgb * v);
}

// What a clear thing lets through at its own thickness ("everything clear"),
// linear: lerp(white, its art's colour, k), k by its class as its own numbers say (item word 15's index, word
// 11's roughness): crystal (index 1.7 and over) 0.12; ice (1.30 to 1.32) 0.15, an ice being (rougher, 0.07 and over)
// 0.35; other glass 0.1 and never under 0.85 luminance. `at`: the item's first byte in g_items.
// A clear thing's index (item word 15 bits 12-19, (ior - 1) x 100; 0: glass's 1.5).
float rt_clear_ior(uint at) {
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    return ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : 1.5f;
}
// Falling water (hit_record.rs CLEAR_FALL): a clear sheet at water's own index and roughness, 1.33 and 0.03 (item
// word 15's index bits 33, word 11's roughness byte 8, as code-drawn water's); a bubble's film is 0.02.
bool rt_clear_fall(uint at) {
    return (g_items.Load(at + 60u) >> 12u & 255u) == 33u && (g_items.Load(at + 44u) >> 16u & 255u) == 8u;
}
float3 rt_clear_through(uint at) {
    const uint colour = g_items.Load(at + 48u);
    const float3 art = max(rt_lin(float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f),
                           0.002f);
    const float ior = rt_clear_ior(at);
    const float roughness = float(g_items.Load(at + 44u) >> 16u & 255u) / 255.0f;
    const bool ice = ior >= 1.295f && ior <= 1.325f;
    const float k = ior >= 1.7f ? 0.12f : ice ? (roughness >= 0.07f ? 0.35f : 0.15f) : 0.1f;
    float3 through = lerp(float3(1.0f, 1.0f, 1.0f), art, k);
    if (!ice && ior < 1.7f) {
        // Clear glass keeps at least 0.85 of white's luminance: what it takes, scaled down to that.
        const float lum = dot(through, float3(0.2126f, 0.7152f, 0.0722f));
        through = lum < 0.85f ? 1.0f - (1.0f - through) * (0.15f / max(1.0f - lum, 1e-4f)) : through;
    }
    return through;
}
// What one face of a clear thing passes: half its body (the square root of its through-colour) and 1 - F head on by
// its own index (Schlick's F0 = ((n - 1) / (n + 1))^2: glass 0.96, crystal 1.8 0.918, a bubble 1.33 0.98).
float3 rt_clear_face(uint at) {
    const float n = rt_clear_ior(at);
    const float r = (n - 1.0f) / (n + 1.0f);
    return sqrt(rt_clear_through(at)) * (1.0f - r * r);
}

// What the blended things on a ray let through, rgb; `first`: how far along the first of them stands (-1:
// none). Every candidate is weighed and none committed (the product does not care for order), at most four: glass and
// crystal their colour's square root (the absorption exp(-sigma t) with kGlassTint 0.5: the thickness cancels) by
// 1 - F at normal incidence (by its index: rt_clear_face); water 0.9 once a ray (a body of water is drawn as several sheets at one
// place: the surface, its back face, a cup; the others weigh nothing and do not count to the four); a translucent
// thing (a cloud, a ghost, jelly, steam, a fall) none under 0.4 alpha at the hit and half from 0.6;
// what glows, what is painted and the rest nothing. A draw that only
// adds light to the frame (item word 1 kItemAdds: a drawn light cone, a beam) takes nothing from the ray.
// The sun's light on a bed under water, focused and spread by the waves overhead (analytic refractive caustics): the
// sun's ray from the bed crosses the surface `depth` units up at item `item`'s triangle `triangle_`; the map from
// the surface to the bed along the refracted ray moves a point by depth (1 - 1/1.333) times the surface's slope, so
// its Jacobian is I + c H (H the waves' curvature there, rt_waves.hlsli sea_curvature, in the water mesh's space) and
// the light on the bed is 1 / |det(I + c H)|: bright lines where the waves focus it, darker between, its mean 1.
// It fades in over the first 40 units (no lines on a wet shore) and out with the water's clear way (deep beds take
// the light even). Waves shorter than the sun's disc at that depth focus nothing that shows (the footprint).
static const float kCausticMost = 4.0f;
float caustic_there(uint item, uint triangle_, float2 where_, float depth) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = g_items.Load4(at), second = g_items.Load4(at + 16u);
    if (first.z >= kMeshNone || !(depth > 0.0f)) {
        return 1.0f;
    }
    const float fade = exp(-depth / rt_water_clear()) * smoothstep(0.0f, 40.0f, depth);
    if (!(fade > 1e-3f)) {
        return 1.0f;
    }
    const uint stream = g_items.Load(at + 40u);
    const uint arena = first.z;
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    float3 q[3];
    float4 r0 = float4(0.0f, 0.0f, 0.0f, 0.0f), r1 = r0, r2 = r0;
    for (uint c = 0u; c < 3u; ++c) {
        const uint row = vertex_rows(arena, base, second.w, stream, corner[c]);
        r0 = asfloat(g_rows.Load4(row));
        r1 = asfloat(g_rows.Load4(row + 16u));
        r2 = asfloat(g_rows.Load4(row + 32u));
        q[c] = asfloat(arena_words(arena, base + second.z + corner[c] * 12u));
    }
    const float3 at_mesh = q[0] * (1.0f - where_.x - where_.y) + q[1] * where_.x + q[2] * where_.y;
    const float3 n_mesh = cross(q[1] - q[0], q[2] - q[0]);
    const float scale = (length(float3(r0.x, r1.x, r2.x)) + length(float3(r0.y, r1.y, r2.y)) + length(float3(r0.z, r1.z, r2.z))) / 3.0f;
    if (!(scale > 1e-9f) || !(dot(n_mesh, n_mesh) > 1e-18f)) {
        return 1.0f;
    }
    const float deep = depth / scale;  // in the mesh's units
    const float3 h = sea_curvature(at_mesh, normalize(n_mesh), max(2.0f * g_sun.w * deep, 1.0f));
    const float c = deep * (1.0f - 1.0f / 1.333f);
    const float det = (1.0f + c * h.x) * (1.0f + c * h.z) - c * c * h.y * h.y;
    const float focus = min(1.0f / max(abs(det), 1.0f / kCausticMost), kCausticMost);
    return lerp(1.0f, focus, fade);
}

// Aerated water: a waterfall's sheet, foam, spray (NEBULA_HIT class 10; and falling water the old cook made clear glass
// at index 1.33 and roughness 8: rt_clear_fall). Never a metre of sea: a veil kFoamVeil units through, lit as a diffuse
// surface by the same sun, lamps and bounce as the rocks beside it; its pixels are reactive for the upscalers.
static const uint kClassWaterFoam = 10u;
static const float kFoamVeil = 18.0f;  // units at normal incidence (10 to 25: a fall's clear gaps)
static const float kFoamReactive = 0.85f;

static const uint kItemAdds = 1u << 27u;  // rt_walk.cpp rt_tables: blend add, destination factor one, not a clear class
// `on_water`: the ray leaves from a water surface (the second layer's water): the point is on the water, never under
// it, so a layer the ray meets (the next crest of its own waves, the sheet it is drawn twice as) is a face crossed
// and no way under water.
float3 let_through_from(float3 origin, float3 direction, float reach, bool on_water, out float first) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    float3 tint = float3(1.0f, 1.0f, 1.0f);
    uint weighed = 0u;
    bool watered = false;
    first = -1.0f;
    // The way the ray runs inside water: its water layers' count (hits within kWaterLayer of a layer met
    // are that layer) and the nearest and farthest.
    uint waters = 0u;
    float water_near = 3.0e38f, water_far = 0.0f;
    while (query.Proceed()) {
        const uint item = rt_hit_item(query.CandidateInstanceID());
        const uint at = g_at.x + item * kItemBytes;
        if ((g_items.Load(at + 4u) & kItemAdds) != 0u) {
            continue;
        }
        const uint class_ = g_items.Load(at + 44u) & 255u;
        float3 passes = float3(1.0f, 1.0f, 1.0f);
        bool counts = true;
        if (class_ == kClassGlass) {
            // The body's transmittance (its class's through-colour), half a body a face, and 1 - F a face
            // by its index.
            passes = rt_clear_face(at);
        } else if (class_ == kClassWater) {
            const float t_water = query.CandidateTriangleRayT();
            if (waters == 0u || (abs(t_water - water_near) > kWaterLayer && abs(t_water - water_far) > kWaterLayer)) {
                ++waters;
                water_near = min(water_near, t_water);
                water_far = max(water_far, t_water);
            }
            counts = !watered;
            passes = !counts ? float3(1.0f, 1.0f, 1.0f)
                             : 0.98f * (rt_part(kPartTransmit) >= 3u  // 1 - F head on
                                           ? caustic_there(item, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                                                           on_water ? 0.0f : query.CandidateTriangleRayT())
                                           : 1.0f).xxx;
            watered = true;
        } else if (class_ == kClassWaterFoam) {
            // A fall's veil: its water and the half its droplets scatter away.
            passes = 0.5f * rt_water_absorb(kFoamVeil);
        } else if (class_ == kClassTranslucent) {
            passes = (1.0f - 0.5f * smoothstep(0.4f, 0.6f, alpha_there(item, query.CandidatePrimitiveIndex(),
                                                                       query.CandidateTriangleBarycentrics()))).xxx;
        } else {
            continue;
        }
        tint *= passes;
        const float t = query.CandidateTriangleRayT();
        first = first < 0.0f ? t : min(first, t);
        if (counts && ++weighed == 4u) {
            query.Abort();
        }
    }
    // One layer: the point is under that water, the way is to it; two or more: the ray crosses a body of water.
    if (waters != 0u && !on_water) {
        const float way = waters == 1u ? water_near : water_far - water_near;
        tint *= rt_water_absorb(way);
    }
    return tint;
}
float3 let_through(float3 origin, float3 direction, float reach, out float first) {
    return let_through_from(origin, direction, reach, false, first);
}

// Whether anything of `mask` stands on the ray (occluder_at).
bool blocked(float3 origin, float3 direction, float reach, uint mask, bool any, out uint met) {
    return occluder_at(origin, direction, reach, mask, any, met) >= 0.0f;
}

// Whether anything of `mask` but the items of slot `own` stands on the ray before `reach`. With `body` (a light's
// shadow), of that slot the items that glow this frame (item word 14 bit 25) are passed over, and its other items only
// inside the light's own sphere (`sphere`: its centre and radius, the emitter's place): a light is one a model, made of
// its glowing parts (rt_walk.cpp rt_emitter), whose sphere is the source itself (a skinned glowing body's light at the
// middle of its joints, a glowing shell about a plain core); beyond it the model's other parts (the rock about a lava
// sea) shadow it. Without `body`, every item of the slot (a clump's sun ray). The walk ends at the first such hit:
// every candidate is offered (forced non-opaque); a cutout's only where its texture is there (a
// railing's holes let the lamp through).
// `plain`: blocked's walk instead, the same answer as blocked(origin, direction, reach, mask, true, met) (`own`, `body`
// and `sphere` unread): forced opaque unless the mask holds cutouts, the first hit ends it, a cutout's only where its
// texture is there. One walk for both, so a caller that picks between them by its `own` traces one ray query, not two.
bool shadow_walk(float3 origin, float3 direction, float reach, uint mask, uint own, bool body, float4 sphere, bool plain) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    const uint flags = plain ? ((mask & kMaskCutout) != 0u ? RAY_FLAG_NONE : RAY_FLAG_FORCE_OPAQUE) |
                                   RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH
                             : RAY_FLAG_FORCE_NON_OPAQUE;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(g_scene, flags, mask, ray);
    while (query.Proceed()) {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) {
            continue;
        }
        const uint id = query.CandidateInstanceID();
        bool passed = false;
        const uint at = g_at.x + rt_hit_item(id) * kItemBytes;
        if (!plain && g_items.Load(at) == own) {
            passed = !body || (g_items.Load(at + 56u) >> 25u & 1u) != 0u;
            if (!passed) {  // a plain part of the light's model: inside the light's sphere it is the source
                const float3 from_light = ray.Origin + ray.Direction * query.CandidateTriangleRayT() - sphere.xyz;
                passed = dot(from_light, from_light) < sphere.w * sphere.w;
            }
        }
        if (!passed && ((rt_hit_kind(id) & kKindCutout) == 0u ||
                        cutout_there(rt_hit_item(id), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                                     ray.Origin + ray.Direction * query.CandidateTriangleRayT()))) {
            query.CommitNonOpaqueTriangleHit();
            query.Abort();
        }
    }
    rt_count(17u);
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}
bool blocked_but(float3 origin, float3 direction, float reach, uint mask, uint own, bool body, float4 sphere) {
    return shadow_walk(origin, direction, reach, mask, own, body, sphere, false);
}

// What an emitter adds at a surface unshadowed, as a share of the surface's own colour: its intensity over the
// distance squared and its own size squared, by the surface's facing max(n.l, 0) (no wrap),
// ending at its reach without a step. Nothing on the thing it belongs to (`self`: the receiver's slot where it
// is a light's body, 0xFFFFFFFF none: a light of no body, slot NEBULA_NONE32, is no receiver's own) nor past its reach.
// `place`: the light's centre and radius, for its own-body sphere (shadow_walk), its shadow ray's spread
// (rt_toward_light) and a highlight's widening, a disc's too.
float3 emitter_light(uint emitter, float3 at, float3 facing, uint self, out float4 place, out uint slot) {
    place = asfloat(g_drops.Load4(emitter));
    const float4 colour = asfloat(g_drops.Load4(emitter + 16u));
    slot = g_drops.Load(emitter + 32u);
    // A disc (a glowing mesh's kind 1, its word 40 bits 0-2 = 5): lit from its point nearest the surface (Karis 2013,
    // area lights' representative point), by its own cosine there, one-sided unless bit 3. The centre stays `place`:
    // a sphere or a spread about the nearest point would leave up to half the disc out and take its far side as a
    // blocker.
    float3 lit_from = place.xyz;
    float disc_cosine = 1.0f;
    const uint shape = g_drops.Load(emitter + 40u);
    if (g_drops.Load(emitter + 36u) == 1u && (shape & 7u) == 5u) {
        float3 n = float3(float2(shape >> 4u & 0x3FFFu, shape >> 18u) * (2.0f / 16383.0f) - 1.0f, 0.0f);
        n.z = 1.0f - abs(n.x) - abs(n.y);
        const float fold = saturate(-n.z);
        n.xy += float2(n.x >= 0.0f ? -fold : fold, n.y >= 0.0f ? -fold : fold);
        n = normalize(n);
        const float3 off = at - place.xyz;
        float3 across = off - dot(off, n) * n;
        const float wide = length(across);
        across *= wide > place.w ? place.w / wide : 1.0f;
        lit_from += across;
        const float3 back = at - lit_from;
        const float c = dot(back, n) * rsqrt(max(dot(back, back), 1e-4f));
        disc_cosine = (shape & 8u) != 0u ? abs(c) : max(c, 0.0f);
    }
    const float3 to = lit_from - at;
    const float far2 = dot(to, to);
    // Within its reach only (a reach of 0 lights nothing, so the window's division never sees 0).
    if ((self != 0xFFFFFFFFu && slot == self) || !(far2 < colour.w * colour.w)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float facing_it = max(dot(facing, to) * rsqrt(max(far2, 1e-4f)), 0.0f);
    const float fade = 1.0f - far2 / (colour.w * colour.w);
    // r^2 / (d^2 + r^2): finite where a light of no size stands on the point itself (0 there, as everywhere for it).
    const float near_ = place.w * place.w;
    return colour.rgb * (near_ > 0.0f ? near_ / (far2 + near_) : 0.0f) * (facing_it * fade * fade * disc_cosine);
}

// ---- The surface images (rt_surface.hlsl writes them; every later pass reads them) ----
// S.guide   r eye distance, g and b the object's slot in two parts (each whole in a half float), a the smooth normal
//           packed (rt_pack_normal; 0: no surface: every later pass leaves the pixel)
// S.normal  rg the smooth normal, ba the geometric normal, each on the octahedral map (rt_oct)
// S.motion  xy the point's move in pixels to where it was, z its eye distance there (0: unknown), w the lift: how far
//           along the geometric normal the smooth surface's point lies (a ray leaves from at + n * (skin + lift))
// S.material r roughness, g metal, b class (low 4 bits) and flags (high 4: 16 lit, 32 emissive, 64 a painted
//           reflection, 128 drawn from both sides), a the share of its look a painted reflection carries
// S.base    rgb the surface's colour under full light (the record's colour by its first map), a its alpha

static const uint kSurfaceLit = 16u, kSurfaceEmissive = 32u, kSurfaceEnvironment = 64u, kSurfaceTwoSided = 128u;
// The hit record's flags (nebula_model.h NEBULA_HIT_*) a pass reads from item word 11.
static const uint kHitPaintedShadow = 64u;

// A pixel's surface as the surface pass left it.
struct RtSurface {
    float away;        // eye distance
    float3 at;         // the eye-space place
    float3 smooth_;    // the shading normal, toward the eye
    float3 normal;     // the geometric normal, toward the eye
    float lift;        // the smooth surface's point over the geometric (S.motion.w)
    uint slot;         // the object's slot
    float skin;        // how far off the surface a ray leaves (the depth's steps grow with distance)
    float3 origin;     // where a ray toward a light leaves from on the lit side
};

// The opaque layer's place comes from the depth at full precision; the blended layer's (which has no depth of its own)
// from the guide's distance.
RtSurface rt_surface(int2 pixel, float4 guide, float4 normals, float lift) {
    RtSurface s;
    const float2 centre = float2(pixel) + 0.5f;
    s.away = rt_second_layer() ? guide.r : -rt_eye_z(g_depth, g_depth_map.Load(int3(pixel, 0)));
    s.at = rt_eye_ray(g_ray, centre) * s.away;
    s.smooth_ = rt_unoct(normals.rg);
    s.normal = rt_unoct(normals.ba);
    s.lift = lift;
    s.slot = uint(guide.g) + uint(guide.b) * 1024u;
    s.skin = max(0.003f * s.away, 0.5f);
    s.origin = s.at + s.normal * (s.lift + s.skin);
    return s;
}

#endif
