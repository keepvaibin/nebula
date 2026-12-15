// SPDX-License-Identifier: GPL-3.0-only
// What every program shares: the view, the composed rows, the instance table, lights, fog's forms and the output variants.
// A program is one stage: programs/v*.hlsl and p*.hlsl (crates/nebula-import/src/cook/programs.rs) and the written ones
// beside this file. Bindings: b0 the view, b1 a generated vertex stage's material constants, b2 a generated pixel stage's
// and both stages' of a written program, b3 the draw's root constants, t16 the composed rows, t17 the instance table;
// the textures and samplers: TEX/SAMP below (every texture at t0 and every sampler at s0 in space1, the draws' lists at
// t18; or, under NEBULA_BOUND_TABLES, the draw's own table at t0 and s0 of NEBULA_TABLE_SLOTS maps).
// Vulkan sets (shader_compile_vk.cpp kDrawBindings): set 0 b0-b2 at bindings 0-2 (dynamic), t16 at 3, t17 at 4, t18 at 5
// (storage buffers); set 1 binding 0 the images (t0, space1 or the bound t0); set 2 binding 0 the samplers (s0, space1 or
// the bound s0); b3 the push constants. The compiler defines NEBULA_VULKAN, and on a device without descriptor indexing
// NEBULA_BOUND_TABLES with NEBULA_TABLE_SLOTS; otherwise the arrays are runtime-sized.
//
// Output variants (defines): NATIVE_REACTIVE (SV_Target1: the reactive mask), NATIVE_LAYER (with NATIVE_REACTIVE: the
// effects layer's colour and transmission at SV_Target2-3), NATIVE_MOTION (SV_Target1: the motion vector), NATIVE_VIS
// (with NATIVE_MOTION, SV_Target2: the visibility buffer's word, below), NATIVE_SAMPLE (inputs per sample: an alpha
// test decides each sample of a multisampled target).

#ifndef PROGRAM_HLSLI
#define PROGRAM_HLSLI

#include "nebula_limits.hlsli"

cbuffer View : register(b0) {
    row_major float4x4 projection;
    float4 motion_prev_proj[2];
    float4 motion_params;      // xy the jitter, z this frame's half viewport, w last frame's
    float4 line_point_raster;  // the viewport's width and height in pixels, the half line width and half point size
    float3 view_sky_up;        // the player's up in eye space, unit length
    uint view_flags;           // bit 0 view_sky_up known, bit 1 enhanced, bit 2 wide target, bit 3 the effects' light (particle.hlsl)
    float4 view_scale;         // x: the frame scale; y: particles' time in this frame; z: their time in the frame before
    float4 view_map_bias;      // the level bias a map's frame bias kind adds (BIAS): x the scene's, y the lines'
};

cbuffer Draw : register(b3) {
    uint draw_first_instance;
    uint draw_flags;
    float draw_half_line;   // a widened line's half width in pixels
    float draw_half_point;  // a widened point's half size in pixels
    uint draw_table;        // the draw's first entry in draw_tables
    // NEBULA_BOUND_TABLES: each map's frame bias kind, two bits a map from map 0; else the first entry of the target
    // slots in draw_tables (MAP_AT).
    uint draw_maps;
    // The draw's first frame list item from 1 (0: it names none): NATIVE_VIS's word (gpu::DrawRoot::vis_item).
    uint draw_vis_item;
    uint draw_wrap;  // how far light comes round the mesh's bends inside it, 0 for most (program_lit.hlsli enh_wrap; gpu::DrawRoot::wrap)
#if NEBULA_VIEW_FORMS
    // Direct3D 11, whose views cannot repeat a channel: each map's channel form, four bits a map from map 0 (x maps 0-7,
    // y 8-15): 0 rgba, 1 aaaa, 2 rrrr, 3 rgb with alpha one, 4 rrrg (d3d11 TextureBackend::write_view).
    uint2 draw_forms;
#endif
};

StructuredBuffer<float4> rows : register(t16);
StructuredBuffer<uint4> instances : register(t17);  // row base, last frame's row base, light base, world row base

