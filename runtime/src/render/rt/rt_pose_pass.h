// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The pose pass (audit 02 2.4, 11.7): every skinned mesh the frame draws placed once, on the GPU (rt_pose.hlsl), from the
// cook's four joints and weights a vertex (SKN4) and the frame's joint palette, into a posed vertex buffer its structure is
// refitted from. Its parts on the CPU:
//  - pose_palette and pose_bind_table: the palette (each joint's tracer world from its bind space) and each draw
//    matrix's way into the bind space, 12 floats an entry.
//  - pose_hash: what a draw's pose is, by its palette's bits and the transform into the tracer's world.
//  - PoseSchedule: where each draw's posed vertices lie, double-buffered (this frame's and the last's, for motion
//    vectors), and whether it is posed at all: a draw whose hash matches its last posed one is skipped (no dispatch, no
//    refit; Geometry::hold keeps its structure).
//  - ParticleQuads: every particle of the frame as a body its square turns in, in a buffer whose room doubles as they
//    grow in number, the unused ones a point each (Geometry::move_remade).
// The rebuild of moving structures every Geometry::kRefitsToRebuild refits, staggered by key and at most
// Geometry::kMostRebuildsPerFrame a frame, is the geometry's (rt_geometry.h).

#include "galaxy/render/affine.h"
#include "galaxy/render/rt/rt_backend.h"
#include "render/rt/rt_geometry.h"

#include <nebula_model.h>

#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace galaxy::render::rt {

// A posed vertex (rt_pose.hlsl): its position (3 floats), its normal octahedral (2 snorm16) and its tangent octahedral
// (2 snorm16, the low bit of the second its sign: set for -1).
inline constexpr std::uint32_t kPosedVertexBytes = 20u;
inline constexpr std::uint32_t kPoseEntryFloats = 12u;  // a palette or draw-table entry: row-major 3x4
inline constexpr std::uint32_t kPoseWeightBytes = NEBULA_MODEL_SKN4_ITEM;
// The pass's flags (rt_pose.hlsl PoseConstants g_count.w).
inline constexpr std::uint32_t kPoseHasTangents = 1u, kPoseHasBentNormals = 2u, kPoseOneMatrix = 4u;

// b0 of the pass, field for field as rt_pose.hlsl declares it.
struct PoseConstants {
    std::uint32_t at[4];      // bytes: the first position (t1), the first matrix (t2), the first attribute (t3), the output (u9)
    std::uint32_t count[4];   // vertices, palette joints, draw-table entries, flags
    std::uint32_t tables_at[4];  // bytes: the palette and the draw table in t4; the tangents and bent normals in t30
};
static_assert(sizeof(PoseConstants) == 48u);

// The palette of one draw into `out`, 12 floats a joint: joint j's to_tracer * world_from_joint[j] * joint_from_bind[j]
// (`joints` 12 floats a joint as the frame list gives them, NebulaFrameBlock::joints; `inverse_binds` the model's, as
// rt_pose_streams.h keeps them). False, `out` empty, when the counts do not match.
bool pose_palette(std::span<const float> joints, std::span<const float> inverse_binds, const Affine34& to_tracer, std::vector<float>& out);
// Each draw matrix's bind_from_draw into `out`, 12 floats an entry: a joint's draw matrix the inverse of the joint's
// inverse bind (its vertices lie in the joint's own space), an envelope's the identity (its vertices lie in bind space).
// False, `out` empty, for a draw matrix naming a joint past the table or an inverse bind that has no inverse.
bool pose_bind_table(std::span<const NebulaModelDrawMatrix> draws, std::span<const float> inverse_binds, std::vector<float>& out);
// FNV-1a 64 over the palette's bits; never 0.
[[nodiscard]] std::uint64_t pose_hash(std::span<const float> palette) noexcept;

// How far a palette may move from the one a draw was last given its identity for and keep it (PoseHold): each linear
// entry by kPoseHoldLinear, each place by kPoseHoldPlace and kPoseHoldPlaceShare of its size. The products' rounding
// under a moving camera stays well inside (a few ulps of the places); a vertex 100 units from its joint is then held
// within 0.002 units of exact near the origin and 0.05 at 40000 out (Mario stands 160).
inline constexpr float kPoseHoldLinear = 1e-5f, kPoseHoldPlace = 2e-3f, kPoseHoldPlaceShare = 1e-6f;

// RB-15: each draw's pose identity for PoseSchedule, held while its palette is within float rounding of the one it was
// last given for. The palette is to_tracer * eye_from_joint * joint_from_bind: with the camera moving both outer factors
// change and the product's low bits with them (238 of 239 frames gave a standing actor a new pose_hash, every one posed
// and refitted), though its joints in the tracer's world never moved. A palette beyond the bounds takes the pose_hash of
// its bits and becomes the one compared, so a pose is never held further than the bounds from the last posed one.
class PoseHold {
public:
    [[nodiscard]] std::uint64_t identity(std::uint64_t key, std::span<const float> palette, std::uint64_t frame);
    // Draws not named in the last `frames` frames are forgotten.
    void forget_unseen(std::uint64_t frame, std::uint64_t frames);
    void clear() noexcept { held_.clear(); }
    [[nodiscard]] std::size_t size() const noexcept { return held_.size(); }

private:
    struct Held {
        std::vector<float> palette;
        std::uint64_t hash = 0u;
        std::uint64_t seen = 0u;
    };
    std::unordered_map<std::uint64_t, Held> held_;
};

// The CPU's form of rt_pose.hlsl for one vertex (the tests', and the reference the shader is held to): its position and
// its normal through the palette and the draw table as the shader takes them. False where the shader places it at the
// origin (a joint or draw matrix past its table, a value that is not a number).
bool pose_vertex(const float position[3], const float normal[3], std::uint32_t draw, const std::uint8_t weights[kPoseWeightBytes],
                 std::span<const float> palette, std::span<const float> binds, float placed[3], float placed_normal[3]) noexcept;

