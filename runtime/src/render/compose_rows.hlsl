// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The compose pass (compose_rows_shape.h, FRAME-MODEL 2.13): the rows the vertex stage reads for a picture, made on the
// graphics card from the list's joints and the picture's cameras, as the tests' CPU reference makes them
// (core/compose_reference.cpp). One thread a draw matrix (a job): its joint at the picture's time (joints_at: a world joint's
// motion between the two steps, affine_motion_at; an eye joint's, eye_at), or an envelope's sum of its joints over their
// inverse binds (weighted_sum); the camera times it; the normal rows (the place's own when no joint has scale, else its
// inverse transpose); a billboard joint turned to the camera; the bump model's normal scale. Six rows a job, written
// where the CPU's were, so everything that reads rows reads them unchanged. The sums keep the reference's order and
// nothing fuses (precise), so a step's rows are compose_rows' to the bit but for the device's divisions and roots;
// between steps the slerp's sines are the device's.

cbuffer ComposeConstants : register(b0) {
    uint g_job_count;
    uint g_inputs_at;  // the inputs' first row (the jobs first)
    uint g_rows_at;    // the walk's first row
    uint g_moving;     // 1: a job's motion stands for its joint (the picture is between two steps)
    float g_t;         // the picture's time between the steps
    uint g_cameras_at; // the walk's cameras' first row
};

// The rows ring from its base: the walk's rows, written, and its inputs, read (the list's jobs, joint records, mixes,
// motions and inverse binds, and the walk's cameras, compose_rows_shape.h). One view of one buffer: a read-only view of it beside the written
// one is refused where the buffer is held for writing (a Direct3D 12 or 11 buffer in the unordered-access state).
RWStructuredBuffer<float4> u_ring : register(u0);

static const uint kNone = 0xFFFFFFFFu;

struct Rows34 {
    float4 r[3];
};

float4 input_row(uint at) {
    return u_ring[g_inputs_at + at];
}

Rows34 load34(uint at) {
    Rows34 m;
    m.r[0] = input_row(at);
    m.r[1] = input_row(at + 1u);
    m.r[2] = input_row(at + 2u);
    return m;
}

Rows34 camera34(uint at) {
    Rows34 m;
    m.r[0] = u_ring[g_cameras_at + at];
    m.r[1] = u_ring[g_cameras_at + at + 1u];
    m.r[2] = u_ring[g_cameras_at + at + 2u];
    return m;
}

// compose.cpp concat_row: the three products summed left to right, the translation last.
float4 concat_row(float4 a, Rows34 b) {
    precise float4 sum = a.x * b.r[0] + a.y * b.r[1];
    sum = sum + a.z * b.r[2];
    sum.w = sum.w + a.w;
    return sum;
}

// affine.cpp affine_motion_at: a rigid pair turns on the sphere and stretches on a line, else every value on a line;
// the translation always on a line.
Rows34 motion_at(uint at, float t) {
    const Rows34 a = load34(at);
    const Rows34 b = load34(at + 3u);
    const float4 qa = input_row(at + 6u);
    const float4 qb = input_row(at + 7u);
    const float4 tail = input_row(at + 14u);  // theta, 1 / sin theta, rigid
    Rows34 m;
    if (tail.z == 0.0f) {
        [unroll] for (uint i = 0u; i < 3u; ++i) {
            precise float4 v = a.r[i] + (b.r[i] - a.r[i]) * t;
            m.r[i] = v;
        }
    } else {
        precise float wa = 1.0f - t;
        precise float wb = t;
        if (tail.x != 0.0f) {
            wa = sin((1.0f - t) * tail.x) * tail.y;
            wb = sin(t * tail.x) * tail.y;
        }
        precise float4 q = qa * wa + qb * wb;
        precise float norm = q.x * q.x + q.y * q.y;
        norm = norm + q.z * q.z;
        norm = norm + q.w * q.w;
        if (!(norm > 1e-12f)) {
            q = qa;
            norm = 1.0f;
        }
        norm = 1.0f / sqrt(norm);
        q = q * norm;
        const float x = q.x, y = q.y, z = q.z, w = q.w;
        precise float3x3 rot = float3x3(1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y - z * w), 2.0f * (x * z + y * w),
                                        2.0f * (x * y + z * w), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z - x * w),
                                        2.0f * (x * z - y * w), 2.0f * (y * z + x * w), 1.0f - 2.0f * (x * x + y * y));
        const float4 sa0 = input_row(at + 8u), sa1 = input_row(at + 9u), sa2 = input_row(at + 10u);
        const float4 sb0 = input_row(at + 11u), sb1 = input_row(at + 12u), sb2 = input_row(at + 13u);
        const float sa[9] = {sa0.x, sa0.y, sa0.z, sa0.w, sa1.x, sa1.y, sa1.z, sa1.w, sa2.x};
        const float sb[9] = {sb0.x, sb0.y, sb0.z, sb0.w, sb1.x, sb1.y, sb1.z, sb1.w, sb2.x};
        float s[9];
        [unroll] for (uint k = 0u; k < 9u; ++k) {
            precise float v = sa[k] + (sb[k] - sa[k]) * t;
            s[k] = v;
        }
        [unroll] for (uint r = 0u; r < 3u; ++r) {
            [unroll] for (uint c = 0u; c < 3u; ++c) {
                precise float v = rot[r][0] * s[c] + rot[r][1] * s[3u + c];
                v = v + rot[r][2] * s[6u + c];
                m.r[r][c] = v;
            }
            precise float move = a.r[r].w + (b.r[r].w - a.r[r].w) * t;
            m.r[r].w = move;
        }
    }
    return m;
}

