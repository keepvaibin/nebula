#pragma once

// The compose pass's inputs (compose_rows.hlsl, which holds the math; render/core/compose_plan.cpp packs them), the same
// on every backend. The pass reads and writes one buffer of 16-byte rows, the rows ring from its base (the rows the draws
// read): the list's inputs lie in it at Constants::inputs_at (the ring's kept region, written once a list): the jobs,
// kJobRows each (one a draw matrix's rows); the joint records, kRecordRows each (a block's joint at the step, and where
// its joint at t comes from); the mixes, one row each (an envelope's joints); the motions, kMotionRows each, or three rows
// for a still eye motion's last rows; the inverse binds, three rows a joint, once a model. The walk's cameras at t lie at
// Constants::cameras_at, three rows each, then their inverses where a world job reads them. A camera row named in an
// input is from cameras_at, any other from inputs_at; a job's out row is from Constants::rows_at.

#include "galaxy/render/affine.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace galaxy::render::compose {

inline constexpr std::uint32_t kGroupThreads = 64u;  // ComposeCS's numthreads
inline constexpr std::uint32_t kJobRows = 3u;
inline constexpr std::uint32_t kRecordRows = 4u;
inline constexpr std::uint32_t kMotionRows = 15u;
inline constexpr std::uint32_t kNone = 0xFFFFFFFFu;
inline constexpr std::uint32_t kJobScaleFree = 1u;   // no scale (no joint of an envelope has): normals are the place's
inline constexpr std::uint32_t kJobBillboard = 2u;   // the joint faces the camera (compose.cpp billboard)
inline constexpr std::uint32_t kJobBillboardY = 4u;  // the joint turns about its Y axis to the camera (billboard_y)
inline constexpr std::uint32_t kJobBaseMoving = 8u;  // base_row's three rows are followed by the motion from the step
                                                     // before's base to them (kMotionRows, pack_motion)
inline constexpr std::uint32_t kJobAtCamera = 16u;   // base_row's column 3 is a centre: the place less it, turned by the
                                                     // camera alone (NEBULA_BLOCK_AT_CAMERA)
inline constexpr std::uint32_t kJobPlaceOnly = 32u;  // writes its place rows alone: another job writes its normal rows
inline constexpr std::uint32_t kJobNormalOnly = 64u; // writes its normal rows alone (a block's normals from another's)
inline constexpr std::uint32_t kJobLight = 128u;     // out_row is a world light's four rows (NebulaFrameLight), which the
                                                     // walk wrote: its place and direction taken into camera_row's view
// The ring's writes after a composing walk start past this boundary (draw_walker.cpp): no page holds both the pass's
// rows and a later write.
inline constexpr std::size_t kPageBytes = 4096u;

struct Constants {
    std::uint32_t job_count = 0u;
    std::uint32_t inputs_at = 0u;  // the inputs' first row from the ring's base (the jobs first)
    std::uint32_t rows_at = 0u;    // the walk's first row from the ring's base
    std::uint32_t moving = 0u;     // 1: a job's motion stands for its joint (the picture is between two steps)
    float t = 1.0f;                // the picture's time between the steps
    std::uint32_t cameras_at = 0u; // the walk's cameras' first row from the ring's base
    std::uint32_t unused[2]{};
};
static_assert(sizeof(Constants) == 32u, "compose_rows.hlsl's cbuffer");

// A draw matrix's job: its place row in the walk's rows; its joint record's row, or with mixes its first mix's; the
// camera's row (kNone: none); its flags; a calc-mode-2 block's base (kNone: none; with kJobBaseMoving the motion from the
// step before's base follows, taken at t as a joint's is: turned on the sphere, stretched and moved on a line, A1.4), the
// camera times it before the joints as compose.cpp does; its normal scale.
struct Job {
    std::uint32_t out_row = 0u;
    std::uint32_t source_row = 0u;
    std::uint32_t camera_row = kNone;
    std::uint32_t mix_count = 0u;  // 0: one joint, rigid
    std::uint32_t flags = 0u;
    std::uint32_t base_row = kNone;
    std::uint32_t unused[2]{};
    float normal_scale[4]{};
};
static_assert(sizeof(Job) == kJobRows * 16u, "a job is three rows");

// A joint record's first row (the joint at the step follows, three rows). Between two steps the joint is its motion at
// t (motion_row; kNone: the joint at the step), or with `still` the three rows at motion_row; then, for an eye motion
// taken apart in the world (EyeMotion::split), the camera at t (eye_camera_row) times it.
struct Record {
    std::uint32_t motion_row = kNone;
    std::uint32_t eye_camera_row = kNone;
    std::uint32_t still = 0u;
    std::uint32_t unused = 0u;
};
static_assert(sizeof(Record) == 16u, "a record's head is one row");

// One joint of an envelope: its record, its inverse bind's rows and its weight.
struct Mix {
    std::uint32_t record_row = 0u;
    std::uint32_t inverse_row = 0u;
    float weight = 0.0f;
    std::uint32_t unused = 0u;
};
static_assert(sizeof(Mix) == 16u, "a mix is one row");

// A motion as ComposeCS reads it: a, b, the two rotations, the two stretches (nine values over three rows each), then
// the slerp's angle, its sine's inverse and whether the pair is rigid.
inline void pack_motion(const AffineMotion& m, float (*out)[4]) noexcept {
    std::memset(out, 0, kMotionRows * 16u);
    std::memcpy(out[0], m.a.data(), 48u);
    std::memcpy(out[3], m.b.data(), 48u);
    std::memcpy(out[6], m.qa, 16u);
    std::memcpy(out[7], m.qb, 16u);
    std::memcpy(out[8], m.stretch_a, 36u);
    std::memcpy(out[11], m.stretch_b, 36u);
    out[14][0] = m.theta;
    out[14][1] = m.inv_sin_theta;
    out[14][2] = m.rigid ? 1.0f : 0.0f;
}

}  // namespace galaxy::render::compose