// The draw's textures: TEX(n) and SAMP(n) are its n-th map and that map's sampler, n a number from 0 to 15. TEX(n).Sample
// adds the frame's part of the map's level bias (BIAS(n): the renderer's SamplerFrameBias, kept out of the sampler so
// dynamic resolution and the upscaler make no new samplers); SAMPLE_MAP(n, uv) is the same for an n that is not a number.
#if NEBULA_BOUND_TABLES
// Devices without descriptor indexing (Vulkan), Metal without texture arrays, Direct3D 11: the draw's own table of
// NEBULA_TABLE_SLOTS maps, bound per draw.
#ifndef NEBULA_TABLE_SLOTS
#error NEBULA_BOUND_TABLES needs NEBULA_TABLE_SLOTS
#endif
Texture2D tex[NEBULA_TABLE_SLOTS] : register(t0);
SamplerState samp[NEBULA_TABLE_SLOTS] : register(s0);
#define MAP_AT(n) tex[n]
#define SAMP(n) samp[n]
#define BIAS_KIND(n) ((draw_maps >> (2u * (n))) & 3u)
#else
// Every texture and sampler in one array each, bound once; the draw's list holds each map's places in them (x the
// texture, y the sampler), the same for every pixel of the draw.
// Unbounded on both back ends: Direct3D 12 binds the descriptor heap, and in SPIR-V they are OpTypeRuntimeArray
// (capability RuntimeDescriptorArray) over the image and sampler sets, whose lengths the renderer chooses.
Texture2D gTextures[] : register(t0, space1);
SamplerState gSamplers[] : register(s0, space1);
// The sampler's place is y's low 30 bits, the map's frame bias kind its top two (gpu::kTableBiasShift).
StructuredBuffer<uint2> draw_tables : register(t18);
// A map that names a target (x's top bit, core::kTargetMap) reads its picture's place in the frame's target slots, at
// draw_maps plus the target's number: the list stands while the target's pictures move (core::TargetSlots).
uint map_slot(uint x) { return x >= 0x80000000u ? draw_tables[draw_maps + (x & 0x7FFFFFFFu)].x : x; }
#define MAP_AT(n) gTextures[map_slot(draw_tables[draw_table + (n)].x)]
#define SAMP(n) gSamplers[draw_tables[draw_table + (n)].y & 0x3FFFFFFFu]
#define BIAS_KIND(n) (draw_tables[draw_table + (n)].y >> 30u)
#endif
// TABLE_BIAS(n): map n's own level bias (the game's, a replacement's), where the sampler does not add it: Metal on a
// device that takes MTLSamplerDescriptor.lodBias and ignores it, or before macOS 26 and iOS 26 (renderer_mtl_draw.mm
// sampler_takes_lod_bias). The draw's sampler table holds the sixteen biases at t18, and draw_flags bit 11
// (gpu::kDrawTableBias) says it does; the bias is added before the sampler's level clamp, as a sampler's bias is.
// Only Metal's bound-table form declares it (NEBULA_METAL_TABLE_BIAS: the Apple build's programs, compile_programs.py
// GALAXY_PROGRAMS_METAL, and Metal's mod programs): Vulkan's bound tables have no binding at t18, and Vulkan, Direct3D
// and the array forms take the bias in their samplers, so their programs keep BIAS(n) as it was, byte for byte.
#define KIND_BIAS(n) (BIAS_KIND(n) == 1u ? view_map_bias.x : BIAS_KIND(n) == 2u ? view_map_bias.y : 0.0)
#if NEBULA_BOUND_TABLES && defined(NEBULA_METAL_TABLE_BIAS)
StructuredBuffer<float> table_bias : register(t18);
#define TABLE_BIAS(n) ((draw_flags & 0x800u) != 0u ? table_bias[n] : 0.0)
#define BIAS(n) (TABLE_BIAS(n) + KIND_BIAS(n))
#else
#define BIAS(n) KIND_BIAS(n)
#endif
// FORM(n, c): what map n read as c gives through its view's channels (the view's own swizzle elsewhere).
#if NEBULA_VIEW_FORMS
float4 nebula_form(uint n, float4 c) {
    const uint form = ((n < 8u ? draw_forms.x : draw_forms.y) >> (4u * (n & 7u))) & 15u;
    return form == 1u ? c.aaaa : form == 2u ? c.rrrr : form == 3u ? float4(c.rgb, 1.0) : form == 4u ? c.rrrg : c;
}
#define FORM(n, c) nebula_form(n, c)
#else
#define FORM(n, c) (c)
#endif
#define SAMPLE_MAP(n, uv) FORM(n, MAP_AT(n).SampleBias(SAMP(n), uv, BIAS(n)))

