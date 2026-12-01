// SPDX-License-Identifier: GPL-3.0-only
// The particle material's vertex stage for the emitters' shapes (R4.4, FRAME-MODEL 2.12): each instance is a particle
// in the world (NebulaParticleShape, five rows from the instance table's z) and the program builds its shape from the
// camera of the picture drawn: the quads (on the shape's planes, or billboards, Y- and D-billboards in the view's
// plane, the material's place and coordinate tables at params.w and test.w), points and lines widened as the widened
// lines were (TypedDraw::widen's corners), and stripes, each instance joined to the next. The game's eye-space matrices
// and the camera's inverse are gone: a billboard's corner is its place plus the view's axes times the old eye-space
// matrix's corner (the view's rotation turned back). The pixel stage is particle.hlsl's.
#define NATIVE_OWN_VERTEX 1
#include "particle.hlsl"
#include "particle_quads.hlsli"

#define KIND_WORLD 0u
#define KIND_BILLBOARD 1u
#define KIND_Y_BILLBOARD 2u
#define KIND_D_BILLBOARD 3u
#define KIND_POINT 4u
#define KIND_LINE 5u
#define KIND_STRIPE 6u

struct ShapeVertexIn {
    uint vertex : SV_VertexID;
    uint instance : SV_InstanceID;
};

// MR::isNearZero: every part within 0.001.
bool near_zero(float3 v) {
    return all(abs(v) <= 0.001);
}

// The coordinates by the instance's mode (bits 8-9): the corner's own; the shape's animation at `frame` as
// ParticleShape.cpp's setTexCoordAnimation made its rows (the turn a 16-bit angle, as Angle::sinShort reads it); or
// the emitter's projection of the corner's place in the view, q in z.
float3 shape_coord(uint mode, float2 st, float frame, float3 eye) {
    if (mode == 1u) {
        const float4 tr = material.coord_anim[0];
        const float4 sc = material.coord_anim[1];
        const float4 rc = material.coord_anim[2];
        precise float trans_s = frame * tr.y + tr.x;
        precise float trans_t = frame * tr.w + tr.z;
        precise float scale_s = frame * sc.y + sc.x;
        precise float scale_t = frame * sc.w + sc.z;
        precise float turn_f = frame * rc.y + rc.x;
        const int turn = int(turn_f);
        const float angle = float(((turn + 32768) & 0xFFFF) - 32768) * 0.000095873799;
        const float sn = sin(angle);
        const float cs = cos(angle);
        const float centre_s = rc.z;
        const float centre_t = rc.w;
        precise float u0 = centre_s + scale_s * (sn * (centre_t + trans_t) - cs * (centre_s + trans_s));
        precise float v0 = centre_t + (-scale_t * (sn * (centre_s + trans_s) + cs * (centre_t + trans_t)));
        precise float u = scale_s * cs * st.x + (-scale_s * sn) * st.y + u0;
        precise float v = scale_t * sn * st.x + scale_t * cs * st.y + v0;
        return float3(u, v, 1.0);
    }
    if (mode == 2u) {
        const float4 e = float4(eye, 1.0);
        return float3(dot(material.prj[0], e), dot(material.prj[1], e), dot(material.prj[2], e));
    }
    return float3(st, 1.0);
}