// compose.cpp inverse_transpose: the cofactors over the determinant; a matrix of no volume leaves the rows as given.
void inverse_transpose(Rows34 m, inout Rows34 n) {
    precise float c00 = m.r[1].y * m.r[2].z - m.r[2].y * m.r[1].z;
    precise float c01 = m.r[1].z * m.r[2].x - m.r[2].z * m.r[1].x;
    precise float c02 = m.r[1].x * m.r[2].y - m.r[1].y * m.r[2].x;
    precise float c10 = m.r[2].y * m.r[0].z - m.r[0].y * m.r[2].z;
    precise float c11 = m.r[2].z * m.r[0].x - m.r[0].z * m.r[2].x;
    precise float c12 = m.r[0].y * m.r[2].x - m.r[0].x * m.r[2].y;
    precise float c20 = m.r[0].y * m.r[1].z - m.r[1].y * m.r[0].z;
    precise float c21 = m.r[0].z * m.r[1].x - m.r[1].z * m.r[0].x;
    precise float c22 = m.r[0].x * m.r[1].y - m.r[0].y * m.r[1].x;
    precise float det = m.r[0].x * c00 + m.r[1].x * c10;
    det = det + m.r[2].x * c20;
    if (det == 0.0f) {
        return;
    }
    precise float inv = 1.0f / det;
    n.r[0] = float4(c00 * inv, c01 * inv, c02 * inv, 0.0f);
    n.r[1] = float4(c10 * inv, c11 * inv, c12 * inv, 0.0f);
    n.r[2] = float4(c20 * inv, c21 * inv, c22 * inv, 0.0f);
}

Rows34 times(Rows34 a, Rows34 b) {
    Rows34 m;
    m.r[0] = concat_row(a.r[0], b);
    m.r[1] = concat_row(a.r[1], b);
    m.r[2] = concat_row(a.r[2], b);
    return m;
}

// A joint record's joint at the picture's time (compose_rows_shape.h Record; compose_reference.cpp joints_at, eye_at).
Rows34 joint_at(uint at) {
    const uint4 head = asuint(input_row(at));
    Rows34 m;
    if (g_moving == 0u || head.x == kNone) {
        m = load34(at + 1u);
    } else if (head.z != 0u) {
        m = load34(head.x);
    } else {
        m = motion_at(head.x, g_t);
    }
    if (g_moving != 0u && head.y != kNone) {
        m = times(camera34(head.y), m);
    }
    return m;
}

// ---- Dual-quaternion skinning (A1.2; galaxy/math/continuous_motion.h DqsAccumulator, step for step, as rt_pose.hlsl) ----
static const float kDqsRigidTolerance = 1e-3f;

float4 dq_multiply(float4 p, float4 q) {
    return float4(p.w * q.xyz + q.w * p.xyz + cross(p.xyz, q.xyz), p.w * q.w - dot(p.xyz, q.xyz));
}

