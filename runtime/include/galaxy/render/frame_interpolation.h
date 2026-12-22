// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Camera, transform and light motion between two game frames, for the frames presented between them and their motion
// vectors. An eye-space transform splits into the camera V (world to eye) and the object's world transform W = V^-1 M: the
// camera moves as one rigid pose, each W on its own, and the transform at t is V_t W_t. No Windows or GPU includes
// (unit-tested offline).

#include "galaxy/render/affine.h"

#include <array>
#include <cstdint>

namespace galaxy::render {

// The game camera between two frames.
struct CameraMotion {
    Affine34 a{};             // world -> eye at t = 0
    Affine34 b{};             // at t = 1
    Affine34 a_inverse{};     // eye -> world
    Affine34 b_inverse{};
    float qa[4]{};            // rotation of a, and of b on qa's hemisphere
    float qb[4]{};
    float eye_a[3]{};         // camera position in world space
    float eye_b[3]{};
    float theta = 0.0f;       // slerp angle; 0 lerps the quaternions
    float inv_sin_theta = 0.0f;
    float turn_degrees = 0.0f;  // the angle between the two rotations (whole: look and roll together)
    float look_degrees = 0.0f;  // the angle between the two view directions
    float roll_degrees = 0.0f;  // the up vector's twist about the newer view direction
    float moved = 0.0f;       // eye distance between a and b
    bool rigid = false;       // both decompose to a rotation: pose interpolation
    bool known = false;       // a and b are both valid cameras
    bool cut = false;         // a and b are not one frame of camera motion
    bool turned = false;      // the cut is the turn rule's (F3): the view turned or rolled too far in one step
};

// Thresholds of a camera cut the camera did not say. The game says its own cuts (a forced camera change, a camera that
// starts taking its view unblended, a camera animation's cut frames: the list's camera_epoch) and blends every other
// change of camera over steps; what it does not say and no one step of camera motion does is a cut here:
// - a teleport of the eye: further than `max_move_units`, and further than `relative` times the step before's movement
//   plus `slack` (a fast flight keeps moving);
// - F3, a turn: the view direction turned more than `max_look_degrees` in one step (the first-person swoop's worst is
//   14 degrees a step, the camera's own blends less; Mario's animation reset uses the same 30), or the up vector rolled
//   more than `max_roll_degrees` about it, or crossed to the other side (a camera carried over a planet's pole: its up
//   is the gravity's and flips). Shown as motion, such a pair sweeps the in-between pictures through views the game never
//   had (1.5.2).
struct CameraCutLimits {
    float max_move_units = 1500.0f;
    float relative = 6.0f;
    float slack = 150.0f;
    float max_look_degrees = 30.0f;
    float max_roll_degrees = 45.0f;
};

// The steps a pair of the game's frames may lie apart and still be one motion: up to three missed between them (a step
// the machine had no time for is no cut; F5). Further apart, the pair is a resume.
inline constexpr std::uint32_t kMostStepsApart = 4u;
// The limits over `steps` steps of motion: as many times as far; a turn never past a quarter circle.
[[nodiscard]] constexpr CameraCutLimits camera_limits_over(const CameraCutLimits& one, std::uint32_t steps) noexcept {
    const float n = static_cast<float>(steps < 1u ? 1u : steps > kMostStepsApart ? kMostStepsApart : steps);
    CameraCutLimits over = one;
    over.max_move_units = one.max_move_units * n;
    over.slack = one.slack * n;
    over.max_look_degrees = one.max_look_degrees * n < 90.0f ? one.max_look_degrees * n : 90.0f;
    over.max_roll_degrees = one.max_roll_degrees * n < 90.0f ? one.max_roll_degrees * n : 90.0f;
    return over;
}

// The unit quaternion (x, y, z, w) of an affine transform's 3x3 part when it is a rotation within tolerance (orthonormal,
// determinant +1); false otherwise (scaled, sheared, mirrored, not finite).
[[nodiscard]] bool affine_rotation_quaternion(const Affine34& m, float q[4]) noexcept;

// `previous_move` is the eye movement of the frame before (0 if unknown).
void camera_motion(const Affine34* a, const Affine34* b, float previous_move,
                   const CameraCutLimits& limits, CameraMotion& out) noexcept;
[[nodiscard]] Affine34 camera_at(const CameraMotion& m, float t) noexcept;

// One eye-space transform pair (M at t = 0 and t = 1) under the camera.
struct EyeMotion {
    AffineMotion world{};     // W pair (or the M pair when !split)
    bool split = false;       // W = V^-1 M; false: M interpolated directly
    bool still = false;       // W (or M) did not change: V_t W_b
    bool snapped = false;     // implausible as one frame of motion: shows b
    bool flipped = false;     // turned too far (a sprite flip): b's rotation,
                              // position and scale still interpolate
};
// `a` may be null (no match): the object is taken as still in the world.
void eye_motion(const Affine34* a, const Affine34& b, const CameraMotion& camera,
                bool orthographic, EyeMotion& out) noexcept;

[[nodiscard]] Affine34 eye_at(const EyeMotion& m, const CameraMotion& camera,
                              const Affine34& camera_t, float t) noexcept;
// A texture-coordinate translation that changed by more than half a repeat
// wrapped and is unwrapped first; one that still moves by more than this many
// repeats is a discrete step (an atlas cell) and shows b.
inline constexpr float kTexStepLimit = 0.25f;
// One texture matrix (3 rows of 4) at t, decided as a whole. `spatial`
// (generated from position, normal or binormals: projection, environment
// and shadow maps): every element lerps. Otherwise (fed by texture
// coordinates) translations unwrap by whole repeats and the matrix lerps,
// unless any element steps (an atlas cell, a scale jump): then it shows b.
// A coordinate's matrix takes (s, t, 1, 1): its translation is column 3, or column 2 in the new form the projection and
// environment kinds and the water drawers write (T1, T3). Both are unwrapped, on the s and t rows only, and only where
// the q row is (0, 0, c2, c3) with c2 + c3 = 1, or all zero (a two-row matrix), the same in both: q is then 1, so a whole
// repeat of s or t shows the same texels. A projective q (any other row 2) unwraps nothing: n / q is no whole repeat.
void tex_matrix_at(const float* a, const float* b, bool spatial, float t, float* out) noexcept;
// T3: whether a coordinate matrix's step moved more than its translation (tex_matrix_at's `spatial`): its linear part
// (columns 0 and 1 of the s and t rows) or its q row changed. Columns 2 and 3 of the s and t rows are the translations
// tex_matrix_at unwraps where q is 1 (the new form's in column 2, the old form's in column 3): a scroll in either is
// never spatial, so it wraps forward instead of sweeping back through the repeat. One rule for every caller (the
// material blocks' mix and the listed rows' walk), so the two never disagree.
[[nodiscard]] bool tex_matrix_spatial(const float* a, const float* b) noexcept;

// T1-T5: how one animated value moves between two steps, by what it is. A row says its kind; no rule guesses it from the
// values (a selector's 0 and 1 and a colour's 0 and 1 look the same).
// - Continuous: a colour, a scale, a position, a weight: a straight line from a to b.
// - RunningSum: a scroll or an angle the producer writes unwrapped (the game's water and whirlpool drawers keep their
//   sums past the wrap, T1/T2): a straight line, never folded; the shader takes frac() or the angle's sine.
// - Wrapped: a value a producer wraps into [0, period) (a mod's row, a value read from data): the shortest way round, so
//   0.95 to 0.05 of a repeat moves +0.1 and 350 to 10 degrees moves +20, never back through the whole period. The result
//   is not folded back into the period (a consumer that reads it wraps it itself).
// - Selector: a blend mode, a compare op, flag bits, a pattern or atlas index, a part id (T4): never blended. It is the
//   newer step's from the first picture after a (t > 0) on: the same moment the pairing switches the textures and
//   pipelines the selector chooses among, so the two never disagree.
// - Size: a texture's size, an integer count (T5): as Selector, so it always describes the texture the picture samples.
enum class RowKind : std::uint8_t { Continuous, RunningSum, Wrapped, Selector, Size };
// One component at t in [0, 1]. `period`: Wrapped's (1 for a repeat, 360 for degrees, 2 pi for radians; not finite or
// not above 0: Continuous). A value that is not finite at either end shows b.
[[nodiscard]] float row_component_at(RowKind kind, float a, float b, float t, float period) noexcept;
// `count` components of one row.
void row_at(RowKind kind, const float* a, const float* b, std::uint32_t count, float t, float period,
            float* out) noexcept;

// One frame of an object's motion: its origin moved less than half its distance from the eye plus 200 units, no axis
// scaled by more than 8x, and it turned less than 150 degrees. A larger turn alone is a flip of an object that stays.
enum class Plausibility : std::uint8_t { motion, flip, teleport };
[[nodiscard]] Plausibility plausibility(const AffineMotion& m, float eye_distance) noexcept;
// The motion keeps b's rotation: scale and translation still interpolate.
void take_rotation_of_b(AffineMotion& m) noexcept;

// One light (16 floats, NebulaFrameLight) at t, in its own space (the world, or the eye for one that follows the camera):
// colour and attenuation lerped, position and direction on a line (the direction at the lerped length). A null `a`, or a
// cut of the light's camera, is b. No view is applied here: the compose pass takes a world light into the picture's.
void light_at(const float* a, const float* b, const CameraMotion& camera, float t,
              float* out) noexcept;

// A unit eye-space direction (three floats) expressed under another view, unit again (sky/ground lighting on generated
// frames); `direction` itself when `from_view` has no inverse or the result has no length.
void eye_direction_at(const float* direction, const Affine34& from_view, const Affine34& to_view, float* out) noexcept;

}  // namespace galaxy::render
