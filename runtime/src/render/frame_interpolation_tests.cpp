#include "galaxy/display_timeline.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/ambient_occlusion_shape.h"
// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests of frame interpolation and the sky-sun search.
#include "galaxy/render/frame_interpolation.h"
#include "galaxy/math/continuous_motion.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

using namespace galaxy::render;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

bool near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps * (1.0f + std::fabs(b)); }

bool near_matrix(const Affine34& a, const Affine34& b, float eps = 1e-3f) {
    for (unsigned i = 0; i < 12u; ++i) {
        if (!near(a[i], b[i], eps)) return false;
    }
    return true;
}

Affine34 rotation_y(float radians, float tx, float ty, float tz) {
    const float c = std::cos(radians), s = std::sin(radians);
    return {c, 0.0f, s, tx, 0.0f, 1.0f, 0.0f, ty, -s, 0.0f, c, tz};
}

// World-to-eye matrix of a camera at `eye` turned by `yaw` about y.
Affine34 camera(float yaw, float ex, float ey, float ez) {
    const Affine34 to_world = rotation_y(yaw, ex, ey, ez);
    Affine34 view{};
    check(affine_inverse(to_world, view), "camera inverse");
    return view;
}

void test_camera_endpoints_and_arc() {
    const Affine34 a = camera(0.0f, 0.0f, 100.0f, 500.0f);
    const Affine34 b = camera(0.4f, 50.0f, 100.0f, 480.0f);
    CameraMotion m;
    camera_motion(&a, &b, 0.0f, CameraCutLimits{}, m);
    check(m.known && m.rigid && !m.cut, "camera pair is a rigid, uncut motion");
    check(near_matrix(camera_at(m, 0.0f), a), "camera at t=0 is a");
    check(near_matrix(camera_at(m, 1.0f), b), "camera at t=1 is b");
    // A camera turning in place keeps every world point at its distance.
    const Affine34 c0 = camera(0.0f, 0.0f, 0.0f, 0.0f);
    const Affine34 c1 = camera(0.6f, 0.0f, 0.0f, 0.0f);
    camera_motion(&c0, &c1, 0.0f, CameraCutLimits{}, m);
    const float world[3]{0.0f, 0.0f, -1000.0f};
    float eye[3]{};
    affine_transform_point(camera_at(m, 0.5f), world, eye);
    const float distance = std::sqrt(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]);
    check(near(distance, 1000.0f, 1e-4f), "turning camera keeps the point's distance (arc, not chord)");
}

void test_camera_cut() {
    const Affine34 a = camera(0.0f, 0.0f, 0.0f, 0.0f);
    const Affine34 b = camera(2.0f, 0.0f, 0.0f, 0.0f);  // 115 degrees in one step
    CameraMotion m;
    camera_motion(&a, &b, 0.0f, CameraCutLimits{}, m);
    check(m.cut && m.turned, "F3: a 115 degree turn in one step is a cut");
    check(near_matrix(camera_at(m, 0.5f), b), "F3: a turn cut shows the new view at once");
    const Affine34 slow = camera(0.4f, 0.0f, 0.0f, 0.0f);  // 22.9 degrees
    camera_motion(&a, &slow, 0.0f, CameraCutLimits{}, m);
    check(!m.cut && !m.turned, "a 23 degree turn in one step is motion");
    check(near_matrix(camera_at(m, 0.5f), camera(0.2f, 0.0f, 0.0f, 0.0f), 1e-4f), "a turn is shown halfway at t=0.5");
    const Affine34 c = camera(0.0f, 5000.0f, 0.0f, 0.0f);
    camera_motion(&a, &c, 0.0f, CameraCutLimits{}, m);
    check(m.cut, "a 5000 unit jump from rest is a cut");
    check(near_matrix(camera_at(m, 0.25f), c), "a cut shows the new camera at once");
    camera_motion(&a, &c, 4000.0f, CameraCutLimits{}, m);
    check(!m.cut, "a 5000 unit move after a 4000 unit move is motion");
}

void test_static_object_under_moving_camera() {
    const Affine34 world = rotation_y(0.3f, 200.0f, 10.0f, -300.0f);
    const Affine34 va = camera(0.0f, 0.0f, 50.0f, 400.0f);
    const Affine34 vb = camera(0.2f, 30.0f, 50.0f, 380.0f);
    CameraMotion cam;
    camera_motion(&va, &vb, 0.0f, CameraCutLimits{}, cam);
    const Affine34 ma = affine_multiply(va, world);
    const Affine34 mb = affine_multiply(vb, world);
    EyeMotion motion;
    eye_motion(&ma, mb, cam, false, motion);
    check(motion.split, "perspective records split camera and object");
    for (float t : {0.0f, 0.3f, 0.7f, 1.0f}) {
        const Affine34 vt = camera_at(cam, t);
        const Affine34 at = eye_at(motion, cam, vt, t);
        Affine34 vt_inverse{};
        check(affine_inverse(vt, vt_inverse), "camera at t inverts");
        check(near_matrix(affine_multiply(vt_inverse, at), world, 2e-3f),
              "a static object stays at its world transform at every t");
    }
    // Unmatched records are taken as still in the world.
    eye_motion(nullptr, mb, cam, false, motion);
    const Affine34 vt = camera_at(cam, 0.5f);
    check(near_matrix(eye_at(motion, cam, vt, 0.5f), affine_multiply(vt, world), 2e-3f),
          "an unmatched record follows the camera from where it is");
}