// TEX(n): a named map per number, whose methods are Texture2D's (a struct holding the number, not the texture: glslang
// and shader model 5.0 take no texture in a struct, and glslang no method of a temporary).
struct NebulaMap {
    uint n;
    float4 Sample(SamplerState s, float2 uv) { return FORM(n, MAP_AT(n).SampleBias(s, uv, BIAS(n))); }
    float4 SampleLevel(SamplerState s, float2 uv, float level) { return FORM(n, MAP_AT(n).SampleLevel(s, uv, level)); }
    float4 Load(int3 texel) { return FORM(n, MAP_AT(n).Load(texel)); }
    void GetDimensions(out uint width, out uint height) { MAP_AT(n).GetDimensions(width, height); }
    void GetDimensions(out float width, out float height) { MAP_AT(n).GetDimensions(width, height); }
};
static NebulaMap nebula_map0 = {0u};
static NebulaMap nebula_map1 = {1u};
static NebulaMap nebula_map2 = {2u};
static NebulaMap nebula_map3 = {3u};
static NebulaMap nebula_map4 = {4u};
static NebulaMap nebula_map5 = {5u};
static NebulaMap nebula_map6 = {6u};
static NebulaMap nebula_map7 = {7u};
static NebulaMap nebula_map8 = {8u};
static NebulaMap nebula_map9 = {9u};
static NebulaMap nebula_map10 = {10u};
static NebulaMap nebula_map11 = {11u};
static NebulaMap nebula_map12 = {12u};
static NebulaMap nebula_map13 = {13u};
static NebulaMap nebula_map14 = {14u};
static NebulaMap nebula_map15 = {15u};
#define TEX(n) nebula_map##n

// A draw matrix is six rows: three of its place, three of its normal.
struct Place {
    uint row;        // this vertex's matrix in the composed rows
    uint world_row;  // the same in the world rows, for coordinates generated in world space
    uint light;      // this draw's light set
    float3 eye;
    float4 clip;
#if NATIVE_MOTION
    float4 mv_cur;
    float4 mv_prev;
#endif
#if NATIVE_VIS
    uint vis_instance;  // the draw's instance: its frame list item past the draw's first (NATIVE_VIS_WORD)
#endif
};

float3 row_times_point(uint r, float4 p) {
    return float3(dot(rows[r], p), dot(rows[r + 1u], p), dot(rows[r + 2u], p));
}

float3 row_times_direction(uint r, float3 n) {
    return float3(dot(rows[r].xyz, n), dot(rows[r + 1u].xyz, n), dot(rows[r + 2u].xyz, n));
}

Place native_place_moved(float3 pos, float3 before, uint draw_matrix, uint instance) {
    const uint4 draw = instances[draw_first_instance + instance];
    Place p;
    p.row = draw.x + draw_matrix * 6u;
    p.world_row = draw.w + draw_matrix * 6u;
    p.light = draw.z;
    const float4 at = float4(pos, 1.0);
    p.eye = row_times_point(p.row, at);
    p.clip = mul(projection, float4(p.eye, 1.0));
#if NATIVE_MOTION
    const float3 prev_eye = row_times_point(draw.y + draw_matrix * 6u, float4(before, 1.0));
    const float4 pp0 = motion_prev_proj[0];
    const float3 prev_clip = motion_prev_proj[1].z == 0.0
        ? float3(pp0.x * prev_eye.x + pp0.y * prev_eye.z, pp0.z * prev_eye.y + pp0.w * prev_eye.z, -prev_eye.z)
        : float3(pp0.x * prev_eye.x + pp0.y, pp0.z * prev_eye.y + pp0.w, 1.0);
    p.mv_cur = float4(p.clip.xy - motion_params.xy * p.clip.w, motion_params.z, p.clip.w);
    p.mv_prev = float4(prev_clip.xy, motion_params.w, prev_clip.z);
#endif
#if NATIVE_VIS
    p.vis_instance = instance;
#endif
    return p;
}

Place native_place(float3 pos, uint draw_matrix, uint instance) {
    return native_place_moved(pos, pos, draw_matrix, instance);
}

// The vertex's normal for lighting: through the matrix's normal rows, unit length or zero.
float3 lit_normal(Place p, float3 nrm) {
    const float3 n = row_times_direction(p.row + 3u, nrm);
    return dot(n, n) > 0.0 ? normalize(n) : n;
}

