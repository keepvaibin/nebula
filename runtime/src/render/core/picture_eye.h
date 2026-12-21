// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A kept picture's camera as one log line, in the harness camera step's own form (luma_test.py's {"camera": {"eye",
// "at", "up", "fov_y"}}): "[rt] picture eye: eye X Y Z at X Y Z up X Y Z fov_y D". A test pinned at that line's pose
// draws the picture's own view: the every-300-frames eye lines were mid-flyover at Space Junk (the camera moved
// 10,000 units between them), so the pinned views missed their subjects (RTQA-052). Header-only: the render core logs
// it at every renderer's kept picture, RT on or off.
//
// `view`: the scene camera's 3x4 rows, eye from world (the game's: the eye looks along its -z, its up +y); `fov_y` the
// vertical field of view in radians as the game built it. The eye is -R^T t; `at` a point kRtPictureLookAway units
// along the look; up the view's y row. False (no line) for a view with no finite place or no look.

#include <array>
#include <cmath>
#include <cstdio>
#include <string>

namespace galaxy::render::core {

inline constexpr double kRtPictureLookAway = 1000.0;

[[nodiscard]] inline std::string picture_eye_line(const std::array<float, 12>& view, float fov_y) {
    double eye[3], look[3], up[3];
    double look_size = 0.0, up_size = 0.0;
    for (int c = 0; c < 3; ++c) {
        eye[c] = -(double{view[c]} * view[3] + double{view[4 + c]} * view[7] + double{view[8 + c]} * view[11]);
        look[c] = -double{view[8 + c]};
        up[c] = view[4 + c];
        look_size += look[c] * look[c];
        up_size += up[c] * up[c];
    }
    look_size = std::sqrt(look_size);
    up_size = std::sqrt(up_size);
    if (!(look_size > 1e-9) || !(up_size > 1e-9) || !std::isfinite(eye[0] + eye[1] + eye[2] + look_size + up_size) ||
        !(fov_y > 0.0f) || !std::isfinite(fov_y)) {
        return {};
    }
    char line[256];
    std::snprintf(line, sizeof(line), "[rt] picture eye: eye %.3f %.3f %.3f at %.3f %.3f %.3f up %.5f %.5f %.5f fov_y %.4f",
                  eye[0], eye[1], eye[2], eye[0] + look[0] / look_size * kRtPictureLookAway,
                  eye[1] + look[1] / look_size * kRtPictureLookAway, eye[2] + look[2] / look_size * kRtPictureLookAway,
                  up[0] / up_size, up[1] / up_size, up[2] / up_size, double{fov_y} * (180.0 / 3.14159265358979323846));
    return line;
}

}  // namespace galaxy::render::core