void test_moving_object_and_teleport() {
    const Affine34 v = camera(0.0f, 0.0f, 0.0f, 0.0f);
    CameraMotion cam;
    camera_motion(&v, &v, 0.0f, CameraCutLimits{}, cam);
    const Affine34 a = rotation_y(0.0f, 0.0f, 0.0f, -500.0f);
    const Affine34 b = rotation_y(0.5f, 40.0f, 0.0f, -500.0f);
    EyeMotion motion;
    eye_motion(&a, b, cam, false, motion);
    check(!motion.still && !motion.snapped, "a moving object interpolates");
    const Affine34 half = eye_at(motion, cam, camera_at(cam, 0.5f), 0.5f);
    check(near(half[3], 20.0f, 1e-3f), "translation halfway at t=0.5");
    check(near_matrix(half, rotation_y(0.25f, 20.0f, 0.0f, -500.0f), 2e-3f), "rotation halfway at t=0.5");
    const Affine34 far = rotation_y(0.0f, 3000.0f, 0.0f, -500.0f);
    eye_motion(&a, far, cam, false, motion);
    check(motion.snapped, "a 3000 unit jump at 500 units from the eye is a teleport");
    check(near_matrix(eye_at(motion, cam, camera_at(cam, 0.3f), 0.3f), far), "a teleport shows b");
    // A pulsing object doubling its size between frames is motion.
    Affine34 pulse = a;
    for (unsigned r = 0; r < 3u; ++r) {
        for (unsigned c = 0; c < 3u; ++c) pulse[r * 4u + c] *= 2.0f;
    }
    eye_motion(&a, pulse, cam, false, motion);
    check(!motion.snapped && !motion.still, "a 2x scale pulse interpolates");
    // A sprite spun by 170 degrees and doubled: b's rotation, scale and position lerp.
    Affine34 spun = rotation_y(2.967f, 20.0f, 0.0f, -500.0f);
    for (unsigned r = 0; r < 3u; ++r) {
        for (unsigned c = 0; c < 3u; ++c) spun[r * 4u + c] *= 2.0f;
    }
    eye_motion(&a, spun, cam, false, motion);
    check(motion.flipped && !motion.snapped, "a flip is not a teleport");
    const Affine34 mid = eye_at(motion, cam, camera_at(cam, 0.5f), 0.5f);
    check(near(mid[3], 10.0f, 1e-3f), "a flipped sprite's position lerps");
    const float column = std::sqrt(mid[0] * mid[0] + mid[4] * mid[4] + mid[8] * mid[8]);
    check(near(column, 1.5f, 1e-3f), "a flipped sprite's scale lerps");
    check(near(mid[0] / column, spun[0] / 2.0f, 1e-3f), "a flipped sprite shows b's rotation");
}

