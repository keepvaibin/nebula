// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The core frame model's contract: World Snapshot, Picture Request and the shot (frame_snapshot.h).
#include "galaxy/render/frame_snapshot.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace galaxy::render {
namespace {

constexpr float kPi = 3.14159265358979f;

// The eye-to-world rotation matrix of a unit quaternion, into an Affine34's 3x3 (translation untouched).
void rotation_matrix(const float q[4], Affine34& m) noexcept {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    m[0] = 1.0f - 2.0f * (y * y + z * z);
    m[1] = 2.0f * (x * y - z * w);
    m[2] = 2.0f * (x * z + y * w);
    m[4] = 2.0f * (x * y + z * w);
    m[5] = 1.0f - 2.0f * (x * x + z * z);
    m[6] = 2.0f * (y * z - x * w);
    m[8] = 2.0f * (x * z - y * w);
    m[9] = 2.0f * (y * z + x * w);
    m[10] = 1.0f - 2.0f * (x * x + y * y);
}

bool finite_row(const AnimationRow& row) noexcept {
    for (std::uint8_t i = 0; i < row.components; ++i) {
        if (!std::isfinite(row.value[i])) return false;
    }
    return std::isfinite(row.period);
}

}  // namespace

const char* cut_reason_name(CutReason reason) noexcept {
    switch (reason) {
    case CutReason::None:
        return "none";
    case CutReason::FirstStep:
        return "first-step";
    case CutReason::GameCut:
        return "game-cut";
    case CutReason::CameraMove:
        return "camera-move";
    case CutReason::CameraRotation:
        return "camera-rotation";
    case CutReason::Resume:
        return "resume";
    }
    return "unknown";
}

bool camera_pose_valid(const CameraPose& pose) noexcept {
    for (double v : pose.eye) {
        if (!std::isfinite(v)) return false;
    }
    float n = 0.0f;
    for (float v : pose.rotation) {
        if (!std::isfinite(v)) return false;
        n += v * v;
    }
    return std::fabs(n - 1.0f) <= 2e-3f && std::isfinite(pose.fov_y) && pose.fov_y > 0.0f && pose.fov_y < kPi &&
           std::isfinite(pose.near_z) && std::isfinite(pose.far_z) && pose.near_z > 0.0f && pose.far_z > pose.near_z;
}

bool camera_pose_from_view(const Affine34& view, float fov_y, float near_z, float far_z, CameraPose& pose) noexcept {
    Affine34 to_world{};
    if (!affine_inverse(view, to_world)) return false;
    CameraPose made;
    if (!affine_rotation_quaternion(to_world, made.rotation)) return false;
    for (unsigned i = 0; i < 3u; ++i) made.eye[i] = static_cast<double>(to_world[i * 4u + 3u]);
    made.fov_y = fov_y;
    made.near_z = near_z;
    made.far_z = far_z;
    if (!camera_pose_valid(made)) return false;
    pose = made;
    return true;
}

Affine34 camera_pose_view(const CameraPose& pose, const double origin[3]) noexcept {
    // The world-to-eye rotation is the transpose of eye-to-world; the translation is -R^T (eye - origin).
    Affine34 to_world{};
    float q[4];
    float n = 0.0f;
    for (unsigned i = 0; i < 4u; ++i) n += pose.rotation[i] * pose.rotation[i];
    n = n > 0.0f ? 1.0f / std::sqrt(n) : 0.0f;
    for (unsigned i = 0; i < 4u; ++i) q[i] = pose.rotation[i] * n;
    rotation_matrix(q, to_world);
    const float e[3]{static_cast<float>(pose.eye[0] - origin[0]), static_cast<float>(pose.eye[1] - origin[1]),
                     static_cast<float>(pose.eye[2] - origin[2])};
    Affine34 view{};
    for (unsigned r = 0; r < 3u; ++r) {
        for (unsigned c = 0; c < 3u; ++c) view[r * 4u + c] = to_world[c * 4u + r];
        view[r * 4u + 3u] = -(view[r * 4u + 0u] * e[0] + view[r * 4u + 1u] * e[1] + view[r * 4u + 2u] * e[2]);
    }
    return view;
}

CameraStep classify_camera_step(const CameraPose& before, const CameraPose& after, float previous_move,
                                const CameraCutLimits& limits) noexcept {
    CameraStep step;
    double moved = 0.0;
    for (unsigned i = 0; i < 3u; ++i) {
        const double d = after.eye[i] - before.eye[i];
        moved += d * d;
    }
    step.moved = static_cast<float>(std::sqrt(moved));
    // The turn and roll on the poses' rotations, the same reading the renderer's camera_motion makes of two views
    // (frame_interpolation.cpp look_and_roll), here on eye-to-world matrices rebuilt at a shared origin.
    const double origin[3]{0.0, 0.0, 0.0};
    const Affine34 view_a = camera_pose_view(before, origin);
    const Affine34 view_b = camera_pose_view(after, origin);
    CameraMotion motion;
    CameraCutLimits turn_only = limits;
    turn_only.max_move_units = std::numeric_limits<float>::infinity();
    camera_motion(&view_a, &view_b, 0.0f, turn_only, motion);
    step.look_degrees = motion.look_degrees;
    step.roll_degrees = motion.roll_degrees;
    const bool teleport = step.moved > limits.max_move_units && step.moved > limits.relative * previous_move + limits.slack;
    if (motion.turned) {
        step.reason = CutReason::CameraRotation;
    } else if (teleport) {
        step.reason = CutReason::CameraMove;
    }
    return step;
}

