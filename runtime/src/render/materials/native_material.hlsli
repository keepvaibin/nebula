// SPDX-License-Identifier: GPL-3.0-only
// A written material: runtime/src/render/materials/<name>.hlsl includes this, defines MaterialConstants (its site's
// SiteMaterial::constants, floats in order), `void material_vertex(NativeVertex v, inout NativeVaryings o)` (its texture
// coordinates) and `float4 material_color(NativeVaryings i)` (its colour, alpha tested by the material itself; native_ps keeps its light above 0 and its alpha 0-1, and leaves light over 1 to a wide target). Bindings
// and output variants are every program's (program.hlsli); b1 holds the material in both stages. NATIVE_WIDE: the vertices
// are corners a site's line or point became. NATIVE_PARTICLE: the corners place themselves by the presented frame's time.
// NATIVE_BRIGHT: it adds up many lights, and itself keeps to white where the target is not wide (view_flags bit 2).
// NATIVE_OWN_VERTEX: the includer writes its own vertex stage (particle_shapes.hlsl).
// NATIVE_COORDS (set by the includer before this header): how many texture coordinates the material reads and its
// varyings carry. Any number: the device's own interpolator count is the limit.
//
// The coordinates come first (TEXCOORD0 up), the motion varyings after them (TEXCOORD NATIVE_COORDS and the next), as a
// generated program's.

#include "program.hlsli"
// NATIVE_LIT: set by a written material that sums the game's lights in its vertex stage (fur, the Mii face, the
// trample star).
#if NATIVE_LIT
#include "program_lit.hlsli"
#endif

#ifndef NATIVE_COORDS
#error a written material defines NATIVE_COORDS before including native_material.hlsli
#endif
#if NATIVE_COORDS < 1
#error NATIVE_COORDS is at least 1
#endif

#if NATIVE_COORDS == 1
#define NEBULA_MOTION_CURRENT_INDEX 1
#define NEBULA_MOTION_PREVIOUS_INDEX 2
#elif NATIVE_COORDS == 2
#define NEBULA_MOTION_CURRENT_INDEX 2
#define NEBULA_MOTION_PREVIOUS_INDEX 3
#elif NATIVE_COORDS == 3
#define NEBULA_MOTION_CURRENT_INDEX 3
#define NEBULA_MOTION_PREVIOUS_INDEX 4
#elif NATIVE_COORDS == 4
#define NEBULA_MOTION_CURRENT_INDEX 4
#define NEBULA_MOTION_PREVIOUS_INDEX 5
#elif NATIVE_COORDS == 5
#define NEBULA_MOTION_CURRENT_INDEX 5
#define NEBULA_MOTION_PREVIOUS_INDEX 6
#elif NATIVE_COORDS == 6
#define NEBULA_MOTION_CURRENT_INDEX 6
#define NEBULA_MOTION_PREVIOUS_INDEX 7
#else
#error a written material reads at most 6 texture coordinates (the motion varyings take the next two of 8)
#endif
#define NATIVE_UV_SEMANTIC TEXCOORD0

cbuffer MaterialBlock : register(b2) {
    MaterialConstants material;
};

#if NATIVE_TUBE
// WarpPod's tube (warp_tube.hlsl): a corner's offset from its path point, the tube's radius (material.params.w) square to
// the view of the picture drawn, as WarpPod's calcTubeCross made it for the step's camera: `on_screen` the path's
// direction with the view's z taken out, the side across it as seen, the up along the view. Corner 0 and 1 the side's
// plus and minus, 2 and 3 the up's; none where the path runs along the view.
float3 native_tube_offset(float3 direction, uint corner, uint draw_matrix, uint instance) {
    const uint row = instances[draw_first_instance + instance].x + draw_matrix * 6u;
    const float3 z = -normalize(rows[row + 2u].xyz);  // MR::getCamZdir in the draw matrix's space
    const float3 along = direction - z * dot(direction, z);
    if (dot(along, along) == 0.0) {
        return float3(0.0, 0.0, 0.0);
    }
    const float3 on_screen = normalize(along);
    const float3 side = normalize(cross(on_screen, z));
    const float3 up = normalize(cross(side, on_screen));
    return (corner < 2u ? side : up) * ((corner & 1u) != 0u ? -material.params.w : material.params.w);
}
#endif

// How much of this pixel lies on the contour where `value` is within half a step (0.5/255) of `level` (both 0-1): a line
// of the same share of the picture at every resolution, its edge antialiased.
float level_line(float value, float level) {
    return saturate((0.5 / 255.0 - abs(value - level)) / max(abs(ddx_fine(value)) + abs(ddy_fine(value)), 0.001 / 255.0) + 0.5);
}