void test_tex_matrices() {
    // A projection map moving with its object: every element lerps.
    const float pa[12]{0.5f, 0.0f, 0.0f, 3.0f, 0.0f, 0.5f, 0.0f, -2.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const float pb[12]{0.45f, 0.1f, 0.0f, 4.5f, -0.1f, 0.45f, 0.0f, -0.4f, 0.0f, 0.0f, 1.0f, 0.0f};
    float out[12];
    tex_matrix_at(pa, pb, true, 0.5f, out);
    check(near(out[3], 3.75f) && near(out[7], -1.2f) && near(out[1], 0.05f), "a spatial matrix lerps whole");
    // The same pair as a texture-coordinate matrix: the translation steps, so all of it shows b.
    tex_matrix_at(pa, pb, false, 0.5f, out);
    check(out[3] == pb[3] && out[1] == pb[1], "a stepping coordinate matrix shows b whole");
    // A scrolling coordinate matrix wraps.
    const float sa[12]{1.0f, 0.0f, 0.0f, 0.95f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const float sb[12]{1.0f, 0.0f, 0.0f, 0.05f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    tex_matrix_at(sa, sb, false, 0.5f, out);
    check(near(out[3], 0.0f, 1e-4f) || near(out[3], 1.0f, 1e-4f), "a scroll wraps forward");
    // T1/T3: the new form's translation in column 2 (the ocean ring, the pipes, WaterRoad, the projection BTKs).
    const float ca[12]{1.0f, 0.0f, 0.95f, 0.0f, 0.0f, 1.0f, 0.10f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const float cb[12]{1.0f, 0.0f, 0.05f, 0.0f, 0.0f, 1.0f, 0.12f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    tex_matrix_at(ca, cb, false, 0.5f, out);
    check(near(out[2], 0.0f, 1e-4f) || near(out[2], 1.0f, 1e-4f), "T1: a column 2 scroll wraps forward, never back through the repeat");
    check(near(out[6], 0.11f, 1e-4f), "T1: the other row's column 2 scroll still lerps");
    // T3: the callers' reading of that pair. A column 2 scroll is no spatial change, so it reaches the unwrap above; the
    // callers once counted any change outside column 3 as spatial and lerped the new form's scroll back through the repeat.
    check(!tex_matrix_spatial(ca, cb), "T3: a column 2 scroll is not spatial (the new form's translation)");
    check(!tex_matrix_spatial(sa, sb), "T3: a column 3 scroll is not spatial (the old form's translation)");
    check(tex_matrix_spatial(pa, pb), "T3: a turned or scaled matrix is spatial");
    {
        float qa2[12], qb2[12];
        for (unsigned i = 0; i < 12u; ++i) qa2[i] = qb2[i] = ca[i];
        qb2[10] = 0.5f;
        qb2[11] = 0.5f;
        check(tex_matrix_spatial(qa2, qb2), "T3: a changed q row is spatial");
    }
    {
        // Through the material blocks' mix (core/material_block.h mix_block's rule): the column 2 scroll wraps forward.
        float mixed[12];
        tex_matrix_at(ca, cb, tex_matrix_spatial(ca, cb), 0.5f, mixed);
        check(near(mixed[2], 0.0f, 1e-4f) || near(mixed[2], 1.0f, 1e-4f), "T3: the callers' rule lets a column 2 scroll wrap forward");
    }
    // A two-row matrix (q row all zero): q is 1, its column 3 scroll unwraps.
    const float ta[12]{1.0f, 0.0f, 0.0f, 0.9f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    const float tb[12]{1.0f, 0.0f, 0.0f, 0.1f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    tex_matrix_at(ta, tb, false, 0.25f, out);
    check(near(out[3], 0.95f, 1e-4f), "a two-row matrix's scroll unwraps (q is 1)");
    // A projective q: n / q is no whole repeat, so nothing unwraps and a jump steps to b.
    const float qa[12]{1.0f, 0.0f, 0.0f, 0.95f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f};
    const float qb[12]{1.0f, 0.0f, 0.0f, 0.05f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f};
    tex_matrix_at(qa, qb, false, 0.5f, out);
    check(out[3] == qb[3], "a projective matrix's jump is a step, not an unwrap");
}

// T1-T5: each row kind between two steps.
void test_row_kinds() {
    check(row_component_at(RowKind::Selector, 1.0f, 3.0f, 0.25f, 0.0f) == 3.0f,
          "T4: a selector never blends (the newer step's from t > 0)");
    check(row_component_at(RowKind::Selector, 1.0f, 3.0f, 0.0f, 0.0f) == 1.0f, "T4: at t = 0 a selector is the older step's");
    check(row_component_at(RowKind::Size, 64.0f, 128.0f, 0.5f, 0.0f) == 128.0f,
          "T5: a texture size is the texture's the picture samples (b's)");
    check(near(row_component_at(RowKind::Continuous, 0.2f, 0.6f, 0.5f, 0.0f), 0.4f), "a colour lerps");
    check(near(row_component_at(RowKind::RunningSum, 7.9f, 8.1f, 0.5f, 0.0f), 8.0f),
          "T1: a running-sum scroll lerps straight past the repeat");
    // T2: a wrapped angle crossing 2 pi moves the short way, never back almost a whole turn.
    const float two_pi = 6.28318530718f;
    const float mid = row_component_at(RowKind::Wrapped, 6.2f, 0.1f, 0.5f, two_pi);
    check(near(mid, 6.2f + 0.5f * (0.1f + two_pi - 6.2f), 1e-4f), "T2: an angle wrapping past 2 pi moves forward");
    check(near(row_component_at(RowKind::Wrapped, 0.1f, 6.2f, 0.5f, two_pi), 0.1f - 0.5f * (0.1f + two_pi - 6.2f), 1e-4f),
          "T2: an angle wrapping back past 0 moves backward");
    check(near(row_component_at(RowKind::Wrapped, 350.0f, 10.0f, 0.25f, 360.0f), 355.0f), "T2: degrees wrap too");
    check(near(row_component_at(RowKind::Wrapped, 0.95f, 0.05f, 0.5f, 1.0f), 1.0f), "T1: a wrapped repeat moves forward");
    check(row_component_at(RowKind::Continuous, std::nanf(""), 2.0f, 0.5f, 0.0f) == 2.0f, "a NaN end shows b");
    float a4[4]{1.0f, 2.0f, 3.0f, 4.0f}, b4[4]{5.0f, 6.0f, 7.0f, 8.0f}, o4[4]{};
    row_at(RowKind::Selector, a4, b4, 4u, 0.6f, 0.0f, o4);
    check(o4[0] == 5.0f && o4[3] == 8.0f, "a whole selector row snaps together");
}

void test_light() {
    const Affine34 va = camera(0.0f, 0.0f, 0.0f, 0.0f);
    const Affine34 vb = camera(0.3f, 100.0f, 0.0f, 0.0f);
    CameraMotion cam;
    camera_motion(&va, &vb, 0.0f, CameraCutLimits{}, cam);
    // A light is mixed in its own space (the world, or the eye for one that follows the camera); no view is applied.
    float a[16]{}, b[16]{}, out[16]{};
    a[10] = 500.0f, a[11] = 200.0f, a[12] = -800.0f;
    b[10] = 520.0f, b[11] = 180.0f, b[12] = -800.0f;
    a[13] = 0.0f, a[14] = -1.0f, a[15] = 0.0f;
    b[13] = 1.0f, b[14] = 0.0f, b[15] = 0.0f;
    a[0] = 0.0f;
    b[0] = 200.0f;
    light_at(a, b, cam, 0.5f, out);
    check(near(out[10], 510.0f) && near(out[11], 190.0f) && near(out[12], -800.0f), "a light's place is mixed on a line");
    check(near(out[0], 100.0f), "a light's colour interpolates");
    const float length = std::sqrt(out[13] * out[13] + out[14] * out[14] + out[15] * out[15]);
    check(near(length, 1.0f, 1e-5f), "a light's direction keeps its mixed length");
    // The same pair under a still camera mixes the same: the camera's motion takes no part.
    CameraMotion still;
    camera_motion(&va, &va, 0.0f, CameraCutLimits{}, still);
    float other[16]{};
    light_at(a, b, still, 0.5f, other);
    check(std::memcmp(out, other, sizeof(out)) == 0, "no light is mixed through the camera's motion");
    // Without a previous frame, at t = 1, or across a cut, the light is b's.
    for (float tt : {0.0f, 0.4f, 1.0f}) {
        light_at(nullptr, b, cam, tt, out);
        check(std::memcmp(out, b, sizeof(out)) == 0, "a light without history is b's");
    }
    light_at(a, b, cam, 1.0f, out);
    check(near(out[10], b[10], 1e-4f) && near(out[11], b[11], 1e-4f) && near(out[12], b[12], 1e-4f), "a light at t=1 is b");
    CameraMotion cut = cam;
    cut.known = true;
    cut.cut = true;
    light_at(a, b, cut, 0.5f, out);
    check(std::memcmp(out, b, sizeof(out)) == 0, "a light across a cut is b's");
}

void test_occlusion_budget_and_sky_direction() {
    for (unsigned height=1; height<=8192; ++height) {
        const unsigned divisor=ao::occlusion_divisor(height);
        check((height+divisor-1u)/divisor <= ao::kFullLines,"AO stays within its working-resolution budget");
    }
    const Affine34 identity=affine_identity();
    const Affine34 roll={0,-1,0,100,1,0,0,200,0,0,1,300};
    const float up[3]={0.0f,1.0f,0.0f};
    float turned[3]{};
    eye_direction_at(up,identity,roll,turned);
    check(std::fabs(turned[0]+1.0f) < 1e-6f && std::fabs(turned[1]) < 1e-6f && std::fabs(turned[2]) < 1e-6f,
          "sky up rotates with the presented camera and ignores translation");
    float round_trip[3]{};
    eye_direction_at(turned,roll,identity,round_trip);
    check(std::fabs(round_trip[0]) < 1e-6f && std::fabs(round_trip[1]-1.0f) < 1e-6f && std::fabs(round_trip[2]) < 1e-6f,
          "sky direction survives eye/world conversion");
    const Affine34 flat={0,0,0,0,0,0,0,0,0,0,0,0};
    float kept[3]{};
    eye_direction_at(up,flat,roll,kept);
    check(kept[0]==0.0f && kept[1]==1.0f && kept[2]==0.0f, "a view without an inverse leaves the direction as it was");
}

}  // namespace

float det3(const Affine34& m) {
    return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
}

// A1.4: a reflection that comes or goes (Mario's mExtraScale.z = -1 on a wall slide or a left punch) never passes through
// a flat matrix: the turn and stretch are b's from the first picture after a, the translation moves on its line.
void test_mirror_flip() {
    const Affine34 a = rotation_y(0.3f, 0.0f, 0.0f, 0.0f);
    Affine34 b = rotation_y(0.4f, 10.0f, 2.0f, -4.0f);
    for (unsigned r = 0; r < 3u; ++r) b[r * 4u + 2u] = -b[r * 4u + 2u];  // z scaled by -1
    AffineMotion motion;
    affine_motion(a, b, motion);
    for (const float t : {0.25f, 0.5f, 0.75f}) {
        const Affine34 at = affine_motion_at(motion, t);
        check(near(det3(at), -1.0f, 1e-4f), "a mirror flip keeps a whole volume at every picture (det(b) = -1, never 0)");
        for (unsigned i : {0u, 1u, 2u, 4u, 5u, 6u, 8u, 9u, 10u}) {
            check(near(at[i], b[i], 1e-4f), "a mirror flip shows b's turn and stretch from the first picture after a");
        }
        check(near(at[3], 10.0f * t) && near(at[7], 2.0f * t) && near(at[11], -4.0f * t),
              "a mirror flip's translation still moves on its line");
    }
    // The other way: b plain, a mirrored.
    affine_motion(b, a, motion);
    check(near(det3(affine_motion_at(motion, 0.5f)), 1.0f, 1e-4f), "an unmirroring flip keeps a whole volume");
    // Under the camera split (eye_motion), the flip is no teleport and no turn: it is motion of b's handedness.
    CameraMotion camera;
    const Affine34 view = rotation_y(0.0f, 0.0f, 0.0f, -100.0f);
    camera_motion(&view, &view, 0.0f, CameraCutLimits{}, camera);
    EyeMotion eye;
    eye_motion(&a, b, camera, false, eye);
    check(!eye.snapped && !eye.still, "a mirror flip under the camera is still motion");
    check(near(det3(eye_at(eye, camera, camera_at(camera, 0.5f), 0.5f)), -1.0f, 1e-3f), "and keeps its volume under the camera");
}

galaxy::math::Quat axis_angle(float x, float y, float z, float radians) {
    const float s = std::sin(radians * 0.5f);
    return {x * s, y * s, z * s, std::cos(radians * 0.5f)};
}

float quat_angle(const galaxy::math::Quat& a, const galaxy::math::Quat& b) {
    const float c = std::fabs(galaxy::math::quat_dot(a, b));
    return 2.0f * std::acos(std::min(c, 1.0f));
}

// A1.3: the slerp and the weighted mean stay unit and turn at an even rate; a chained blend keeps its rotation whole.
void test_unit_quaternions() {
    using namespace galaxy::math;
    const Quat a{};
    const Quat b = axis_angle(0.0f, 1.0f, 0.0f, 2.9670597f);  // 170 degrees
    for (int i = 0; i <= 8; ++i) {
        const float t = static_cast<float>(i) / 8.0f;
        const Quat q = quat_slerp(a, b, t);
        check(near(quat_dot(q, q), 1.0f, 1e-5f), "a slerp is unit length at every t");
        check(near(quat_angle(a, q), 2.9670597f * t, 1e-3f), "a slerp turns at an even rate");
    }
    // Shortest arc: -b is b; the slerp to it turns the same 170 degrees, not 190.
    const Quat nb{-b.x, -b.y, -b.z, -b.w};
    check(near(quat_angle(quat_slerp(a, nb, 0.5f), axis_angle(0.0f, 1.0f, 0.0f, 1.4835299f)), 0.0f, 1e-3f),
          "a slerp takes the shorter arc of an antipodal end");
    // Four walk/run tracks blended by running weight (XanimeCore's blendTracks): the mean is unit length and lies where
    // the tracks are; the console's unnormalised chain shrinks.
    const Quat tracks[4] = {axis_angle(0.0f, 0.0f, 1.0f, 1.2f), axis_angle(0.0f, 0.0f, 1.0f, -1.2f),
                            axis_angle(0.0f, 0.0f, 1.0f, 1.0f), axis_angle(0.0f, 0.0f, 1.0f, -1.0f)};
    const float weights[4] = {0.25f, 0.25f, 0.25f, 0.25f};
    const Quat mean = quat_blend(tracks, weights, 4u);
    check(near(quat_dot(mean, mean), 1.0f, 1e-5f), "a weighted mean of four tracks is unit length");
    check(near(quat_angle(mean, Quat{}), 0.0f, 1e-4f), "a symmetric four-track mean is the middle rotation");
    // Antipodal inputs (q and -q of one turn) do not cancel.
    const Quat pair[2] = {tracks[0], Quat{-tracks[0].x, -tracks[0].y, -tracks[0].z, -tracks[0].w}};
    const float half[2] = {0.5f, 0.5f};
    check(near(quat_angle(quat_blend(pair, half, 2u), tracks[0]), 0.0f, 1e-4f), "a mean of q and -q is that rotation");
    // Two-track mean by weight lies on the arc at that weight.
    const float w2[2] = {0.75f, 0.25f};
    const Quat two[2] = {a, b};
    const Quat two_mean = quat_blend(two, w2, 2u);
    check(near(quat_angle(a, two_mean) + quat_angle(two_mean, b), quat_angle(a, b), 1e-4f), "a two-track mean lies on their arc");
    check(quat_angle(a, two_mean) < quat_angle(two_mean, b), "nearer the heavier track");
}

// A1.2: dual-quaternion skinning keeps a twisted limb's volume where the linear blend flattens it.
void test_dual_quaternion_skinning() {
    using namespace galaxy::math;
    // Two joints along x, the second twisted 170 degrees about x; a vertex half on each.
    const float c = std::cos(2.9670597f), s = std::sin(2.9670597f);
    const float j0[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const float j1[12] = {1, 0, 0, 5, 0, c, -s, 0, 0, s, c, 0};
    const float* joints[2] = {j0, j1};
    const float w[2] = {0.5f, 0.5f};
    float out[12];
    check(dqs_blend(joints, w, 2u, out), "a rigid pair blends as dual quaternions");
    const Affine34 m{out[0], out[1], out[2], out[3], out[4], out[5], out[6], out[7], out[8], out[9], out[10], out[11]};
    check(near(det3(m), 1.0f, 1e-4f), "a twisted half-and-half vertex keeps its volume (det 1): no candy wrapper");
    // A point one unit off the axis stays one unit off it (the linear blend's is cos(85 degrees) = 0.09).
    const float p[3] = {0.0f, 1.0f, 0.0f};
    float q[3];
    affine_transform_point(m, p, q);
    check(near(std::sqrt(q[1] * q[1] + q[2] * q[2]), 1.0f, 1e-4f), "a skinned point keeps its distance from the twist's axis");
    check(near(q[0], 2.5f, 1e-4f), "and moves half way along the limb");
    // Weights on one joint are that joint, exactly as the matrix.
    const float one[2] = {1.0f, 0.0f};
    const float one_second[2] = {0.0f, 1.0f};
    check(dqs_blend(joints, one_second, 2u, out), "one joint of weight 1 blends");
    for (unsigned i = 0; i < 12u; ++i) check(near(out[i], j1[i], 1e-5f), "one joint of weight 1 is its own matrix");
    check(dqs_blend(joints, one, 2u, out) && near(out[0], 1.0f, 1e-6f) && near(out[3], 0.0f, 1e-6f), "the first alone is the first");
    // A mirrored set (every joint mirrored) blends with the mirror taken out: still a whole, mirrored volume.
    float m0[12], m1[12];
    for (unsigned i = 0; i < 12u; ++i) {
        m0[i] = j0[i];
        m1[i] = j1[i];
    }
    for (unsigned r = 0; r < 3u; ++r) {
        m0[r * 4u] = -m0[r * 4u];
        m1[r * 4u] = -m1[r * 4u];
    }
    const float* mirrored[2] = {m0, m1};
    check(dqs_blend(mirrored, w, 2u, out), "a wholly mirrored set blends as dual quaternions");
    check(near(det3(Affine34{out[0], out[1], out[2], out[3], out[4], out[5], out[6], out[7], out[8], out[9], out[10], out[11]}),
               -1.0f, 1e-4f),
          "a mirrored blend keeps a whole mirrored volume");
    // Mixed handedness and a squash keep the linear blend, exactly.
    const float* mixed[2] = {j0, m1};
    check(!dqs_blend(mixed, w, 2u, out), "a set of mixed handedness keeps the linear blend");
    for (unsigned i = 0; i < 12u; ++i) check(near(out[i], 0.5f * j0[i] + 0.5f * m1[i], 1e-6f), "the linear blend, as summed");
    const float squash[12] = {2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const float* squashed[2] = {j0, squash};
    check(!dqs_blend(squashed, w, 2u, out), "a squashed joint keeps the linear blend");
    // A uniformly scaled rigid joint stays rigid; the scale blends on a line.
    const float big[12] = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0};
    const float* scaled[2] = {j0, big};
    check(dqs_blend(scaled, w, 2u, out) && near(out[0], 1.5f, 1e-5f) && near(out[5], 1.5f, 1e-5f),
          "a uniformly scaled joint blends its scale on a line");
}

void test_orthonormal_tangent() {
    using namespace galaxy::math;
    const float n[3] = {0.0f, 0.0f, 2.0f};
    const float t[3] = {1.0f, 0.0f, 1.0f};
    float out[3];
    orthonormal_tangent(n, t, out);
    check(near(out[0], 1.0f, 1e-6f) && near(out[1], 0.0f, 1e-6f) && near(out[2], 0.0f, 1e-6f), "a skewed tangent is laid square to its normal");
    const float along[3] = {0.0f, 0.0f, 3.0f};
    orthonormal_tangent(n, along, out);
    check(near(out[0] * out[0] + out[1] * out[1] + out[2] * out[2], 1.0f, 1e-6f) && near(out[2], 0.0f, 1e-6f),
          "a tangent along its normal is replaced by a unit one square to it");
}

void perspective_rows(float fov_y, float aspect, float n, float f, float (&p)[4][4]) {
    galaxy::math::Perspective v;
    v.sy = 1.0f / std::tan(0.5f * fov_y);
    v.sx = v.sy / aspect;
    v.near_z = n;
    v.inverse_far = 1.0f / f;
    galaxy::math::perspective_matrix(v, p);
}

// A1.4: the first-person toggle (near plane 100 <-> 10, field of view 45 <-> 60 degrees) moves the lens by its own
// parameters; the matrix is a lens at every picture, not a mix of two.
void test_projection_parameters() {
    using namespace galaxy::math;
    float a[4][4], b[4][4];
    perspective_rows(0.7853982f, 16.0f / 9.0f, 100.0f, 100000.0f, a);
    perspective_rows(1.0471976f, 16.0f / 9.0f, 10.0f, 100000.0f, b);
    Perspective pa, pb;
    check(perspective_from_matrix(a, pa) && perspective_from_matrix(b, pb), "the host's perspective projections take apart");
    check(near(pa.near_z, 100.0f, 1e-4f) && near(1.0f / pa.inverse_far, 100000.0f, 1e-3f), "near and far read back");
    Perspective mid;
    check(perspective_at(pa, pb, 0.5f, mid), "the lens between two perspectives");
    check(near(mid.near_z, std::sqrt(1000.0f), 1e-4f), "the near plane moves geometrically (sqrt(100 x 10) half way)");
    check(near(perspective_fov_y(mid), 0.5f * (0.7853982f + 1.0471976f), 1e-4f), "the field of view moves on a line");
    check(near(mid.sx / mid.sy, pa.sx / pa.sy, 1e-4f), "the shape of the picture holds");
    float rebuilt[4][4];
    perspective_matrix(mid, rebuilt);
    Perspective back;
    check(perspective_from_matrix(rebuilt, back) && near(back.near_z, mid.near_z, 1e-4f), "the lens rebuilt is a lens");
    // A point on the near plane at t lands on clip depth 1, as every real lens puts it.
    const float z = -mid.near_z;
    check(near((rebuilt[2][2] * z + rebuilt[2][3]) / -z, 1.0f, 1e-4f), "the near plane at t is depth 1");
    // The ends are exact.
    Perspective end;
    check(perspective_at(pa, pb, 1.0f, end) && near(end.near_z, 10.0f, 1e-4f) && near(end.sy, pb.sy, 1e-5f), "t = 1 is b");
    // An orthographic projection is no perspective.
    const float ortho[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 2}, {0, 0, 0, 1}};
    check(!perspective_from_matrix(ortho, pa), "an orthographic projection is not taken for a perspective");

    // The render core's record between steps (view_lens_at): the matrix a lens at every t, its near plane, far plane and
    // field of view the lens's, never sixteen numbers on lines (half way, the raw mix's near plane is 18.2, not the
    // lens's 31.6, and its depth 1 lies off the record's near plane).
    ViewLens la;
    ViewLens lb;
    std::memcpy(la.matrix, a, sizeof(a));
    std::memcpy(lb.matrix, b, sizeof(b));
    la.near_z = 100.0f;
    lb.near_z = 10.0f;
    la.far_z = lb.far_z = 100000.0f;
    la.fov_y = 0.7853982f;
    lb.fov_y = 1.0471976f;
    for (const float t : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}) {
        ViewLens at;
        view_lens_at(la, lb, t, at);
        Perspective p;
        const bool lens = perspective_from_matrix(at.matrix, p);
        check(lens && near(p.near_z, at.near_z, 1e-3f) && near(p.near_z, 100.0f * std::pow(0.1f, t), 1e-2f),
              "a view's projection between steps is a lens whose near plane is the record's, moving geometrically");
        check(near(at.fov_y, 0.7853982f + (1.0471976f - 0.7853982f) * t, 1e-4f) && near(at.fov_y, perspective_fov_y(p), 1e-5f),
              "a view's field of view between steps is the lens's, on a line");
        check(near(at.far_z, 100000.0f, 1.0f), "a view's far plane between steps holds");
        const float near_plane = -at.near_z;
        check(near((at.matrix[2][2] * near_plane + at.matrix[2][3]) / -near_plane, 1.0f, 1e-4f),
              "the record's near plane is depth 1 in the matrix at t");
    }
    // An orthographic view mixes each value on a line.
    ViewLens oa;
    ViewLens ob;
    const float ortho_b[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, 1, 4}, {0, 0, 0, 1}};
    std::memcpy(oa.matrix, ortho, sizeof(ortho));
    std::memcpy(ob.matrix, ortho_b, sizeof(ortho_b));
    ViewLens ot;
    view_lens_at(oa, ob, 0.5f, ot);
    check(near(ot.matrix[0][0], 1.5f, 1e-6f) && near(ot.matrix[2][3], 3.0f, 1e-6f) && ot.matrix[3][3] == 1.0f,
          "an orthographic view between steps mixes each value on a line");
}

// A2.6: the pointer's move at the picture's moment, weighted at each vertex: the plain move carries the whole view, the
// depth weight carries a trail's head alone, a plane weight stretches a tether from its held end.
void test_weighted_pointer_move() {
    using namespace galaxy::math;
    const auto place = [](const float (&p)[4][4], float x, float y, float z, float (&out)[2]) {
        float clip[4];
        for (unsigned r = 0; r < 4u; ++r) clip[r] = p[r][0] * x + p[r][1] * y + p[r][2] * z + p[r][3];
        out[0] = clip[0] / clip[3];
        out[1] = clip[1] / clip[3];
    };
    // A 2-D picture: x across 0..640, y down 0..480, z kept (the game's orthographic 2-D view).
    const float base[4][4] = {{2.0f / 640.0f, 0, 0, -1}, {0, -2.0f / 480.0f, 0, 1}, {0, 0, 1.0f / 30000.0f, 0.5f}, {0, 0, 0, 1}};
    const float by_x = 12.0f, by_y = -5.0f;  // the pointer moved 12 across and 5 up since the step
    const auto moved_by = [&](const float (&weight)[4], float x, float y, float z, float (&delta)[2]) {
        float p[4][4];
        std::memcpy(p, base, sizeof(p));
        move_projection(p, by_x, by_y, weight);
        float before[2], after[2];
        place(base, x, y, z, before);
        place(p, x, y, z, after);
        // Back into the view's units.
        delta[0] = (after[0] - before[0]) * 320.0f;
        delta[1] = -(after[1] - before[1]) * 240.0f;
    };
    float d[2];
    const float plain[4] = {0, 0, 0, 1};
    moved_by(plain, 100, 200, 0, d);
    check(near(d[0], 12.0f, 1e-3f) && near(d[1], -5.0f, 1e-3f), "the plain move carries a vertex by the pointer's distance");
    moved_by(plain, 500, 20, 1, d);
    check(near(d[0], 12.0f, 1e-3f) && near(d[1], -5.0f, 1e-3f), "the plain move carries every vertex alike");
    const float depth[4] = {0, 0, 1, 0};
    moved_by(depth, 300, 100, 0, d);
    check(near(d[0], 0.0f, 1e-4f) && near(d[1], 0.0f, 1e-4f), "a trail's vertex at depth 0 stays where the step drew it");
    moved_by(depth, 300, 100, 1, d);
    check(near(d[0], 12.0f, 1e-3f) && near(d[1], -5.0f, 1e-3f), "a trail's head at depth 1 follows the pointer");
    // A tether from its object at (100, 100) to the pointer at (400, 500): the plane 0 at the object, 1 at the pointer.
    const float dx = 300.0f, dy = 400.0f, length2 = dx * dx + dy * dy;
    const float tether[4] = {dx / length2, dy / length2, 0.0f, -(100.0f * dx + 100.0f * dy) / length2};
    moved_by(tether, 100, 100, 0, d);
    check(near(d[0], 0.0f, 1e-3f) && near(d[1], 0.0f, 1e-3f), "a tether's held end stays");
    moved_by(tether, 400, 500, 0, d);
    check(near(d[0], 12.0f, 1e-2f) && near(d[1], -5.0f, 1e-2f), "a tether's head follows the pointer");
    moved_by(tether, 250, 300, 0, d);
    check(near(d[0], 6.0f, 1e-2f) && near(d[1], -2.5f, 1e-2f), "a tether stretches between its ends");
    float p[4][4];
    std::memcpy(p, base, sizeof(p));
    const float bad[4] = {0, 0, std::numeric_limits<float>::quiet_NaN(), 0};
    move_projection(p, by_x, by_y, bad);
    check(std::memcmp(p, base, sizeof(p)) == 0, "a weight not finite leaves the view as the step drew it");
}

// A1.4: the path through the steps has no corner at a step (C1), and a broken velocity is a straight line.
void test_hermite_path() {
    using namespace galaxy::math;
    // Four steps of an even run round a circle of radius 100, 10 degrees a step.
    float p[4][3];
    for (int i = 0; i < 4; ++i) {
        const float angle = 0.17453292f * static_cast<float>(i);
        p[i][0] = 100.0f * std::cos(angle);
        p[i][1] = 100.0f * std::sin(angle);
        p[i][2] = 0.0f;
    }
    const HermiteSegment first = hermite_segment(p[0], p[1], p[2]);
    const HermiteSegment next = hermite_segment(p[1], p[2], p[3]);
    check(first.cubic && next.cubic, "an even run is a cubic path");
    float end_velocity[3], start_velocity[3];
    hermite_velocity_at(first, 1.0f, end_velocity);
    hermite_velocity_at(next, 0.0f, start_velocity);
    for (unsigned i = 0; i < 3u; ++i) check(near(end_velocity[i], start_velocity[i], 1e-4f), "the velocity carries across a step (C1)");
    float at[3], end[3];
    hermite_at(first, 0.0f, at);
    hermite_at(first, 1.0f, end);
    check(near(at[0], p[1][0]) && near(end[1], p[2][1]), "the path passes through every step");
    // Half way it stays nearer the circle than the chord does.
    hermite_at(first, 0.5f, at);
    const float radius = std::sqrt(at[0] * at[0] + at[1] * at[1]);
    const float chord = 100.0f * std::cos(0.5f * 0.17453292f);
    check(std::fabs(radius - 100.0f) < 0.5f * std::fabs(chord - 100.0f), "half way the path keeps nearer the circle than the chord");
    // A bounce (the velocity turned back) and a launch (8x faster) are straight lines; no step before is a straight line.
    const float back[3] = {p[2][0], p[2][1], 0.0f};
    check(!hermite_segment(back, p[1], p[2]).cubic, "a velocity that turned back is a straight line");
    const float slow[3] = {p[1][0] - 0.1f * (p[2][0] - p[1][0]), p[1][1] - 0.1f * (p[2][1] - p[1][1]), 0.0f};
    check(!hermite_segment(slow, p[1], p[2]).cubic, "a launch from near rest is a straight line");
    check(!hermite_segment(nullptr, p[1], p[2]).cubic, "an object with no step before is a straight line");
    hermite_at(hermite_segment(nullptr, p[1], p[2]), 0.5f, at);
    check(near(at[0], 0.5f * (p[1][0] + p[2][0])), "the straight line is the lerp");
}

int main() {
    test_mirror_flip();
    test_unit_quaternions();
    test_dual_quaternion_skinning();
    test_orthonormal_tangent();
    test_projection_parameters();
    test_weighted_pointer_move();
    test_hermite_path();
    test_row_kinds();
    check(galaxy::presentation_grid_at(100, 114, 8) == 98, "presentation phase differs from app start phase");
    check(galaxy::presentation_grid_at(148, 114, 8) == 146, "skipped callbacks retain display phase");
    check(galaxy::presentation_grid_at(98, 114, 8) == 98, "exact presentation tick remains exact");
    check(galaxy::presentation_grid_at(100, 0, 8) == 100, "legacy callback uses its original phase");

    for (const auto height : galaxy::render::kInternalHeights) {
        for (const auto size : {std::pair{2504u, 2256u}, std::pair{2520u, 1080u}, std::pair{1280u, 720u}, std::pair{5120u, 1440u}}) {
            const auto got = galaxy::render::internal_extent(size.first, size.second, height, 16384u);
            check(got.second == (height ? height : size.second), "internal height follows explicit preset or output");
            check(std::abs(double(got.first) / got.second - double(size.first) / size.second) <= 0.5 / got.second + 1e-6, "internal width follows aspect while folding or resizing");
        }
    }

    test_occlusion_budget_and_sky_direction();
    test_tex_matrices();
    test_camera_endpoints_and_arc();
    test_camera_cut();
    test_static_object_under_moving_camera();
    test_moving_object_and_teleport();
    test_light();
    if (failures != 0) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("frame_interpolation: all tests passed\n");
    return 0;
}