NativeVaryings native_vs(ShapeVertexIn input) {
    const uint at = instances[draw_first_instance].z + input.instance * 5u;
    const float4 r0 = rows[at];
    const float4 r1 = rows[at + 1u];
    const float4 r2 = rows[at + 2u];
    const float4 r3 = rows[at + 3u];
    const float4 r4 = rows[at + 4u];
    const uint kind = asuint(r0.w);
    const uint shape = kind & 0xFFu;
    // The view: the draw matrix's rows (the camera's; the particles' matrix is the world's).
    const uint view = instances[draw_first_instance].x;
    const float3 vx = rows[view].xyz;
    const float3 vy = rows[view + 1u].xyz;
    const float3 vz = rows[view + 2u].xyz;

    // The corner's place now and a game frame ago, its offset from them (the same at both), its own coordinates.
    float3 now = r0.xyz;
    float3 was = r1.xyz;
    float3 offset = float3(0.0, 0.0, 0.0);
    float2 st = float2(0.0, 0.0);
    // Points and lines: the edge the corner is on and the line's other end; the width.
    uint wide = 0u;
    bool right = false;
    bool bottom = false;
    float3 other_now = now;
    float3 other_was = was;
    float size = r4.x;
    if (shape <= KIND_D_BILLBOARD) {
        const uint quad = input.vertex / 6u;
        const uint corner = quad_corner(input.vertex - quad * 6u);
        const float3 p = quad_place(uint(material.params.w) + quad * 72u + corner);
        st = quad_coord(uint(material.test.w) + corner);
        if (shape == KIND_WORLD) {
            precise float3 w = r2.xyz * p.x;
            w = w + r3.xyz * p.y;
            w = w + r4.xyz * p.z;
            offset = w;
        } else {
            // The old eye-space matrix's rows (ParticleDraw.cpp's billboards), then turned back into the world.
            const float sx = r2.x;
            const float sy = r2.y;
            float3 e0 = float3(0.0, 0.0, 0.0);
            float3 e1 = float3(0.0, 0.0, 0.0);
            float3 e2 = float3(0.0, 0.0, 1.0);
            bool shown = true;
            if (shape == KIND_D_BILLBOARD) {
                // The way it faces crossed with the view's z, turned into the view.
                float3 d = cross(r3.xyz, vz);
                shown = !near_zero(d);
                d = shown ? normalize(d) : d;
                const float dx = dot(vx, d);
                const float dy = dot(vy, d);
                e0 = float3(dx * sx, -dy * sy, 0.0);
                e1 = float3(dy * sx, dx * sy, 0.0);
            } else {
                const float sn = r2.z;
                const float cs = r3.x;
                e0 = float3(cs * sx, -sn * sy, 0.0);
                e1 = float3(sn * sx, cs * sy, 0.0);
                if (shape == KIND_Y_BILLBOARD) {
                    // EmitterManager::calcYBBCam: the view's y and z rows' y parts, unit length.
                    float2 yz = float2(vy.y, vz.y);
                    shown = !near_zero(float3(0.0, yz));
                    yz = shown ? normalize(yz) : yz;
                    e2 = float3(e1.x * yz.y, e1.y * yz.y, yz.x);
                    e1 = float3(e1.x * yz.x, e1.y * yz.x, -yz.y);
                }
            }
            if (shown) {
                const float3 eye = float3(dot(e0, p), dot(e1, p), dot(e2, p));
                precise float3 w = vx * eye.x;
                w = w + vy * eye.y;
                w = w + vz * eye.z;
                offset = w;
            }
        }
    } else if (shape == KIND_STRIPE) {
        // The old strip's two triangles between this particle's corners (c0, c1) and the next's: c0 c1 c0', c1 c1' c0'.
        const uint v = input.vertex;
        const bool next = v == 2u || v == 4u || v == 5u;
        const bool second = v == 1u || v == 3u || v == 4u;
        const uint from = next ? at + 5u : at;
        now = second ? rows[from + 2u].xyz : rows[from].xyz;
        was = second ? rows[from + 3u].xyz : rows[from + 1u].xyz;
        st = float2(second ? 1.0 : 0.0, rows[from + 4u].x);
    } else {
        // A point's corner or a line's (TypedDraw::widen's corners: a b, a b right, b a right, b a).
        const uint q = quad_corner(input.vertex);
        right = q == 1u || q == 2u;
        if (shape == KIND_POINT) {
            wide = 1u;
            bottom = q >= 2u;
        } else {
            wide = 2u;
            const bool far_end = q >= 2u;
            now = far_end ? r2.xyz : r0.xyz;
            was = far_end ? r3.xyz : r1.xyz;
            other_now = far_end ? r0.xyz : r2.xyz;
            other_was = far_end ? r1.xyz : r3.xyz;
            st = float2(0.0, far_end ? 1.0 : 0.0);
        }
    }

    const float3 here = lerp(was, now, view_scale.y) + offset;
    const float3 before = lerp(was, now, view_scale.z) + offset;
    const Place place = native_place_moved(here, before, 0u, 0u);
    NativeVaryings o = (NativeVaryings)0;
    PLACE_OUT(o, place);
    const float3 uv = shape_coord((kind >> 8u) & 3u, st, r3.w, row_times_point(view, float4(now + offset, 1.0)));
    particle_out(uv.xy, uv.z, st, particle_color(asuint(r1.w)), particle_color(asuint(r2.w)), o);
    if (wide == 1u) {
        // A point: moved out by its size in pixels each way; the texture spreads a texel on the far edges.
        const float2 signs = float2(right ? 1.0 : -1.0, bottom ? -1.0 : 1.0);
        o.pos.xy += signs * (draw_half_point * size) / line_point_raster.xy * o.pos.w;
        if ((draw_flags & 2u) != 0u) {
            const float2 spread = float2(right ? 1.0 : 0.0, bottom ? 1.0 : 0.0);
            o.uv[0].xy += spread;
            o.uv[1].xy += spread;
            o.uv[2].xy += spread;
        }
    } else if (wide == 2u) {
        // A line: moved out across its major axis on screen (a steep one across x, a flat one across y).
        const float4 tip =
            mul(projection, float4(row_times_point(place.row, float4(lerp(other_was, other_now, view_scale.y), 1.0)), 1.0));
        const float2 delta = abs(o.pos.xy / o.pos.w - tip.xy / tip.w);
        const bool tall = line_point_raster.y * delta.y > line_point_raster.x * delta.x;
        const float half_line = draw_half_line * size;
        const float2 move = tall ? float2(half_line / line_point_raster.x, 0.0) : float2(0.0, -half_line / line_point_raster.y);
        o.pos.xy += (right ? move : -move) * o.pos.w;
        if ((draw_flags & 1u) != 0u) {
            const float spread = right ? 1.0 : 0.0;
            o.uv[0].x += spread;
            o.uv[1].x += spread;
            o.uv[2].x += spread;
        }
    }
    return o;
}
