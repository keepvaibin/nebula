// SPDX-License-Identifier: GPL-3.0-only
// TDDraw's shapes from their numbers (Game/Util/DirectDraw.cpp; FRAME-MODEL 2.12, R4.1): each instance is a shape
// (NebulaShapeInstance, six rows from the instance table's z) and its vertices are the shape's triangles, made here
// from the vertex's number: a fan, a quad, a box's six faces, a cylinder's side, part of a sphere, a widened line
// (R4.5), a triangle of three colours (R4.7). The corners are in
// the draw matrix's space, where the site wrote its vertices before. The pixel stage is the site's (vertex_color.hlsl,
// dd_texture.hlsl, dd_texture_color.hlsl, tex_vertex_alpha.hlsl: their varyings are the same).
#define NATIVE_OWN_VERTEX 1
#include "vertex_color.hlsl"

// The kinds (NEBULA_SHAPE_* in nebula_frame_list.h).
#define SHAPE_FAN 0u
#define SHAPE_QUAD 1u
#define SHAPE_BOX 2u
#define SHAPE_CYLINDER 3u
#define SHAPE_SPHERE 4u
#define SHAPE_LINE 5u
#define SHAPE_TRIANGLE 6u
// A fan whose axes are the picture's view's (NEBULA_SHAPE_FACING_*): its normal the view's z; its first rim point the
// view's y (FACING_Y) or the normal's own square axis (FACING_AXIS), at the length d.z.
#define SHAPE_FACING_Y 0x100u
#define SHAPE_FACING_AXIS 0x200u

struct ShapeVertexIn {
    uint vertex : SV_VertexID;
    uint instance : SV_InstanceID;
};

float4 shape_color(uint word) {
    return float4(uint4(word >> 24u, word >> 16u, word >> 8u, word) & 255u) / 255.0;
}

// The strip vertex corner c of triangle t is (odd triangles turned to keep the winding, as IndexPatterns' strip).
uint strip_vertex(uint t, uint c) {
    const bool odd = (t & 1u) != 0u;
    return c == 2u ? t + 2u : ((c == 0u) != odd ? t : t + 1u);
}

// A quad's two triangles: corners 0, 1, 2 and 0, 2, 3.
uint shape_quad_corner(uint v) {
    return v < 3u ? v : (v == 3u ? 0u : v - 2u);
}

// The box's corner for face corner n (0-23): faces 0 1 2 3, 7 4 0 3, 6 2 1 5, 0 4 5 1, 6 7 3 2, 6 5 4 7, as
// drawFillBox3D wrote them. Packed, not an indexed array: some drivers put an indexed one in private memory.
uint box_corner(uint n) {
    const uint word = n < 8u ? 0x30473210u : (n < 16u ? 0x15405126u : 0x74562376u);
    return (word >> (4u * (n & 7u))) & 15u;
}

