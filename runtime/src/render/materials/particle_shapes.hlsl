// SPDX-License-Identifier: GPL-3.0-only
// The particle material's vertex stage for the emitters' shapes (R4.4, FRAME-MODEL 2.12): each instance is a particle
// in the world (NebulaParticleShape, eight rows from the instance table's z) and the program builds its shape from the
// camera of the picture drawn: the quads (on the shape's planes, or billboards, Y- and D-billboards in the view's
// plane, the material's place and coordinate tables at params.w and test.w), points and lines widened as the widened
// lines were (TypedDraw::widen's corners), and stripes, each instance joined to the next. The game's eye-space matrices
// and the camera's inverse are gone: a billboard's corner is its place plus the view's axes times the old eye-space
// matrix's corner (the view's rotation turned back). Everything a particle changes goes from what it was a game frame ago
// to what it is at the presented picture's time (view_scale.y): its place, size, turn, way, colours and coordinates. The
// pixel stage is particle.hlsl's.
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

#define SHAPE_ROWS 8u
#define STRIPE_FIRST 0x400u
#define STRIPE_LAST 0x800u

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
float3 shape_coord(uint mode, float2 st, float frame, float3 eye, float time) {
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
        const float3 now = float3(dot(material.prj[0], e), dot(material.prj[1], e), dot(material.prj[2], e));
        const float3 was = float3(dot(material.prj_before[0], e), dot(material.prj_before[1], e), dot(material.prj_before[2], e));
        return lerp(was, now, time);
    }
    return float3(st, 1.0);
}

// A way with its length, from `was` to `now` at `time`: the length by the time, the way along the shorter turn (two
// opposite ways: the one it has now).
float3 shape_turn(float3 was, float3 now, float time) {
    const float l0 = length(was);
    const float l1 = length(now);
    if (l0 <= 1.0e-9 || l1 <= 1.0e-9) {
        return lerp(was, now, time);
    }
    const float3 way = lerp(was / l0, now / l1, time);
    const float l = length(way);
    return (l > 1.0e-3 ? way / l : now / l1) * lerp(l0, l1, time);
}

// A quad's corner `p` (its plane's units) from the particle's place, in the world: the shape's values between the game
// frame before (rows 5-7) and this one (2-4) at `time`, seen along the view's axes.
float3 shape_offset(uint shape, uint at, float3 p, float time, float3 vx, float3 vy, float3 vz) {
    const float3 a0 = rows[at + 5u].xyz;
    const float3 b0 = rows[at + 6u].xyz;
    const float3 c0 = rows[at + 7u].xyz;
    const float3 a1 = rows[at + 2u].xyz;
    const float3 b1 = rows[at + 3u].xyz;
    const float3 c1 = rows[at + 4u].xyz;
    // How far along each of the shape's three ways, and the ways in the world.
    float3 along = p;
    float3 way0 = vx;
    float3 way1 = vy;
    float3 way2 = vz;
    // The old eye-space matrix's rows (ParticleDraw.cpp's billboards), then turned back into the world.
    const float sx = lerp(a0.x, a1.x, time);
    const float sy = lerp(a0.y, a1.y, time);
    float3 e0 = float3(0.0, 0.0, 0.0);
    float3 e1 = float3(0.0, 0.0, 0.0);
    float3 e2 = float3(0.0, 0.0, 1.0);
    if (shape == KIND_WORLD) {
        way0 = shape_turn(a0, a1, time);
        way1 = shape_turn(b0, b1, time);
        way2 = shape_turn(c0, c1, time);
        e0 = float3(1.0, 0.0, 0.0);
        e1 = float3(0.0, 1.0, 0.0);
    } else if (shape == KIND_D_BILLBOARD) {
        // The way it faces crossed with the view's z, turned into the view.
        const float3 d = cross(shape_turn(b0, b1, time), vz);
        const bool shows = !near_zero(d);
        along = shows ? p : float3(0.0, 0.0, 0.0);
        const float3 u = shows ? normalize(d) : float3(1.0, 0.0, 0.0);
        const float dx = dot(vx, u);
        const float dy = dot(vy, u);
        e0 = float3(dx * sx, -dy * sy, 0.0);
        e1 = float3(dy * sx, dx * sy, 0.0);
    } else {
        const float3 turn = shape_turn(float3(a0.z, b0.x, 0.0), float3(a1.z, b1.x, 0.0), time);
        const float sn = turn.x;
        const float cs = turn.y;
        e0 = float3(cs * sx, -sn * sy, 0.0);
        e1 = float3(sn * sx, cs * sy, 0.0);
        if (shape == KIND_Y_BILLBOARD) {
            // EmitterManager::calcYBBCam: the view's y and z rows' y parts, unit length.
            const bool shows = !near_zero(float3(0.0, vy.y, vz.y));
            along = shows ? p : float3(0.0, 0.0, 0.0);
            const float2 yz = shows ? normalize(float2(vy.y, vz.y)) : float2(1.0, 0.0);
            e2 = float3(e1.x * yz.y, e1.y * yz.y, yz.x);
            e1 = float3(e1.x * yz.x, e1.y * yz.x, -yz.y);
        }
    }
    const float3 eye = float3(dot(e0, along), dot(e1, along), dot(e2, along));
    precise float3 w = way0 * eye.x;
    w = w + way1 * eye.y;
    w = w + way2 * eye.z;
    return w;
}

