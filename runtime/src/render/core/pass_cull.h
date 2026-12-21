// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// G2.8 (I-003): what a recorded pass may leave out (pass_replay.h). An item is left out only when one of its view's side
// planes has its bound outside at both ends of the picture pair by its radius and by how far its centre's path can stray
// from the line between the ends while the camera turns and moves. Plain arithmetic, no GPU types.

#include <cmath>

namespace galaxy::render::core {

// How far a bound's centre in the eye's space strays, between the pair's ends, from the straight line joining its ends: the
// camera turns at an even rate by `turn` radians over the pair (camera_at's slerp) while its eye moves `moved` units on a
// line, and the centre is at most `farthest` from the eye. The centre is c(t) = R(t)(p - e(t)); a curve strays from its chord by at
// most an eighth of its largest second derivative, |c''| <= turn^2 |p - e| + 2 turn |e1 - e0|. An affine camera that is
// blended word by word (not rigid) moves the centre on the line itself: 0.
inline float path_stray(float turn, float moved, float farthest) noexcept {
    return (turn * turn * farthest + 2.0f * turn * moved) * (1.0f / 8.0f) * 1.01f;
}

// Item culling over a picture pair: the bound's centre in the view's eye space at t = 0 and at t = 1, its radius (the larger of
// the two ends') and the centre's stray (path_stray), against the view's four side planes (normal, length), which do not
// change over the pair. Culled only when one plane has the centre outside by the radius and the stray at both ends: the
// line between the ends is then outside it, and the centre's path within the stray of the line.
inline bool outside_plane(const float* plane, const float* centre, float radius) noexcept {
    return plane[0] * centre[0] + plane[1] * centre[1] + plane[2] * centre[2] < -radius * plane[3];
}
inline bool culled_over_pair(const float* planes, const float* centre0, const float* centre1, float radius, float stray) noexcept {
    const float reach = radius + stray;
    if (!std::isfinite(reach) || !std::isfinite(centre0[0] + centre0[1] + centre0[2]) ||
        !std::isfinite(centre1[0] + centre1[1] + centre1[2])) {
        return false;
    }
    for (unsigned k = 0; k < 4u; ++k) {
        if (outside_plane(planes + k * 4u, centre0, reach) && outside_plane(planes + k * 4u, centre1, reach)) {
            return true;
        }
    }
    return false;
}

}  // namespace galaxy::render::core
