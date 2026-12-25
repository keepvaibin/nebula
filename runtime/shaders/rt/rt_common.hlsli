// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the passes of a frame's traced light share (rt_surface, rt_sun, rt_lights, and the passes of the
// sky, reflections, the light volume and the reference): the frame's bindings by register, the mesh memory and how a
// pixel or a ray finds its triangle there, rays, and the surface images' encodings. A pass declares its own images
// (t9-t20 read, u0-u7 written); what it does not use the compiler leaves out of it.
#ifndef NEBULA_RT_COMMON_HLSLI
#define NEBULA_RT_COMMON_HLSLI
#include "rt_waves.hlsli"

#include "rt_bindings.hlsli"
#include "rt_query.hlsli"
#include "rt_frame.hlsli"
#include "rt_sample.hlsli"
#include "rt_offset.hlsli"
#include "rt_box.hlsli"
#include "rt_falloff.hlsli"
// The items' buffer, before the closure: a pass of the tracer's own (as rt_wide.hlsli tells them) reads the closure's table of shares from it (surface_closure.hlsli pbr_dfg, at
// g_sky.w). As a constant of the shader, the 8 KB of it stood in every thread's own memory on Vulkan.
#if !defined(NEBULA_PBR_ENHANCED_SURFACE_HLSLI) && defined(__SHADER_STAGE_COMPUTE) && __SHADER_TARGET_STAGE == __SHADER_STAGE_COMPUTE
ByteAddressBuffer g_items : register(t1);
#define NEBULA_RT_DFG_BUFFER 1
#endif
#include "rt_sky.hlsli"
#include "shade_core.hlsli"
#include "rt_ice.hlsli"

RaytracingAccelerationStructure g_scene : register(t0);
// Thirty-two uints an item (rt_walk.cpp rt_tables, kItemBytes; words 14-19 rt_frame.hlsli and rt_shade.hlsli read): its slot; its flags and light set; its mesh for a pixel that wants its
// triangle: the arena bound (8 up: none), its attributes' and indices' first bytes there, an index's bytes, its
// positions' first byte, its matrix's first row; for an alpha-tested material its first map among the textures (all
// ones: none) and the alpha from which it is there; its matrix stream's first byte from 1 (0: the one row places every
// vertex; else a uint a vertex names the matrix, six rows each from the item's first row); what a ray that meets it
// shows: its material's class, flags, roughness and metal, a byte each; its colour under full light, a byte a channel,
// and the share of its look a painted reflection carries; the first row its matrix had the frame before; two spare;
// word 16 its object-space relief (rt_shade.hlsli rt_object_relief, 0: none); word 22 the mesh's later coordinate its record's pictures lie by (rt_shade.hlsli rt_corners, 0: the first); word 23 its optics (rt_optics) and word 24 its painted reflection's colour
// (rt_env_tint), rt_record.h; word 25 whether it changes by itself (rt_frame.hlsli kItemChangesAt); word
// 26 its fog (rt_fog_of); word 27 its colour map's level bias; word 28 its cutout states (cutout_state); 29-31 spare: g_items, above.
#if !defined(NEBULA_RT_DFG_BUFFER)
ByteAddressBuffer g_items : register(t1);
#endif
#include "rt_wide.hlsli"
// The level bias of an item's colour map (item word 27, rt_glue.cpp rt_map_bias): 0 to 15 over its footprint's level,
// never finer than the footprint (a Wii bias under 0 aliased as the camera moved); kRtFirstLevelBias (-15) alone under
// 0, for a warped draw whose map is read at its first level as the game reads it.
static const float kRtFirstLevelBias = -15.0f;
float rt_map_bias(uint at_item) {
    const float bias = asfloat(g_items.Load(at_item + 108u));
    return bias == kRtFirstLevelBias ? bias : bias == bias && bias > 0.0f && bias < 16.0f ? bias : 0.0f;
}

// Whether an item (from 0) changes by itself (rt_frame.hlsli kItemChangesAt).
bool rt_item_changes(uint item) {
    return (g_items.Load(g_at.x + item * kItemBytes + kItemChangesAt) & kItemChanges) != 0u;
}
// Whether it is a glowing line of the lamps' list.
bool rt_item_line(uint item) {
    return (g_items.Load(g_at.x + item * kItemBytes + kItemChangesAt) & kItemLine) != 0u;
}