static uint g_light_base;
float4 native_position_row(uint r) { return rows[r]; }
float4 native_normal_row(uint r) { return rows[r + 3u]; }
// Row w of light n, or zero when the set holds no light n.
float4 native_light_row(uint n, uint w) { return n < light_count(g_light_base) ? rows[light_row(g_light_base, n) + w] : float4(0.0, 0.0, 0.0, 0.0); }
uint native_light_count() { return light_count(g_light_base); }
float4 channel_light(uint n, uint atten, uint diffuse, float3 pos, float3 nrm) {
    return light_term(g_light_base, n, atten, diffuse, pos, nrm);
}

// fog over the colour, from its values (fog: start, end, near, far; fog_color: rgb, w the fog type): its type (fog_color.w:
// perspective 2-7 by the distance from the eye, the eye-space position's length (radial: the same at the screen's sides
// as at its middle, as programs.rs fog_lines lays it); orthographic 10-15 by the depth between near and far as the
// console's depth runs, near 0 to far 1, which the host's reversed depth gives as 1 - z), the range start-end, its curve.
float3 native_fog(float3 c, float4 pos, float3 eye, float4 fog, float4 fog_color) {
    const uint type = uint(fog_color.w);
    if (type == 0u) {
        return c;
    }
    const float ze = (type & 8u) != 0u ? lerp(fog.z, fog.w, 1.0 - pos.z) : length(eye);
    float f = saturate((ze - fog.x) / max(fog.y - fog.x, 1.0e-6));
    switch (type & 7u) {
    case 4u: f = 1.0 - exp2(-8.0 * f); break;
    case 5u: f = 1.0 - exp2(-8.0 * f * f); break;
    case 6u: f = exp2(-8.0 * (1.0 - f)); break;
    case 7u: f = 1.0 - f; f = exp2(-8.0 * f * f); break;
    default: break;
    }
    return program_fog_curve(c, fog_color.rgb, f);
}

#define NATIVE_LIT_MEMBERS

// fog_eye: the eye-space position, which a fogged material's distance is the length of (native_fog). Its coordinate is
// the last Vulkan guarantees (TEXCOORD13, location 15: vk/shader_compile_vk.cpp semantic_location), past every written
// material's own (6 at most), the motion's two and the visibility instance, so no material's numbering meets it.
#define NATIVE_VARYING_MEMBERS \
    float4 pos : SV_Position; PER_SAMPLE float4 color : COLOR0; PER_SAMPLE float4 color1 : COLOR1; PER_SAMPLE float4 uv[NATIVE_COORDS] : NATIVE_UV_SEMANTIC; \
    PER_SAMPLE float3 fog_eye : TEXCOORD13; VARYINGS_MOTION NATIVE_LIT_MEMBERS

// What the vertex stage writes and the pixel stage reads.
struct NativeVaryings {
    NATIVE_VARYING_MEMBERS
};

float4 material_color(NativeVaryings i);

#if !NATIVE_OWN_VERTEX
struct NativeVertexIn {
    float3 pos : POSITION;
    float3 nrm : NORMAL;
#if NATIVE_WIDE
    float3 other : TANGENT;    // a widened line corner's other end
    uint widen : BLENDINDICES1; // 1 a point, 2 a line; 4 its right edge, 8 its bottom edge
#else
    float3 tangent : TANGENT;
#endif
    float3 binormal : BINORMAL;
    float4 color0 : COLOR0;
    float4 color1 : COLOR1;
    float2 uv[NATIVE_COORDS] : TEXCOORD;
    uint draw_matrix : BLENDINDICES0;
#if NATIVE_MOTION
    float3 before : POSITION1;  // where the vertex was a frame ago
#endif
    uint instance : SV_InstanceID;
};

// What a material's vertex function sees: the vertex in the space its draw sent it (object), its position in the eye
// space of the draw's position matrix, its colours (0-1) and texture coordinates.
struct NativeVertex {
    float3 pos;
    float3 eye;
    float3 nrm;      // as sent (object space)
    float3 eye_nrm;  // in eye space (the position matrix's turn; unit length or zero)
    float3 tangent;
    float3 binormal;
    float4 color0;
    float4 color1;
    float2 uv[NATIVE_COORDS];
    uint pn_row;     // the position matrix's first row
};

void material_vertex(NativeVertex v, inout NativeVaryings o);

// The vertex's normal in eye space through its draw's normal rows (unit length, or zero): what a lit material lights.
float3 native_lit_normal(NativeVertex v) {
    const uint nq = v.pn_row;
    const float3 nt = float3(dot(native_normal_row(nq).xyz, v.nrm), dot(native_normal_row(nq + 1u).xyz, v.nrm),
                             dot(native_normal_row(nq + 2u).xyz, v.nrm));
    return dot(nt, nt) > 0.0 ? normalize(nt) : nt;
}