// What an environment map reads: the normal turned into eye space and not normalized. The model's scale stays in it, and
// maps are authored with it: a large model repeats its map. A vertex with its own matrix takes the normal rows.
float3 eye_normal_rigid(Place p, float3 nrm) { return row_times_direction(p.row, nrm); }
float3 eye_normal_skinned(Place p, float3 nrm) { return row_times_direction(p.row + 3u, nrm); }
float3 world_position(Place p, float3 pos) { return row_times_point(p.world_row, float4(pos, 1.0)); }
float3 world_normal_rigid(Place p, float3 nrm) { return row_times_direction(p.world_row, nrm); }
float3 world_normal_skinned(Place p, float3 nrm) { return row_times_direction(p.world_row + 3u, nrm); }

// A draw's light set at `base` (Place.light): a header row (x the number of lights), then four rows a light. There is
// no limit on the count; a light number past it lights nothing.
uint light_count(uint base) { return uint(rows[base].x); }
uint light_row(uint base, uint n) { return base + 1u + 4u * n; }

// Light 4 is the point light. More point lights asked at the same time are the set's lights from number 8 on, which no
// other light takes (nebula_frame_list.h): a channel names lights among the first eight, and light 4 stands for them all.
static const uint kPointLight = 4u;
static const uint kMorePointLights = 8u;

// Light n's contribution to a lit channel, in 0-255 units (rgb, and a for an alpha channel): its colour by its attenuation
// (1 specular, 2 directional, 3 spot) and diffuse function (0 none, 1 signed, 2 clamped), at the eye-space position and
// normal. Four rows: colour; cosine attenuation, distance attenuation x; distance y and z, position x and y; position z,
// direction.
float4 one_light_term(uint base, uint n, uint atten, uint diffuse, float3 pos, float3 nrm) {
    if (n >= light_count(base)) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    const uint at = light_row(base, n);
    const float4 lcol = rows[at];
    const float4 le1 = rows[at + 1u];
    const float4 le2 = rows[at + 2u];
    const float4 le3 = rows[at + 3u];
    const float3 lpos = float3(le2.z, le2.w, le3.x);
    const float3 ldvec = float3(le3.y, le3.z, le3.w);
    const float3 cos_a = le1.xyz;
    const float3 dist_a = float3(le1.w, le2.x, le2.y);
    const float3 delta = lpos - pos;
    const float dd = dot(delta, delta);
    float3 ldir = dd > 0.0 ? delta * rsqrt(dd) : nrm;
    float attn = 1.0;
    if (atten == 1u) {
        attn = dot(nrm, ldir) >= 0.0 ? min(max(0.0, dot(nrm, ldvec)), 1.0e18) : 0.0;
        const float dad = dot(dist_a, dist_a);
        const float3 dist_attn = diffuse == 0u ? dist_a : (dad > 0.0 ? dist_a * rsqrt(dad) : dist_a);
        const float denom = dot(dist_attn, float3(1.0, attn, attn * attn));
        attn = denom != 0.0 ? max(0.0, dot(cos_a, float3(1.0, attn, attn * attn))) / denom : 0.0;
    } else if (atten == 3u) {
        const float dist = min(sqrt(dd), 1.0e18);
        const float dist2 = min(dd, 1.0e36);
        ldir = dist > 0.0 ? delta / dist : nrm;
        attn = min(max(0.0, dot(ldir, ldvec)), 1.0e18);
        const float denom = dot(dist_a, float3(1.0, dist, dist2));
        attn = denom != 0.0 ? max(0.0, cos_a.x + cos_a.y * attn + cos_a.z * attn * attn) / denom : 0.0;
    }
    const float facing = diffuse == 1u ? dot(ldir, nrm) : diffuse == 2u ? max(0.0, dot(ldir, nrm)) : 1.0;
    return attn * facing * lcol;
}

// Light n's term; light 4's with the more point lights'.
float4 light_term(uint base, uint n, uint atten, uint diffuse, float3 pos, float3 nrm) {
    float4 term = one_light_term(base, n, atten, diffuse, pos, nrm);
    if (n == kPointLight) {
        for (uint m = kMorePointLights; m < light_count(base); ++m) {
            term += one_light_term(base, m, atten, diffuse, pos, nrm);
        }
    }
    return term;
}

