// SPDX-License-Identifier: GPL-3.0-only
// MR::blendMtxRotate and MR::blendMtx (A1.3): the turn between two matrices at an even rate on the sphere, a rotation at
// every blend. The console lerped the quaternions: a 170-degree blend turned 36 degrees by a quarter, 85 by half and 134
// by three quarters (slow at the ends, fast between), and Mario's homing look, blended a tenth a step toward its target
// and fed back, turned unevenly.
#include "Game/Util/MtxUtil.hpp"
#include "Game/System/NebulaArena.hpp"

#include <math.h>
#include <stdio.h>

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) {
            printf("FAIL: %s\n", what);
            failures++;
        }
    }

    void rotationY(f32 radians, Mtx m) {
        NebulaMtxIdentity(m);
        const f32 c = cosf(radians), s = sinf(radians);
        m[0][0] = c;
        m[0][2] = s;
        m[2][0] = -s;
        m[2][2] = c;
    }

    // The angle of a rotation matrix's turn (radians) and whether it is a rotation (orthonormal, determinant 1).
    f32 turnOf(Mtx m) {
        const f32 c = (m[0][0] + m[1][1] + m[2][2] - 1.0f) * 0.5f;
        return acosf(c > 1.0f ? 1.0f : (c < -1.0f ? -1.0f : c));
    }

    bool isRotation(Mtx m) {
        const f32 det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                        m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        f32 worst = fabsf(det - 1.0f);
        for (int a = 0; a < 3; a++) {
            for (int b = 0; b < 3; b++) {
                const f32 d = m[0][a] * m[0][b] + m[1][a] * m[1][b] + m[2][a] * m[2][b];
                const f32 e = fabsf(d - (a == b ? 1.0f : 0.0f));
                worst = e > worst ? e : worst;
            }
        }
        return worst < 1e-4f;
    }
}  // namespace

int main() {
    const f32 total = 170.0f * 0.017453292f;
    Mtx a, b;
    rotationY(0.0f, a);
    rotationY(total, b);
    for (int i = 1; i < 8; i++) {
        const f32 t = static_cast< f32 >(i) / 8.0f;
        Mtx out;
        MR::blendMtxRotate(a, b, t, out);
        expect(isRotation(out), "a blended turn is a rotation");
        expect(fabsf(turnOf(out) - total * t) < 1e-3f, "a blended turn moves at an even rate (slerp, not the console's lerp)");
    }

    // The homing look: a tenth of the way toward a 150-degree target each step, fed back. Each step's turn is a tenth
    // of what is left, on the sphere.
    Mtx homing, target;
    rotationY(0.0f, homing);
    rotationY(150.0f * 0.017453292f, target);
    f32 left = 150.0f * 0.017453292f;
    bool even = true;
    for (int step = 0; step < 40; step++) {
        MR::blendMtx(homing, target, 0.1f, homing);
        left *= 0.9f;
        even = even && isRotation(homing) && fabsf((150.0f * 0.017453292f - turnOf(homing)) - left) < 2e-3f;
    }
    expect(even, "the fed-back homing blend closes a tenth of the remaining turn each step, a rotation throughout");

    // The translation of blendMtx is on its line.
    Mtx ta, tb, tr;
    rotationY(0.2f, ta);
    rotationY(1.2f, tb);
    ta[0][3] = 10.0f;
    tb[0][3] = 30.0f;
    MR::blendMtx(ta, tb, 0.25f, tr);
    expect(fabsf(tr[0][3] - 15.0f) < 1e-4f && fabsf(turnOf(tr) - 0.45f) < 1e-3f, "blendMtx moves the translation on its line and turns evenly");

    if (failures != 0) {
        printf("%d failure(s)\n", failures);
        return 1;
    }
    printf("PASS: matrix blends turn at an even rate and stay rotations, fed back or not.\n");
    return 0;
}