void animation_row_at(const AnimationRow* a, const AnimationRow& b, float t, AnimationRow& out) noexcept {
    out = b;
    if (a == nullptr || a->key != b.key || a->owner != b.owner || a->kind != b.kind || a->components != b.components ||
        a->period != b.period) {
        return;
    }
    const std::uint32_t count = std::min<std::uint32_t>(b.components, 4u);
    row_at(b.kind, a->value, b.value, count, t, b.period, out.value);
}

const AnimationRow* WorldSnapshot::find_row(std::uint64_t key) const noexcept {
    const auto at = std::lower_bound(rows_.begin(), rows_.end(), key,
                                     [](const AnimationRow& row, std::uint64_t k) { return row.key < k; });
    return at != rows_.end() && at->key == key ? &*at : nullptr;
}

SnapshotBuilder::Begin SnapshotBuilder::begin(std::uint64_t step_index, std::uint64_t game_epoch,
                                              const CameraPose& camera, std::uint32_t scene_id, bool paused) noexcept {
    if (!camera_pose_valid(camera)) return Begin::BadCamera;
    if (has_last_ && step_index <= last_step_) return Begin::NotForward;
    if (step_index == 0u) return Begin::NotForward;
    auto made = std::shared_ptr<WorldSnapshot>(new WorldSnapshot());
    made->clock_.step_index = step_index;
    made->clock_.scene_id = scene_id;
    made->clock_.paused = paused;
    made->camera_ = camera;
    CutReason reason = CutReason::None;
    if (!has_last_) {
        reason = CutReason::FirstStep;
    } else if (game_epoch != last_epoch_) {
        reason = CutReason::GameCut;
    } else if (broken_ || step_index - last_step_ > kMostStepsApart) {
        reason = CutReason::Resume;
    }
    steps_ = has_last_ ? static_cast<std::uint32_t>(std::min<std::uint64_t>(step_index - last_step_, kMostStepsApart)) : 1u;
    if (has_last_) {
        made->camera_step_ = classify_camera_step(last_camera_, camera, last_move_ * static_cast<float>(steps_),
                                                  camera_limits_over(limits_, steps_));
        if (reason == CutReason::None) reason = made->camera_step_.reason;
    }
    made->clock_.cut_reason = reason;
    made->clock_.shot_id = reason == CutReason::None ? shot_id_ : shot_id_ + 1u;
    building_ = std::move(made);
    last_epoch_ = game_epoch;
    return Begin::Started;
}

bool SnapshotBuilder::add_row(const AnimationRow& row) {
    if (building_ == nullptr || row.components == 0u || row.components > 4u || !finite_row(row)) return false;
    if (row.kind == RowKind::Wrapped && !(row.period > 0.0f)) return false;
    std::vector<AnimationRow>& rows = building_->rows_;
    const auto at = std::lower_bound(rows.begin(), rows.end(), row.key,
                                     [](const AnimationRow& r, std::uint64_t k) { return r.key < k; });
    if (at != rows.end() && at->key == row.key) return false;
    AnimationRow stored = row;
    for (std::uint8_t i = row.components; i < 4u; ++i) stored.value[i] = 0.0f;
    if (row.kind != RowKind::Wrapped) stored.period = 0.0f;
    rows.insert(at, stored);
    return true;
}

std::shared_ptr<const WorldSnapshot> SnapshotBuilder::publish() {
    if (building_ == nullptr) return nullptr;
    std::shared_ptr<WorldSnapshot> made = std::move(building_);
    building_.reset();
    // The movement that seeds the next step's teleport test: none across a cut (a cut's jump is no flight speed).
    last_move_ = made->clock_.cut_reason == CutReason::None ? made->camera_step_.moved / static_cast<float>(steps_) : 0.0f;
    broken_ = false;
    last_camera_ = made->camera_;
    last_step_ = made->clock_.step_index;
    shot_id_ = made->clock_.shot_id;
    has_last_ = true;
    return made;
}

void SnapshotBuilder::forget() noexcept {
    building_.reset();
    has_last_ = false;
    broken_ = false;
    last_move_ = 0.0f;
}

PictureRequest make_picture(const WorldSnapshot& step, float t, std::uint32_t picture_index) noexcept {
    PictureRequest picture;
    picture.step_index = step.step_index();
    picture.t = std::isnan(t) ? 1.0f : std::clamp(t, 0.0f, 1.0f);
    picture.shot_id = step.shot_id();
    picture.cut_reason = step.cut_reason();
    picture.picture_index = picture_index;
    return picture;
}

bool temporal_reset_policy(TemporalConsumer consumer, CutReason reason) noexcept {
    if (consumer != TemporalConsumer::Exposure) return true;
    return reason == CutReason::FirstStep || reason == CutReason::Resume || reason == CutReason::GameCut;
}

ShotTransition ShotContinuityTracker::observe(const PictureRequest& picture) noexcept {
    ShotTransition transition;
    if (!seen_) {
        seen_ = true;
        shot_ = picture.shot_id;
        transition.reset = true;
        transition.reason = picture.cut_reason == CutReason::None ? CutReason::FirstStep : picture.cut_reason;
        ++resets_;
        return transition;
    }
    if (picture.shot_id < shot_) {
        transition.stale = true;
        return transition;
    }
    if (picture.shot_id == shot_) return transition;
    shot_ = picture.shot_id;
    const CutReason reason = picture.cut_reason == CutReason::None ? CutReason::CameraMove : picture.cut_reason;
    transition.reason = reason;
    transition.reset = temporal_reset_policy(consumer_, reason);
    resets_ += transition.reset ? 1u : 0u;
    return transition;
}

}  // namespace galaxy::render