// A stage takes a register as an operand a, b or c through its low 8 bits: a value an unclamped stage left past 1 or below
// 0 wraps.
float low8(float x) { return x - floor(x * 255.0 / 256.0) * 256.0 / 255.0; }
float3 low8(float3 x) { return x - floor(x * 255.0 / 256.0) * 256.0 / 255.0; }
float4 low8(float4 x) { return x - floor(x * 255.0 / 256.0) * 256.0 / 255.0; }

// Fog curves over how far into the range a pixel is. Linear is 2, 3 and their orthographic forms.
float fog_amount(float ze, float start, float end) { return saturate((ze - start) / max(end - start, 1.0e-6)); }
float fog_exp(float f) { return 1.0 - exp2(-8.0 * f); }
float fog_exp2(float f) { return 1.0 - exp2(-8.0 * f * f); }
float fog_rev_exp(float f) { return exp2(-8.0 * (1.0 - f)); }
float fog_rev_exp2(float f) { const float g = 1.0 - f; return exp2(-8.0 * g * g); }

#if NATIVE_MOTION
#define NEBULA_TEXCOORD_IMPL(n) TEXCOORD##n
#define NEBULA_TEXCOORD(n) NEBULA_TEXCOORD_IMPL(n)
// The motion varyings follow the program's own coordinates: the text that uses them defines the two indices (numbers).
#if NATIVE_VIS
// The visibility form's vertex stage hands its pixel stage the draw's instance (Place::vis_instance), after the motion's
// two in both stages' structures, so a batch of the walk's draws (one call, an instance a frame list item) names each.
// The instance travels in the coordinate after the motion's two (a numbered TEXCOORD: Vulkan's stages match it by its
// location, vk/shader_compile_vk.cpp semantic_location; Vulkan guarantees 16 of them, COLOR0-1 and TEXCOORD0-13).
// Expanded where the structure is written, after the text has defined NEBULA_MOTION_PREVIOUS_INDEX.
#define NEBULA_VIS_AFTER_1 2
#define NEBULA_VIS_AFTER_2 3
#define NEBULA_VIS_AFTER_3 4
#define NEBULA_VIS_AFTER_4 5
#define NEBULA_VIS_AFTER_5 6
#define NEBULA_VIS_AFTER_6 7
#define NEBULA_VIS_AFTER_7 8
#define NEBULA_VIS_AFTER_8 9
#define NEBULA_VIS_AFTER_9 10
#define NEBULA_VIS_AFTER_10 11
#define NEBULA_VIS_AFTER_11 12
#define NEBULA_VIS_AFTER_12 13
#define NEBULA_VIS_AFTER_IMPL(n) NEBULA_VIS_AFTER_##n
#define NEBULA_VIS_AFTER(n) NEBULA_VIS_AFTER_IMPL(n)
#define VARYINGS_MOTION float4 mv_cur : NEBULA_TEXCOORD(NEBULA_MOTION_CURRENT_INDEX); float4 mv_prev : NEBULA_TEXCOORD(NEBULA_MOTION_PREVIOUS_INDEX); \
    nointerpolation uint vis_instance : NEBULA_TEXCOORD(NEBULA_VIS_AFTER(NEBULA_MOTION_PREVIOUS_INDEX));
#define PLACE_OUT(o, p) o.pos = p.clip; o.mv_cur = p.mv_cur; o.mv_prev = p.mv_prev; o.vis_instance = p.vis_instance
#else
#define VARYINGS_MOTION float4 mv_cur : NEBULA_TEXCOORD(NEBULA_MOTION_CURRENT_INDEX); float4 mv_prev : NEBULA_TEXCOORD(NEBULA_MOTION_PREVIOUS_INDEX);
#define PLACE_OUT(o, p) o.pos = p.clip; o.mv_cur = p.mv_cur; o.mv_prev = p.mv_prev
#endif
#else
#define VARYINGS_MOTION
#define PLACE_OUT(o, p) o.pos = p.clip
#endif
#if NATIVE_SAMPLE
#define PER_SAMPLE sample
#else
#define PER_SAMPLE
#endif


