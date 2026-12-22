// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The core frame model's contract (audit 01 sections 1.6 and 5.2, Contract 1): one immutable World Snapshot per 60 Hz
// game step, one Picture Request per picture the display shows, and one continuity signal, the shot id, that every
// temporal consumer resets on once per shot.
//
// - A WorldSnapshot holds what the step made, in the world's (or the stage's) space only: the step's index, its shot and
//   the reason the shot began, the camera's pose (eye, rotation, vertical field of view, near and far) and the typed
//   animation rows of actors, drawers and materials. Nothing in it depends on a view or a viewport: no view or projection
//   matrix, no aspect, no pixel size, no eye-space value. Each picture resolves those for its own view. It is built by a
//   SnapshotBuilder and never changes once published (the builder hands out a shared pointer to const).
// - A PictureRequest names one picture: the step it reaches (`step_index`: its t = 1 is that step's snapshot, its t = 0
//   the step before's), its t in [0, 1], its shot and cut reason, and its index among the pictures shown. Its time is the
//   one time base of every animated value, (step_index - 1 + t) / 60 seconds: no consumer keeps a wall clock or counts
//   pictures.
// - The shot id changes only at a cut: the game's own (its camera epoch), or one the camera's motion shows and the game
//   did not say (F3: the view turned more than 30 degrees, or rolled more than 45 or across a pole, in one step; or the
//   eye teleported), or a resume after steps were dropped. A ShotContinuityTracker gives each temporal consumer (the
//   upscaler or DLSS-RR, the tracer's histories, motion vectors, exposure, GTAO, depth of field, motion blur) its reset
//   on the first picture of a new shot only: at 240 Hz the four pictures of a cut's step share its shot, and only the
//   first resets (F5; draw_walker reset on all four).
//
// No renderer, Windows or GPU includes (unit-tested offline, frame_snapshot_tests.cpp).

#include "galaxy/render/frame_interpolation.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace galaxy::render {

// The game's fixed step rate (nebula_game_api.h NEBULA_STEPS_PER_SECOND).
inline constexpr double kSnapshotStepsPerSecond = 60.0;

// Why a shot began. A consumer may soften its reset by the reason (temporal_reset_policy).
enum class CutReason : std::uint8_t {
    None = 0,        // no cut: the step continues its shot
    FirstStep,       // no step before it: the first snapshot of a run, after a lost device or a forgotten history
    GameCut,         // the game said a cut (its camera epoch changed: a forced change, a camera animation's cut, a scene)
    CameraMove,      // the eye teleported further than one step of camera motion goes (CameraCutLimits)
    CameraRotation,  // F3: the view turned more than 30 degrees, or rolled more than 45 or across a pole, in one step
    Resume,          // steps were dropped between this one and the last (a stall, a sleep, a focus loss held the game)
};
[[nodiscard]] const char* cut_reason_name(CutReason reason) noexcept;

// The scene camera's pose in the world: no view matrix, no aspect. `rotation` turns the eye's axes into the world's
// (eye-to-world; the eye looks down its -z, its up is +y), a unit quaternion (x, y, z, w).
struct CameraPose {
    double eye[3]{};
    float rotation[4]{0.0f, 0.0f, 0.0f, 1.0f};
    float fov_y = 0.0f;  // vertical field of view, radians, in (0, pi)
    float near_z = 0.0f;
    float far_z = 0.0f;
};
// A pose with a finite eye, a unit rotation (within 1e-3), a field of view in (0, pi) and 0 < near < far.
[[nodiscard]] bool camera_pose_valid(const CameraPose& pose) noexcept;
// The pose of a world-to-eye matrix (a rigid view: rotation and translation, no scale); false when `view` is not one or
// the lens values are not valid.
[[nodiscard]] bool camera_pose_from_view(const Affine34& view, float fov_y, float near_z, float far_z,
                                         CameraPose& pose) noexcept;
// The world-to-eye matrix of a pose, for a view to resolve at its own picture (the eye relative to `origin`, so a far
// eye keeps float precision: the camera-relative frame).
[[nodiscard]] Affine34 camera_pose_view(const CameraPose& pose, const double origin[3]) noexcept;

// How one step of the camera reads (F3, and the eye teleport): None for one step of motion.
struct CameraStep {
    CutReason reason = CutReason::None;
    float moved = 0.0f;         // the eye's distance
    float look_degrees = 0.0f;  // the view direction's turn
    float roll_degrees = 0.0f;  // the up vector's twist about the newer view direction (180 across a pole)
};
// `previous_move`: the step before's eye movement (0 unknown). The thresholds are CameraCutLimits' (one definition of a
// cut for the snapshot and the renderer's camera motion).
[[nodiscard]] CameraStep classify_camera_step(const CameraPose& before, const CameraPose& after,
                                              float previous_move = 0.0f, const CameraCutLimits& limits = {}) noexcept;

