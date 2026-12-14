// The mirror view's oblique near plane (Game/Render/ObliqueClip.hpp, W4b): the clip plane becomes the near plane, what
// lies behind it is clipped, what lies before it inside the frustum keeps a depth between near and far, and the w row,
// the eye distance fog and the traced picture read, is unchanged.
#include "Game/Render/ObliqueClip.hpp"

#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}
// The host's perspective (FrameList hostProjection of the console's): depth 1 at the near plane, 0 at the far.
void hostPerspective(f32 (*p)[4], f32 fovY, f32 aspect, f32 nearZ, f32 farZ) {
    const f32 t = 1.0f / std::tan(0.5f * fovY);
    for (u32 r = 0; r < 4; r++) {
        for (u32 c = 0; c < 4; c++) {
            p[r][c] = 0.0f;
        }
    }
    p[0][0] = t / aspect;
    p[1][1] = t;
    p[2][2] = nearZ / (farZ - nearZ);  // the console's -n / (f - n), negated
    p[2][3] = farZ * nearZ / (farZ - nearZ);
    p[3][2] = -1.0f;
}
void clipOf(const f32 (*p)[4], const f32 e[3], f32 out[4]) {
    for (u32 r = 0; r < 4; r++) {
        out[r] = p[r][0] * e[0] + p[r][1] * e[1] + p[r][2] * e[2] + p[r][3];
    }
}
}  // namespace