// NATIVE_VIS (with NATIVE_MOTION): the visibility buffer's word at target 2, what the tracer takes as the pixel's
// surface (galaxy/render/rt/vis_buffer.h): the pixel's frame list item from 1 (draw_vis_item, the draw's first item from 1,
// plus its instance: the walk draws a run of items as one call's instances) and the triangle the raster drew,
// SV_PrimitiveID (counted within each instance), the structure's own triangle number; (0, kNativeVisNoPrimitive) where
// the draw names no item. The tracer takes the list item to its own (RtWalk::frame_vis_items, rt_primary_vis.hlsl). A
// generated pixel program declares NATIVE_VIS_INPUT and puts VARYINGS_VIS in its inputs (tools/dev/build_programs.py
// vis_inputs); a written shader, whose vertex stage writes the same structure its pixel stage reads, cannot read
// SV_PrimitiveID and writes the no-surface word.
static const uint kNativeVisNoPrimitive = 0xFFFFFFFFu;  // vis_buffer.h kVisNoPrimitive
#if NATIVE_VIS && NATIVE_VIS_INPUT
#define VARYINGS_VIS uint vis_primitive : SV_PrimitiveID;
#define NATIVE_VIS_WORD(i) \
    (draw_vis_item != 0u ? uint2(draw_vis_item + i.vis_instance, i.vis_primitive) : uint2(0u, kNativeVisNoPrimitive))
#else
#define VARYINGS_VIS
#define NATIVE_VIS_WORD(i) uint2(0u, kNativeVisNoPrimitive)
#endif

#if NATIVE_LAYER
struct NativeOut { float4 color : SV_Target0; float reactive : SV_Target1; float4 layer : SV_Target2;
                   float4 trans : SV_Target3; };
#elif NATIVE_REACTIVE
struct NativeOut { float4 color : SV_Target0; float reactive : SV_Target1; };
#elif NATIVE_MOTION && NATIVE_VIS
struct NativeOut { float4 color : SV_Target0; float2 motion : SV_Target1; uint2 vis : SV_Target2; };
#elif NATIVE_MOTION
struct NativeOut { float4 color : SV_Target0; float2 motion : SV_Target1; };
#else
struct NativeOut { float4 color : SV_Target0; };
#endif

// The colour as it is; the target rounds it once.
NativeOut native_out_of(float4 c) {
    NativeOut o;
    o.color = c;
#if NATIVE_REACTIVE
    o.reactive = min(saturate(c.a), 0.9);
#endif
#if NATIVE_LAYER
    o.layer = c;
    o.trans = c;
#endif
#if NATIVE_MOTION
    o.motion = float2(0.0, 0.0);
#endif
#if NATIVE_MOTION && NATIVE_VIS
    o.vis = uint2(0u, kNativeVisNoPrimitive);
#endif
    return o;
}

// Fog at once (the same math as the fog step had in place).
float3 program_fog(float3 c, float3 colour, float amount) { return lerp(c, colour, amount); }
float3 program_fog_curve(float3 c, float3 colour, float amount) { return lerp(c, colour, amount); }
#define PROGRAM_LIGHT(c) (c)
// A sea's colour: its pattern and ring, the scene behind under its tint, and the painted environment.
float4 sea_colour(float3 pattern, float3 ring, float3 screen, float3 tint, float3 painted, float alpha) {
    return float4(pattern + ring + screen * tint + painted, alpha);
}

#ifndef ENV_FETCH
#define ENV_FETCH(t) (t)
#endif

#if NATIVE_MOTION
// The move since the previous frame in pixels (mv_cur.z and mv_prev.z: the half viewport).
#if NATIVE_VIS
#define PROGRAM_VIS(o) o.vis = NATIVE_VIS_WORD(i);
#else
#define PROGRAM_VIS(o)
#endif
#define PROGRAM_RETURN(c) { NativeOut out_ = native_out_of(PROGRAM_LIGHT(c)); \
    if (i.mv_cur.w > 0.0 && i.mv_prev.w > 0.0) { \
        out_.motion = (i.mv_prev.xy / i.mv_prev.w - i.mv_cur.xy / i.mv_cur.w) * float2(i.mv_cur.z, i.mv_prev.z); \
    } PROGRAM_VIS(out_) return out_; }
#else
#define PROGRAM_RETURN(c) return native_out_of(PROGRAM_LIGHT(c))
#endif

// The inspector's picture of one selected stage; nothing otherwise.
#if defined(NATIVE_SHOW_STAGE)
#define NATIVE_STAGE(n, value) if (n == NATIVE_SHOW_STAGE) { PROGRAM_RETURN(value); }
#else
#define NATIVE_STAGE(n, value)
#endif

#endif  // PROGRAM_HLSLI