NativeVaryings native_vs(ShapeVertexIn input) {
    const uint at = instances[draw_first_instance].z + input.instance * 6u;
    const float4 r0 = rows[at];
    const float4 r1 = rows[at + 1u];
    const float4 r2 = rows[at + 2u];
    const float4 r3 = rows[at + 3u];
    const float4 r4 = rows[at + 4u];
    const float4 r5 = rows[at + 5u];
    const uint kind = asuint(r0.w);
    const uint v = input.vertex;
    float3 pos = r0.xyz;
    float2 uv = float2(0.0, 0.0);
    uint color = asuint(r1.w);
    // A line's corner: its end, the other end and which edge (TypedDraw::widen's corners a b, a b right, b a right, b a).
    bool is_line = false;
    bool right = false;
    float3 other = pos;
    switch (kind & 0xFFu) {
    case SHAPE_LINE: {
        const uint q = shape_quad_corner(v);
        is_line = true;
        right = q == 1u || q == 2u;
        pos = q < 2u ? r0.xyz : r1.xyz;
        other = q < 2u ? r1.xyz : r0.xyz;
        color = q < 2u ? asuint(r1.w) : asuint(r2.w);
        break;
    }
    case SHAPE_FAN: {
        // Triangle t is the centre and rim points t and t + 1; rim point k at the angle start + k * step about the
        // normal: centre + P + A cos + B sin (A and B the rim's first point square to the normal and turned a quarter
        // about it, P its part along the normal).
        const uint t = v / 3u;
        const uint c = v - t * 3u;
        if (c != 0u) {
            float3 a = r1.xyz;
            float3 b = r2.xyz;
            float3 p = r3.xyz;
            if ((kind & (SHAPE_FACING_Y | SHAPE_FACING_AXIS)) != 0u) {
                // The view's axes in the draw matrix's space (MR::getCamZdir, getCamYdir: the view's rows, z negated).
                const uint row = instances[draw_first_instance].x;
                const float3 n = -normalize(rows[row + 2u].xyz);
                float3 first;
                if ((kind & SHAPE_FACING_Y) != 0u) {
                    first = normalize(rows[row + 1u].xyz);
                } else {
                    first = n.x != 0.0 ? float3(n.y, -n.x, 0.0) : float3(0.0, -n.z, n.y);
                    first = dot(first, first) > 0.0 ? normalize(first) : first;
                }
                first *= r4.z;
                p = n * dot(n, first);
                a = first - p;
                b = cross(n, first);
            }
            const float angle = r4.x + float(t + c - 1u) * r4.y;
            const float cs = cos(angle);
            const float sn = sin(angle);
            pos = r0.xyz + p + a * cs + b * sn;
            uv = float2(cs, sn) * r5.x;
            color = asuint(r2.w);
        }
        break;
    }
    case SHAPE_TRIANGLE: {
        // Each corner its own colour: color0, color1, then the count's word.
        pos = v == 0u ? r0.xyz : (v == 1u ? r1.xyz : r2.xyz);
        color = v == 0u ? asuint(r1.w) : (v == 1u ? asuint(r2.w) : asuint(r3.w));
        break;
    }
    case SHAPE_QUAD: {
        const uint q = shape_quad_corner(v);
        pos = q == 0u ? r0.xyz : (q == 1u ? r1.xyz : (q == 2u ? r2.xyz : r3.xyz));
        uv = float2((q == 1u || q == 2u) ? r5.z : r5.x, q >= 2u ? r5.w : r5.y);
        break;
    }
    case SHAPE_BOX: {
        // Corner k: the base's corners (centre + side - front, - side - front, - side + front, + side + front), the top's
        // the same plus the height: sums of the same values in the same order as drawFillBox3D's (a sign is exact).
        const uint k = box_corner((v / 6u) * 4u + shape_quad_corner(v - (v / 6u) * 6u));
        const uint base = k & 3u;
        const float side = (base == 0u || base == 3u) ? 1.0 : -1.0;
        const float front = base >= 2u ? 1.0 : -1.0;
        precise float3 p = r0.xyz + r2.xyz * side;
        p = p + r3.xyz * front;
        if (k >= 4u) {
            p = p + r1.xyz;
        }
        pos = p;
        break;
    }
    case SHAPE_CYLINDER: {
        // A strip of the base's and the top's rim points in turn (base, top for each of segments + 1 angles).
        const uint t = v / 3u;
        const uint s = strip_vertex(t, v - t * 3u);
        const float angle = float(s >> 1u) * r4.y;
        const bool top = (s & 1u) != 0u;
        pos = (top ? r0.xyz + r3.xyz : r0.xyz) + r1.xyz * cos(angle) + r2.xyz * sin(angle);
        color = top ? asuint(r2.w) : asuint(r1.w);
        break;
    }
    default: {
        // SHAPE_SPHERE: a strip per azimuth segment (the point at the azimuth before and this one for each polar
        // step), the radius r4.x, azimuths r4.y to r4.z, polar angles r5.x to r5.y about the front axis.
        const uint polar_steps = asuint(r4.w);
        const uint per_strip = polar_steps * 6u;
        const uint strip = v / per_strip;
        const uint w = v - strip * per_strip;
        const uint t = w / 3u;
        const uint s = strip_vertex(t, w - t * 3u);
        const uint i = strip + (s & 1u);
        const uint j = s >> 1u;
        const float azimuth = i == 0u ? r4.y : r4.y + (float(i) / float(asuint(r3.w))) * (r4.z - r4.y);
        const float polar = r5.x + (float(j) / float(polar_steps)) * (r5.y - r5.x);
        const float3 radial = (r1.xyz * cos(azimuth) + r2.xyz * sin(azimuth)) * r4.x;
        pos = r0.xyz + r3.xyz * (cos(polar) * r4.x) + radial * sin(polar);
        break;
    }
    }
    const Place place = native_place_moved(pos, pos, 0u, 0u);
    NativeVaryings o = (NativeVaryings)0;
    PLACE_OUT(o, place);
    o.color = shape_color(color);
    o.uv[0] = float4(uv, 1.0, 0.0);
    if (is_line) {
        // Moved out by the draw's half width in pixels across the line's major axis on screen (a steep one across x, a
        // flat one across y), as native_material.hlsli's widened lines.
        const float4 tip = mul(projection, float4(row_times_point(place.row, float4(other, 1.0)), 1.0));
        const float2 delta = abs(o.pos.xy / o.pos.w - tip.xy / tip.w);
        const bool tall = line_point_raster.y * delta.y > line_point_raster.x * delta.x;
        const float2 offset = tall ? float2(draw_half_line / line_point_raster.x, 0.0) : float2(0.0, -draw_half_line / line_point_raster.y);
        o.pos.xy += (right ? offset : -offset) * o.pos.w;
    }
    return o;
}