// A stripe's corner (its first or second) of the particle whose rows are at `at`, at `time`.
float3 stripe_corner(uint at, bool second, float time) {
    return second ? lerp(rows[at + 3u].xyz, rows[at + 2u].xyz, time) : lerp(rows[at + 1u].xyz, rows[at].xyz, time);
}

// The stripe between this particle (s 0) and the next (1) at `time`: a Catmull-Rom curve through its particles, its knots
// the square roots of the ways between them (centripetal: no loop or overshoot where particles crowd), the same knots for
// both edges. A segment at the stripe's end is the parabola its other end's way makes.
float3 stripe_place(uint at, uint kind, bool second, float s, float time) {
    const float3 p1 = stripe_corner(at, second, time);
    const float3 p2 = stripe_corner(at + SHAPE_ROWS, second, time);
    const float3 m1 = p1 + stripe_corner(at, !second, time);
    const float3 m2 = p2 + stripe_corner(at + SHAPE_ROWS, !second, time);
    const float k12 = sqrt(0.5 * length(m2 - m1));
    if (k12 <= 1.0e-3 || s <= 0.0 || s >= 1.0) {
        return lerp(p1, p2, s);
    }
    float3 p0 = 2.0 * p1 - p2;
    float3 p3 = 2.0 * p2 - p1;
    float k01 = k12;
    float k23 = k12;
    if ((kind & STRIPE_FIRST) == 0u) {
        p0 = stripe_corner(at - SHAPE_ROWS, second, time);
        k01 = sqrt(0.5 * length(m1 - p0 - stripe_corner(at - SHAPE_ROWS, !second, time)));
    }
    if ((kind & STRIPE_LAST) == 0u) {
        p3 = stripe_corner(at + 2u * SHAPE_ROWS, second, time);
        k23 = sqrt(0.5 * length(p3 + stripe_corner(at + 2u * SHAPE_ROWS, !second, time) - m2));
    }
    k01 = max(k01, 0.05 * k12);
    k23 = max(k23, 0.05 * k12);
    float3 t1 = k12 * ((p1 - p0) / k01 - (p2 - p0) / (k01 + k12) + (p2 - p1) / k12);
    float3 t2 = k12 * ((p2 - p1) / k12 - (p3 - p1) / (k12 + k23) + (p3 - p2) / k23);
    if ((kind & STRIPE_FIRST) != 0u) {
        t1 = 2.0 * (p2 - p1) - t2;
    } else if ((kind & STRIPE_LAST) != 0u) {
        t2 = 2.0 * (p2 - p1) - t1;
    }
    const float s2 = s * s;
    const float s3 = s2 * s;
    return (2.0 * s3 - 3.0 * s2 + 1.0) * p1 + (s3 - 2.0 * s2 + s) * t1 + (3.0 * s2 - 2.0 * s3) * p2 + (s3 - s2) * t2;
}