int main() {
    const f32 nearZ = 10.0f, farZ = 50000.0f;
    f32 plain[4][4];
    hostPerspective(plain, 0.8f, 16.0f / 9.0f, nearZ, farZ);
    {
        const f32 at_near[3] = {0.0f, 0.0f, -nearZ}, at_far[3] = {0.0f, 0.0f, -farZ};
        f32 a[4], b[4];
        clipOf(plain, at_near, a);
        clipOf(plain, at_far, b);
        expect(std::fabs(a[2] / a[3] - 1.0f) < 1e-5f && std::fabs(b[2] / b[3]) < 1e-5f, "the host's depth: 1 at the near plane, 0 at the far");
    }

    // A mirror 900 units ahead, turned. The mirror's view keeps what lies beyond the glass in its own space (the real
    // camera's side, reflected): the plane's kept side away from the eye.
    f32 n[3] = {0.3f, -0.2f, 1.0f};
    const f32 len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for (f32& v : n) {
        v /= len;
    }
    // Through (0, 0, -900): -n . p - 900 n.z = 0, kept where n . p <= -900 n.z (beyond it).
    const f32 plane[4] = {-n[0], -n[1], -n[2], -n[2] * 900.0f};
    f32 oblique[4][4];
    for (u32 r = 0; r < 4; r++) {
        for (u32 c = 0; c < 4; c++) {
            oblique[r][c] = plain[r][c];
        }
    }
    expect(ObliqueClip::apply(oblique, plane, 1.0f, 0.0f), "the plane is taken");
    bool w_same = true;
    for (u32 c = 0; c < 4; c++) {
        w_same = w_same && oblique[3][c] == plain[3][c] && oblique[0][c] == plain[0][c] && oblique[1][c] == plain[1][c];
    }
    expect(w_same, "only the depth row changes: the w row, the eye distance, is the same");

    // Points over the frustum, through the plane.
    int behind_clipped = 0, before_kept = 0, before_total = 0, behind_total = 0;
    f32 worst_on = 0.0f;
    for (int ix = -6; ix <= 6; ix++) {
        for (int iy = -6; iy <= 6; iy++) {
            for (int iz = 1; iz <= 60; iz++) {
                const f32 z = -nearZ * std::pow(farZ / nearZ, static_cast< f32 >(iz) / 61.0f);
                const f32 e[3] = {static_cast< f32 >(ix) / 6.0f * -z * 0.6f, static_cast< f32 >(iy) / 6.0f * -z * 0.38f, z};
                f32 c0[4], c1[4];
                clipOf(plain, e, c0);
                if (std::fabs(c0[0]) > c0[3] || std::fabs(c0[1]) > c0[3]) {
                    continue;  // outside the frustum's sides
                }
                clipOf(oblique, e, c1);
                const f32 side = plane[0] * e[0] + plane[1] * e[1] + plane[2] * e[2] + plane[3];
                const f32 depth = c1[2] / c1[3];
                if (side > 1.0f) {
                    before_total++;
                    before_kept += depth >= -1e-4f && depth <= 1.0f ? 1 : 0;
                } else if (side < -1.0f) {
                    behind_total++;
                    behind_clipped += depth > 1.0f ? 1 : 0;
                }
            }
        }
    }
    // Points on the plane: depth 1, the near plane's.
    for (int k = 0; k < 64; k++) {
        const f32 u = static_cast< f32 >(k % 8) * 40.0f - 140.0f, v = static_cast< f32 >(k / 8) * 30.0f - 105.0f;
        // n . p = n . (0, 0, -900): solve z from x and y.
        const f32 e[3] = {u, v, (-n[2] * 900.0f - n[0] * u - n[1] * v) / n[2]};
        f32 c1[4];
        clipOf(oblique, e, c1);
        worst_on = std::fmax(worst_on, std::fabs(c1[2] / c1[3] - 1.0f));
    }
    expect(worst_on < 1e-3f, "a point on the plane lies on the near plane");
    expect(behind_total > 1000 && behind_clipped == behind_total, "everything on the plane's other side is clipped");
    expect(before_total > 1000 && before_kept == before_total, "everything on the kept side inside the frustum keeps a depth from near to far");

    // A plane behind the eye keeps no far corner: refused, the projection untouched.
    f32 again[4][4];
    for (u32 r = 0; r < 4; r++) {
        for (u32 c = 0; c < 4; c++) {
            again[r][c] = plain[r][c];
        }
    }
    const f32 behind_eye[4] = {0.0f, 0.0f, 1.0f, -5.0f};  // keeps z >= 5: behind the eye
    expect(!ObliqueClip::apply(again, behind_eye, 1.0f, 0.0f) && again[2][2] == plain[2][2] && again[2][3] == plain[2][3], "a plane that keeps nothing ahead is refused");

    // A world plane in the eye's space: the same side of it for every point, at the same distance.
    const f32 eyeToWorld[3][4] = {{0.0f, 0.0f, 1.0f, 300.0f}, {0.0f, 1.0f, 0.0f, -40.0f}, {-1.0f, 0.0f, 0.0f, 12.0f}};
    const f32 world[4] = {0.6f, 0.0f, 0.8f, -250.0f};
    f32 eyePlane[4];
    ObliqueClip::planeToEye(eyeToWorld, world, eyePlane);
    f32 worst_plane = 0.0f;
    for (int k = 0; k < 64; k++) {
        const f32 e[3] = {static_cast< f32 >(k % 4) * 90.0f - 120.0f, static_cast< f32 >((k / 4) % 4) * 70.0f - 100.0f, -static_cast< f32 >(k / 16) * 400.0f - 15.0f};
        f32 w[3];
        for (u32 r = 0; r < 3; r++) {
            w[r] = eyeToWorld[r][0] * e[0] + eyeToWorld[r][1] * e[1] + eyeToWorld[r][2] * e[2] + eyeToWorld[r][3];
        }
        const f32 a = world[0] * w[0] + world[1] * w[1] + world[2] * w[2] + world[3];
        const f32 b = eyePlane[0] * e[0] + eyePlane[1] * e[1] + eyePlane[2] * e[2] + eyePlane[3];
        worst_plane = std::fmax(worst_plane, std::fabs(a - b));
    }
    expect(worst_plane < 1e-2f, "the world's plane in the eye's space");

    if (failures != 0) {
        printf("oblique_clip_tests: %d failed\n", failures);
        return 1;
    }
    printf("oblique_clip_tests: %d points kept, %d clipped, on the plane %.2e off the near plane; all passed\n", before_kept, behind_clipped, worst_on);
    return 0;
}