// Shepperd: the largest of the four squares first; r[row][col].
float4 dq_from_rotation(float3x3 r) {
    float4 q;
    const float trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0.0f) {
        const float s = 0.5f / sqrt(trace + 1.0f);
        q = float4((r[2][1] - r[1][2]) * s, (r[0][2] - r[2][0]) * s, (r[1][0] - r[0][1]) * s, 0.25f / s);
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const float s = 2.0f * sqrt(max(1.0f + r[0][0] - r[1][1] - r[2][2], 1e-30f));
        q = float4(0.25f * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s, (r[2][1] - r[1][2]) / s);
    } else if (r[1][1] > r[2][2]) {
        const float s = 2.0f * sqrt(max(1.0f + r[1][1] - r[0][0] - r[2][2], 1e-30f));
        q = float4((r[0][1] + r[1][0]) / s, 0.25f * s, (r[1][2] + r[2][1]) / s, (r[0][2] - r[2][0]) / s);
    } else {
        const float s = 2.0f * sqrt(max(1.0f + r[2][2] - r[0][0] - r[1][1], 1e-30f));
        q = float4((r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25f * s, (r[1][0] - r[0][1]) / s);
    }
    return q * rsqrt(max(dot(q, q), 1e-30f));
}

// One joint taken apart (continuous_motion.h dqs_joint): false when its 3x3 part is no rotation times one scale.
bool dq_joint(Rows34 m, out float4 real, out float4 dual, out float scale, out bool mirrored) {
    real = float4(0.0f, 0.0f, 0.0f, 1.0f);
    dual = (float4)0;
    scale = 1.0f;
    mirrored = false;
    const float3 c0 = float3(m.r[0].x, m.r[1].x, m.r[2].x);
    const float3 c1 = float3(m.r[0].y, m.r[1].y, m.r[2].y);
    const float3 c2 = float3(m.r[0].z, m.r[1].z, m.r[2].z);
    const float l0 = dot(c0, c0), l1 = dot(c1, c1), l2 = dot(c2, c2);
    const float mean = (l0 + l1 + l2) / 3.0f;
    if (!(mean > 1e-30f)) {
        return false;
    }
    const float tol = kDqsRigidTolerance * mean;
    if (abs(l0 - mean) > tol || abs(l1 - mean) > tol || abs(l2 - mean) > tol || abs(dot(c0, c1)) > tol || abs(dot(c0, c2)) > tol ||
        abs(dot(c1, c2)) > tol) {
        return false;
    }
    const float3x3 a = float3x3(m.r[0].xyz, m.r[1].xyz, m.r[2].xyz);
    mirrored = determinant(a) < 0.0f;
    scale = sqrt(mean);
    const float inv = 1.0f / scale;
    const float flip = mirrored ? -1.0f : 1.0f;
    const float3x3 r = float3x3(a[0][0] * inv * flip, a[0][1] * inv, a[0][2] * inv,
                                a[1][0] * inv * flip, a[1][1] * inv, a[1][2] * inv,
                                a[2][0] * inv * flip, a[2][1] * inv, a[2][2] * inv);
    real = dq_from_rotation(r);
    dual = 0.5f * dq_multiply(float4(m.r[0].w, m.r[1].w, m.r[2].w, 0.0f), real);
    return true;
}

