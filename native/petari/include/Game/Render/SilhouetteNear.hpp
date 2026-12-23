#pragma once

// The player's flat copy behind a wall (MarioActor::calcViewSilhouetteModel) is laid in the plane through his feet square
// to the view. The floor before his soles lies nearer than that plane, so they counted as hidden and the rim showed a
// white edge under both shoes. In the looks that draw the rim the copy is drawn a little nearer to the eye along the view
// rays: scaled about the eye, so its place and size in the picture do not change.

namespace SilhouetteRim {
    // How much nearer, in game units: more than a shoe's length, less than the player stands from a wall that hides him.
    inline constexpr float cReach = 60.0f;

    // Scales `matrix` (3x4, rows) about `eye` so the copy, `depth` units along the view axis, comes cReach nearer; never
    // past half the way to the eye.
    inline void bringNearer(float (*matrix)[4], const float* eye, float depth) {
        if (!(depth > 0.0f)) {
            return;
        }
        const float reach = cReach < depth * 0.5f ? cReach : depth * 0.5f;
        const float scale = 1.0f - reach / depth;
        for (int row = 0; row < 3; ++row) {
            matrix[row][0] *= scale;
            matrix[row][1] *= scale;
            matrix[row][2] *= scale;
            matrix[row][3] = eye[row] + (matrix[row][3] - eye[row]) * scale;
        }
    }
}  // namespace SilhouetteRim
