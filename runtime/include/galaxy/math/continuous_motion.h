// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Continuous motion between two game steps, for the pictures presented between them (A1): unit quaternions, their slerp
// and their weighted mean on the sphere; dual-quaternion skinning (the CPU reference of rt_pose.hlsl and
// compose_rows.hlsl); a tangent laid square to its normal (Gram-Schmidt); a perspective projection between two steps by
// its own parameters; a velocity-continuous (C1) cubic Hermite path from the step history. Header only, no Windows or GPU
// includes (unit-tested offline: frame_interpolation_tests.cpp).

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace galaxy::math {

// ---------------------------------------------------------------------------------------------------------------------
// Unit quaternions (x, y, z, w).

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

[[nodiscard]] inline float quat_dot(const Quat& a, const Quat& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

// q at unit length; the identity when q has no length or is not finite.
[[nodiscard]] inline Quat quat_normalize(const Quat& q) noexcept {
    const float n = std::sqrt(quat_dot(q, q));
    if (!(n > 1e-30f) || !std::isfinite(n)) {
        return Quat{};
    }
    return Quat{q.x / n, q.y / n, q.z / n, q.w / n};
}

// p * q: q's turn first, then p's.
[[nodiscard]] inline Quat quat_multiply(const Quat& p, const Quat& q) noexcept {
    return Quat{p.w * q.x + p.x * q.w + p.y * q.z - p.z * q.y, p.w * q.y + p.y * q.w + p.z * q.x - p.x * q.z,
                p.w * q.z + p.z * q.w + p.x * q.y - p.y * q.x, p.w * q.w - p.x * q.x - p.y * q.y - p.z * q.z};
}

[[nodiscard]] inline Quat quat_conjugate(const Quat& q) noexcept { return Quat{-q.x, -q.y, -q.z, q.w}; }

// The turn from a to b at t along the shorter arc (q and -q are one rotation: b is taken on a's hemisphere), at unit
// length at every t, so a chain of blends never shrinks or grows the rotation it carries. Where the two nearly agree
// (sin theta below float precision) the normalised lerp stands in: there the two agree to the last bit.
[[nodiscard]] inline Quat quat_slerp(const Quat& a_in, const Quat& b_in, float t) noexcept {
    const Quat a = quat_normalize(a_in);
    Quat b = quat_normalize(b_in);
    float c = quat_dot(a, b);
    if (c < 0.0f) {
        c = -c;
        b = Quat{-b.x, -b.y, -b.z, -b.w};
    }
    float wa = 1.0f - t;
    float wb = t;
    if (c < 0.9995f) {
        const float theta = std::acos(std::min(c, 1.0f));
        const float s = std::sin(theta);
        wa = std::sin((1.0f - t) * theta) / s;
        wb = std::sin(t * theta) / s;
    }
    return quat_normalize(Quat{a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb});
}

// The weighted mean of `n` rotations on the unit sphere: each taken on the first's hemisphere (antipodal q and -q are
// one rotation, and summing them would cancel), summed by weight, normalised. The weights need not sum to 1. For two
// rotations it lies on their arc; for any number it is unit length. No weight above 0: the identity.
[[nodiscard]] inline Quat quat_blend(const Quat* q, const float* weights, unsigned n) noexcept {
    Quat sum{0.0f, 0.0f, 0.0f, 0.0f};
    bool any = false;
    Quat first{};
    for (unsigned i = 0; i < n; ++i) {
        if (!(weights[i] > 0.0f)) {
            continue;
        }
        Quat v = quat_normalize(q[i]);
        if (!any) {
            first = v;
            any = true;
        } else if (quat_dot(first, v) < 0.0f) {
            v = Quat{-v.x, -v.y, -v.z, -v.w};
        }
        sum.x += v.x * weights[i];
        sum.y += v.y * weights[i];
        sum.z += v.z * weights[i];
        sum.w += v.w * weights[i];
    }
    return any ? quat_normalize(sum) : Quat{};
}

// The quaternion of a rotation matrix r[row][col] (Shepperd: the largest of the four squares first).
[[nodiscard]] inline Quat quat_from_rotation(const float (&r)[3][3]) noexcept {
    Quat q;
    const float trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0.0f) {
        const float s = 0.5f / std::sqrt(trace + 1.0f);
        q = Quat{(r[2][1] - r[1][2]) * s, (r[0][2] - r[2][0]) * s, (r[1][0] - r[0][1]) * s, 0.25f / s};
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const float s = 2.0f * std::sqrt(std::max(1.0f + r[0][0] - r[1][1] - r[2][2], 1e-30f));
        q = Quat{0.25f * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s, (r[2][1] - r[1][2]) / s};
    } else if (r[1][1] > r[2][2]) {
        const float s = 2.0f * std::sqrt(std::max(1.0f + r[1][1] - r[0][0] - r[2][2], 1e-30f));
        q = Quat{(r[0][1] + r[1][0]) / s, 0.25f * s, (r[1][2] + r[2][1]) / s, (r[0][2] - r[2][0]) / s};
    } else {
        const float s = 2.0f * std::sqrt(std::max(1.0f + r[2][2] - r[0][0] - r[1][1], 1e-30f));
        q = Quat{(r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25f * s, (r[1][0] - r[0][1]) / s};
    }
    return quat_normalize(q);
}

// The rotation matrix r[row][col] of a unit quaternion.
inline void rotation_from_quat(const Quat& q, float (&r)[3][3]) noexcept {
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    r[0][0] = 1.0f - 2.0f * (y * y + z * z);
    r[0][1] = 2.0f * (x * y - z * w);
    r[0][2] = 2.0f * (x * z + y * w);
    r[1][0] = 2.0f * (x * y + z * w);
    r[1][1] = 1.0f - 2.0f * (x * x + z * z);
    r[1][2] = 2.0f * (y * z - x * w);
    r[2][0] = 2.0f * (x * z - y * w);
    r[2][1] = 2.0f * (y * z + x * w);
    r[2][2] = 1.0f - 2.0f * (x * x + y * y);
}

// ---------------------------------------------------------------------------------------------------------------------
// Dual-quaternion skinning (Kavan et al. 2008), the reference rt_pose.hlsl and compose_rows.hlsl follow.
//
// A joint's 3x4 matrix (row-major, p' = M [p, 1]) is rigid when its 3x3 part is a rotation times one scale s: then it is
// a unit dual quaternion (its turn and translation) and that scale. A vertex's (or an envelope's) joints, all rigid and
// of one handedness, blend as dual quaternions: each on the first's hemisphere, summed by weight, normalised; the scales
// blend on a line. A linear blend of rotation matrices is no rotation (a twist of 180 degrees between two joints is a
// flat matrix: the candy wrapper), the dual quaternions' blend always is. A mirrored set (every joint's determinant below
// 0, the game's mirrored models) blends with the mirror D = diag(-1, 1, 1) taken out on the right: M_k = (M_k D) D, so
// the vertex is mirrored first and the rigid parts blend. A set that is not rigid (a squash, a shear) or of mixed
// handedness keeps the linear blend: it is exact for what it is, and no rotation is lost to it that a rigid set has.

struct DualQuat {
    Quat real{};                                // the turn
    Quat dual{0.0f, 0.0f, 0.0f, 0.0f};          // 0.5 (t, 0) * real
};

// One joint's matrix taken apart for the blend.
struct DqsJoint {
    DualQuat dq{};
    float scale = 1.0f;
    bool mirrored = false;
    bool rigid = false;  // false: the 3x3 part is no rotation times one scale (within kDqsRigidTolerance), or not finite
};

// Relative tolerance of a rigid joint: each column's squared length within this of the mean, each pair of columns
// square to this of the mean (float joints composed through a skeleton keep 1e-5 or better).
inline constexpr float kDqsRigidTolerance = 1e-3f;

[[nodiscard]] inline DqsJoint dqs_joint(const float* m) noexcept {
    DqsJoint j;
    for (unsigned i = 0; i < 12u; ++i) {
        if (!std::isfinite(m[i])) {
            return j;
        }
    }
    const float c[3][3] = {{m[0], m[4], m[8]}, {m[1], m[5], m[9]}, {m[2], m[6], m[10]}};  // columns
    const float l0 = c[0][0] * c[0][0] + c[0][1] * c[0][1] + c[0][2] * c[0][2];
    const float l1 = c[1][0] * c[1][0] + c[1][1] * c[1][1] + c[1][2] * c[1][2];
    const float l2 = c[2][0] * c[2][0] + c[2][1] * c[2][1] + c[2][2] * c[2][2];
    const float mean = (l0 + l1 + l2) / 3.0f;
    if (!(mean > 1e-30f)) {
        return j;
    }
    const float d01 = c[0][0] * c[1][0] + c[0][1] * c[1][1] + c[0][2] * c[1][2];
    const float d02 = c[0][0] * c[2][0] + c[0][1] * c[2][1] + c[0][2] * c[2][2];
    const float d12 = c[1][0] * c[2][0] + c[1][1] * c[2][1] + c[1][2] * c[2][2];
    const float tol = kDqsRigidTolerance * mean;
    if (std::fabs(l0 - mean) > tol || std::fabs(l1 - mean) > tol || std::fabs(l2 - mean) > tol || std::fabs(d01) > tol ||
        std::fabs(d02) > tol || std::fabs(d12) > tol) {
        return j;
    }
    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) +
                      m[2] * (m[4] * m[9] - m[5] * m[8]);
    j.mirrored = det < 0.0f;
    j.scale = std::sqrt(mean);
    const float inv = 1.0f / j.scale;
    // R = M D / s for a mirrored joint (its first column turned over), M / s otherwise.
    const float flip = j.mirrored ? -1.0f : 1.0f;
    const float r[3][3] = {{m[0] * inv * flip, m[1] * inv, m[2] * inv},
                           {m[4] * inv * flip, m[5] * inv, m[6] * inv},
                           {m[8] * inv * flip, m[9] * inv, m[10] * inv}};
    j.dq.real = quat_from_rotation(r);
    const Quat t{m[3], m[7], m[11], 0.0f};
    const Quat d = quat_multiply(t, j.dq.real);
    j.dq.dual = Quat{0.5f * d.x, 0.5f * d.y, 0.5f * d.z, 0.5f * d.w};
    j.rigid = true;
    return j;
}

// The blend of `n` joints (3x4 each, `joints[k]` 12 floats) by `weights` as one 3x4 matrix `out`: the dual quaternions'
// rigid transform times the blended scale (and the mirror, for a mirrored set). True when the set blended as dual
// quaternions; false when it is not rigid or of mixed handedness: `out` is then the linear blend sum w_k M_k (the weights
// as given, as the console's envelopes sum them). Weights at or below 0 take no part. No joint with weight: false, `out`
// zero.
// The blend one joint at a time, for a sum of any length in its own order (compose_rows.hlsl and compose_reference.cpp
// weigh an envelope's joints in the envelope's order; dqs_blend weighs a vertex's four): the linear sum and the dual
// quaternions side by side, the dual quaternions' answer where the set stayed rigid and of one handedness.
class DqsAccumulator {
public:
    void add(const float* joint, float w) noexcept {
        if (!(w > 0.0f)) {
            return;
        }
        for (unsigned i = 0; i < 12u; ++i) linear_[i] += w * joint[i];
        if (!rigid_) {
            return;
        }
        const DqsJoint j = dqs_joint(joint);
        if (!j.rigid || (any_ && j.mirrored != mirrored_)) {
            rigid_ = false;
            return;
        }
        DualQuat dq = j.dq;
        if (!any_) {
            first_ = dq.real;
            mirrored_ = j.mirrored;
        } else if (quat_dot(first_, dq.real) < 0.0f) {
            dq.real = Quat{-dq.real.x, -dq.real.y, -dq.real.z, -dq.real.w};
            dq.dual = Quat{-dq.dual.x, -dq.dual.y, -dq.dual.z, -dq.dual.w};
        }
        any_ = true;
        total_ += w;
        scale_ += w * j.scale;
        real_ = Quat{real_.x + w * dq.real.x, real_.y + w * dq.real.y, real_.z + w * dq.real.z, real_.w + w * dq.real.w};
        dual_ = Quat{dual_.x + w * dq.dual.x, dual_.y + w * dq.dual.y, dual_.z + w * dq.dual.z, dual_.w + w * dq.dual.w};
    }

    // The blend in `out` (3x4): true for the dual quaternions', false for the linear sum (not rigid, mixed handedness or
    // no joint with weight: then zero).
    [[nodiscard]] bool result(float* out) const noexcept {
        for (unsigned i = 0; i < 12u; ++i) out[i] = linear_[i];
        if (!any_ || !rigid_) {
            return false;
        }
        const float len = std::sqrt(quat_dot(real_, real_));
        if (!(len > 1e-30f)) {
            return false;
        }
        const Quat real{real_.x / len, real_.y / len, real_.z / len, real_.w / len};
        const Quat dual{dual_.x / len, dual_.y / len, dual_.z / len, dual_.w / len};
        // t = 2 dual real*: the part of dual along real only reaches the scalar, so the translation needs no correction.
        const Quat t = quat_multiply(dual, quat_conjugate(real));
        float r[3][3];
        rotation_from_quat(real, r);
        // The scales on a line by the weights as given (sum w_k s_k), as the linear blend applies them: a set whose weights
        // sum to 1 keeps its scale; the console's envelopes always do.
        const float flip = mirrored_ ? -1.0f : 1.0f;
        for (unsigned row = 0; row < 3u; ++row) {
            out[row * 4u + 0u] = r[row][0] * scale_ * flip;
            out[row * 4u + 1u] = r[row][1] * scale_;
            out[row * 4u + 2u] = r[row][2] * scale_;
        }
        // Weights that do not sum to 1 scale the translation as the linear blend does.
        out[3] = 2.0f * t.x * total_;
        out[7] = 2.0f * t.y * total_;
        out[11] = 2.0f * t.z * total_;
        return true;
    }

private:
    float linear_[12]{};
    Quat real_{0.0f, 0.0f, 0.0f, 0.0f};
    Quat dual_{0.0f, 0.0f, 0.0f, 0.0f};
    Quat first_{};
    float total_ = 0.0f;
    float scale_ = 0.0f;
    bool any_ = false;
    bool rigid_ = true;
    bool mirrored_ = false;
};

[[nodiscard]] inline bool dqs_blend(const float* const* joints, const float* weights, unsigned n, float* out) noexcept {
    DqsAccumulator sum;
    for (unsigned k = 0; k < n; ++k) sum.add(joints[k], weights[k]);
    return sum.result(out);
}

// ---------------------------------------------------------------------------------------------------------------------
// A tangent square to its normal (Gram-Schmidt): t less its part along n, at unit length. A tangent along the normal (or
// of no length) is replaced by the unit vector square to n nearest the x axis, so the frame always stands.

inline void orthonormal_tangent(const float* n_in, const float* t_in, float* out) noexcept {
    float n[3] = {n_in[0], n_in[1], n_in[2]};
    const float ln = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!(ln > 1e-30f) || !std::isfinite(ln)) {
        out[0] = 1.0f;
        out[1] = 0.0f;
        out[2] = 0.0f;
        return;
    }
    for (float& v : n) v /= ln;
    const float d = n[0] * t_in[0] + n[1] * t_in[1] + n[2] * t_in[2];
    float t[3] = {t_in[0] - d * n[0], t_in[1] - d * n[1], t_in[2] - d * n[2]};
    float lt = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
    if (!(lt > 1e-6f) || !std::isfinite(lt)) {
        // x less its part along n; y where n is (nearly) x.
        const float axis[3] = {std::fabs(n[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(n[0]) < 0.9f ? 0.0f : 1.0f, 0.0f};
        const float e = n[0] * axis[0] + n[1] * axis[1];
        t[0] = axis[0] - e * n[0];
        t[1] = axis[1] - e * n[1];
        t[2] = -e * n[2];
        lt = std::sqrt(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
    }
    out[0] = t[0] / lt;
    out[1] = t[1] / lt;
    out[2] = t[2] / lt;
}

// ---------------------------------------------------------------------------------------------------------------------
// A perspective projection between two steps by its parameters, not its sixteen numbers.
//
// The host's projection (nebula_frame_list.h NebulaFrameView: clip z / w from 1 at the near plane to 0 at the far one)
// of a perspective view is
//     [ sx  0   ox  0 ]      sx, sy: 1 / tan of the half angles across and up
//     [ 0   sy  oy  0 ]      ox, oy: the centre's offsets (a frustum off the axis)
//     [ 0   0   A   B ]      A = n / (f - n), B = f n / (f - n)   (A = 0, B = n: no far plane)
//     [ 0   0  -1   0 ]
// Each number on a line between two such matrices is a matrix of no lens: the half angles' tangents move on a line
// (not their angles), and n and f, which A and B each mix, sweep the depth through planes neither step had (the
// first-person view's near plane goes 100 <-> 10 as it starts and ends, and the picture stretches between). Here the
// vertical half angle moves on a line and the picture's shape (its width over its height) beside it, the offsets on a line, the near plane geometrically (depth precision is relative to it) and
// the far plane by its reciprocal (an endless far plane is 0), and the matrix is built again from them.

struct Perspective {
    float sx = 1.0f;
    float sy = 1.0f;
    float ox = 0.0f;
    float oy = 0.0f;
    float near_z = 1.0f;
    float inverse_far = 0.0f;  // 1 / f; 0: no far plane
};

// False when `p` is no perspective projection of the form above (an orthographic one, an oblique near plane, a lens
// that is not finite or has its planes out of order).
[[nodiscard]] inline bool perspective_from_matrix(const float (&p)[4][4], Perspective& out) noexcept {
    for (unsigned r = 0; r < 4u; ++r) {
        for (unsigned c = 0; c < 4u; ++c) {
            if (!std::isfinite(p[r][c])) return false;
        }
    }
    if (p[3][0] != 0.0f || p[3][1] != 0.0f || p[3][3] != 0.0f || !(p[3][2] < 0.0f)) return false;
    // The whole matrix may carry a scale (the divide removes it): w's row is -1 once it is taken out.
    const float k = -1.0f / p[3][2];
    if (p[0][1] != 0.0f || p[1][0] != 0.0f || p[0][3] != 0.0f || p[1][3] != 0.0f || p[2][0] != 0.0f || p[2][1] != 0.0f) {
        return false;
    }
    const float sx = p[0][0] * k, sy = p[1][1] * k, a = p[2][2] * k, b = p[2][3] * k;
    if (!(sx != 0.0f) || !(sy != 0.0f) || !(a >= 0.0f) || !(b > 0.0f)) return false;
    out.sx = sx;
    out.sy = sy;
    out.ox = p[0][2] * k;
    out.oy = p[1][2] * k;
    out.near_z = b / (1.0f + a);
    out.inverse_far = a / b;  // A / B = 1 / f
    return out.near_z > 0.0f && out.inverse_far * out.near_z < 1.0f;
}

inline void perspective_matrix(const Perspective& v, float (&p)[4][4]) noexcept {
    for (auto& row : p) {
        for (float& e : row) e = 0.0f;
    }
    p[0][0] = v.sx;
    p[1][1] = v.sy;
    p[0][2] = v.ox;
    p[1][2] = v.oy;
    // A = n / (f - n) = n (1/f) / (1 - n (1/f)); B = f n / (f - n) = n / (1 - n (1/f)).
    const float denominator = 1.0f - v.near_z * v.inverse_far;
    p[2][2] = v.near_z * v.inverse_far / denominator;
    p[2][3] = v.near_z / denominator;
    p[3][2] = -1.0f;
}

// The lens at t between a (t = 0) and b (t = 1) as above. A half angle keeps its side of the axis (a picture turned
// over by a negative scale stays turned over). False when either is no perspective of that form: the caller keeps its
// own rule for those.
[[nodiscard]] inline bool perspective_at(const Perspective& a, const Perspective& b, float t, Perspective& out) noexcept {
    const auto half = [](float s) { return std::atan(1.0f / s); };  // signed: atan keeps the sign of 1 / s
    const auto lerp = [t](float x, float y) { return x + (y - x) * t; };
    // The vertical half angle on a line; the picture's shape (sy / sx, its width over its height) on a line beside it,
    // so a lens of one shape keeps it at every picture (two half angles each on a line would bend it between).
    out.sy = 1.0f / std::tan(lerp(half(a.sy), half(b.sy)));
    out.sx = out.sy / lerp(a.sy / a.sx, b.sy / b.sx);
    out.ox = lerp(a.ox, b.ox);
    out.oy = lerp(a.oy, b.oy);
    out.near_z = std::exp(lerp(std::log(a.near_z), std::log(b.near_z)));
    out.inverse_far = lerp(a.inverse_far, b.inverse_far);
    return std::isfinite(out.sx) && std::isfinite(out.sy) && std::isfinite(out.near_z) && out.near_z > 0.0f;
}

// The vertical field of view (radians) of a lens: 2 atan(1 / |sy|).
[[nodiscard]] inline float perspective_fov_y(const Perspective& v) noexcept { return 2.0f * std::atan(1.0f / std::fabs(v.sy)); }

// A view's projection moved by the pointer at the picture's moment (nebula_frame_list.h NebulaFrameMove): the view's space
// moved by `by` (its own units, across and down) at each vertex in the measure `weight` (x, y, z, 1) gives it, so
// P' = P (I + b w^T) with b = (by_x, by_y, 0, 0). A weight of (0, 0, 0, 1) moves the whole view (the plain move); (0, 0, 1, 0)
// moves each vertex by its depth (a trail whose head is drawn at depth 1 and the rest at 0 keeps its tail where the step
// drew it and its head on the pointer); a plane through one end of a line and 1 at the other stretches the line (a tether
// held at its object). Matrices whose terms are not finite are left as they are.
inline void move_projection(float (&p)[4][4], float by_x, float by_y, const float (&weight)[4]) noexcept {
    if (!std::isfinite(by_x) || !std::isfinite(by_y)) {
        return;
    }
    for (const float w : weight) {
        if (!std::isfinite(w)) {
            return;
        }
    }
    for (unsigned r = 0; r < 4u; ++r) {
        const float moved = p[r][0] * by_x + p[r][1] * by_y;
        for (unsigned c = 0; c < 4u; ++c) {
            p[r][c] += moved * weight[c];
        }
    }
}

// A view's projection record (nebula_frame_list.h NebulaFrameView: the matrix, near and far planes, vertical field of view
// in radians) at t between two steps' (the render core's views between pictures): a perspective lens by its parameters
// (perspective_at), the near plane, the far plane and the field of view read from the lens it makes, so the record and
// the matrix never disagree; any other pair (an orthographic view, an oblique near plane, a lens not finite) each value on
// a line. A value not finite on either side keeps b's.
struct ViewLens {
    float matrix[4][4]{};
    float near_z = 0.0f;
    float far_z = 0.0f;
    float fov_y = 0.0f;
};

inline void view_lens_at(const ViewLens& a, const ViewLens& b, float t, ViewLens& out) noexcept {
    const auto lerp = [t](float& at, float from, float to) {
        at = std::isfinite(from) && std::isfinite(to) ? from + (to - from) * t : to;
    };
    Perspective pa;
    Perspective pb;
    Perspective lens;
    if (perspective_from_matrix(a.matrix, pa) && perspective_from_matrix(b.matrix, pb) && perspective_at(pa, pb, t, lens)) {
        perspective_matrix(lens, out.matrix);
        out.near_z = lens.near_z;
        if (lens.inverse_far > 0.0f) {
            out.far_z = 1.0f / lens.inverse_far;
        } else {
            lerp(out.far_z, a.far_z, b.far_z);
        }
        out.fov_y = perspective_fov_y(lens);
        return;
    }
    for (unsigned r = 0; r < 4u; ++r) {
        for (unsigned c = 0; c < 4u; ++c) {
            lerp(out.matrix[r][c], a.matrix[r][c], b.matrix[r][c]);
        }
    }
    lerp(out.near_z, a.near_z, b.near_z);
    lerp(out.far_z, a.far_z, b.far_z);
    lerp(out.fov_y, a.fov_y, b.fov_y);
}

// ---------------------------------------------------------------------------------------------------------------------
// A path through the steps with no corner at each step (C1): a cubic Hermite segment from a to b whose velocity at each
// end is the step's own movement into it, a - before at a and b - a at b. The next segment starts at b with b - a, the
// velocity this one ends with, so the path's speed and direction carry across every step (a straight lerp turns its
// direction at each step: the 16.67 ms corners of a run round a small planet). It needs no step after b (a Catmull-Rom
// spline would, and with it a step more of latency).
//
// A velocity that breaks (the step before moved more than `kHermiteBreak` times this one or the other way round, or
// turned more than 90 degrees: a bounce, a stop, a launch) or a step that is no motion (`before` unknown: a new object, a
// newLife, a camera cut) makes the segment the straight line: no curve overshoots into a place the object never was.

inline constexpr float kHermiteBreak = 4.0f;

struct HermiteSegment {
    float a[3]{};
    float b[3]{};
    float velocity_a[3]{};  // per step
    float velocity_b[3]{};
    bool cubic = false;     // false: the straight line a -> b
};

// `before`: the place one step before a, or null.
[[nodiscard]] inline HermiteSegment hermite_segment(const float* before, const float* a, const float* b) noexcept {
    HermiteSegment s;
    for (unsigned i = 0; i < 3u; ++i) {
        s.a[i] = a[i];
        s.b[i] = b[i];
        s.velocity_b[i] = b[i] - a[i];
        s.velocity_a[i] = s.velocity_b[i];
    }
    if (before == nullptr) {
        return s;
    }
    float in[3];
    float in2 = 0.0f, out2 = 0.0f, dot = 0.0f;
    for (unsigned i = 0; i < 3u; ++i) {
        in[i] = a[i] - before[i];
        in2 += in[i] * in[i];
        out2 += s.velocity_b[i] * s.velocity_b[i];
        dot += in[i] * s.velocity_b[i];
    }
    if (!std::isfinite(in2) || !std::isfinite(out2) || !(in2 > 0.0f) || !(out2 > 0.0f)) {
        return s;
    }
    const float limit = kHermiteBreak * kHermiteBreak;
    if (in2 > limit * out2 || out2 > limit * in2 || dot <= 0.0f) {
        return s;
    }
    for (unsigned i = 0; i < 3u; ++i) s.velocity_a[i] = in[i];
    s.cubic = true;
    return s;
}

// The place at t in [0, 1].
inline void hermite_at(const HermiteSegment& s, float t, float* out) noexcept {
    if (!s.cubic) {
        for (unsigned i = 0; i < 3u; ++i) out[i] = s.a[i] + (s.b[i] - s.a[i]) * t;
        return;
    }
    const float t2 = t * t, t3 = t2 * t;
    const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
    const float h10 = t3 - 2.0f * t2 + t;
    const float h01 = -2.0f * t3 + 3.0f * t2;
    const float h11 = t3 - t2;
    for (unsigned i = 0; i < 3u; ++i) {
        out[i] = h00 * s.a[i] + h10 * s.velocity_a[i] + h01 * s.b[i] + h11 * s.velocity_b[i];
    }
}

// The velocity (per step) at t: the curve's derivative.
inline void hermite_velocity_at(const HermiteSegment& s, float t, float* out) noexcept {
    if (!s.cubic) {
        for (unsigned i = 0; i < 3u; ++i) out[i] = s.b[i] - s.a[i];
        return;
    }
    const float t2 = t * t;
    const float d00 = 6.0f * t2 - 6.0f * t;
    const float d10 = 3.0f * t2 - 4.0f * t + 1.0f;
    const float d01 = -6.0f * t2 + 6.0f * t;
    const float d11 = 3.0f * t2 - 2.0f * t;
    for (unsigned i = 0; i < 3u; ++i) {
        out[i] = d00 * s.a[i] + d10 * s.velocity_a[i] + d01 * s.b[i] + d11 * s.velocity_b[i];
    }
}

}  // namespace galaxy::math