// A band record's side when its binormal's z is 0 (WaterPlant, FRAME-MODEL 2.12's site 23): the right axis of the view
// the picture is drawn for, in the draw matrix's space, flat on the ground (y 0).
float3 native_view_side(uint draw_matrix, uint instance) {
    const float4 right = rows[instances[draw_first_instance + instance].x + draw_matrix * 6u];
    return float3(right.x, 0.0, right.z);
}

// A band record's side and front when its binormal's z is 3 (the marine snow's flakes, R4.5): the right and up axes of
// the view the picture is drawn for, unit length, in the draw matrix's space.
float3 native_view_axis(uint axis, uint draw_matrix, uint instance) {
    const float3 a = rows[instances[draw_first_instance + instance].x + draw_matrix * 6u + axis].xyz;
    return dot(a, a) > 0.0 ? normalize(a) : a;
}

// A band record's front when its binormal's z is 2 (MarioFoo's trail head, FRAME-MODEL 2.12's sites 54-55): the way
// along the band (the tangent) with the view's z taken out, unit length, turned a quarter about the view's z
// (MR::getCamZdir of the picture's view, in the draw matrix's space); none where the band runs along the view.
float3 native_turned_front(float3 along, uint draw_matrix, uint instance) {
    const uint row = instances[draw_first_instance + instance].x + draw_matrix * 6u;
    const float3 z = -normalize(rows[row + 2u].xyz);
    const float3 across = along - z * dot(along, z);
    if (dot(across, across) == 0.0) {
        return float3(0.0, 0.0, 0.0);
    }
    return cross(normalize(across), z);
}

#if NATIVE_BAND_OFFSET
// Set by a material whose band points move as values (the whirls' spiral): the offset of the point numbered `index`
// (the binormal's z), added to its position before the corner's side and front.
float3 material_band_offset(float index);
#endif

#if NATIVE_WIDE
// A spreading line's or point's texture coordinates move a whole texel-space unit on its far edges.
void native_texcoord_spread(inout NativeVaryings v, bool right, bool bottom) {
    [unroll] for (uint i = 0u; i < (NATIVE_COORDS < 3 ? NATIVE_COORDS : 3); ++i) {
        v.uv[i].x += right ? 1.0 : 0.0;
        v.uv[i].y += bottom ? 1.0 : 0.0;
    }
}
#endif