// What the schedule decided for one draw this frame.
struct PoseStep {
    bool pose = false;        // dispatch and refit: its pose changed (or it is new, or its memory moved)
    bool first = false;       // no earlier pose of it: its last frame's vertices are this frame's (no motion)
    std::uint64_t write_at = 0u;  // bytes in the posed buffer: where this frame's vertices lie
    std::uint64_t prev_at = 0u;   // where the last frame's lie (write_at when it has none or did not move)
};

// The posed buffer's places, by draw key, and the pose-or-skip decision. One buffer of `capacity` bytes; a draw holds two
// slots of its vertices (the frame's and the last's) side by side, 256-byte aligned.
class PoseSchedule {
public:
    explicit PoseSchedule(std::uint64_t capacity = 0u);
    // A new buffer (grown, or the device's memory made again): every draw is placed anew and posed.
    void reset(std::uint64_t capacity);
    // Draw `key` named this frame with `vertices` vertices and pose hash `hash`. False where the buffer has no room (the
    // caller grows it, reset(), and names every draw again).
    bool name(std::uint64_t key, std::uint32_t vertices, std::uint64_t hash, std::uint64_t frame, PoseStep& out);
    // The pose name() asked for was not recorded (the upload memory full, the dispatch refused): the draw is as it was before,
    // so the next frame's same pose is asked for again, not held over vertices nothing wrote.
    void not_posed(std::uint64_t key) noexcept;
    // Once a frame, after every name(): a draw no frame named for Geometry::kFramesToForget frames gives its slots back
    // kFramesToRelease frames later (the GPU may still read them).
    void end_frame(std::uint64_t frame);
    [[nodiscard]] std::uint64_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::uint32_t posed() const noexcept { return posed_; }      // in the last frame
    [[nodiscard]] std::uint32_t skipped() const noexcept { return skipped_; }  // in the last frame
    [[nodiscard]] std::size_t draws() const noexcept { return draws_.size(); }
    [[nodiscard]] std::uint64_t used_bytes() const noexcept { return pages_.used_bytes(); }
    // The bytes a draw of `vertices` vertices holds (its two slots).
    [[nodiscard]] static std::uint64_t slot_bytes(std::uint32_t vertices) noexcept;

private:
    struct Draw {
        Range range{};
        std::uint32_t vertices = 0u;
        std::uint64_t hash = 0u;
        std::uint64_t named_frame = 0u;
        std::uint32_t current = 0u;  // the slot holding the newest pose
        bool posed = false;
        std::uint64_t hash_before = 0u;  // as before the frame's name(): not_posed
        std::uint32_t current_before = 0u;
        bool posed_before = false;
    };
    RangePages pages_;
    std::uint64_t capacity_ = 0u, frame_ = ~0ull;
    std::unordered_map<std::uint64_t, Draw> draws_;
    std::vector<std::pair<std::uint64_t, Range>> retired_;
    std::uint32_t posed_ = 0u, skipped_ = 0u;
};

// A particle's square faces whatever ray meets it (rt_mirror_sprites.hlsli), so what stands for it in the structure is a
// body that holds it turned every way: an eight-sided one about the ball of its corners (half side r, the ball r sqrt 2,
// the points r sqrt 6 out along the eye's axes). A ray leaves it by exactly one of its faces, the only ones it meets (a
// face's front is its inside): the sprites on a ray are those, the sprite's number the triangle's over eight.
constexpr std::uint32_t kParticleFaces = 8u;
constexpr float kParticleReach = 2.4494898f;  // sqrt 6: rt_mirror_sprites.hlsli kSpriteReach

// One particle's body, its points in the tracer's world: along the eye's x, y and z, the far side of each first
// (-x, +x, -y, +y, -z, +z). Face f takes the positive point of axis a where its bit a is set.
struct ParticleQuad {
    float points[6][3]{};
};

class ParticleQuads {
public:
    // `least`: the room it starts with and never goes under.
    explicit ParticleQuads(std::uint32_t least);
    // The frame's particles, all of them, in slots 0 up; every other slot collapsed onto its own first point as it lay
    // (its triangles points, active and never met). Where they outgrow the room it doubles till it holds them; where a
    // quarter of it would have done for kFramesToShrink frames it halves: the vertex and index counts change only then.
    void update(std::span<const ParticleQuad> live);
    static constexpr std::uint32_t kFramesToShrink = 300u;
    [[nodiscard]] std::span<const float> positions() const noexcept { return positions_; }        // 18 floats a particle
    [[nodiscard]] std::span<const std::uint32_t> indices() const noexcept { return indices_; }    // 24 a particle
    [[nodiscard]] std::uint32_t capacity() const noexcept { return capacity_; }
    [[nodiscard]] std::uint32_t live() const noexcept { return live_; }
    // Whether a slot's points are one (each of its triangles degenerate: v0 == v1 == v2).
    [[nodiscard]] bool collapsed(std::uint32_t slot) const noexcept;
    // The structure's input over the positions at `positions` (an upload of positions()) and the indices at `indices` (a
    // buffer holding indices(), made again where the capacity changed).
    [[nodiscard]] TriangleInput input(gpu::Address positions, gpu::Address indices) const noexcept;

private:
    void resize(std::uint32_t capacity);
    std::uint32_t least_ = 0u, capacity_ = 0u, live_ = 0u;
    std::uint32_t roomy_ = 0u;  // the frames in a row a quarter of the room would have done
    std::vector<float> positions_;
    std::vector<std::uint32_t> indices_;
};

}  // namespace galaxy::render::rt