// Who owns an animation row. Each is a stage-space value: a material's colour or scroll, a drawer's angle or part, an
// actor's pattern frame.
enum class RowOwner : std::uint8_t { Actor, Drawer, Material };

// One typed animated value of a step (T1-T5), up to four components, keyed by a stable id: the owner's id in the high
// bits and the row's in the low (animation_row_key). Its kind says how it moves between two steps (RowKind).
struct AnimationRow {
    std::uint64_t key = 0;
    RowOwner owner = RowOwner::Material;
    RowKind kind = RowKind::Continuous;
    std::uint8_t components = 4;  // 1..4
    float period = 0.0f;          // RowKind::Wrapped's period (1, 360, 2 pi); 0 otherwise
    float value[4]{};
};
[[nodiscard]] constexpr std::uint64_t animation_row_key(std::uint64_t owner_id, std::uint32_t row) noexcept {
    return (owner_id << 16u) | (row & 0xFFFFu);
}
// A row at t between its value in the older step `a` and the newer `b` (the same key, owner, kind and components; a row
// with no `a`, or one whose description changed, is b's).
void animation_row_at(const AnimationRow* a, const AnimationRow& b, float t, AnimationRow& out) noexcept;

// What a step's snapshot says about time and continuity.
struct SnapshotClock {
    std::uint64_t step_index = 0;  // 1 for the first step of a run; one more each step
    std::uint64_t shot_id = 0;     // 1 for the first shot; one more at each cut
    CutReason cut_reason = CutReason::FirstStep;  // why this step's shot began (None: the step continues its shot)
    std::uint32_t scene_id = 0;
    bool paused = false;
    // The step's moment in the animation time base, seconds: step_index / 60. Unwrapped (a double: exact for 2^53
    // steps), the same value a PictureRequest at t = 1 of this step gives.
    [[nodiscard]] double seconds() const noexcept {
        return static_cast<double>(step_index) / kSnapshotStepsPerSecond;
    }
};

class SnapshotBuilder;

// One step's snapshot. Immutable: only a SnapshotBuilder makes one, and it is handed out as a pointer to const.
class WorldSnapshot {
public:
    [[nodiscard]] const SnapshotClock& clock() const noexcept { return clock_; }
    [[nodiscard]] std::uint64_t step_index() const noexcept { return clock_.step_index; }
    [[nodiscard]] std::uint64_t shot_id() const noexcept { return clock_.shot_id; }
    [[nodiscard]] CutReason cut_reason() const noexcept { return clock_.cut_reason; }
    [[nodiscard]] const CameraPose& camera() const noexcept { return camera_; }
    // The camera's step from the snapshot before (F3's reading of it).
    [[nodiscard]] const CameraStep& camera_step() const noexcept { return camera_step_; }
    // The rows, by key, ascending.
    [[nodiscard]] std::span<const AnimationRow> rows() const noexcept { return rows_; }
    [[nodiscard]] const AnimationRow* find_row(std::uint64_t key) const noexcept;

private:
    friend class SnapshotBuilder;
    WorldSnapshot() = default;
    SnapshotClock clock_{};
    CameraPose camera_{};
    CameraStep camera_step_{};
    std::vector<AnimationRow> rows_;
};

// Builds one snapshot a step and keeps what continuity needs from the one before (its camera, its eye movement, its
// step and shot). Its calls run on the game thread that ends the step; the snapshots it publishes are read from any
// thread.
class SnapshotBuilder {
public:
    explicit SnapshotBuilder(const CameraCutLimits& limits = {}) noexcept : limits_(limits) {}

    // What a step's begin said.
    enum class Begin : std::uint8_t {
        Started,       // the step began
        BadCamera,     // the pose is not valid (camera_pose_valid): nothing began
        NotForward,    // the step index is not past the last published one: nothing began
    };
    // A step begins. `game_epoch`: the game's camera epoch (a change is a GameCut); `camera`: the scene camera's pose.
    // A step index more than kMostStepsApart past the last published, or the first after break_shot, is a Resume cut;
    // fewer missed steps go on with the shot, the camera read over as many steps' motion (camera_limits_over). The first
    // step of a builder (or after forget) is FirstStep.
    Begin begin(std::uint64_t step_index, std::uint64_t game_epoch, const CameraPose& camera, std::uint32_t scene_id,
                bool paused) noexcept;
    // A row of the step begun. False (nothing added) with no step begun, a key already added this step, a component count
    // outside 1..4, a value that is not finite, or a Wrapped row with no period above 0.
    bool add_row(const AnimationRow& row);
    // The step's snapshot; the builder then waits for the next begin. Null with no step begun.
    [[nodiscard]] std::shared_ptr<const WorldSnapshot> publish();
    // Something that is no step of the shot was shown (a list with no 3D scene): the next step is a Resume.
    void break_shot() noexcept { broken_ = true; }
    // The history is forgotten (a lost device, a new scene graph): the next step begins a shot of FirstStep.
    void forget() noexcept;