NativeVaryings native_vs(NativeVertexIn input) {
    NativeVertex v;
    v.pos = input.pos;
    v.nrm = input.nrm;
    v.binormal = input.binormal;
#if !NATIVE_WIDE
    v.tangent = input.tangent;
#else
    v.tangent = float3(0.0, 0.0, 0.0);
#endif
#if NATIVE_PARTICLE
    // A particle's corner: where it was a game frame ago (in the normal's place) and where it is, at this frame's time.
    const float3 here = lerp(input.nrm, input.pos, view_scale.y);
    const float3 before = lerp(input.nrm, input.pos, view_scale.z);
#elif NATIVE_TUBE && !NATIVE_WIDE
    // WarpPod's tube: the path point moved out square to the view (native_tube_offset): the corner in the first
    // coordinate's s, the path's direction in the normal.
    const float3 here = input.pos + native_tube_offset(input.nrm, uint(input.uv[0].x), input.draw_matrix, input.instance);
    const float3 before = here;
#elif NATIVE_SHELL && !NATIVE_WIDE
    // Fur: a shell's corner along its growth, by its length; a corner with no fur sinks under the skin.
    const float3 here = input.pos + input.binormal * (input.tangent.x == 0.0 ? -1.0 : material.shell.x * input.tangent.x);
    const float3 before = here;
#elif !NATIVE_WIDE
    // A band corner (NEBULA_ITEM_BAND, draw flag 4; FRAME-MODEL 2.12's band sites): the point's position, side (the
    // normal) and front (the tangent) and the corner's numbers (the binormal's x and y), summed in the order the site's
    // old draw summed them. The binormal's z: 1 the record's side and front; 0 the side the view's (native_view_side);
    // 2 the front a way along the band turned square to the view (native_turned_front); 3 both the view's right and up
    // (native_view_axis). A material with its own offset
    // (NATIVE_BAND_OFFSET) reads the z as the point's number instead. Its motion: the corner's offset from the point a
    // list before.
    precise float3 here = input.pos;
    if ((draw_flags & 4u) != 0u) {
#if NATIVE_BAND_OFFSET
        here = here + material_band_offset(input.binormal.z);
        const float3 side = input.nrm;
        const float3 front = input.tangent;
#else
        const float3 side = input.binormal.z == 0.0 ? native_view_side(input.draw_matrix, input.instance)
                            : input.binormal.z == 3.0 ? native_view_axis(0u, input.draw_matrix, input.instance)
                                                      : input.nrm;
        const float3 front = input.binormal.z == 2.0 ? native_turned_front(input.tangent, input.draw_matrix, input.instance)
                             : input.binormal.z == 3.0 ? native_view_axis(1u, input.draw_matrix, input.instance)
                                                       : input.tangent;
#endif
        here = here + side * input.binormal.x;
        here = here + front * input.binormal.y;
        v.pos = here;
    }
#if NATIVE_MOTION
    const float3 before = input.before + (here - input.pos);
#else
    const float3 before = here;
#endif
#else
    const float3 here = input.pos;
#if NATIVE_MOTION
    const float3 before = input.before;
#else
    const float3 before = input.pos;
#endif
#endif
    const Place place = native_place_moved(here, before, input.draw_matrix, input.instance);
    g_light_base = place.light;
    v.pn_row = place.row;
    v.eye = place.eye;
    const float3 n = row_times_direction(place.row, input.nrm);
    v.eye_nrm = dot(n, n) > 0.0 ? normalize(n) : n;
    v.color0 = input.color0;
    v.color1 = input.color1;
    [unroll] for (uint i = 0u; i < NATIVE_COORDS; ++i) {
        v.uv[i] = input.uv[i];
    }
    NativeVaryings o = (NativeVaryings)0;
    PLACE_OUT(o, place);
    o.fog_eye = place.eye;
    material_vertex(v, o);
#if NATIVE_WIDE
    // A corner of a widened point or line: moved out by the draw's size in pixels. A line widens across its major axis
    // (a steep one across x, a flat one across y); the second edge's coordinates move.
    const bool right = (input.widen & 4u) != 0u;
    const bool bottom = (input.widen & 8u) != 0u;
    if ((input.widen & 1u) != 0u) {
        const float2 signs = float2(right ? 1.0 : -1.0, bottom ? -1.0 : 1.0);
        o.pos.xy += signs * draw_half_point / line_point_raster.xy * o.pos.w;
        if ((draw_flags & 2u) != 0u) {
            native_texcoord_spread(o, right, bottom);
        }
    } else {
        const float4 other = mul(projection, float4(row_times_point(place.row, float4(input.other, 1.0)), 1.0));
        const float2 delta = abs(o.pos.xy / o.pos.w - other.xy / other.w);
        const bool tall = line_point_raster.y * delta.y > line_point_raster.x * delta.x;
        const float2 offset = tall ? float2(draw_half_line / line_point_raster.x, 0.0)
                                   : float2(0.0, -draw_half_line / line_point_raster.y);
        o.pos.xy += (right ? offset : -offset) * o.pos.w;
        if ((draw_flags & 1u) != 0u) {
            native_texcoord_spread(o, right, false);
        }
    }
#endif
    return o;
}
#endif


// The visibility buffer's word (program.hlsli NATIVE_VIS). The triangle is an input of this stage alone, never a member of
// NativeVaryings: the vertex stage writes that structure whole and cannot write SV_PrimitiveID. Without it no pixel of a
// code-drawn surface named its item, and the tracer, which held the surface, left the raster's own colour on it (Snow
// Cap's snow bright green, Beach Bowl's kelp orange in the dark).
#if NATIVE_MOTION && NATIVE_VIS
#define NATIVE_PS_VIS , uint vis_primitive : SV_PrimitiveID
#undef NATIVE_VIS_WORD
#define NATIVE_VIS_WORD(i) \
    (draw_vis_item != 0u ? uint2(draw_vis_item + i.vis_instance, vis_primitive) : uint2(0u, kNativeVisNoPrimitive))
#else
#define NATIVE_PS_VIS
#endif

NativeOut native_ps(NativeVaryings i NATIVE_PS_VIS) {
    // The material's colour as it is (the target rounds it once), its light unclamped above 1 (W4): in the wide (FP16)
    // scene of the enhanced look and of ray tracing a sea's glint, a glow's core or a flash keeps its highlight for the HDR
    // picture and the bloom. Never below 0 (no light is negative; a NaN is 0, as saturate made it); the alpha stays 0-1, for
    // its blend. In the original look the target is 8-bit UNORM, which clamps the output to 0-1 itself, before any blend too:
    // its pixels are the same bits as with the old clamp. A NATIVE_BRIGHT material ends at 64.
    const float4 m = material_color(i);
#if NATIVE_BRIGHT
    const float4 c = float4(min(max(m.rgb, 0.0), 64.0), saturate(m.a));
#else
    const float4 c = float4(max(m.rgb, 0.0), saturate(m.a));
#endif
    PROGRAM_RETURN(c);
}