// The game's fog over what a draw shows, in the display's values (item word 26: its block's byte in this buffer, 0 none;
// rt_glue.cpp rt_fog): its colour by its amount at the point's distance from the eye, as the draw's program lays it
// (programs.rs fog_lines; program.hlsli fog_amount, its curves, program_fog_curve). A perspective type (2-7) measures the
// eye-space position's length (radial: the same distance at the screen's sides as at its middle, so an ultrawide
// picture's edges fog as its centre does and turning the camera moves no fog); an orthographic type (10-15) reads the
// depth between its near and far, which for the camera's own planes is the depth along the view.
// rt_fog_of: the fog's colour (rgb) and amount (a, 0 none) at `eye`, the point in eye space.
float rt_fog_distance(uint type, float3 eye) {
    return (type & 8u) != 0u ? -eye.z : length(eye);
}
float4 rt_fog_of(uint at_item, float3 eye) {
    const uint block = g_items.Load(at_item + 104u);
    if (block == 0u) {
        return float4(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const float4 range = asfloat(RT_WIDE(g_items, block));
    const uint tint = g_items.Load(block + 16u);
    const float depth = rt_fog_distance(tint >> 24u, eye);
    float f = saturate((depth - range.x) / max(range.y - range.x, 1.0e-6f));
    switch ((tint >> 24u) & 7u) {
    case 4u: f = 1.0f - exp2(-8.0f * f); break;
    case 5u: f = 1.0f - exp2(-8.0f * f * f); break;
    case 6u: f = exp2(-8.0f * (1.0f - f)); break;
    case 7u: f = exp2(-8.0f * (1.0f - f) * (1.0f - f)); break;
    default: break;
    }
    return float4(float(tint & 255u), float(tint >> 8u & 255u), float(tint >> 16u & 255u), 255.0f * f) / 255.0f;
}
// The waves' world (rt_waves.hlsli): a point of the eye's space in the world's, g_world_from_eye from its anchor plus
// the anchor (g_look.xyz), so every body of water shares one field whatever its model's matrix; a direction each way
// (the view is a rotation).
float3 rt_wave_world(float3 p) {
    const float4 h = float4(p, 1.0f);
    return float3(dot(g_world_from_eye[0], h), dot(g_world_from_eye[1], h), dot(g_world_from_eye[2], h)) + g_look.xyz;
}
// Back from the waves' world to the eye's space (the matrix is a turn and a move).
float3 rt_eye_place(float3 w) {
    const float3 r = w - g_look.xyz - float3(g_world_from_eye[0].w, g_world_from_eye[1].w, g_world_from_eye[2].w);
    return g_world_from_eye[0].xyz * r.x + g_world_from_eye[1].xyz * r.y + g_world_from_eye[2].xyz * r.z;
}
float3 rt_world_dir(float3 d) {
    return float3(dot(g_world_from_eye[0].xyz, d), dot(g_world_from_eye[1].xyz, d), dot(g_world_from_eye[2].xyz, d));
}
float3 rt_eye_dir(float3 w) {
    return g_world_from_eye[0].xyz * w.x + g_world_from_eye[1].xyz * w.y + g_world_from_eye[2].xyz * w.z;
}
#include "rt_ambient.hlsli"
ByteAddressBuffer g_sets : register(t2);   // a light set's fill and lights (rt_glue.cpp rt_set_fills, kRtSetFloats)
// A set's entry: a fill slot (32 bytes, zero: the game's rig fill is not traced light); the count of its lights (a word, then three unused); its first kSetLightsMost
// lights, kSetLightBytes each in the raster's four rows (program.hlsli one_light_term), in the eye's space.
static const uint kSetFillBytes = 32u, kSetLightsMost = 16u, kSetLightBytes = 64u;

// An item's light set from 1: item word 1 bits 8-24.
// Where a lit alpha channel is lit (rt_program_colour_over), as GX lights it: per vertex, the clamped result taken
// across the triangle. The corners of the hit's triangle (their places in the eye's space and their normals, unit, as
// program.hlsli lit_normal turns them), the hit's weights among them, and the draw's light set from 1 (item word 1 bits
// 8-24; 0 none). Lit at the pixel alone, a large floor's channel read saturated where the game's corners give less: the
// Observatory's floor at 0 Grand Stars (StoneWallMat_v, its ALPHA0 by a light at the eye) read 0.996 where the game's
// reads 0.957, and its grey (1.4 (1 - RASA)) a tenth of the game's (RTQA-021).
struct RtLitPlace {
    float3 corner_at[3];
    float3 corner_n[3];
    float3 weight;
    uint set;
};
ByteAddressBuffer g_drops : register(t3);  // the emitters (48 bytes each, from g_glow.x), the strands' segments and the reservoirs' remap (g_kept.x)
ByteAddressBuffer g_tiles : register(t4);  // the emitters' tiles (two uints a tile: first entry, how many) and entries
Texture2D<float> g_depth_map : register(t5);
Texture2D<uint2> g_item_map : register(t6);  // the pixel's item, from 1, and its triangle
// The clear layer's sun visibility as it is shown (rt_transmit.hlsl, rt_clear.hlsl): the sun pass's second layer is its
// raw ray a pixel (rt_sun.hlsl: a point of the disc each, no filter and no history on that layer), which over water
// and falls drew a salt-and-pepper of lit and shadowed pixels across every penumbra (the piers' and the island's
// shadows on Beach Bowl's lagoon, on its bed seen through it and in the sun's glint). Averaged over the penumbra's own
// width on the screen (the caster's distance, the raw image's a, times the disc's tangent: rt_sun.hlsl), its taps
// kSunSoftTaps a side at least a pixel apart, weighed by a Gaussian over that width, of the pixel's own item and
// on the pixel's own plane within kSunSoftDepth (an edge keeps its side). Where no caster stood near, the pixel's
// own value, sharp.
static const int kSunSoftTaps = 3;          // -3 to 3: 49 taps
static const int kSunSoftSeek = 2, kSunSoftSeekStep = 4;  // the caster sought on 25 taps 4 pixels apart
static const float kSunSoftDepth = 0.02f;   // the share of the eye distance a tap may differ by
float3 rt_sun_soft(Texture2D<float4> raw, Texture2D<float4> guide, int2 p) {
    const float4 centre = raw.Load(int3(p, 0));
    const float away = guide.Load(int3(p, 0)).r;
    if (!(away > 0.0f)) {
        return centre.rgb;
    }
    uint width, height;
    raw.GetDimensions(width, height);
    const int2 last = int2(width - 1u, height - 1u);
    const uint item = g_item_map.Load(int3(p, 0)).x;
    // The surface's own plane on the screen: 1 / distance runs linearly across a plane, so a tap on the same surface
    // is one whose 1 / distance this slope foresees (a flat test of distance threw away most taps of a sea seen low,
    // whose distance changes fast up the screen). Each slope is the gentler side's, so a near edge does not bend it.
    const float inv = 1.0f / away;
    float2 slope;
    {
        const float l = 1.0f / max(guide.Load(int3(clamp(p - int2(1, 0), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        const float r = 1.0f / max(guide.Load(int3(clamp(p + int2(1, 0), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        const float u = 1.0f / max(guide.Load(int3(clamp(p - int2(0, 1), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        const float d = 1.0f / max(guide.Load(int3(clamp(p + int2(0, 1), int2(0, 0), last), 0)).r, 1e-4f) - inv;
        slope = float2(abs(l) < abs(r) ? -l : r, abs(u) < abs(d) ? -u : d);
    }
    // The nearest caster around: a lit pixel inside a penumbra holds no caster of its own (its ray reached the sun),
    // so the width is read from the shadowed taps about it (NVIDIA's SIGMA reads it per tile the same way). None near:
    // no edge here, V is whole.
    float caster = centre.a < kNoOccluder * 0.5f ? centre.a : kNoOccluder;
    [loop] for (int sy = -kSunSoftSeek; sy <= kSunSoftSeek; ++sy) {
        [loop] for (int sx = -kSunSoftSeek; sx <= kSunSoftSeek; ++sx) {
            const int2 q = clamp(p + int2(sx, sy) * kSunSoftSeekStep, int2(0, 0), last);
            const float a = raw.Load(int3(q, 0)).a;
            if (a < caster && g_item_map.Load(int3(q, 0)).x == item) {
                caster = a;
            }
        }
    }
    if (!(caster < kNoOccluder * 0.5f)) {
        return centre.rgb;
    }
    const float penumbra = 2.0f * g_sun.w * caster / max(away * abs(g_ray.x), 1e-4f);  // pixels
    const float step_ = clamp(penumbra / float(2 * kSunSoftTaps), 1.0f, 6.0f);
    const float sigma2 = max(0.25f * penumbra * penumbra, 1.0f);
    float3 sum = float3(0.0f, 0.0f, 0.0f);
    float weight = 0.0f;
    [loop] for (int y = -kSunSoftTaps; y <= kSunSoftTaps; ++y) {
        [loop] for (int x = -kSunSoftTaps; x <= kSunSoftTaps; ++x) {
            const int2 q = clamp(p + int2(round(float2(x, y) * step_)), int2(0, 0), last);
            const float2 off = float2(q - p);
            const float foreseen = inv + dot(off, slope);
            const float tap = guide.Load(int3(q, 0)).r;
            if (g_item_map.Load(int3(q, 0)).x != item || !(tap > 0.0f) || abs(1.0f / tap - foreseen) > kSunSoftDepth * inv) {
                continue;
            }
            const float w = exp(-0.5f * dot(off, off) / sigma2);
            sum += w * raw.Load(int3(q, 0)).rgb;
            weight += w;
        }
    }
    return weight > 0.0f ? sum / weight : centre.rgb;
}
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
// A diagnostic's bins after the counters (rt_backend.h kOccluderBins).
static const uint kOccluderFirst = 64u, kOccluderBins = 4096u;
// The census of items (g_more.z bit 20, rt_walk.h kRtCountItems; rt_apply.hlsl): three words an item from the bins'
// first, the rows they hold.
static const uint kRtCountItems = 1u << 20u;
// An area light reaches past kIndirectReach (rt_walk.h kRtFarGlow): gathered rays look on for it (rt_indirect.hlsl).
static const uint kRtFarGlow = 1u << 21u;
// The glows light nothing (rt_walk.h kRtNoGlowLight, --diagnostics rt-no-glow): rt_shade.hlsli rt_hit_emission.
static const uint kRtNoGlowLight = 1u << 24u;
// The frame's scene holds water (rt_walk.h kRtHasWater): a gathered ray looks for it on its way (rt_shade.hlsli rt_water_way).
static const uint kRtHasWater = 1u << 26u;
// The frame's items hold paint of a surface (rt_walk.h kRtHasPaint), and the bytes of an item's words that say so (rt_paint.h: 30 its
// cover, 31 its blend, how its alpha's picture repeats and which that is; 0: no paint).
static const uint kRtHasPaint = 1u << 27u;
// The frame's items hold a bubble only a ray finds (rt_walk.h kRtHasBubbles): a ray bent into water looks for one on its way.
static const uint kRtHasBubbles = 1u << 28u;
// The log-only counters are read this frame (rt_walk.h kRtPassCounts; --diagnostics rt-frame-counts, rt-items).
static const uint kRtPassCounts = 1u << 29u;
// The frame's items hold a shell of a mirror's look (rt_walk.h kRtHasShells): a look walks the blended things for one (rt_shade.hlsli).
static const uint kRtHasShells = 1u << 30u;
// Something in the scene takes some of the sun's light that passes through it (rt_walk.h kRtHasTints): let_through_from asks for it.
static const uint kRtHasTints = 1u << 31u;
static const uint kItemPaintCover = 120u, kItemPaint = 124u;
static const uint kRtItemCensusRows = 2u * kOccluderBins / 3u;

static const float3 kLuminance = float3(0.2126f, 0.7152f, 0.0722f);
// sRGB's decode: rt_lin (rt_frame.hlsli).

// sRGB's encode, unclamped above 1 (rt_lin's inverse).
float3 rt_enc(float3 c) {
    c = max(c, 0.0f);
    return lerp(1.055f * pow(c, 1.0f / 2.4f) - 0.055f, c * 12.92f, step(c, 0.0031308f));
}

// A de-baking gain word (RTGN, debake.rs encode): a signed log2 byte a channel, red low, kRtGainSteps an octave;
// a gain of linear light. 0: 1.
static const float kRtGainSteps = 31.0f;  // debake.rs GAIN_STEPS
float3 rt_gain(uint word) {
    const int3 steps = int3(word << 24u, word << 16u, word << 8u) >> 24;
    return exp2(float3(steps) / kRtGainSteps);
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

// The side a pixel's look begins on, on a frame of halves, by the place it begins at. Never by what it shows: past the round horizon of a ball of
// water (Bonefin) the sky lies under the plane by the eye, as a cave's wall does beside a channel, and stood there as a black or turquoise band.
bool rt_look_under(int2 pixel) {
    return rt_sea_over(rt_eye_ray(g_ray, float2(pixel) + 0.5f) * kEyeLens) < 0.0f;
}
// The same of a pixel that meets nothing clear, by the clear layer's guide there, which holds it by the sea as it is drawn (rt_primary_vis.hlsl).
bool rt_empty_under(float4 clear_guide) {
    return clear_guide.g != 0.0f;
}
// One on the sea by the face it met, which its word holds (rt_primary_vis.hlsl); one on water drawn as a level sheet (rt_eye_sheet) by its look, which
// rises to a sheet it is under and falls to one it is over. For the clear layer's passes, whose words are bound.
bool rt_clear_under(int2 pixel) {
    const uint2 named = g_item_map.Load(int3(pixel, 0));
    if (named.x != 0u && named.y != kItemNoTriangle && (named.y & kVisRingHit) != 0u) {
        return (named.y & 1u) != 0u;
    }
    if (rt_eye_sheet() && named.x != 0u && (g_items.Load(g_at.x + (named.x - 1u) * kItemBytes + 44u) & 255u) == kClassWater) {
        return dot(g_eye_sea.xyz, rt_eye_ray(g_ray, float2(pixel) + 0.5f)) > 0.0f;
    }
    return rt_look_under(pixel);
}
void rt_eye_side_clear(int2 pixel) {
    [branch] if (rt_eye_halves()) {
        rt_eye_side(rt_clear_under(pixel));
    }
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

// The three words (arena_word3) or three triples of words (arena_words3) at `at`'s three bytes of an arena, read in one
// loop: the arena's nine-way choice is made once a triangle and not at every corner. Each read was its own switch in
// every pass that inlined it (rt_indirect 134 OpSwitch, rt_apply 80, rt_reflect 68, rt_near 46, the cache's update 74):
// shader bytes, compile time and instruction cache that every ray paid for. A loop the compiler keeps ([loop]) holds one
// switch; the results go out through selects, never a dynamically indexed array (which would spill to scratch).
uint3 arena_word3(uint arena, uint3 at) {
    uint3 out_ = uint3(0u, 0u, 0u);
    [loop] for (uint c = 0u; c < 3u; ++c) {
        const uint word = arena_word(arena, c == 0u ? at.x : (c == 1u ? at.y : at.z));
        out_ = c == 0u ? uint3(word, out_.y, out_.z) : (c == 1u ? uint3(out_.x, word, out_.z) : uint3(out_.x, out_.y, word));
    }
    return out_;
}
void arena_words3(uint arena, uint3 at, out uint3 w0, out uint3 w1, out uint3 w2) {
    w0 = w1 = w2 = uint3(0u, 0u, 0u);
    [loop] for (uint c = 0u; c < 3u; ++c) {
        const uint3 words = arena_words(arena, c == 0u ? at.x : (c == 1u ? at.y : at.z));
        w0 = c == 0u ? words : w0;
        w1 = c == 1u ? words : w1;
        w2 = c == 2u ? words : w2;
    }
}

uint mesh_at(uint n) {
    return n < 4u ? g_mesh_at[0][n] : n < 8u ? g_mesh_at[1][n - 4u] : g_mesh_at[2][n - 8u];
}

// A program map's word (rt_glue.cpp rt_program_maps): its texture below bit 20; bit 31 for levels drawn by hand (the
// renderer's SamplerFrameBias::lines: each level its own picture, the level the picture), with bits 20-29 the level
// bias the raster adds (its own and the frame's lines over the game's), 32 steps a level about 512. Such a map read
// through the hit's coordinate (kRtStageSameCoord: the cook marks a map whose every level is one value, as Beach Bowl's
// TransparencyMM, through any coordinate from the same source) takes that bias at the hit's level: the shallows clear
// near and turquoise further. One drawn by hand through another coordinate keeps its mean: read through the colour
// map's coordinate, Honeyhive's and Reverse's falls showed their streaks at the wrong scale, a speckle of white.
static const uint kRtMapIndex = (1u << 20u) - 1u;

// The first byte of the six rows that place each of a triangle's vertices `corner`: the item's row, or the matrix each
// vertex names in the mesh's matrix stream (`stream`: its first byte from 1, 0 when one row places the mesh).
uint3 vertex_rows3(uint arena, uint base, uint first_row, uint stream, uint3 corner) {
    const uint row = mesh_at(8u) + first_row * 16u;
    if (stream == 0u) {
        return uint3(row, row, row);
    }
    return row + arena_word3(arena, base + (stream - 1u) + corner * 4u) * 96u;
}

// ---- The water's traced rings (core/rt_walk.cpp place_water). A ring stands under its body's drawn water item, so its
// hits are shaded as that water; but its triangles are its own, not the drawn mesh's. Read as the drawn mesh's, a ring's
// triangle number named indices and vertices past that mesh's end: a normal and a place of nothing, and on Direct3D 12 a
// read outside the buffer, which hung the card. So a hit on a ring carries kRingHit and the ring's number in place of a
// triangle's, and its face is its body's own still surface (rt_ring_normal), the waves over it the water's field as on
// any other water.
// The water's table, after the items (g_sky_faces.z its first byte in the items' buffer as a uint's bits, 0: no water's):
// the scene's instance the first ring is, how many follow it in order, where the sea's words lie (rt_sea.hlsli SeaField; a byte
// from the table's first, 0 none), a word free; then four words a ring: its body's first row (a byte from the table's first),
// how many, its body's words (SeaBody; 0 none), 1 for a slide's track (ring_is_slide). A row is eight floats, in the eye's space: a place of the surface,
// how far along its rail it stands, its normal there, a word free. One row: a flat body (its normal), or a round one (no
// normal: the row's place is its centre); more: a channel's rail, in order.
static const uint kRingHit = 0x80000000u;
// What a hit's triangle number is: the ring's for a hit on one. `instance` the hit's instance index in the scene.
uint rt_hit_triangle(uint instance, uint primitive) {
    const uint table = asuint(g_sky_faces.z);
    if (table == 0u) {
        return primitive;
    }
    const uint2 rings = g_items.Load2(g_at.x + table);
    const uint ring = instance - rings.x;  // an instance before the first wraps past every ring
    return ring < rings.y ? kRingHit | ring : primitive;
}
bool rt_ring_hit(uint triangle_) {
    return (triangle_ & kRingHit) != 0u;
}
// A pixel's water by its item: the first ring standing under it, as a hit on it names one (item word 29, 0 none: core/rt_walk.cpp);
// 0 for water no ring takes.
uint rt_item_ring(uint at) {
    const uint ring = g_items.Load(at + 116u);
    return ring != 0u ? kRingHit | (ring - 1u) : 0u;
}
// Where `at` (the eye's space) stands by its ring's rail: the nearest stretch's row, its share of it and how far along the rail
// that is. False for a body without a rail (one row). The last place found is kept: a pixel asks at one place for the still surface, the
// swell and what the bank leaves of each reading of the waves, and a channel's 64 rows were gone through for each.
static const float kRailSame = 0.1f;  // units: places no farther apart are one (rt_eye_place's rounding)
static uint s_rail_ring = 0u, s_rail_row = 0u;
static float3 s_rail_at = float3(0.0f, 0.0f, 0.0f);
static float s_rail_share = 0.0f, s_rail_along = 0.0f;
bool rt_ring_stretch(uint triangle_, float3 at, out uint row, out float share, out float along) {
    const uint table = g_at.x + asuint(g_sky_faces.z);
    const uint2 body = g_items.Load2(table + 16u + (triangle_ & ~kRingHit) * 16u);
    row = table + body.x;
    share = along = 0.0f;
    if (body.y < 2u) {
        return false;
    }
    const float3 apart = at - s_rail_at;
    [branch] if (s_rail_ring != triangle_ || dot(apart, apart) > kRailSame * kRailSame) {
        uint from_row = row;
        float4 from = asfloat(g_items.Load4(from_row));
        float nearest = 3.0e38f;
        [loop] for (uint k = 1u; k < body.y; ++k) {
            const float4 to = asfloat(g_items.Load4(from_row + 32u));
            const float3 way = to.xyz - from.xyz;
            const float s = saturate(dot(at - from.xyz, way) / max(dot(way, way), 1e-6f));
            const float3 off = at - from.xyz - way * s;
            if (dot(off, off) < nearest) {
                nearest = dot(off, off);
                s_rail_row = from_row;
                s_rail_share = s;
                s_rail_along = lerp(from.w, to.w, s);
            }
            from = to;
            from_row += 32u;
        }
        s_rail_ring = triangle_;
        s_rail_at = at;
    }
    row = s_rail_row;
    share = s_rail_share;
    along = s_rail_along;
    return true;
}
// The normal of the still surface of the ring's body at the place `at` (the eye's space), away from the water.
float3 rt_ring_normal(uint triangle_, float3 at) {
    uint row;
    float share, along;
    const bool rail = rt_ring_stretch(triangle_, at, row, share, along);
    const float3 normal = asfloat(g_items.Load3(row + 16u));
    if (!rail) {
        const float3 out_ = at - asfloat(g_items.Load3(row));
        return dot(normal, normal) > 0.25f ? normal : out_ * rsqrt(max(dot(out_, out_), 1e-12f));
    }
    const float3 mixed = lerp(normal, asfloat(g_items.Load3(row + 48u)), share);
    return mixed * rsqrt(max(dot(mixed, mixed), 1e-12f));
}
#include "rt_sea.hlsli"

// The three vertices of triangle `triangle_` of the item whose words `first`, `second` are: three 16-bit indices (each
// read from the 4-byte word it lies in) or three 32-bit ones, one arena read a corner in one loop.
uint3 triangle_corners(uint4 first, uint4 second, uint triangle_) {
    const uint arena = first.z;
    const uint indices = mesh_at(arena) + second.x;
    const uint3 n = triangle_ * 3u + uint3(0u, 1u, 2u);
    if (second.y == 2u) {
        const uint3 byte_ = indices + n * 2u;
        const uint3 word = arena_word3(arena, byte_ & ~3u);
        return select((byte_ & 2u) != 0u, word >> 16u, word & 0xFFFFu);
    }
    return arena_word3(arena, indices + n * 4u);
}

// A triangle's three corners' first texture coordinates (the 8 bytes from each vertex's 16th: its colour word, then the
// coordinate, from byte `stream_at` of the vertex stream, 24 bytes a vertex).
void triangle_coordinates(uint arena, uint stream_at, uint3 corner, out float2 c0, out float2 c1, out float2 c2) {
    uint3 w0, w1, w2;
    arena_words3(arena, stream_at + corner * 24u + 12u, w0, w1, w2);
    c0 = asfloat(w0.yz);
    c1 = asfloat(w1.yz);
    c2 = asfloat(w2.yz);
}

// A triangle's corners in the eye's space: `first`, `second` the item's words 0-3 and 4-7, `stream` its word 10 (the
// matrix stream). False where the item names no mesh, and for a number no mesh has: a traced ring's hit (kRingHit), the
// clear layer's word for a pixel on the rings (rt_frame.hlsli kVisRingHit, the same bit: its other bits are a distance)
// and kItemNoTriangle. Read as a triangle's, such a number is far past the mesh's end (rt_sun.hlsl's own triangle on water).
bool triangle_corners_eye(uint4 first, uint4 second, uint stream, uint triangle_, out float3 place[3]) {
    place[0] = place[1] = place[2] = float3(0.0f, 0.0f, 0.0f);
    const uint arena = first.z;
    if (arena >= kMeshNone || (triangle_ & kRingHit) != 0u) {
        return false;
    }
    const uint base = mesh_at(arena);
    const uint3 corner = triangle_corners(first, second, triangle_);
    const uint3 rows = vertex_rows3(arena, base, second.w, stream, corner);
    uint3 w[3];
    arena_words3(arena, base + second.z + corner * 12u, w[0], w[1], w[2]);
    [unroll] for (uint c = 0u; c < 3u; ++c) {
        const uint row = rows[c];
        const float4 r0 = asfloat(RT_WIDE(g_rows, row)), r1 = asfloat(RT_WIDE(g_rows, row + 16u)), r2 = asfloat(RT_WIDE(g_rows, row + 32u));
        const float4 p = float4(asfloat(w[c]), 1.0f);
        place[c] = float3(dot(r0, p), dot(r1, p), dot(r2, p));
    }
    return true;
}
// A point's weights among a triangle's corners by the sub-triangles' areas over the whole's (e0 x e1): exact for a long
// sliver, where d00 d11 - d01^2 cancels. (1, 0, 0) for a triangle of no area.
float3 triangle_weights(float3 place[3], float3 p) {
    const float3 e0 = place[1] - place[0], e1 = place[2] - place[0], e2 = p - place[0];
    const float3 across = cross(e0, e1);
    const float whole = dot(across, across);
    if (!(whole > 1e-24f)) {
        return float3(1.0f, 0.0f, 0.0f);
    }
    const float v = dot(cross(e2, e1), across) / whole;
    const float w = dot(cross(e0, e2), across) / whole;
    return float3(1.0f - v - w, v, w);
}
// Whether `p` (eye space, on or near its plane) lies on triangle `triangle_` of item `item` (from 0), its least weight
// at least `edge` (rt_sun.hlsl: a place within the pixel stays on the pixel's own triangle, a thin strip's too).
bool rt_on_triangle(uint item, uint triangle_, float3 p, float edge) {
    const uint at = g_at.x + item * kItemBytes;
    float3 place[3];
    if (triangle_ == 0xFFFFFFFFu || !triangle_corners_eye(RT_WIDE(g_items, at), RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), triangle_, place)) {
        return false;
    }
    const float3 weight = triangle_weights(place, p);
    return min(weight.x, min(weight.y, weight.z)) >= edge;
}
// The share of `step_` from `at` that stays on the triangle so: whole, half, or none; its corners read once for both.
float rt_step_on_triangle(uint item, uint triangle_, float3 at_, float3 step_, float edge) {
    const uint at = g_at.x + item * kItemBytes;
    float3 place[3];
    if (triangle_ == 0xFFFFFFFFu || !triangle_corners_eye(RT_WIDE(g_items, at), RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), triangle_, place)) {
        return 0.0f;
    }
    const float3 whole = triangle_weights(place, at_ + step_), half_ = triangle_weights(place, at_ + 0.5f * step_);
    return min(whole.x, min(whole.y, whole.z)) >= edge ? 1.0f : min(half_.x, min(half_.y, half_.z)) >= edge ? 0.5f : 0.0f;
}

// How far behind the opaque depth a clear sheet may stand and still be the clear layer's: a share of the depth (in front of
// the eye), at least a unit (rt_primary_vis.hlsl names it, rt_transmit.hlsl keeps it: one test).
static const float kClearSlack = 0.005f;
// Whether the clear surface `away` in front of the eye stands behind what is drawn at the pixel (rt_transmit.hlsl main's test).
bool rt_clear_hidden(int2 pixel, float away) {
    const float depth = g_depth_map.Load(int3(pixel, 0));
    const float drawn_z = -rt_eye_z(g_depth, depth);
    return !rt_far(g_depth, depth) && away > drawn_z + max(kClearSlack * drawn_z, 1.0f) * 1.001f;
}
// The share of that slack a shore's edge eases over: a clear surface behind the drawn ground by more is hidden by it
// (rt_transmit.hlsl main's share), and never named the clear layer's in place of a nearer one (rt_primary_vis.hlsl).
static const float kShoreEdge = 0.25f;
// Sheets of water this near one another, across the water (along the player's up), are one surface drawn as stacked
// sheets (Beach Bowl: its code-drawn sea, the CxSea waves and the GxCup lagoon a few units apart, their waves crossing).
// Beach Bowl's OceanBowl heaves its vertices up to 70 units (OceanBowlPoint.cpp: 40 + 30): by a 30-unit gap a crest
// over its CxSeaMat or GxCupMat split the stacked sheets, a sharp seam moving across the cove.
// rt_primary_vis.hlsl shows one of them; a look out of the water through its surface meets none of them again
// (rt_water_nearest, g_water_left).
static const float kClearSheetGap = 85.0f;

// A direction within `spread` (a tangent) of `toward`, by two numbers in 0-1.
float3 within(float3 toward, float spread, float2 noise) {
    const float turn = 6.2831853f * noise.x;
    const float out_ = sqrt(noise.y) * spread;
    const float3 side = normalize(abs(toward.y) < 0.9f ? cross(toward, float3(0.0f, 1.0f, 0.0f)) : cross(toward, float3(1.0f, 0.0f, 0.0f)));
    const float3 up = cross(side, toward);
    return normalize(toward + (side * cos(turn) + up * sin(turn)) * out_);
}

// The coordinate the colour map of the item whose row starts at `at` is read through: the mesh's first coordinate `uv`
// through the two rows its draw moves it by (item word 21's block, words 16-23 under word 3's kCoordBase: rt_glue.cpp
// rt_coordinates), as program.hlsli makes it (float4(uv, 1, 1) by each row): a scrolling fall's streaks, a lava's flow,
// a stretched tile, where the raster draws them. `uv` where the draw moves it by none. `stretch`: the map's area per
// area of the mesh's coordinate (the rows' determinant), for the map's level.
static const uint kCoordBase = 2u;
float2 rt_base_coordinate(uint at, float2 uv, out float stretch) {
    stretch = 1.0f;
    const uint block = g_items.Load(at + 84u);
    if (block == 0u || (g_items.Load(block + 12u) & kCoordBase) == 0u) {
        return uv;
    }
    const float4 r0 = asfloat(RT_WIDE(g_items, block + 64u)), r1 = asfloat(RT_WIDE(g_items, block + 80u));
    const float4 c = float4(uv, 1.0f, 1.0f);
    stretch = max(abs(r0.x * r1.y - r0.y * r1.x), 1e-8f);
    return float2(dot(c, r0), dot(c, r1));
}

// The block's word 3 (rt_glue.cpp rt_coordinates): its colour map is warped (the record's byte 119), its warp map's
// coordinate's rows are words 24-31, its warp matrix's words 32-39.
static const uint kCoordWarpRows = 8u, kCoordWarpMatrix = 16u;

// The alpha of item `item`'s first map where a ray meets its triangle `triangle_` at `where_` (1: no map to read).
float alpha_there(uint item, uint triangle_, float2 where_) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = RT_WIDE(g_items, at), second = RT_WIDE(g_items, at + 16u);
    const uint map = g_items.Load(at + 32u);
    if (first.z >= kMeshNone || map == 0xFFFFFFFFu) {
        return 1.0f;
    }
    const uint base = mesh_at(first.z);
    const uint3 corner = triangle_corners(first, second, triangle_);
    float2 c0, c1, c2;
    triangle_coordinates(first.z, base + first.w, corner, c0, c1, c2);
    float stretch;
    const float2 coordinate = rt_base_coordinate(at, c0 * (1.0f - where_.x - where_.y) + c1 * where_.x + c2 * where_.y, stretch);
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
        const float3 u = float3(dot(asfloat(RT_WIDE(g_items, base)), p), dot(asfloat(RT_WIDE(g_items, base + 16u)), p),
                                dot(asfloat(RT_WIDE(g_items, base + 32u)), p));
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
    return (g_clip.z & 3u) == 2u ? !inside : inside;
}

// The Vulkan specification's reference (VK_EXT_opacity_micromap, "Reference Code"): which micro-triangle of a
// triangle at `level` holds the point at barycentrics u, v (the second and third corners' weights). rt_omm.hlsl bakes by
// it, cutout_there reads the cook's states by it, omm_bake.rs micro_index is it line for line.
uint micro_index(float u, float v, uint level) {
    u = clamp(u, 0.0f, 1.0f);
    v = clamp(v, 0.0f, 1.0f);
    const float fu = u * float(1u << level), fv = v * float(1u << level);
    uint iu = uint(fu), iv = uint(fv);
    const float uf = fu - float(iu), vf = fv - float(iv);
    if (iu >= (1u << level)) {
        iu = (1u << level) - 1u;
    }
    if (iv >= (1u << level)) {
        iv = (1u << level) - 1u;
    }
    const uint iuv = iu + iv;
    if (iuv >= (1u << level)) {
        iu -= iuv - (1u << level) + 1u;
    }
    uint iw = ~(iu + iv);
    if (uf + vf >= 1.0f && iuv < (1u << level) - 1u) {
        --iw;
    }
    uint b0 = ~(iu ^ iw);
    b0 &= (1u << level) - 1u;
    const uint t = (iu ^ iv) & b0;
    uint f = t;
    f ^= f >> 1u;
    f ^= f >> 2u;
    f ^= f >> 4u;
    f ^= f >> 8u;
    uint b1 = ((f ^ iu) & ~b0) | t;
    b0 = (b0 | (b0 << 8u)) & 0x00ff00ffu;
    b0 = (b0 | (b0 << 4u)) & 0x0f0f0f0fu;
    b0 = (b0 | (b0 << 2u)) & 0x33333333u;
    b0 = (b0 | (b0 << 1u)) & 0x55555555u;
    b1 = (b1 | (b1 << 8u)) & 0x00ff00ffu;
    b1 = (b1 | (b1 << 4u)) & 0x0f0f0f0fu;
    b1 = (b1 | (b1 << 2u)) & 0x33333333u;
    b1 = (b1 | (b1 << 1u)) & 0x55555555u;
    return b0 | (b1 << 1u);
}

// The cook's cutout states (item word 28, their first byte in the mesh's arena from 1; 0 none: rt_glue.cpp): 64 bytes a
// triangle, a micro-triangle's two bits at level 4 by micro_index, packed from each byte's lowest bit (omm_bake.rs).
// OPAQUE (1) where every texel the test below can read there (the first level's) passes the material's test, in every map
// of the model; TRANSPARENT (0) where every one fails; else unknown (3): the map is read. A back end whose structures take a
// micromap meets only the unknown micro-triangles here; one that takes none (Metal, Shader Model 6.6) skips the map at
// every micro-triangle the cook decided (E2E P1-4).
static const uint kCutoutStatesLevel = 4u, kCutoutStatesBytes = 64u, kCutoutOpaque = 1u, kCutoutTransparent = 0u;
uint cutout_state(uint arena, uint states_from_1, uint triangle_, float2 where_) {
    const uint micro = micro_index(where_.x, where_.y, kCutoutStatesLevel);
    const uint byte_ = states_from_1 - 1u + triangle_ * kCutoutStatesBytes + (micro >> 2u);
    return (arena_word(arena, byte_ & ~3u) >> ((byte_ & 3u) * 8u + (micro & 3u) * 2u)) & 3u;
}

// Whether an alpha-tested surface is there where a ray meets it: item `item`'s triangle `triangle_`, at `where_`
// among its corners (the second and third's weights), `at_eye` the place met. Its first map's alpha at the vertices'
// first coordinates, against the material's threshold: what the cutout of a leaf, a fence or a flower is drawn by.
// Where the item gives no mesh or no map (a skinned or frame-made mesh), it is not there: a sheet whose holes the
// pass cannot read casts no shadow rather than a solid one (counted). A clipped map part (kItemClipped) is there
// where its clip areas show it (and its map, if it has one and its program alpha-tests, says so).
bool cutout_there(uint item, uint triangle_, float2 where_, float3 at_eye) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = RT_WIDE(g_items, at), second = RT_WIDE(g_items, at + 16u);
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
        return false;
    }
    const uint base = mesh_at(arena);
    // The cook's answer where it has one: its states were made through the map's plain coordinate, so never where a
    // block moves it (opacity_symbolic.rs texel_alpha bakes none for a moved coordinate; the check keeps the two apart).
    const uint states = g_items.Load(at + 112u);
    const uint block = g_items.Load(at + 84u);
    if (states != 0u && (block == 0u || (g_items.Load(block + 12u) & kCoordBase) == 0u)) {
        const uint state = cutout_state(arena, base + states, triangle_, where_);
        if (state == kCutoutOpaque || state == kCutoutTransparent) {
            rt_count(63u);
            return state == kCutoutOpaque;
        }
    }
    const uint3 corner = triangle_corners(first, second, triangle_);
    // A vertex's colour word and first coordinate: the 12 bytes from its 12th.
    float2 c0, c1, c2;
    triangle_coordinates(arena, base + first.w, corner, c0, c1, c2);
    float stretch;
    const float2 coordinate = rt_base_coordinate(at, c0 * (1.0f - where_.x - where_.y) + c1 * where_.x + c2 * where_.y, stretch);
    rt_count(21u);
    return g_textures[NonUniformResourceIndex(map.x)].SampleLevel(g_wrap, coordinate, 0.0f).a >= asfloat(map.y);
}

// A character's own body near the ray's start (set by the caller for one ray, then cleared): a skinned body is traced
// in one pose and form while the draw shows it in its own (the curved or the plain mesh, a pass's pose), a few units
// apart, so a ray leaving the drawn skin starts inside the traced one and meets it at once (Mario read as in shadow
// whole, his cap's top too). Hits on that slot nearer than g_ray_own_reach are passed over; past it the body shadows
// itself (an arm over the chest). Within that reach only the faces a ray leaves the body by (back faces: it started
// inside the traced body) are passed over, and the faces it meets from outside nearer than kCharacterSkinFront: a
// 12-unit hole passed through a whole arm (thinner than that), and a backlit arm shaded nothing of itself.
// The faces a look passes (rt_transmit.hlsl: a look through glass sees what the raster draws there); none for every other ray.
static uint g_ray_cull = RAY_FLAG_NONE;
static uint g_ray_own_slot = 0xFFFFFFFFu;
static float g_ray_own_reach = 0.0f;
static const float kCharacterSkin = 12.0f, kCharacterSkinFront = 3.0f;
// The one walk of every ray that wants what it meets (occluder_at_but here, rt_closest in rt_shade.hlsli): the item,
// triangle, the weights of its second and third corners and the distance of the hit it keeps; false where none.
// `cull`: RAY_FLAG_CULL_BACK_FACING_TRIANGLES for a ray that sees what the raster draws (the eye's, rt_primary_vis.hlsl):
// each instance's faces as its draw culls them (rt_scene.cpp: kInstanceNoCull for both, kInstanceFlip by the rows).
bool nearest_on_ray(float3 origin, float3 direction, float reach, uint mask, bool any, uint own, out uint item, out uint triangle_,
                    out float2 where_, out float far_, uint cull = RAY_FLAG_NONE) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    const bool own_whole = (own != 0xFFFFFFFFu && (own & kOwnWhole) != 0u) || g_ray_own_slot != 0xFFFFFFFFu;
    const uint own_id = own & ~kOwnWhole;
    const uint flags = (own_whole ? RAY_FLAG_FORCE_NON_OPAQUE
                        : (mask & kMaskCutout) != 0u || own != 0xFFFFFFFFu ? RAY_FLAG_NONE : RAY_FLAG_FORCE_OPAQUE) |
                       (any ? RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH : RAY_FLAG_NONE) | cull | g_ray_cull;
    NEBULA_RAY_QUERY(RAY_FLAG_NONE) query;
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
            (!query.CandidateTriangleFrontFace() || query.CandidateTriangleRayT() < kCharacterSkinFront) &&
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
    return hit ? far_ : -1.0f;
}

float occluder_at(float3 origin, float3 direction, float reach, uint mask, bool any, out uint met) {
    return occluder_at_but(origin, direction, reach, mask, any, 0xFFFFFFFFu, met);
}

// Water's clear way, green's 1/e way in units. Seen from the air, one for all water: 60 metres (a unit a centimetre), so two metres of it have next to
// no colour, fifteen are blue-cyan and thirty deep blue and dark: how deep a ground lies is seen by it. By a way twice and four times as long a pool's
// absorption did nothing, and the only tint left was the water's own light: a pale blue sheet with no depth (the owner, 12-23).
static const float kWaterClear = 6000.0f;
// With the eye under water the stage's own (rt_stages.tsv water clear, g_look.w; default 1770) times kWaterClarity: how far a swimmer sees.
static const float kWaterClarity = 7.0f;
float rt_water_clear() {
    return !rt_eye_under() ? kWaterClear : (g_look.w > 0.0f ? g_look.w : 1770.0f) * kWaterClarity;
}
static const float kWaterLayer = 2.0f;  // water hits this near one another are one sheet of it drawn twice
// Water's absorption against green's: red's 1/e way 22 metres, green's 60, blue's 150 (kWaterClear), so its colour comes of the way through it alone: none
// where it is thin, blue-cyan where it is deeper, and ever darker.
// That is the sea's (water_plan.h kWaterOptics); each stage's water kind gives its own (g_water_absorb).
float3 rt_water_ratio() {
    return g_water_absorb.y > 0.0f ? g_water_absorb.xyz : float3(0.154f, 0.0565f, 0.0226f) / 0.0565f;
}
// Water's colour: what its way absorbs, at the share of its hue its kind keeps (g_water_absorb.w). Whole (1): the way's own
// absorption, red taken first, so a white bed under a few metres of clear water reads cyan and deeper water blue (at
// half, red came back halfway toward grey and Beach Bowl's lagoon read a grey violet over its sand).
// A stage whose water the game draws with no absorption (a water ball: Bonefin's arena) takes 0, a grey loss: by the
// sea's hue its bones read sky blue in a cyan light where the game shows them grey-green (RTAAA-017).
float rt_water_hue_share() {
    return g_water_absorb.y > 0.0f ? saturate(g_water_absorb.w) : 1.0f;
}
float3 rt_water_hue(float3 c) {
    const float l = dot(c, float3(0.2126f, 0.7152f, 0.0722f));
    return lerp(float3(l, l, l), c, rt_water_hue_share());
}
// What `way` units under water let through of a light's beam (the sun's down to a bed, a lamp's, a shadow ray's): the
// water's absorption alone, its particles scattering the beam forward and keeping it.
float3 rt_water_taken(float way) {
    return rt_water_hue(exp(-way / rt_water_clear() * rt_water_ratio()));
}
// The longest way the absorption counts for a beam or a picture, units (a unit a centimetre). The game's seas are toy
// worlds: Beach Bowl's lagoon bed lies 3,400 units down where the game paints a bright shallow. Taken over the whole way
// the sun lost two thirds of its red on the way down and the sky dome, seen from under water with no surface between,
// was taken over a hundred thousand units: dim sand, navy far water. A Caribbean shallow of some 15 m keeps most of
// its blue and green and loses a quarter of its red (Jerlov's oceanic type I: Jerlov, Marine Optics, 1976; Solonenko and
// Mobley 2015, doi:10.1364/AO.54.005392). How deep water reads is the body's own (rt_water_cover, not held).
static const float kWaterLongestWay = 1500.0f;
// With the eye under water the look's way is held too, far longer: past it the far water and the sky over it keep a light
// cyan (red all but gone, green and blue by half) instead of fading to navy. From above it is not held: a sea over the
// void reads deep by that way.
static const float kWaterLongestLook = 20000.0f;
// A swimmer's eye is used to the light under water: of the red a beam loses on its way down he sees this share gone.
static const float kUnderUsed = 0.3f;
float3 rt_water_absorb(float way) {
    return rt_water_taken(min(way, kWaterLongestWay) * (rt_eye_under() ? kUnderUsed : 1.0f));
}
// The particles a body of water holds (sand, a reef's lime, plankton) scatter every colour alike: along the eye's line
// they take a bed's picture away grey, and send the body's own colour back in its place (a lagoon's turquoise over a
// shelf the pure water's absorption alone turned royal blue: green taken six times faster than blue). The way, in
// clear ways, over which they leave 1/e of the bed's picture. At 3 Beach Bowl's lagoon read a milky mint over its
// sand where the owner asks for clear water (12-08).
float rt_water_particle_ways() {
    return g_water_body.w > 0.0f ? g_water_body.w : 8.0f;
}
// What `way` units under water let through of a bed's picture to the eye: the absorption and the particles' scatter.
float3 rt_water_view(float way) {
    const float held = rt_eye_under() ? min(way, kWaterLongestLook) : way;
    return rt_water_taken(held) * exp(-way / (rt_water_clear() * rt_water_particle_ways()));
}
// What the water itself scatters back over `way` units of it (what it takes from the bed's picture is what it sends
// back in its own colour), as a share of its own colour: 1 - luminance(T); 1 where it has no bed (way infinite).
float rt_water_cover(float way) {
    const float3 whole = rt_water_taken(way) * exp(-way / (rt_water_clear() * rt_water_particle_ways()));
    return 1.0f - dot(whole, float3(0.2126f, 0.7152f, 0.0722f));
}
// The light a body of water sends back of its own where it is deep: a deep blue-cyan, a tenth or two of what enters it. By a half of it every sea lay under an
// even pale veil, its ground gone (the owner, 12-23). Each stage's water kind gives its own (water_plan.h kWaterOptics, g_water_body).
float3 rt_water_body() {
    return g_water_body.w > 0.0f ? g_water_body.rgb : float3(0.010f, 0.130f, 0.210f);
}
// The share of the sun's light on a face square to it that enters level water: its height over it (mu) times what the
// surface lets through there (Fresnel, F0 0.02). By the stage's up, not the surface's own normal: by that a ball of water
// showed its facets. A low sun lays little on water; none from under the horizon.
float rt_sun_into_water() {
    const float l2 = dot(g_up.xyz, g_up.xyz);
    if (l2 <= 0.25f) {
        return 1.0f;  // no up known
    }
    const float3 up = g_up.xyz * rsqrt(l2);
    const float mu = saturate(dot(rt_sun_about(up), up)), g = 1.0f - mu;
    return mu * (1.0f - (0.02f + 0.98f * g * g * g * g * g));
}
// The light a body of water scatters at the place `at` of its surface, in light units: the lighting sky and the sun by
// its visibility there `v`, with no facing (water scatters what enters it the same every way), over `way` units of it.
float3 rt_water_scattered(float way, float3 v) {
    return rt_water_cover(way) * rt_water_body() * (g_sky_light.rgb + g_sun_light.rgb * v * rt_sun_into_water());
}
// The water as a medium the eye is in (g_more.z bit 12). kWaterBody is what a sea sends back up through its surface
// as the game shows it from above (luminance 0.24 of the stage's light); as the haze every way under water, every way
// alike, it laid a milky teal veil over everything past a few metres (Bonefin's ball read teal soup with its fortress
// lost, where the game shows deep clear water). Clear water's particles scatter forward (Petzold's ocean phase function,
// g 0.8 to 0.9; Henyey-Greenstein at kUnderForward stands in for it): little comes back every way (kUnderBackscatter of
// kWaterBody, the sky's light alone), while a beam (the sun's down through the surface, a lamp's, a vent's) lights the
// water along it and glows toward an eye that looks along it: shafts under the surface, a halo about a light. The
// particles' way, kUnderScatterWay clear ways (1/e), is the same water's: what they turn aside of a beam they keep
// going forward, so it takes nothing from what the eye sees through it (rt_water_view's own particles do that).
static const float kUnderBackscatter = 0.3f;
static const float kUnderForward = 0.75f;
static const float kUnderScatterWay = 0.5f;
float3 rt_under_scattered(float way, float3 v) {
    return rt_water_cover(way) * (rt_water_body() * kUnderBackscatter) * (g_sky_light.rgb + g_sun_light.rgb * v * rt_sun_into_water());
}
// How far a swimmer sees: near things stay clear, and past a quarter of the stage's clear way (kUnderSight; Beach Bowl's: seventy metres, Bonefin's
// ball twice that) they go over into the water's own light, as in the clearest sea. By the clear way alone Beach Bowl's sky, its clouds and rocks a
// hundred metres off stood sharp behind a swimmer, as behind glass. Of the way's power kUnderSightBend, so what is a few metres off loses nothing.
static const float kUnderSight = 0.25f, kUnderSightBend = 1.6f;
float rt_under_sight(float way) {
    return exp(-pow(max(way, 0.0f) / (kUnderSight * rt_water_clear()), kUnderSightBend));
}
// The light far water sends a swimmer along `look`: the water's own colour a little toward blue, never navy, under the stage's light (`v` the sun's
// share). What comes down through the water falls off with depth by kUnderDown of what a look loses on its way, so a look up ends in lighter water
// and a look down in darker: the sum of its light along the look, 1 / (1 - kUnderDown x the look's rise) of a level one's.
static const float3 kUnderFar = float3(2.4f, 4.0f, 3.4f);
static const float kUnderDown = 0.65f;
float3 rt_under_far(float3 v, float3 look) {
    const float rise = dot(g_up.xyz, g_up.xyz) > 0.25f ? dot(look, normalize(g_up.xyz)) : 0.0f;
    return rt_water_body() * kUnderFar * (g_sky_light.rgb + g_sun_light.rgb * v * rt_sun_into_water()) / (1.0f - kUnderDown * rise);
}
// The share of rt_under_far that the water sends over a way through which `sight` of a picture comes: the sum of its light as far as that way
// goes. By 1 - sight a look up to a near surface took more than twice the light the water on the way sends, and the surface lay under a pale wall.
float rt_under_sent(float sight, float3 look) {
    const float rise = dot(g_up.xyz, g_up.xyz) > 0.25f ? dot(look, normalize(g_up.xyz)) : 0.0f;
    return 1.0f - pow(max(sight, 0.0f), 1.0f - kUnderDown * rise);
}
float rt_under_sigma() {
    return 1.0f / (rt_water_clear() * kUnderScatterWay);
}
// Henyey-Greenstein times 4 pi: 1 for light that goes every way alike.
float rt_hg4pi(float cosine, float g) {
    const float d = 1.0f + g * g - 2.0f * g * cosine;
    return (1.0f - g * g) / (d * sqrt(d));
}

// What a clear thing lets through at its own thickness ("everything clear"),
// linear: lerp(white, its art's colour, k), k its record's tint keep (item word 15 bits 0-7: the review's share of its
// art's colour the light through it keeps), else its class's as its index says: crystal (index 1.7 and over) 0.12;
// ice its own absorption over its thickness (rt_ice.hlsli); other glass 0.1 and never under 0.85 luminance. `at`: the item's first byte in g_items.
// A clear thing's index (item word 15 bits 12-19, (ior - 1) x 100; 0: glass's 1.5).
float rt_clear_ior(uint at) {
    const uint ior_bits = g_items.Load(at + 60u) >> 12u & 255u;
    return ior_bits != 0u ? 1.0f + float(ior_bits) / 100.0f : 1.5f;
}
// A gem the game draws solid (core::rt_gem: glass, its tint whole): every ray meets it as a solid, and
// none that walks the blended draws meets it again.
bool rt_gem_solid(uint at) {
    return (g_items.Load(at + 44u) & 255u) == kClassGlass && (g_items.Load(at + 60u) & 255u) == 255u && rt_clear_ior(at) >= 1.7f;
}
// Falling water (hit_record.rs CLEAR_FALL): a clear sheet at water's own index and roughness, 1.33 and 0.03 (item
// word 15's index bits 33, word 11's roughness byte 8, as code-drawn water's); a bubble's film is 0.02.
bool rt_clear_fall(uint at) {
    return (g_items.Load(at + 60u) >> 12u & 255u) == 33u && (g_items.Load(at + 44u) >> 16u & 255u) == 8u;
}
// A star's body (a Power Star, a Grand Star, a Launch Star, Rainbow Mario; substances.tsv star, told by its record's depth of 6 5 3):
// it shows the game's picture of it, which is the light it gives, under a clear coat that mirrors what stands about it. The coat
// lies over that light and takes none of it: a star is as bright as the game has it, or brighter.
static const uint kRtStarScatter = 0x93028180u;  // the record's word 9 (pbr_shared_exponent of 6 5 3)
static const float kRtStarCoat = 0.06f;          // the coat's roughness
static const float kRtStarShine = 3.0f;          // its mirror's strength, of a plain coat's (4 % seen straight on)
bool rt_star(uint at) {
    const uint named = g_items.Load(at + 72u);
    return (named & kRtRecordFlag) != 0u && g_items.Load((named & ~kRtRecordFlag) * 64u + 36u) == kRtStarScatter;
}

// A clear thing's optics (item word 23, rt_record.h rt_look_of_record, from RTMT body and shine): the share of its face
// that its painted body covers, lit as a plain surface (body: 0
// the class's own, all clear: a jewel, a pane; the Ice Basa Basa 0.5, half clear); the gain on its sun's glint (shine,
// 0 to 16: 1 the class's own; a cage's panes 2, whose painted sheen showed against dark space).
struct RtOptics {
    float body;
    float shine;
};
RtOptics rt_optics(uint at) {
    const uint word = g_items.Load(at + 92u);
    const uint body = word >> 8u & 255u, shine = word >> 16u & 255u;
    RtOptics o;
    o.body = body != 0u ? float(body - 1u) / 254.0f : 0.0f;
    o.shine = shine != 0u ? float(shine - 1u) / 254.0f * 16.0f : 1.0f;
    return o;
}

// A clear thing's art under full light (item word 12) in linear light, held under 0.9 a channel as the hit shading holds
// an albedo.
// The clear layer's colour alpha (rt_surface.hlsl g_base for the second layer; rt_clear.hlsl, rt_transmit.hlsl): 0 the
// record's colour alone, kRtLayerOwn the mesh's own (its maps and vertex colour) with no alpha the game blends it by,
// from kRtLayerPaint to 1 the game's own colour (its program's, a code-drawn sea's) with that alpha from 0 to 1.
static const float kRtLayerOwn = 0.25f, kRtLayerPaint = 0.5f;
// A sheet of white the game blends over still water (a water record with a body: Freezeflame's ice slide): the share of
// the pixel its froth covers, from the alpha the surface pass wrote for it (0 for every other colour of the layer).
float rt_froth_cover(float layer_alpha) {
    return layer_alpha > 0.5f * (kRtLayerOwn + kRtLayerPaint) ? saturate((layer_alpha - kRtLayerPaint) / (1.0f - kRtLayerPaint)) : 0.0f;
}
// A code-drawn sea's own paint (rt_glue.cpp rt_sea_block): item word 23's flag, word 17 its block (a byte in g_items).
static const uint kRtOpticsSea = 1u << 31u;
// Item word 23 (rt_glue.cpp kRtOpticsDrawnOpaque): a clear layer's draw the game draws opaque, its alpha covering nothing.
static const uint kRtOpticsDrawnOpaque = 1u << 30u;
// Item word 23 of a solid (rt_glue.cpp kRtOpticsPastCopy): drawn after the copy of the frame a code-drawn sea shows
// through itself (an ocean ring's pipe), so not seen through that sea (rt_transmit.hlsl transmit_look).
static const uint kRtOpticsPastCopy = 1u << 29u;
static const uint kRtSeaPattern = 1u, kRtSeaSphere = 2u, kRtSeaVertexAlpha = 1u, kRtSeaEnvironment = 2u, kRtSeaMask = 4u;
float3 rt_clear_art(uint at) {
    const uint colour = g_items.Load(at + 48u);
    return min(rt_lin(float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f), 0.9f);
}
// A deep stone (core::kRtGemDeep: glass of a crystal's index, dyed whole, of little body: the rolling rock's ruby) is cut finer than its
// mesh: each triangle in kDeepCuts^2 small faces, each leaned its own way by kDeepLean. Laid by the triangle's own edges, they turn with
// the stone. `n` toward the eye, `p` the pixel's place in the eye's space; w the small face's own number, 0 to 1.
static const float kDeepCuts = 3.0f, kDeepLean = 0.45f, kDeepBodyMost = 0.3f;
bool rt_deep_stone(uint at) {
    return (g_items.Load(at + 60u) & 255u) >= 240u && rt_optics(at).body < kDeepBodyMost;
}
float4 rt_deep_cut(uint item, uint triangle_, float3 p, float3 n) {
    const uint at = g_at.x + item * kItemBytes;
    float3 place[3];
    if (triangle_ == 0xFFFFFFFFu || !triangle_corners_eye(RT_WIDE(g_items, at), RT_WIDE(g_items, at + 16u), g_items.Load(at + 40u), triangle_, place)) {
        return float4(n, 0.5f);
    }
    const uint3 cell = uint3(saturate(triangle_weights(place, p)) * (kDeepCuts - 1e-3f));
    const uint pick = rt_hash(triangle_ * 64u + cell.x * 16u + cell.y * 4u + cell.z);
    const float2 lean = float2(float(pick & 0xFFFFu), float(pick >> 16u)) / 32767.5f - 1.0f;
    const float3 along = normalize(place[1] - place[0] + 1e-6f);
    const float3 cut = normalize(n + kDeepLean * (lean.x * along + lean.y * cross(n, along))), look = normalize(p);
    // None turns its back to the eye.
    return float4(normalize(cut - look * max(dot(cut, look) + 0.15f, 0.0f)), float(rt_hash(pick) & 0xFFFFu) / 65535.0f);
}
// How much of its hue a clear cut stone shows: its tint keep over the clear law's whole one (rt_records.h kRtGemClear, kRtGemShown). A dyed
// stone's is over it (the ruby, a Star Bit): it stands as it is.
static const float kGemKeep = 0.65f;
float rt_gem_shown(uint at) {
    return min(float(g_items.Load(at + 60u) & 255u) / 255.0f / kGemKeep, 1.0f);
}
// The art a clear thing's body shows (rt_transmit.hlsl a gem's in-scatter albedo) (linear, held under 0.9 as an albedo): the record's where it carries a configured
// tint and no live program paints the pixel (rt_transmit.hlsl transmit_filter: the configured cast is the material's
// whole colour), else the pixel's own where the layer knows it, else the record's.
float3 rt_clear_body_art(uint at, float4 layer) {
    const bool configured = (g_items.Load(at + 60u) & 255u) != 0u;
    const bool live_paint = layer.a > 0.5f * (kRtLayerOwn + kRtLayerPaint);
    const bool own = layer.a > 0.5f * kRtLayerOwn && (live_paint || !configured);
    return own ? min(rt_lin(layer.rgb), 0.9f) : rt_clear_art(at);
}
// By a given art colour (linear): the pixel's own, as its program gives it (its maps and vertex colour: rt_transmit.hlsl
// takes the clear layer's), where the record's colour is the material's alone (rt_clear_through).
float3 rt_clear_through_art(uint at, float3 art_given) {
    const float3 art = max(art_given, 0.002f);
    const float ior = rt_clear_ior(at);
    const uint keep = g_items.Load(at + 60u) & 255u;
    if (ice_by_index(ior)) {
        return ice_through(clamp(rt_finite(asfloat(g_items.Load(at + 68u))), 0.0f, 1000.0f));  // ice takes what ice takes, whatever its paint
    }
    const float k = keep != 0u ? float(keep) / 255.0f : ior >= 1.7f ? 0.12f : 0.1f;
    float3 through = lerp(float3(1.0f, 1.0f, 1.0f), art, k);
    if (keep == 0u && ior < 1.7f) {
        // Clear glass keeps at least 0.85 of white's luminance: what it takes, scaled down to that.
        const float lum = dot(through, float3(0.2126f, 0.7152f, 0.0722f));
        through = lum < 0.85f ? 1.0f - (1.0f - through) * (0.15f / max(1.0f - lum, 1e-4f)) : through;
    }
    return through;
}
float3 rt_clear_through(uint at) {
    const uint colour = g_items.Load(at + 48u);
    return rt_clear_through_art(at, rt_lin(float3(float(colour & 255u), float(colour >> 8u & 255u), float(colour >> 16u & 255u)) / 255.0f));
}
// What one face of a clear thing passes: half its body (the square root of its through-colour) and half of what a
// clear sheet of its index passes, the light reflected between its two faces counted (Stokes: a sheet passes
// (1 - R) / (1 + R), R = ((n - 1) / (n + 1))^2 head on): glass 0.961 a face, crystal 1.78 0.924, a bubble 1.33 0.990.
// By 1 - R a face, a sheet's inner reflections lost, a crystal cage passed 0.85 of the sun before its tint and the
// star ball inside it read dim (L-CRY-sdcage); a clear crystal sheet now passes 0.854, glass 0.923.
float rt_sheet_face(float n) {
    const float r = (n - 1.0f) / (n + 1.0f);
    const float reflected = r * r;
    return sqrt((1.0f - reflected) / (1.0f + reflected));
}
float3 rt_clear_face(uint at) {
    return sqrt(rt_clear_through(at)) * rt_sheet_face(rt_clear_ior(at));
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
// its Jacobian is I + c H (H the waves' curvature there, rt_sea.hlsli sea_curvature) and
// the light on the bed is 1 / |det(I + c H)|: bright lines where the waves focus it, darker between, its mean 1.
// It fades in over the first 40 units (no lines on a wet shore) and out with the water's clear way (deep beds take
// the light even). Waves shorter than the sun's disc at that depth focus nothing that shows (the footprint).
static const float kCausticMost = 4.0f;
// Lines finer than kCausticDrawn of the finest wave drawn there are not drawn (rt_transmit.hlsl bed_caustic); kCausticShown of the
// lines' light is moved, the rest lies even (the owner, 12-22: softer lines).
static const float kCausticDrawn = 1.2f;
static const float kCausticShown = 0.75f;
// Below this the lines are drawn as here. By the whole depth the sun's own width and the waves' crossing leave a bed forty metres down no line at all,
// and Beach Bowl's and Bonefin's sand lay in an even light.
static const float kCausticDeep = 1000.0f;
// Set where the sun's visibility goes on into a filter (rt_sun.hlsl): the waves' lines left out of it. They run, and what holds a share of
// the light between 0 and 1 and averages it over its history made an even grey of them, dimmer than the sun they gather. Who
// shades the pixel lays them on after, whole (rt_apply.hlsl sun_lines).
static bool g_sun_even = false;
// `at_ray`: the place met, by the ray (a ring's hit has no triangle of the item's to read: rt_hit_triangle). `drawn`: the width of the
// pixel that sees the bed there (0: a ray's hit, not known).
float caustic_there(uint item, uint triangle_, float2 where_, float3 at_ray, float depth, float drawn) {
    const uint at = g_at.x + item * kItemBytes;
    const uint4 first = RT_WIDE(g_items, at), second = RT_WIDE(g_items, at + 16u);
    const bool ring = rt_ring_hit(triangle_);
    if ((!ring && first.z >= kMeshNone) || !(depth > 0.0f)) {
        return 1.0f;
    }
    const float fade = kCausticShown * exp(-depth / rt_water_clear()) * smoothstep(0.0f, 40.0f, depth);
    if (!(fade > 1e-3f)) {
        return 1.0f;
    }
    // The surface's point and normal in the eye's space, then the waves' world (rt_wave_world: the surface's field).
    float3 at_eye = at_ray, n_eye;
    if (ring) {
        n_eye = rt_ring_normal(triangle_, at_ray);
    } else {
        const uint stream = g_items.Load(at + 40u);
        const uint arena = first.z;
        const uint base = mesh_at(arena);
        const uint3 corner = triangle_corners(first, second, triangle_);
        float3 q[3];
        // The last corner's rows place the surface (as the loop over the corners kept them before).
        const uint row = vertex_rows3(arena, base, second.w, stream, corner).z;
        const float4 r0 = asfloat(RT_WIDE(g_rows, row)), r1 = asfloat(RT_WIDE(g_rows, row + 16u)), r2 = asfloat(RT_WIDE(g_rows, row + 32u));
        uint3 w0, w1, w2;
        arena_words3(arena, base + second.z + corner * 12u, w0, w1, w2);
        q[0] = asfloat(w0);
        q[1] = asfloat(w1);
        q[2] = asfloat(w2);
        const float3 at_mesh = q[0] * (1.0f - where_.x - where_.y) + q[1] * where_.x + q[2] * where_.y;
        const float3 n_mesh = cross(q[1] - q[0], q[2] - q[0]);
        if (!(dot(n_mesh, n_mesh) > 1e-18f)) {
            return 1.0f;
        }
        const float4 hm = float4(at_mesh, 1.0f);
        at_eye = float3(dot(r0, hm), dot(r1, hm), dot(r2, hm));
        n_eye = float3(dot(r0.xyz, n_mesh), dot(r1.xyz, n_mesh), dot(r2.xyz, n_mesh));
    }
    if (!(dot(n_eye, n_eye) > 1e-18f)) {
        return 1.0f;
    }
    const float deep = min(depth, kCausticDeep);
    g_sea_smooth = true;
    const float3 h = sea_curvature(sea_water(triangle_, g_items.Load(at + 60u), deep), rt_wave_world(at_eye), rt_world_dir(normalize(n_eye)),
                                   max(2.0f * g_sun.w * deep, kCausticDrawn * drawn), deep);
    g_sea_smooth = false;
    const float c = deep * (1.0f - 1.0f / 1.333f);
    const float det = (1.0f + c * h.x) * (1.0f + c * h.z) - c * c * h.y * h.y;
    const float focus = min(1.0f / max(abs(det), 1.0f / kCausticMost), kCausticMost);
    return lerp(1.0f, focus, fade);
}

// Aerated water: a waterfall's sheet, foam, spray (NEBULA_HIT class 10; and falling water the old cook made clear glass
// at index 1.33 and roughness 8: rt_clear_fall). Never a metre of sea: a veil kFoamVeil units through where its art
// leaves gaps; its pixels are reactive for the upscalers. Its class: rt_frame.hlsli kClassWaterFoam. A fall is water,
// its shine by its aeration as its white water is (water_optics.hlsli fall_roughness): the clear stretches mirror the sky,
// the cliffs and the sun's glint, the foam glints as wet droplets do, and both move down with the flow.
static const float kFoamVeil = 18.0f;  // units at normal incidence (10 to 25: a fall's clear gaps)
static const float kFoamReactive = 0.85f;

static const uint kItemAdds = 1u << 27u;  // rt_glue.cpp kRtItemAdds: blend add, destination factor one, not a clear class
// `on_water`: the ray leaves from a water surface (the second layer's water): the point is on the water, never under
// it, so a layer the ray meets (the next crest of its own waves, the sheet it is drawn twice as) is a face crossed
// and no way under water.
float3 let_through_from(float3 origin, float3 direction, float reach, bool on_water, out float first) {
    first = -1.0f;
    if ((g_more.z & kRtHasTints) == 0u) {
        return float3(1.0f, 1.0f, 1.0f);  // nothing in the scene does
    }
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    NEBULA_RAY_QUERY(RAY_FLAG_FORCE_NON_OPAQUE) query;
    query.TraceRayInline(g_scene, RAY_FLAG_FORCE_NON_OPAQUE, kMaskBlended, ray);
    float3 tint = float3(1.0f, 1.0f, 1.0f);
    // The four nearest layers the ray passes: rgb what one lets through, a its distance. The walk offers faces in an order
    // no specification fixes, so the first four offered could be other layers after a structure was built again (audit D3).
    float4 layer[4];
    uint held = 0u, water_slot = 4u;  // water_slot: where the one layer of water stands (4: none)
    float water_first = 3.0e38f;      // the nearest water face
    // The way the ray runs inside water: its water layers' count (hits within kWaterLayer of a layer met
    // are that layer) and the nearest and farthest.
    uint waters = 0u;
    float water_near = 3.0e38f, water_far = 0.0f;
    // The water face it counts (the nearest): its caustic read after the walk, once, not inside the walk's candidate
    // loop (RTQA-051: the waves' curvature and the face's corners inlined in every ray query's traversal of it).
    uint caustic_item = 0xFFFFFFFFu, caustic_triangle = 0u, caustic_instance = 0u;
    float2 caustic_where = float2(0.0f, 0.0f);
    float caustic_t = 0.0f;
    while (query.Proceed()) {
        const uint item = rt_hit_item(query.CandidateInstanceID());
        const uint at = g_at.x + item * kItemBytes;
        if ((g_items.Load(at + 4u) & kItemAdds) != 0u || (g_items.Load(at + 56u) >> 25u & 1u) != 0u) {
            continue;  // light added, or a body that is a lamp of the list (word 14: a glowing ring, a halo): light throws no shadow
        }
        if (rt_gem_solid(at)) {
            continue;
        }
        const uint class_ = g_items.Load(at + 44u) & 255u;
        float3 passes = float3(1.0f, 1.0f, 1.0f);
        float t = query.CandidateTriangleRayT();
        if (class_ == kClassGlass) {
            // The body's transmittance (its class's through-colour), half a body a face, and 1 - F a face
            // by its index.
            passes = rt_clear_face(at);
        } else if (class_ == kClassWater) {
            if (waters == 0u || (abs(t - water_near) > kWaterLayer && abs(t - water_far) > kWaterLayer)) {
                ++waters;
                water_near = min(water_near, t);
                water_far = max(water_far, t);
            }
            first = first < 0.0f ? t : min(first, t);
            if (t < water_first) {
                water_first = t;
                caustic_item = item;
                caustic_triangle = query.CandidatePrimitiveIndex();
                caustic_instance = query.CandidateInstanceIndex();
                caustic_where = query.CandidateTriangleBarycentrics();
                caustic_t = on_water ? 0.0f : t;
                if (water_slot < 4u) {
                    layer[water_slot].a = t;
                }
            }
            if (water_slot < 4u) {
                continue;  // the water is counted once
            }
            t = water_first;
            passes = 0.98f.xxx;  // 1 - F head on; its caustic after the walk
        } else if (class_ == kClassWaterFoam) {
            // A fall's veil: its water and the half its droplets scatter away.
            passes = 0.5f * rt_water_absorb(kFoamVeil);
        } else if (class_ == kClassTranslucent && g_items.Load(at + kItemPaint) == 0u) {  // a stain is on its surface: it shades nothing
            passes = (1.0f - 0.5f * smoothstep(0.4f, 0.6f, alpha_there(item, query.CandidatePrimitiveIndex(),
                                                                       query.CandidateTriangleBarycentrics()))).xxx;
        } else {
            continue;
        }
        first = first < 0.0f ? t : min(first, t);
        uint slot = held;
        if (held == 4u) {
            slot = 0u;
            [unroll] for (uint k = 1u; k < 4u; ++k) {
                slot = layer[k].a > layer[slot].a ? k : slot;
            }
            if (!(t < layer[slot].a)) {
                continue;
            }
        } else {
            ++held;
        }
        water_slot = slot == water_slot ? 4u : water_slot;
        water_slot = class_ == kClassWater ? slot : water_slot;
        layer[slot] = float4(passes, t);
    }
    [unroll] for (uint k = 0u; k < 4u; ++k) {
        if (k < held) {
            tint *= layer[k].rgb;
        }
    }
    // The caustics with the clear layer: the counted water face's, none where four layers lie nearer than any water.
    caustic_item = water_slot < 4u ? caustic_item : 0xFFFFFFFFu;
    if (!g_sun_even && caustic_item != 0xFFFFFFFFu && rt_part(kPartTransmit) >= 2u) {
        tint *= caustic_there(caustic_item, rt_hit_triangle(caustic_instance, caustic_triangle), caustic_where,
                              origin + direction * caustic_t, caustic_t, 0.0f);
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

// Whether anything of `mask` but the items of slot `own` (0xFFFFFFFF: none passed over) stands on the ray before `reach`. With `body` (a
// light's shadow), of that slot the items that glow this frame (item word 14 bit 25) are passed over: a light is one a model, made of its
// glowing parts (rt_walk.cpp rt_emitter), and the model's other parts (the rock about a lava sea) shadow it. Inside the light's own sphere
// they are the source itself, and there no such ray goes: it ends where it enters the sphere (rt_body_light.hlsli rt_short_of_light). Without
// `body`, every item of the slot (a clump's sun ray).
// The first hit ends it, found by the hardware alone: the ray's shader is asked at what may let it through and nowhere else. That is a
// cutout (there only where its texture is: a railing's holes let the lamp through) and a lamp's own body, which the scene marks so
// (rt_walk.h rt_placed_as). Of a clump's sun ray every hit is asked, which needs no mark.
static float s_shadow_at = -1.0f;  // how far the last walk went to what stopped it; under 0: nothing did
bool shadow_walk(float3 origin, float3 direction, float reach, uint mask, uint own, bool body) {
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.0f;
    ray.TMax = reach;
    const bool any_own = own != 0xFFFFFFFFu;
    const uint flags = any_own && !body ? RAY_FLAG_FORCE_NON_OPAQUE : any_own || (mask & kMaskCutout) != 0u ? RAY_FLAG_NONE : RAY_FLAG_FORCE_OPAQUE;
    NEBULA_RAY_QUERY(RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH) query;
    query.TraceRayInline(g_scene, flags, mask, ray);
    while (query.Proceed()) {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) {
            continue;
        }
        const uint id = query.CandidateInstanceID();
        const uint at = g_at.x + rt_hit_item(id) * kItemBytes;
        const bool passed = any_own && g_items.Load(at) == own && (!body || (g_items.Load(at + 56u) >> 25u & 1u) != 0u);
        if (!passed && ((rt_hit_kind(id) & kKindCutout) == 0u ||
                        cutout_there(rt_hit_item(id), query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics(),
                                     ray.Origin + ray.Direction * query.CandidateTriangleRayT()))) {
            query.CommitNonOpaqueTriangleHit();
            query.Abort();
        }
    }
    const bool stopped = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    s_shadow_at = stopped ? query.CommittedRayT() : -1.0f;
    return stopped;
}

// What an emitter adds at a surface unshadowed, as a share of the surface's own colour: its intensity over the
// distance squared and its own size squared, by the surface's facing max(n.l, 0) (no wrap),
// ending at its reach without a step. Nothing on the thing it belongs to (`self`: the receiver's slot where it
// is a light's body, 0xFFFFFFFF none: a light of no body, slot NEBULA_NONE32, is no receiver's own) nor past its reach.
// `place`: the light's centre and radius, for where its shadow ray ends (rt_short_of_light), that ray's spread
// (rt_toward_light) and a highlight's widening, a disc's too.
// A lamp's beam (rt_emitters.h kRtEmitterBeam): lit from the disc's point over the surface, along its way only, as
// wide as the disc and the spread (its kind word's bits 16-31, 1/4096 each) a unit along it, with an edge that softens
// with the distance (an extended source's penumbra: kBeamEdge of its width there, kBeamSpread of the way past the
// disc), fading to its reach as (1 - (d / reach)^2)^2; its colour the share it adds at the disc, at any distance in a
// beam with no spread (a searchlight's light runs on parallel), over the cone's width squared in one with a spread (a
// headlamp's spreads as it goes).
static const uint kRtEmitterBeam = 3u;
static const float kBeamEdge = 0.15f, kBeamSpread = 0.06f;
// A spotlight (rt_emitters.h kRtEmitterSpot): a lamp's light and falloff, whole within its inner cone about its way and
// none past its outer (kind word bits 16-23 and 24-31, kSpotAngleStep degrees each), smooth between.
static const uint kRtEmitterSpot = 4u;
static const float kSpotAngleStep = 90.0f / 255.0f;
// A beam's or a spot's way (its shape word's bits 4-31: octahedral, 14 bits each).
float3 emitter_way(uint shape) {
    float3 n = float3(float2(shape >> 4u & 0x3FFFu, shape >> 18u) * (2.0f / 16383.0f) - 1.0f, 0.0f);
    n.z = 1.0f - abs(n.x) - abs(n.y);
    const float fold = saturate(-n.z);
    n.xy += float2(n.x >= 0.0f ? -fold : fold, n.y >= 0.0f ? -fold : fold);
    return normalize(n);
}
#include "rt_strand.hlsli"
RtSegment rt_segment(uint n) {  // after the emitters, 32 bytes each (rt_walk.cpp)
    const uint at = g_glow.x + g_glow.w * 48u + n * 32u;
    const float4 a = asfloat(RT_WIDE(g_drops, at)), b = asfloat(RT_WIDE(g_drops, at + 16u));
    RtSegment segment;
    segment.middle = a.xyz;
    segment.half_ = a.w;
    segment.way = b.xyz;
    segment.share = b.w;
    return segment;
}
// `self`: the slot whose lamps light nothing here (none: 0xFFFFFFFF). Its bit 31 set: the slot in its low bits is lit
// by its lamps but those inside its body (shape bit 3 on a sphere, kRtShapeOwnBody: a being's own glow).
static const uint kSelfOnlyOwnBody = 0x80000000u, kShapeOwnBody = 8u;
// A strand of the list (rt_emitters.h kRtEmitterStrand: a glowing line): its segments, its thickness and its reach squared (its colour.w is its
// bound, which goes past its reach), and whether it is `self`'s own, which lights nothing there.
struct RtLine {
    uint first, count;
    float r2, reach2;
    bool own;
};
RtLine emitter_line(uint emitter, uint kind_word, float thick, float bound, uint slot, uint self) {
    const uint shape = g_drops.Load(emitter + 40u);
    const float reach = max(bound - float(shape >> 16u) * kRtStrandBoundStep, 0.0f);
    RtLine line_;
    line_.first = shape & 0xFFFFu;
    line_.count = rt_strand_count(kind_word);
    line_.r2 = thick * thick;
    line_.reach2 = reach * reach;
    line_.own = self != 0xFFFFFFFFu && slot == (self & ~kSelfOnlyOwnBody) && (self & kSelfOnlyOwnBody) == 0u;
    return line_;
}
float3 emitter_light(uint emitter, float3 at, float3 facing, uint self, out float4 place, out uint slot) {
    place = asfloat(RT_WIDE(g_drops, emitter));
    const float4 colour = asfloat(RT_WIDE(g_drops, emitter + 16u));
    // Out of reach from every point of its own body (its nearest is no nearer than its middle less its radius): nothing, its other
    // words unread. A tile's list holds each light whose reach covers the tile in the picture, at any depth.
    {
        const float3 middle = place.xyz - at;
        const float most = place.w + colour.w;
        [branch] if (dot(middle, middle) > most * most) {
            slot = 0xFFFFFFFFu;
            return float3(0.0f, 0.0f, 0.0f);
        }
    }
    slot = g_drops.Load(emitter + 32u);
    const uint kind_word = g_drops.Load(emitter + 36u);
    // A strand: its whole line's light (rt_strand.hlsli). `place`: the sphere at its brightest point for this face.
    [branch] if ((kind_word & 0xFFFFu) == kRtEmitterStrand) {
        const RtLine line_ = emitter_line(emitter, kind_word, place.w, colour.w, slot, self);
        const RtStrandLight strand = rt_strand_light(line_.first, line_.count, at, facing, line_.r2, line_.reach2, kRtStrandRayFine);
        place = float4(at + strand.to, rt_strand_thick(strand.to, facing, place.w));
        return line_.own ? float3(0.0f, 0.0f, 0.0f) : colour.rgb * strand.share;
    }
    const bool beam = (kind_word & 0xFFFFu) == kRtEmitterBeam;
    const float beam_spread = beam ? float(kind_word >> 16u) * (1.0f / 4096.0f) : 0.0f;
    float beam_share = 1.0f;
    // A disc (a glowing mesh's kind 1, its word 40 bits 0-2 = 5): lit from its point nearest the surface (Karis 2013,
    // area lights' representative point), by its own cosine there, one-sided unless bit 3. The centre stays `place`:
    // a sphere or a spread about the nearest point would leave up to half the disc out and take its far side as a
    // blocker.
    float3 lit_from = place.xyz;
    float disc_cosine = 1.0f;
    const uint shape = g_drops.Load(emitter + 40u);
    if ((kind_word & 0xFFFFu) == kRtEmitterSpot) {
        const float3 out_way = at - place.xyz;
        const float c = dot(out_way, emitter_way(shape)) * rsqrt(max(dot(out_way, out_way), 1e-4f));
        const float inner = cos(radians(float(kind_word >> 16u & 255u) * kSpotAngleStep));
        const float outer = cos(radians(float(kind_word >> 24u) * kSpotAngleStep));
        disc_cosine = smoothstep(outer, max(inner, outer + 1e-3f), c);
    }
    if ((g_drops.Load(emitter + 36u) == 1u && (shape & 7u) == 5u) || beam) {
        const float3 n = emitter_way(shape);
        const float3 off = at - place.xyz;
        float3 across = off - dot(off, n) * n;
        const float wide = length(across);
        across *= wide > place.w ? place.w / wide : 1.0f;
        lit_from += across;
        const float3 back = at - lit_from;
        const float c = dot(back, n) * rsqrt(max(dot(back, back), 1e-4f));
        disc_cosine = beam ? 1.0f : (shape & 8u) != 0u ? abs(c) : max(c, 0.0f);
        if (beam) {
            const float along = dot(off, n);
            const float width = place.w + beam_spread * max(along, 0.0f);
            const float soft = kBeamEdge * width + kBeamSpread * max(along, 0.0f);
            const float reach = max(colour.w, 1.0f);
            const float spread_over = place.w / max(width, 1e-3f);
            beam_share = along > 0.0f ? (1.0f - smoothstep(width - soft, width + soft, wide)) * rt_reach_window(along * along, reach * reach) *
                                            spread_over * spread_over
                                      : 0.0f;
        }
    }
    const float3 to = lit_from - at;
    const float far2 = dot(to, to);
    // Within its reach only (a reach of 0 lights nothing, so the window's division never sees 0).
    const bool own_body = (shape & 7u) == 0u && (shape & kShapeOwnBody) != 0u;
    const bool on_self = self != 0xFFFFFFFFu && slot == (self & ~kSelfOnlyOwnBody) && ((self & kSelfOnlyOwnBody) == 0u || own_body);
    if (on_self || !(far2 < colour.w * colour.w)) {
        return float3(0.0f, 0.0f, 0.0f);
    }
    const float facing_it = max(dot(facing, to) * rsqrt(max(far2, 1e-4f)), 0.0f);
    if (beam) {
        return colour.rgb * (facing_it * beam_share);
    }
    return colour.rgb * rt_lamp_falloff(far2, place.w * place.w, colour.w * colour.w) * (facing_it * disc_cosine);
}
// What an emitter adds to the air at `at`, which faces no way: a lamp as if faced (its n.l 1), a strand's whole line. `toward` the way to it.
float3 emitter_light_in_air(uint emitter, float3 at, out float3 toward, out float4 place, out uint slot) {
    const float4 middle = asfloat(RT_WIDE(g_drops, emitter));
    toward = middle.xyz - at;
    const uint kind_word = g_drops.Load(emitter + 36u);
    [branch] if ((kind_word & 0xFFFFu) == kRtEmitterStrand) {
        place = middle;
        slot = g_drops.Load(emitter + 32u);
        const float4 colour = asfloat(RT_WIDE(g_drops, emitter + 16u));
        if (dot(toward, toward) > colour.w * colour.w) {
            return float3(0.0f, 0.0f, 0.0f);
        }
        const uint shape = g_drops.Load(emitter + 40u);
        const float reach = max(colour.w - float(shape >> 16u) * kRtStrandBoundStep, 0.0f);
        const RtStrandLight strand = rt_strand_air(shape & 0xFFFFu, rt_strand_count(kind_word), at, place.w * place.w, reach * reach);
        toward = strand.to;
        place.xyz = at + strand.to;
        return colour.rgb * strand.share;
    }
    // Facing the light: all of it. emitter_light takes a unit facing (its n.l); the way itself was the distance
    // times n.l, every lamp in the air as many times too bright as it was units away.
    const float far2 = dot(toward, toward);
    return emitter_light(emitter, at, far2 > 1e-8f ? toward * rsqrt(far2) : float3(0.0f, 0.0f, 0.0f), 0xFFFFFFFFu, place, slot);
}

// ---- The surface images (rt_surface.hlsl writes them; every later pass reads them) ----
// S.guide   r eye distance, g and b the object's slot in two parts (each whole in a half float), a the smooth normal
//           packed (rt_pack_normal; 0: no surface: every later pass leaves the pixel)
// S.normal  rg the smooth normal, ba the geometric normal, each on the octahedral map (rt_oct)
// S.motion  xy the point's move in pixels to where it was, z its eye distance there (0: unknown), w the lift: how far
//           along the geometric normal the smooth surface's point lies (a ray leaves from at + n * (skin + lift))
// S.material r roughness, g metal, b class (low 4 bits) and flags (high 4: 16 lit, 32 emissive, 64 a painted
//           reflection, 128 drawn from both sides), a how far its own relief (a height map) shades it from the sun
// S.base    rgb the surface's colour under full light (the record's colour by its first map), a its alpha

// A pixel's surface as the surface pass left it.
struct RtSurface {
    float away;        // eye distance
    float3 at;         // the eye-space place
    float3 smooth_;    // the shading normal, toward the eye
    float3 normal;     // the geometric normal, toward the eye
    float lift;        // the smooth surface's point over `at` along the geometric normal (S.motion.w)
    uint slot;         // the object's slot
    float skin;        // how far off the surface a ray leaves (the depth's steps grow with distance)
    float3 origin;     // where a ray toward a light leaves from on the lit side, its whole lift taken (rt_origin_toward: a ray's own part)
};

// The opaque layer's place comes from the depth at full precision; the blended layer's (which has no depth of its own)
// from the guide's distance, a half float; a pixel on the water's rings from its word, which holds the ray's own. By the guide's
// the far sea's places stood a unit off in steps, every other pixel's under its wave: its mirror met the bed.
RtSurface rt_surface(int2 pixel, float4 guide, float4 normals, float lift) {
    RtSurface s;
    const float2 centre = float2(pixel) + 0.5f;
    if (rt_second_layer()) {
        const uint word = g_item_map.Load(int3(pixel, 0)).y;
        s.away = word != kItemNoTriangle && (word & kVisRingHit) != 0u ? asfloat(word & ~kVisRingHit) : guide.r;
    } else {
        s.away = -rt_eye_z(g_depth, g_depth_map.Load(int3(pixel, 0)));
    }
    s.at = rt_eye_ray(g_ray, centre) * s.away;
    s.smooth_ = rt_unoct(normals.rg);
    s.normal = rt_unoct(normals.ba);
    s.lift = lift;
    s.slot = uint(guide.g) + uint(guide.b) * 1024u;
    s.skin = max(0.003f * s.away, 0.5f);
    // As rt_start (rt_shade.hlsli): by what the place is not known to, then by the floats' own steps. The skin was 0.3 % of
    // the distance: 30 units at 100 m, past any sheet, step or toe thinner than that.
    const float3 smooth_at = s.at + s.normal * s.lift;
    s.origin = offset_ray(smooth_at + s.normal * (length(smooth_at) / 131072.0f + 1.0f / 128.0f), s.normal);
    return s;
}
// The same for a ray toward `way` (unit): with the part of the lift that ray needs (rt_offset.hlsli lift_toward).
float3 rt_origin_toward(RtSurface s, float3 way) {
    const float3 from = s.at + s.normal * lift_toward(s.lift, dot(s.normal, way), s.away);
    return offset_ray(from + s.normal * (length(from) / 131072.0f + 1.0f / 128.0f), s.normal);
}

#endif
