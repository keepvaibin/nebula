#pragma once

// A view's near plane moved onto a clip plane (W4b; Lengyel, "Oblique View Frustum Depth Projection and Clipping", 2005):
// the mirror's view keeps only what lies on the mirror's own side, with no clip distance in any program. Only the
// projection's depth row changes; its w row, the eye distance fog and the traced picture read, stays as it was, so the
// depth along the view stays linear in w. The near plane is where the depth is `nearNdc`, the far where it is `farNdc`
// (the host's projection: near 1, far 0; FrameList hostProjection).

#include <nebula_types.h>

namespace ObliqueClip {
    // m's inverse (4 x 4, row-major); false when it has none.
    inline bool invert(const f32 (*m)[4], f32 (*out)[4]) {
        f32 a[4][8];
        for (u32 r = 0; r < 4; r++) {
            for (u32 c = 0; c < 4; c++) {
                a[r][c] = m[r][c];
                a[r][c + 4] = r == c ? 1.0f : 0.0f;
            }
        }
        for (u32 c = 0; c < 4; c++) {
            u32 pivot = c;
            for (u32 r = c + 1; r < 4; r++) {
                const f32 x = a[r][c] < 0.0f ? -a[r][c] : a[r][c];
                const f32 y = a[pivot][c] < 0.0f ? -a[pivot][c] : a[pivot][c];
                pivot = x > y ? r : pivot;
            }
            if (a[pivot][c] == 0.0f) {
                return false;
            }
            for (u32 k = 0; k < 8; k++) {
                const f32 t = a[c][k];
                a[c][k] = a[pivot][k];
                a[pivot][k] = t;
            }
            const f32 inv = 1.0f / a[c][c];
            for (u32 k = 0; k < 8; k++) {
                a[c][k] *= inv;
            }
            for (u32 r = 0; r < 4; r++) {
                if (r != c) {
                    const f32 f = a[r][c];
                    for (u32 k = 0; k < 8; k++) {
                        a[r][k] -= f * a[c][k];
                    }
                }
            }
        }
        for (u32 r = 0; r < 4; r++) {
            for (u32 c = 0; c < 4; c++) {
                out[r][c] = a[r][c + 4];
            }
        }
        return true;
    }

    // The plane `plane` (a x + b y + c z + d >= 0 kept, the eye's space) as the projection's near plane, the far plane
    // through the frustum's far corner on the plane's kept side. False, the projection unchanged, for a plane that keeps
    // no far corner (one behind the eye or edge-on), or a projection with no inverse.
    inline bool apply(f32 (*proj)[4], const f32 plane[4], f32 nearNdc, f32 farNdc) {
        f32 inv[4][4];
        if (!invert(proj, inv)) {
            return false;
        }
        // The plane in the clip space (P^-T C): its signs across and down pick the far corner.
        f32 clip[4];
        for (u32 j = 0; j < 4; j++) {
            clip[j] = plane[0] * inv[0][j] + plane[1] * inv[1][j] + plane[2] * inv[2][j] + plane[3] * inv[3][j];
        }
        const f32 corner[4] = {clip[0] > 0.0f ? 1.0f : clip[0] < 0.0f ? -1.0f : 0.0f, clip[1] > 0.0f ? 1.0f : clip[1] < 0.0f ? -1.0f : 0.0f, farNdc, 1.0f};
        f32 q[4];
        for (u32 r = 0; r < 4; r++) {
            q[r] = inv[r][0] * corner[0] + inv[r][1] * corner[1] + inv[r][2] * corner[2] + inv[r][3] * corner[3];
        }
        const f32 cq = plane[0] * q[0] + plane[1] * q[1] + plane[2] * q[2] + plane[3] * q[3];
        const f32 wq = proj[3][0] * q[0] + proj[3][1] * q[1] + proj[3][2] * q[2] + proj[3][3] * q[3];
        const f32 span = nearNdc > farNdc ? nearNdc - farNdc : farNdc - nearNdc;
        const f32 side = nearNdc > farNdc ? 1.0f : -1.0f;
        if (!(cq > 1e-6f * (wq > 0.0f ? wq : -wq)) || span == 0.0f) {
            return false;
        }
        // side (near row3 - row2') = lambda C, the far plane (row2' = far row3) through q.
        const f32 lambda = span * wq / cq;
        for (u32 j = 0; j < 4; j++) {
            proj[2][j] = nearNdc * proj[3][j] - side * lambda * plane[j];
        }
        return true;
    }

    // A world plane (a x + b y + c z + d) in a view's eye space, from the view's eye-to-world rows.
    inline void planeToEye(const f32 (*eyeToWorld)[4], const f32 planeWorld[4], f32 out[4]) {
        for (u32 j = 0; j < 3; j++) {
            out[j] = planeWorld[0] * eyeToWorld[0][j] + planeWorld[1] * eyeToWorld[1][j] + planeWorld[2] * eyeToWorld[2][j];
        }
        out[3] = planeWorld[0] * eyeToWorld[0][3] + planeWorld[1] * eyeToWorld[1][3] + planeWorld[2] * eyeToWorld[2][3] + planeWorld[3];
    }
}  // namespace ObliqueClip
