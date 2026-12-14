#include "galaxy/display_timeline.h"
#include "galaxy/render/render_config.h"
#include "galaxy/render/ambient_occlusion_shape.h"
// SPDX-License-Identifier: GPL-3.0-only
// Tests of frame interpolation and the sky-sun search.
#include "galaxy/render/frame_interpolation.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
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

int main() {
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