    [[nodiscard]] std::uint64_t last_step() const noexcept { return last_step_; }
    [[nodiscard]] std::uint64_t last_shot() const noexcept { return shot_id_; }

private:
    CameraCutLimits limits_;
    std::shared_ptr<WorldSnapshot> building_;
    bool has_last_ = false;
    bool broken_ = false;  // break_shot since the last step published
    std::uint64_t last_step_ = 0;
    std::uint64_t last_epoch_ = 0;
    CameraPose last_camera_{};
    float last_move_ = 0.0f;  // of one step
    std::uint32_t steps_ = 1u;  // the step begun lies this many past the last
    std::uint64_t shot_id_ = 0;
};

// One picture the display shows.
struct PictureRequest {
    std::uint64_t step_index = 0;  // the step whose snapshot is t = 1
    float t = 1.0f;                // in [0, 1]
    std::uint64_t shot_id = 0;
    CutReason cut_reason = CutReason::None;  // the step's: why its shot began at it (None: the step continues its shot)
    std::uint32_t picture_index = 0;         // counts every picture shown, in order (an id: never a clock)
    // The one time base: (step_index - 1 + t) / 60 seconds.
    [[nodiscard]] double seconds() const noexcept {
        return (static_cast<double>(step_index) - 1.0 + static_cast<double>(t)) / kSnapshotStepsPerSecond;
    }
};
// The picture at `t` toward `step`'s snapshot. A t that is not a number shows the step itself (1); one outside [0, 1] is
// clamped into it.
[[nodiscard]] PictureRequest make_picture(const WorldSnapshot& step, float t, std::uint32_t picture_index) noexcept;

// The consumers of temporal history that read the shot.
enum class TemporalConsumer : std::uint8_t {
    Upscaler,       // DLSS, FSR, XeSS, DLSS-RR: their accumulated history
    RtHistory,      // the tracer's ReSTIR reservoirs, world cache and denoiser histories
    MotionVectors,  // the picture before's positions (no motion across a cut)
    Exposure,       // the eye's adaptation
    Gtao,           // temporal ambient occlusion
    DepthOfField,
    MotionBlur,
};
// Whether a consumer starts over at a shot of `reason`. Every consumer does at every cut, except exposure, which keeps
// its adaptation across a camera's cut (the light did not change) and starts over only where nothing before it is the
// same world: the first step, a resume after dropped steps, or a game cut (a scene change is one). A new shot whose
// reason the consumer did not see (None: it missed the shot's first step) is taken as a camera's cut.
[[nodiscard]] bool temporal_reset_policy(TemporalConsumer consumer, CutReason reason) noexcept;

// What one picture means to a temporal consumer.
struct ShotTransition {
    bool reset = false;   // the consumer's history starts over at this picture
    bool stale = false;   // the picture is of a shot older than one already seen (a list walked unseen for history,
                          // after a newer shot): it resets nothing and should add nothing to the history
    CutReason reason = CutReason::None;  // the shot's reason where reset
};

// F5: one consumer's view of the pictures it is given, in order. reset is true on the first picture of a shot newer than
// the newest it has seen, and on the first picture it is given at all; never again within the shot, however many pictures
// a step has (four at 240 Hz, all sharing the step's shot).
class ShotContinuityTracker {
public:
    explicit ShotContinuityTracker(TemporalConsumer consumer = TemporalConsumer::Upscaler) noexcept
        : consumer_(consumer) {}
    ShotTransition observe(const PictureRequest& picture) noexcept;
    // The consumer lost its history on its own (a resize, a recreated device): the next picture resets.
    void forget() noexcept { seen_ = false; }
    [[nodiscard]] std::uint64_t shot() const noexcept { return shot_; }
    [[nodiscard]] std::uint64_t resets() const noexcept { return resets_; }

private:
    TemporalConsumer consumer_;
    bool seen_ = false;
    std::uint64_t shot_ = 0;
    std::uint64_t resets_ = 0;
};

}  // namespace galaxy::render
