// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The player's flat copy behind a wall (Game/Render/SilhouetteNear.hpp): his soles stand before the floor, nothing moves in
// the picture, and a wall that hides him still hides all of it.
#include "Game/Render/SilhouetteNear.hpp"

#include <cmath>
#include <cstdio>

namespace {
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAILED: %s\n", what);
        ++failures;
    }
}

// The eye above and behind the feet at the origin, looking down at them: the floor is y = 0.
struct View {
    float eye[3];
    float axis[3];
    float depth;
    explicit View(float up, float back) {
        const float far = std::sqrt(up * up + back * back);
        eye[0] = 0.0f, eye[1] = up, eye[2] = -back;
        axis[0] = 0.0f, axis[1] = -up / far, axis[2] = back / far;
        depth = far;
    }
    float along(const float (&p)[3]) const {
        return (p[0] - eye[0]) * axis[0] + (p[1] - eye[1]) * axis[1] + (p[2] - eye[2]) * axis[2];
    }
};

// The copy as the game lays it: the model's axes with their part along the view taken out, at the feet.
void flat(const View& view, float (&matrix)[3][4]) {
    for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
            matrix[row][column] = (row == column ? 1.0f : 0.0f) - view.axis[row] * view.axis[column];
        }
    }
    matrix[0][3] = matrix[1][3] = matrix[2][3] = 0.0f;
}

void place(const float (&matrix)[3][4], const float (&model)[3], float (&out)[3]) {
    for (int row = 0; row < 3; ++row) {
        out[row] = matrix[row][0] * model[0] + matrix[row][1] * model[1] + matrix[row][2] * model[2] + matrix[row][3];
    }
}
}  // namespace

int main() {
    const View view(500.0f, 1000.0f);
    float matrix[3][4];
    flat(view, matrix);
    // A sole that shows just under the feet's point, a shoe's length of 25 units.
    const float sole[3] = {10.0f, -25.0f, 0.0f};
    float before[3];
    place(matrix, sole, before);
    expect(before[1] < 0.0f, "laid flat, the sole lies under the floor, which hides it");
    SilhouetteRim::bringNearer(matrix, view.eye, view.depth);
    float after[3];
    place(matrix, sole, after);
    expect(after[1] > 0.0f, "brought nearer, the sole is above the floor");
    // Same ray from the eye: the same place and size in the picture.
    const float a[3] = {before[0] - view.eye[0], before[1] - view.eye[1], before[2] - view.eye[2]};
    const float b[3] = {after[0] - view.eye[0], after[1] - view.eye[1], after[2] - view.eye[2]};
    const float cross = std::fabs(a[1] * b[2] - a[2] * b[1]) + std::fabs(a[2] * b[0] - a[0] * b[2]) +
                        std::fabs(a[0] * b[1] - a[1] * b[0]);
    expect(cross < 1.0f && a[0] * b[0] + a[1] * b[1] + a[2] * b[2] > 0.0f, "the sole keeps its place in the picture");
    expect(std::fabs(view.along(before) - view.along(after) - SilhouetteRim::cReach) < 1.0f, "nearer by the reach");
    // A wall 80 units before him still hides all of the copy.
    expect(view.along(after) > view.depth - 80.0f, "a wall before him still hides the copy");
    // The eye close by: never past half the way.
    const View close(30.0f, 40.0f);
    flat(close, matrix);
    SilhouetteRim::bringNearer(matrix, close.eye, close.depth);
    float feet[3];
    const float zero[3] = {0.0f, 0.0f, 0.0f};
    place(matrix, zero, feet);
    expect(close.along(feet) > 24.0f, "the eye close by: the copy stays before it");
    if (failures != 0) {
        std::printf("silhouette near tests FAILED\n");
        return 1;
    }
    std::printf("silhouette near tests passed\n");
    return 0;
}
