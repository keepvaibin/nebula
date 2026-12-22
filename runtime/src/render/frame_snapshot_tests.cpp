// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Tests of the core frame model's contract (frame_snapshot.h): the snapshot, the picture's time base, the shot (F3) and
// the reset once per shot (F5).
#include "galaxy/render/frame_snapshot.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <type_traits>
#include <utility>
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

constexpr float kPi = 3.14159265358979f;

// The pose of an eye at `eye` turned `yaw` about the world's y, then pitched `pitch` about its x, then rolled `roll`
// about its view direction (radians): q = yaw * pitch * roll.
CameraPose pose(double x, double y, double z, float yaw, float pitch = 0.0f, float roll = 0.0f) {
    const auto mul = [](const float a[4], const float b[4], float out[4]) {
        out[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
        out[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
        out[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
        out[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
    };
    const float qy[4]{0.0f, std::sin(yaw * 0.5f), 0.0f, std::cos(yaw * 0.5f)};
    const float qx[4]{std::sin(pitch * 0.5f), 0.0f, 0.0f, std::cos(pitch * 0.5f)};
    const float qz[4]{0.0f, 0.0f, std::sin(roll * 0.5f), std::cos(roll * 0.5f)};
    float yp[4];
    mul(qy, qx, yp);
    CameraPose p;
    mul(yp, qz, p.rotation);
    p.eye[0] = x;
    p.eye[1] = y;
    p.eye[2] = z;
    p.fov_y = 0.785f;
    p.near_z = 10.0f;
    p.far_z = 100000.0f;
    return p;
}

float degrees(float d) { return d * kPi / 180.0f; }

// A run of steps through the builder: each step's yaw and eye x, and its game epoch.
struct Step {
    float yaw_degrees;
    double x;
    std::uint64_t epoch;
};

std::vector<std::shared_ptr<const WorldSnapshot>> run(const std::vector<Step>& steps) {
    SnapshotBuilder builder;
    std::vector<std::shared_ptr<const WorldSnapshot>> made;
    std::uint64_t index = 1;
    for (const Step& s : steps) {
        check(builder.begin(index++, s.epoch, pose(s.x, 100.0, 0.0, degrees(s.yaw_degrees)), 7u, false) ==
                  SnapshotBuilder::Begin::Started,
              "a step begins");
        made.push_back(builder.publish());
    }
    return made;
}

void test_snapshot_is_immutable_and_world_space() {
    static_assert(!std::is_default_constructible_v<WorldSnapshot>, "only a builder makes a snapshot");
    static_assert(std::is_same_v<decltype(std::declval<SnapshotBuilder&>().publish()),
                                 std::shared_ptr<const WorldSnapshot>>,
                  "a published snapshot is const");
    // The pose round-trips through a view matrix: a world-space record, the view resolved from it.
    const Affine34 view = camera_pose_view(pose(1000.0, -50.0, 250.0, 0.7f, 0.2f, 0.1f), std::array<double, 3>{}.data());
    CameraPose back;
    check(camera_pose_from_view(view, 0.9f, 5.0f, 5000.0f, back), "a rigid view gives a pose");
    check(std::fabs(back.eye[0] - 1000.0) < 1e-2 && std::fabs(back.eye[1] + 50.0) < 1e-2 &&
              std::fabs(back.eye[2] - 250.0) < 1e-2,
          "the pose's eye is the view's, in the world");
    // A view resolved about another origin holds the same pose (camera-relative precision, no camera space stored).
    const double origin[3]{1000.0, -50.0, 250.0};
    const Affine34 relative = camera_pose_view(back, origin);
    check(std::fabs(relative[3]) < 1e-3f && std::fabs(relative[7]) < 1e-3f && std::fabs(relative[11]) < 1e-3f,
          "about the eye's own origin the view has no translation");
    Affine34 scaled = view;
    for (unsigned i = 0; i < 3u; ++i) scaled[i] *= 2.0f;
    check(!camera_pose_from_view(scaled, 0.9f, 5.0f, 5000.0f, back), "a scaled matrix is no camera pose");
    CameraPose bad = pose(0.0, 0.0, 0.0, 0.0f);
    bad.near_z = 0.0f;
    check(!camera_pose_valid(bad), "a near plane of 0 is no pose");
    bad = pose(0.0, 0.0, 0.0, 0.0f);
    bad.eye[1] = std::nan("");
    check(!camera_pose_valid(bad), "a NaN eye is no pose");

    SnapshotBuilder builder;
    check(builder.begin(1, 0, bad, 0u, false) == SnapshotBuilder::Begin::BadCamera, "a bad pose begins no step");
    check(builder.publish() == nullptr, "nothing begun: nothing published");
    check(builder.begin(1, 0, pose(0, 0, 0, 0), 3u, false) == SnapshotBuilder::Begin::Started, "a first step begins");
    AnimationRow row;
    row.key = animation_row_key(42u, 3u);
    row.kind = RowKind::Selector;
    row.components = 1;
    row.value[0] = 2.0f;
    check(builder.add_row(row), "a row is added");
    check(!builder.add_row(row), "the same key twice in a step is refused");
    AnimationRow nan_row = row;
    nan_row.key = animation_row_key(42u, 4u);
    nan_row.value[0] = std::nanf("");
    check(!builder.add_row(nan_row), "a NaN row is refused");
    AnimationRow wrapped = row;
    wrapped.key = animation_row_key(42u, 5u);
    wrapped.kind = RowKind::Wrapped;
    wrapped.period = 0.0f;
    check(!builder.add_row(wrapped), "a wrapped row with no period is refused");
    AnimationRow early = row;
    early.key = animation_row_key(1u, 0u);
    check(builder.add_row(early), "a second row is added");
    const auto snap = builder.publish();
    check(snap != nullptr && snap->rows().size() == 2u && snap->rows()[0].key < snap->rows()[1].key,
          "rows are kept by key");
    check(snap->find_row(row.key) != nullptr && snap->find_row(row.key)->value[0] == 2.0f, "a row is found by key");
    check(snap->find_row(animation_row_key(99u, 0u)) == nullptr, "an absent key finds nothing");
    check(snap->clock().cut_reason == CutReason::FirstStep && snap->shot_id() == 1u, "the first step begins shot 1");
    check(std::fabs(snap->clock().seconds() - 1.0 / 60.0) < 1e-15, "step 1's moment is 1/60 s");
    check(builder.begin(1, 0, pose(0, 0, 0, 0), 3u, false) == SnapshotBuilder::Begin::NotForward,
          "a step index not past the last begins nothing");
    check(!builder.add_row(row), "no step begun: no row");
}

void test_picture_time_base() {
    const auto snaps = run({{0.0f, 0.0, 0}, {1.0f, 10.0, 0}, {2.0f, 20.0, 0}});
    const WorldSnapshot& third = *snaps[2];
    const PictureRequest quarter = make_picture(third, 0.25f, 9u);
    check(std::fabs(quarter.seconds() - 2.25 / 60.0) < 1e-12, "(step - 1 + t) / 60");
    check(quarter.shot_id == third.shot_id() && quarter.picture_index == 9u, "the picture carries its shot");
    check(make_picture(third, std::nanf(""), 0u).t == 1.0f, "a NaN t shows the step itself");
    check(make_picture(third, 3.0f, 0u).t == 1.0f && make_picture(third, -1.0f, 0u).t == 0.0f, "t clamps into [0, 1]");
    // 240 Hz over three steps: every picture's time is later than the one before, and t = 1 of a step is that step's
    // moment exactly.
    double last = -1.0;
    bool rising = true;
    for (const auto& s : snaps) {
        for (int k = 1; k <= 4; ++k) {
            const double now = make_picture(*s, static_cast<float>(k) / 4.0f, 0u).seconds();
            rising = rising && now > last;
            last = now;
        }
        rising = rising && std::fabs(make_picture(*s, 1.0f, 0u).seconds() - s->clock().seconds()) < 1e-15;
    }
    check(rising, "the time base rises with every picture and meets each step's moment at t = 1");
}

// F5: four pictures a step at 240 Hz; the shot changes at step 5 (a game cut). Each consumer resets on the very first
// picture and on the first picture of step 5, never on the other three of step 5.
void test_reset_once_per_shot() {
    std::vector<Step> steps;
    for (int i = 0; i < 10; ++i) steps.push_back({0.0f, static_cast<double>(i) * 5.0, i < 4 ? 0u : 1u});
    const auto snaps = run(steps);
    check(snaps[4]->cut_reason() == CutReason::GameCut && snaps[4]->shot_id() == 2u && snaps[3]->shot_id() == 1u,
          "the epoch's change is a game cut and a new shot");
    for (TemporalConsumer consumer : {TemporalConsumer::Upscaler, TemporalConsumer::RtHistory,
                                      TemporalConsumer::MotionVectors, TemporalConsumer::Gtao}) {
        ShotContinuityTracker tracker(consumer);
        std::vector<std::uint32_t> reset_at;
        std::uint32_t index = 0;
        for (const auto& s : snaps) {
            for (int k = 1; k <= 4; ++k) {
                const PictureRequest picture = make_picture(*s, static_cast<float>(k) / 4.0f, index);
                if (tracker.observe(picture).reset) reset_at.push_back(index);
                ++index;
            }
        }
        check(reset_at.size() == 2u, "F5: two resets over ten steps with one cut (the first picture and the cut's first)");
        check(reset_at.size() == 2u && reset_at[0] == 0u && reset_at[1] == 16u,
              "F5: the resets fall on picture 0 and on the first picture of step 5 only");
        check(tracker.resets() == 2u, "F5: the tracker counts two resets");
    }
    // A picture of the shot before, walked after the new one (a list walked unseen for history), resets nothing.
    ShotContinuityTracker tracker;
    (void)tracker.observe(make_picture(*snaps[3], 1.0f, 0u));
    (void)tracker.observe(make_picture(*snaps[4], 0.25f, 1u));
    const ShotTransition back = tracker.observe(make_picture(*snaps[3], 1.0f, 2u));
    check(!back.reset && back.stale, "an older shot's picture after a newer one is stale and resets nothing");
    check(!tracker.observe(make_picture(*snaps[4], 0.5f, 3u)).reset, "the shot's next picture resets nothing");
    tracker.forget();
    check(tracker.observe(make_picture(*snaps[4], 0.75f, 4u)).reset, "after forget the next picture resets");
}

void test_exposure_keeps_across_a_camera_cut() {
    // Step 3 turns 90 degrees: a camera cut (F3). Step 6 changes the epoch: a game cut.
    const auto snaps = run({{0, 0, 0}, {0, 0, 0}, {90, 0, 0}, {90, 0, 0}, {90, 0, 0}, {90, 0, 1}, {90, 0, 1}});
    check(snaps[2]->cut_reason() == CutReason::CameraRotation, "a 90 degree turn in a step is a rotation cut");
    ShotContinuityTracker exposure(TemporalConsumer::Exposure);
    ShotContinuityTracker upscaler(TemporalConsumer::Upscaler);
    unsigned exposure_resets = 0, upscaler_resets = 0;
    std::uint32_t index = 0;
    for (const auto& s : snaps) {
        const PictureRequest picture = make_picture(*s, 1.0f, index++);
        exposure_resets += exposure.observe(picture).reset ? 1u : 0u;
        upscaler_resets += upscaler.observe(picture).reset ? 1u : 0u;
    }
    check(upscaler_resets == 3u, "the upscaler starts over at the first step, the camera cut and the game cut");
    check(exposure_resets == 2u, "exposure keeps its adaptation across the camera's cut, not the game's");
    check(temporal_reset_policy(TemporalConsumer::Exposure, CutReason::Resume), "exposure starts over on a resume");
}

// F3: the turn and roll rules, on the snapshot's poses and on the renderer's camera motion alike.
void test_camera_rotation_cut() {
    const CameraPose a = pose(0, 0, 0, 0.0f);
    check(classify_camera_step(a, pose(0, 0, 0, degrees(35.0f))).reason == CutReason::CameraRotation,
          "F3: a 35 degree turn in one step is a cut");
    check(classify_camera_step(a, pose(0, 0, 0, degrees(25.0f))).reason == CutReason::None,
          "a 25 degree turn in one step is motion");
    check(classify_camera_step(a, pose(0, 0, 0, degrees(14.1f))).reason == CutReason::None,
          "the first-person swoop's worst step (14.1 degrees) is motion");
    check(classify_camera_step(a, pose(0, 0, 0, 0.0f, degrees(32.0f))).reason == CutReason::CameraRotation,
          "F3: a 32 degree pitch in one step is a cut");
    check(classify_camera_step(a, pose(0, 0, 0, 0.0f, 0.0f, degrees(50.0f))).reason == CutReason::CameraRotation,
          "F3: a roll over 45 degrees about the view is a cut");
    check(classify_camera_step(a, pose(0, 0, 0, 0.0f, 0.0f, degrees(40.0f))).reason == CutReason::None,
          "a 40 degree roll is motion");
    // Over a planet's pole the up vector flips while the view direction barely moves (a 179 degree roll).
    const CameraStep pole = classify_camera_step(a, pose(0, 0, 0, 0.0f, 0.0f, degrees(179.0f)));
    check(pole.reason == CutReason::CameraRotation && pole.roll_degrees > 90.0f, "F3: an up vector across a pole is a cut");
    // The eye's teleport rule is unchanged beside it.
    check(classify_camera_step(a, pose(5000, 0, 0, 0.0f)).reason == CutReason::CameraMove, "a 5000 unit jump is a cut");
    check(classify_camera_step(a, pose(5000, 0, 0, 0.0f), 4000.0f).reason == CutReason::None,
          "a 5000 unit move after a 4000 unit one is a flight");

    // The renderer's own reading of two views, the path pairing.cpp takes.
    const double origin[3]{0.0, 0.0, 0.0};
    const Affine34 va = camera_pose_view(a, origin);
    const Affine34 vb = camera_pose_view(pose(0, 0, 0, degrees(115.0f)), origin);
    CameraMotion m;
    camera_motion(&va, &vb, 0.0f, CameraCutLimits{}, m);
    check(m.cut && m.turned, "F3: the renderer cuts a 115 degree turn the game did not say");
    check(std::fabs(m.look_degrees - 115.0f) < 0.05f, "the turn reads 115 degrees");
    const Affine34 vc = camera_pose_view(pose(0, 0, 0, degrees(20.0f)), origin);
    camera_motion(&va, &vc, 0.0f, CameraCutLimits{}, m);
    check(!m.cut && !m.turned, "a 20 degree turn is shown as motion");

    // Through the builder: a cut's shot, and the flight speed forgotten across it.
    const auto snaps = run({{0, 0, 0}, {10, 0, 0}, {50, 0, 0}, {60, 0, 0}});
    check(snaps[1]->shot_id() == 1u && snaps[2]->shot_id() == 2u && snaps[3]->shot_id() == 2u,
          "F3: the 40 degree step begins shot 2, the 10 degree one after it continues it");
    check(snaps[2]->camera_step().look_degrees > 39.0f && snaps[2]->camera_step().look_degrees < 41.0f,
          "the step's reading is kept with the snapshot");
}

void test_resume_and_forget() {
    SnapshotBuilder builder;
    check(builder.begin(1, 0, pose(0, 0, 0, 0), 0u, false) == SnapshotBuilder::Begin::Started, "step 1");
    (void)builder.publish();
    check(builder.begin(2, 0, pose(0, 0, 0, 0), 0u, false) == SnapshotBuilder::Begin::Started, "step 2");
    check(builder.publish()->cut_reason() == CutReason::None, "the next step continues the shot");
    check(builder.begin(9, 0, pose(0, 0, 0, 0), 0u, false) == SnapshotBuilder::Begin::Started, "step 9");
    const auto resumed = builder.publish();
    check(resumed->cut_reason() == CutReason::Resume && resumed->shot_id() == 2u, "dropped steps begin a resume shot");
    builder.forget();
    check(builder.begin(10, 0, pose(0, 0, 0, 0), 0u, false) == SnapshotBuilder::Begin::Started, "step 10");
    const auto first = builder.publish();
    check(first->cut_reason() == CutReason::FirstStep && first->shot_id() == 3u, "after forget the shot starts over");
}

void test_animation_rows_between_steps() {
    AnimationRow a, b;
    a.key = b.key = animation_row_key(5u, 1u);
    a.kind = b.kind = RowKind::Selector;
    a.components = b.components = 1;
    a.value[0] = 1.0f;
    b.value[0] = 3.0f;
    AnimationRow out;
    animation_row_at(&a, b, 0.25f, out);
    check(out.value[0] == 3.0f, "T4: a selector row shows the newer step's value, never 1.5");
    a.kind = b.kind = RowKind::Wrapped;
    a.period = b.period = 360.0f;
    a.value[0] = 350.0f;
    b.value[0] = 10.0f;
    animation_row_at(&a, b, 0.5f, out);
    check(std::fabs(out.value[0] - 360.0f) < 1e-3f, "T2: an angle wrapped into 0..360 moves the short way");
    AnimationRow other = a;
    other.kind = RowKind::Continuous;
    animation_row_at(&other, b, 0.5f, out);
    check(out.value[0] == 10.0f, "a row whose kind changed shows the newer step's");
    animation_row_at(nullptr, b, 0.5f, out);
    check(out.value[0] == 10.0f, "a row with no step before shows its own");
}

// One to three steps the renderer never saw are no cut: the camera is judged over the steps that passed. More than that, or
// a list with no scene between, begins a new shot, and a real jump is still a cut whatever was missed.
void test_missed_steps_keep_the_shot() {
    for (std::uint64_t apart = 1u; apart <= 6u; ++apart) {
        SnapshotBuilder builder;
        double x = 0.0;
        for (std::uint64_t step = 1u; step <= 3u; ++step, x += 40.0) {
            check(builder.begin(step, 1u, pose(x, 0.0, 0.0, 0.0f), 7u, false) == SnapshotBuilder::Begin::Started, "a step begins");
            (void)builder.publish();
        }
        x += 40.0 * static_cast<double>(apart - 1u);
        check(builder.begin(3u + apart, 1u, pose(x, 0.0, 0.0, 0.0f), 7u, false) == SnapshotBuilder::Begin::Started, "a later step begins");
        const auto made = builder.publish();
        const bool kept = apart <= kMostStepsApart;
        check(made->clock().cut_reason == (kept ? CutReason::None : CutReason::Resume),
              kept ? "a few missed steps are no cut" : "a longer gap is a resume");
        check(made->shot_id() == (kept ? 1u : 2u), "and only the longer gap begins a shot");
    }
    SnapshotBuilder builder;
    (void)builder.begin(1u, 1u, pose(0.0, 0.0, 0.0, 0.0f), 7u, false);
    (void)builder.publish();
    builder.break_shot();
    (void)builder.begin(3u, 1u, pose(0.0, 0.0, 0.0, 0.0f), 7u, false);
    check(builder.publish()->clock().cut_reason == CutReason::Resume, "a list with no scene between: a resume");
    (void)builder.begin(5u, 1u, pose(500000.0, 0.0, 0.0, 0.0f), 7u, false);
    check(builder.publish()->clock().cut_reason != CutReason::None, "a jump over a missed step is still a cut");
}

}  // namespace

int main() {
    test_snapshot_is_immutable_and_world_space();
    test_picture_time_base();
    test_reset_once_per_shot();
    test_exposure_keeps_across_a_camera_cut();
    test_camera_rotation_cut();
    test_resume_and_forget();
    test_missed_steps_keep_the_shot();
    test_animation_rows_between_steps();
    if (failures != 0) {
        std::printf("frame snapshot: %d failed\n", failures);
        return 1;
    }
    std::printf("frame snapshot: all passed\n");
    return 0;
}