// The envelope's place: each joint times its inverse bind, weighted in the envelope's order, blended as dual
// quaternions where every joint is rigid and of one handedness (a twist keeps the limb's volume), else summed (compose.cpp
// weighted_sum, the console's envelope sum, exact for what it is: a squash, a shear).
Rows34 weighted_sum(uint first, uint count) {
    Rows34 sum;
    sum.r[0] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    sum.r[1] = sum.r[0];
    sum.r[2] = sum.r[0];
    bool any = false, rigid = true, mirrored = false;
    float total = 0.0f, scale = 0.0f;
    float4 sum_real = (float4)0, sum_dual = (float4)0, first_real = (float4)0;
    [loop] for (uint i = 0u; i < count; ++i) {
        const uint4 mix = asuint(input_row(first + i));
        const Rows34 world = joint_at(mix.x);
        const Rows34 inverse = load34(mix.y);
        const float weight = asfloat(mix.z);
        Rows34 product;
        [unroll] for (uint r = 0u; r < 3u; ++r) {
            product.r[r] = concat_row(world.r[r], inverse);
            precise float4 v = sum.r[r] + product.r[r] * weight;
            sum.r[r] = v;
        }
        if (!(weight > 0.0f) || !rigid) {
            continue;
        }
        float4 real, dual;
        float s;
        bool m;
        if (!dq_joint(product, real, dual, s, m) || (any && m != mirrored)) {
            rigid = false;
            continue;
        }
        if (!any) {
            first_real = real;
            mirrored = m;
        } else if (dot(first_real, real) < 0.0f) {
            real = -real;
            dual = -dual;
        }
        any = true;
        total += weight;
        scale += weight * s;
        sum_real += weight * real;
        sum_dual += weight * dual;
    }
    const float len = sqrt(dot(sum_real, sum_real));
    if (!any || !rigid || !(len > 1e-30f)) {
        return sum;
    }
    const float4 real = sum_real / len;
    const float4 dual = sum_dual / len;
    const float4 t = dq_multiply(dual, float4(-real.xyz, real.w));
    const float x = real.x, y = real.y, z = real.z, w = real.w;
    const float flip = mirrored ? -1.0f : 1.0f;
    Rows34 blended;
    blended.r[0] = float4((1.0f - 2.0f * (y * y + z * z)) * scale * flip, 2.0f * (x * y - z * w) * scale, 2.0f * (x * z + y * w) * scale,
                          2.0f * t.x * total);
    blended.r[1] = float4(2.0f * (x * y + z * w) * scale * flip, (1.0f - 2.0f * (x * x + z * z)) * scale, 2.0f * (y * z - x * w) * scale,
                          2.0f * t.y * total);
    blended.r[2] = float4(2.0f * (x * z - y * w) * scale * flip, 2.0f * (y * z + x * w) * scale, (1.0f - 2.0f * (x * x + y * y)) * scale,
                          2.0f * t.z * total);
    return blended;
}

// compose.cpp billboard: each column's length on the diagonal, the translation kept.
void billboard(inout Rows34 m) {
    precise float x = m.r[0].x * m.r[0].x + m.r[1].x * m.r[1].x;
    x = x + m.r[2].x * m.r[2].x;
    precise float y = m.r[0].y * m.r[0].y + m.r[1].y * m.r[1].y;
    y = y + m.r[2].y * m.r[2].y;
    precise float z = m.r[0].z * m.r[0].z + m.r[1].z * m.r[1].z;
    z = z + m.r[2].z * m.r[2].z;
    if (x > 0.0f) x = sqrt(x);
    if (y > 0.0f) y = sqrt(y);
    if (z > 0.0f) z = sqrt(z);
    m.r[0].xyz = float3(x, 0.0f, 0.0f);
    m.r[1].xyz = float3(0.0f, y, 0.0f);
    m.r[2].xyz = float3(0.0f, 0.0f, z);
}

// compose.cpp billboard_y: the X and Z columns' lengths, the Y column kept, Z turned in the Y-Z plane.
void billboard_y(inout Rows34 m) {
    precise float x = m.r[0].x * m.r[0].x + m.r[1].x * m.r[1].x;
    x = x + m.r[2].x * m.r[2].x;
    precise float z = m.r[0].z * m.r[0].z + m.r[1].z * m.r[1].z;
    z = z + m.r[2].z * m.r[2].z;
    if (x > 0.0f) x = sqrt(x);
    if (z > 0.0f) z = sqrt(z);
    float vy = -m.r[2].y;
    float vz = m.r[1].y;
    precise float span = 0.0f * 0.0f + vz * vz;
    span = span + vy * vy;
    precise float r = 1.0f / sqrt(span);
    if (!isfinite(r)) {
        // A Y column along X has no direction in the Y-Z plane: the Z axis stands in.
        r = 1.0f;
        vy = 0.0f;
        vz = 1.0f;
    }
    precise float yz = (vy * r) * z;
    precise float zz = (vz * r) * z;
    m.r[0].x = x;
    m.r[0].z = 0.0f;
    m.r[1].x = 0.0f;
    m.r[1].z = yz;
    m.r[2].x = 0.0f;
    m.r[2].z = zz;
}