// The light a particle takes at `eye` with the normal `n` (both in the view), as a factor of its colour in linear light:
// the key light, as much of it as reaches the emitter, and the light from all about, more from above. A sprite stands for a
// cloud, not a drop: PARTICLE_MANY_TIMES of the key light was scattered many times over and leaves alike every way, wrapped
// round the puff (Bohren 1987), so spray with the sun behind the eye is white; by one scattering alone it gave back a
// tenth. The rest was scattered once, toward the eye by Henyey and Greenstein's function (1 where it scatters alike every
// way), through the thin of the puff whichever way it faces: smoke before the sun shines.
#define PARTICLE_MANY_TIMES 0.75
float3 particle_light(float3 eye, float3 n, float3 key) {
    const float3 to_eye = dot(eye, eye) > 0.0 ? normalize(-eye) : float3(0.0, 0.0, 1.0);
    const float g = material.substance.z;
    const float around = max(1.0 + g * g + 2.0 * g * dot(key, to_eye), 1.0e-4);
    const float once = min((1.0 - g * g) / (around * sqrt(around)), 4.0);
    const float wrapped = 0.35 + 0.65 * saturate((dot(n, key) + 0.5) / 1.5);
    const float3 up = (view_flags & 1u) != 0u ? view_sky_up : float3(0.0, 1.0, 0.0);
    const float3 light = material.ambient.rgb * (1.0 + 0.3 * dot(n, up)) + material.key_light.rgb * (material.key_way.w * lerp(once, wrapped, PARTICLE_MANY_TIMES));
    return lerp(float3(1.0, 1.0, 1.0), clamp(light, 0.15, 3.0), material.substance.y);
}