[numthreads(64, 1, 1)]
void ComposeCS(uint3 id : SV_DispatchThreadID) {
    if (id.x >= g_job_count) {
        return;
    }
    const uint at = id.x * 3u;
    // The place's row from the walk's first; the joint record's or the first mix's; the camera's; the mixes.
    const uint4 job = asuint(input_row(at));
    const uint flags = asuint(input_row(at + 1u).x);
    if ((flags & 128u) != 0u) {
        // A world light (FRAME-MODEL 2.14): its place and direction in the picture's view, in the rows the walk wrote
        // (colour; the cosine terms and distance x; distance y and z, place x and y; place z, direction). A value that is
        // not finite leaves the light as it is.
        const uint light = g_rows_at + job.x;
        float4 r2 = u_ring[light + 2u];
        float4 r3 = u_ring[light + 3u];
        const float3 p = float3(r2.z, r2.w, r3.x);
        const float3 d = r3.yzw;
        if (all(isfinite(p)) && all(isfinite(d))) {
            const Rows34 v = camera34(job.z);
            precise float3 e;
            precise float3 n;
            [unroll] for (uint i = 0u; i < 3u; ++i) {
                e[i] = v.r[i].x * p.x + v.r[i].y * p.y + v.r[i].z * p.z + v.r[i].w;
                n[i] = v.r[i].x * d.x + v.r[i].y * d.y + v.r[i].z * d.z;
            }
            r2.z = e.x;
            r2.w = e.y;
            r3 = float4(e.z, n);
            u_ring[light + 2u] = r2;
            u_ring[light + 3u] = r3;
        }
        return;
    }
    const uint base_row = asuint(input_row(at + 1u).y);
    const float3 normal_scale = input_row(at + 2u).xyz;

    Rows34 place;
    if (job.w != 0u) {
        place = weighted_sum(job.y, job.w);
    } else {
        place = joint_at(job.y);
    }
    // The view over the joints: the camera's, a calc-mode-2 block's base (mixed at t), or the camera times the base.
    if (base_row != kNone) {
        Rows34 base = load34(base_row);
        if (g_moving != 0u && (flags & 8u) != 0u) {
            // The motion from the step before's base (compose_plan.cpp), taken at t as a joint's: a turning base stays a
            // turn between steps (A1.4), never a mix of two rotations that shrinks the model half way.
            base = motion_at(base_row + 3u, g_t);
        }
        if ((flags & 16u) != 0u) {
            // A sky: its place about the centre the game put it on, turned by the picture's camera alone.
            [unroll] for (uint i = 0u; i < 3u; ++i) {
                precise float about = place.r[i].w - base.r[i].w;
                place.r[i].w = about;
            }
            if (job.z != kNone) {
                Rows34 turn = camera34(job.z);
                [unroll] for (uint k = 0u; k < 3u; ++k) {
                    turn.r[k].w = 0.0f;
                }
                place = times(turn, place);
            }
        } else {
            if (job.z != kNone) {
                base = times(camera34(job.z), base);
            }
            place = times(base, place);
        }
    } else if (job.z != kNone) {
        place = times(camera34(job.z), place);
    }
    Rows34 normal;
    normal.r[0] = float4(0.0f, 0.0f, 0.0f, 0.0f);
    normal.r[1] = normal.r[0];
    normal.r[2] = normal.r[0];
    if ((flags & 1u) != 0u) {
        [unroll] for (uint i = 0u; i < 3u; ++i) {
            normal.r[i] = float4(place.r[i].xyz, 0.0f);
        }
    } else {
        inverse_transpose(place, normal);
    }
    if ((flags & 2u) != 0u) {
        billboard(place);
        precise float nx = 1.0f / place.r[0].x;
        precise float ny = 1.0f / place.r[1].y;
        precise float nz = 1.0f / place.r[2].z;
        normal.r[0] = float4(nx, 0.0f, 0.0f, 0.0f);
        normal.r[1] = float4(0.0f, ny, 0.0f, 0.0f);
        normal.r[2] = float4(0.0f, 0.0f, nz, 0.0f);
    } else if ((flags & 4u) != 0u) {
        billboard_y(place);
        inverse_transpose(place, normal);
    }
    if (any(normal_scale != 0.0f)) {
        [unroll] for (uint i = 0u; i < 3u; ++i) {
            precise float3 scaled = normal.r[i].xyz * normal_scale;
            normal.r[i].xyz = scaled;
        }
    }
    // A block that takes another's normal rows: its own job writes the place, its source's the normal (flags 32 and 64).
    const uint out_row = g_rows_at + job.x;
    [unroll] for (uint r = 0u; r < 3u; ++r) {
        if ((flags & 64u) == 0u) {
            u_ring[out_row + r] = place.r[r];
        }
        if ((flags & 32u) == 0u) {
            u_ring[out_row + 3u + r] = normal.r[r];
        }
    }
}