NativeVaryings native_vs(ShapeVertexIn input) {
    const uint at = instances[draw_first_instance].z + input.instance * SHAPE_ROWS;
    const float4 r0 = rows[at];
    const float4 r1 = rows[at + 1u];
    const float4 r2 = rows[at + 2u];
    const float4 r3 = rows[at + 3u];
    const float4 r4 = rows[at + 4u];
    const float4 r5 = rows[at + 5u];
    const float4 r6 = rows[at + 6u];
    const float4 r7 = rows[at + 7u];
    const uint kind = asuint(r0.w);
    const uint shape = kind & 0xFFu;
    const float time = view_scale.y;
    // The view: the draw matrix's rows (the camera's; the particles' matrix is the world's).
    const uint view = instances[draw_first_instance].x;
    const float3 vx = rows[view].xyz;
    const float3 vy = rows[view + 1u].xyz;
    const float3 vz = rows[view + 2u].xyz;

    // The corner's place in this picture and in the one before, its own coordinates; the particle's middle.
    float3 here = lerp(r1.xyz, r0.xyz, time);
    float3 before = lerp(r1.xyz, r0.xyz, view_scale.z);
    const float3 middle = here;
    float2 st = float2(0.0, 0.0);
    float4 prm = lerp(particle_color(asuint(r5.w)), particle_color(asuint(r1.w)), time);
    float4 env = lerp(particle_color(asuint(r6.w)), particle_color(asuint(r2.w)), time);
    // Points and lines: the edge the corner is on and the line's other end; the width; the soft fade's share of the size.
    uint wide = 0u;
    bool right = false;
    bool bottom = false;
    bool far_end = false;
    float3 other = here;
    const float size = lerp(r7.x, r4.x, time);
    float reach = 1.0e6;
    float3 normal = float3(0.0, 0.0, 1.0);
    if (shape <= KIND_D_BILLBOARD) {
        const uint quad = input.vertex / 6u;
        const uint corner = quad_corner(input.vertex - quad * 6u);
        const float3 p = quad_place(uint(material.params.w) + quad * 72u + corner);
        st = quad_coord(uint(material.test.w) + corner);
        const float3 offset = shape_offset(shape, at, p, time, vx, vy, vz);
        here += offset;
        before += shape_offset(shape, at, p, view_scale.z, vx, vy, vz);
        // Round as a puff: the corner's normal leans out from the middle.
        reach = 0.5 * length(offset);
        const float3 out_eye = float3(dot(vx, offset), dot(vy, offset), dot(vz, offset));
        normal = normalize(float3(0.0, 0.0, 1.0) + (reach > 0.0 ? out_eye / (2.0 * reach) : float3(0.0, 0.0, 0.0)));
    } else if (shape == KIND_STRIPE) {
        // The old strip's two triangles between this particle's corners (c0, c1) and the next's: c0 c1 c0', c1 c1' c0',
        // cut into r4.y pieces along the curve through the particles.
        const uint cuts = max(uint(r4.y), 1u);
        const uint piece = input.vertex / 6u;
        const uint v = input.vertex - piece * 6u;
        const bool next = v == 2u || v == 4u || v == 5u;
        const bool second = v == 1u || v == 3u || v == 4u;
        const float s = float(piece + (next ? 1u : 0u)) / float(cuts);
        here = stripe_place(at, kind, second, s, time);
        before = stripe_place(at, kind, second, s, view_scale.z);
        reach = 0.5 * length(here - stripe_place(at, kind, !second, s, time));
        const uint on = at + SHAPE_ROWS;
        st = float2(second ? 1.0 : 0.0, lerp(size, lerp(rows[on + 7u].x, rows[on + 4u].x, time), s));
        prm = lerp(prm, lerp(particle_color(asuint(rows[on + 5u].w)), particle_color(asuint(rows[on + 1u].w)), time), s);
        env = lerp(env, lerp(particle_color(asuint(rows[on + 6u].w)), particle_color(asuint(rows[on + 2u].w)), time), s);
    } else {
        // A point's corner or a line's (TypedDraw::widen's corners: a b, a b right, b a right, b a).
        const uint q = quad_corner(input.vertex);
        right = q == 1u || q == 2u;
        if (shape == KIND_POINT) {
            wide = 1u;
            bottom = q >= 2u;
        } else {
            wide = 2u;
            far_end = q >= 2u;
            const float3 tip = lerp(r3.xyz, r2.xyz, time);
            other = far_end ? here : tip;
            if (far_end) {
                here = tip;
                before = lerp(r3.xyz, r2.xyz, view_scale.z);
            }
            st = float2(0.0, far_end ? 1.0 : 0.0);
        }
    }

    const Place place = native_place_moved(here, before, 0u, 0u);
    NativeVaryings o = (NativeVaryings)0;
    PLACE_OUT(o, place);
    const float3 uv = shape_coord((kind >> 8u) & 3u, st, lerp(r7.w, r3.w, time), place.eye, time);
    particle_out(uv.xy, uv.z, st, prm, env, o);
    if ((view_flags & 8u) != 0u) {
        const float3 key = float3(dot(vx, material.key_way.xyz), dot(vy, material.key_way.xyz), dot(vz, material.key_way.xyz));
        float fade = min(material.substance.w, reach);
        const uint soft = uint(material.ambient.w);
        if ((soft & 16u) != 0u && (soft & 3u) != 0u && shape >= KIND_BILLBOARD && shape <= KIND_D_BILLBOARD) {
            // White water facing the eye is a cloud as deep as it is wide (particle.hlsl particle_cloud): its depth is its near side's.
            const float deep = min(1.4142 * reach, 0.5 * max(o.pos.w, 0.0));
            const float side = PARTICLE_NEAR * deep;
            o.pos.z = min(o.pos.z + projection[2][3] * side / max(o.pos.w - side, 1.0e-3), max(o.pos.z, o.pos.w));
            fade = -deep;
        }
        o.uv[2] = float4(particle_light(row_times_point(view, float4(middle, 1.0)), normal, key), fade);
    }
    // A point or line is at least a pixel wide; a thinner one shows by as much less, so it neither breaks up nor crawls.
    if (wide == 1u) {
        // A point: moved out by its size in pixels each way; the texture spreads a texel on the far edges.
        const float2 signs = float2(right ? 1.0 : -1.0, bottom ? -1.0 : 1.0);
        const float half_point = max(draw_half_point * size, 0.5);
        o.color.a *= saturate(draw_half_point * size / half_point);
        o.pos.xy += signs * half_point / line_point_raster.xy * o.pos.w;
        if ((draw_flags & 2u) != 0u) {
            const float2 spread = float2(right ? 1.0 : 0.0, bottom ? 1.0 : 0.0);
            o.uv[0].xy += spread;
            o.uv[1].xy += spread;
        }
    } else if (wide == 2u) {
        // A line: moved out square to it on the screen, the same width whichever way it runs. An end behind the eye has
        // no place on the screen; the other end's side of the way then stands for it.
        const float4 tip = mul(projection, float4(row_times_point(place.row, float4(other, 1.0)), 1.0));
        const float2 a = o.pos.xy * line_point_raster.xy / max(o.pos.w, 1.0e-3);
        const float2 b = tip.xy * line_point_raster.xy / max(tip.w, 1.0e-3);
        const float2 along = far_end ? a - b : b - a;
        const float run = length(along);
        const float2 side = run > 1.0e-3 ? float2(along.y, -along.x) / run : float2(1.0, 0.0);
        const float half_line = max(draw_half_line * size, 0.5);
        o.color.a *= saturate(draw_half_line * size / half_line);
        const float2 move = side * half_line / line_point_raster.xy;
        o.pos.xy += (right ? move : -move) * o.pos.w;
        if ((draw_flags & 1u) != 0u) {
            const float spread = right ? 1.0 : 0.0;
            o.uv[0].x += spread;
            o.uv[1].x += spread;
        }
    }
    return o;
}
