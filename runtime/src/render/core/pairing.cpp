// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/frame_core.h"

#include "galaxy/render/frame_snapshot.h"


#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace galaxy::render::core {

namespace {

Affine34 affine_of(const float (*rows)[4]) noexcept {
    Affine34 out;
    std::memcpy(out.data(), rows, 12u * sizeof(float));
    return out;
}

// The pose of camera `camera` of `list` as its scene's (F3): its view matrix with the lens of a perspective view a pass
// names it the scene camera with. False where no pass does, or the matrix is no rigid pose.
bool scene_camera_pose(const NebulaFrameList& list, std::uint32_t camera, const Affine34& view, CameraPose& pose) noexcept {
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        if (pass.scene_camera != camera || pass.scene_view >= list.view_count) continue;
        const NebulaFrameView& lens = list.views[pass.scene_view];
        if (lens.orthographic == 0u && camera_pose_from_view(view, lens.fov_y, lens.near_z, lens.far_z, pose)) return true;
    }
    return false;
}

// Whether the lights two sets share (the first of each, as many as the smaller set holds) follow the camera alike.
bool same_follow(const NebulaFrameList& a, const NebulaFrameLightSet& set_a, const NebulaFrameList& b,
                 const NebulaFrameLightSet& set_b) noexcept {
    const std::uint32_t common = std::min(set_a.count, set_b.count);
    for (std::uint32_t l = 0u; l < common; ++l) {
        const std::uint32_t bit_a = a.light_follow[set_a.follow_first + l / 32u] >> (l % 32u) & 1u;
        const std::uint32_t bit_b = b.light_follow[set_b.follow_first + l / 32u] >> (l % 32u) & 1u;
        if (bit_a != bit_b) {
            return false;
        }
    }
    return true;
}

}  // namespace

void Pairing::pair(ListData& now, const ListData* before) {
    if (now.paired) {
        return;
    }
    now.paired = true;
    const NebulaFrameList& list = *now.list;
    now.block_before.assign(list.block_count, NEBULA_NONE32);
    now.camera_before.assign(list.camera_count, NEBULA_NONE32);
    now.constants_before.assign(list.constants_count, NEBULA_NONE32);
    now.view_before.assign(list.view_count, NEBULA_NONE32);
    now.light_set_before.assign(list.light_set_count, NEBULA_NONE32);
    now.item_before.assign(list.item_count, NEBULA_NONE32);
    now.motion_ready = false;
    if (before == nullptr) {
        return;
    }
    const NebulaFrameList& last = *before->list;
    // A cut in any list since the one before (one never shown too) parts the pair (G2.7).
    now.cut = list.camera_epoch != last.camera_epoch;

    // Cameras pair by what they are for. The game's own (scene, mirror, shadow) pair in order. The OTHER ones are views a
    // draw named (2D model views, capture views, a world site drawn in a 2D phase), listed in the order a frame first used
    // them, which can change from frame to frame: those pair by the nearest view matrix, the closest pairs first.
    {
        std::array<std::uint32_t, NEBULA_CAMERA_ROLE_COUNT> next{};
        const auto role_of = [](const NebulaFrameCamera& camera) {
            return std::min<std::uint32_t>(camera.role, NEBULA_CAMERA_ROLE_COUNT - 1u);
        };
        std::uint64_t other_now = 0u, other_last = 0u;
        for (std::uint32_t c = 0; c < list.camera_count; ++c) {
            other_now += role_of(list.cameras[c]) == NEBULA_CAMERA_OTHER ? 1u : 0u;
        }
        for (std::uint32_t p = 0; p < last.camera_count; ++p) {
            other_last += role_of(last.cameras[p]) == NEBULA_CAMERA_OTHER ? 1u : 0u;
        }
        // A list with very many views (the candidates are every pair) keeps the order rule instead of costing a sort.
        const bool nearest = other_now * other_last <= kNearestCameraPairs;
        camera_pairs_.clear();
        for (std::uint32_t c = 0; nearest && c < list.camera_count; ++c) {
            if (role_of(list.cameras[c]) != NEBULA_CAMERA_OTHER) {
                continue;
            }
            for (std::uint32_t p = 0; p < last.camera_count; ++p) {
                if (role_of(last.cameras[p]) != NEBULA_CAMERA_OTHER) {
                    continue;
                }
                float distance = 0.0f;
                for (std::uint32_t row = 0; row < 3u; ++row) {
                    for (std::uint32_t column = 0; column < 4u; ++column) {
                        const float d = list.cameras[c].view[row][column] - last.cameras[p].view[row][column];
                        distance += d * d;
                    }
                }
                // An unreadable matrix is the farthest candidate, not an unordered one.
                if (!(distance <= std::numeric_limits<float>::max())) {
                    distance = std::numeric_limits<float>::max();
                }
                camera_pairs_.push_back({distance, c, p});
            }
        }
        // Equal distances (the same views in both lists) keep the list order, so identical cameras pair nth with nth.
        std::sort(camera_pairs_.begin(), camera_pairs_.end(), [](const CameraCandidate& a, const CameraCandidate& b) {
            if (a.distance != b.distance) return a.distance < b.distance;
            if (a.now != b.now) return a.now < b.now;
            return a.before < b.before;
        });
        camera_used_.assign(last.camera_count, 0u);
        for (const CameraCandidate& candidate : camera_pairs_) {
            if (now.camera_before[candidate.now] == NEBULA_NONE32 && camera_used_[candidate.before] == 0u) {
                now.camera_before[candidate.now] = candidate.before;
                camera_used_[candidate.before] = 1u;
            }
        }
        for (std::uint32_t c = 0; c < list.camera_count; ++c) {
            const std::uint32_t role = role_of(list.cameras[c]);
            if (nearest && role == NEBULA_CAMERA_OTHER) {
                continue;
            }
            std::uint32_t seen = 0u;
            for (std::uint32_t p = 0; p < last.camera_count; ++p) {
                if (role_of(last.cameras[p]) == role && seen++ == next[role]) {
                    now.camera_before[c] = p;
                    break;
                }
            }
            ++next[role];
        }
    }

    // Blocks by slot: an open-addressed table at most half full, its entries emptied by the stamp. Not a table indexed by
    // the slot: a model takes a slot once and never gives it back (Frame::newSlot), so such a table grew with every model
    // the session ever made (P-343: 4.5 MB to 9 MB at 45 minutes of the soak, and on, doubling).
    {
        std::size_t capacity = 64u;
        while (capacity < std::size_t{last.block_count} * 2u) capacity *= 2u;
        if (slots_.size() < capacity) {
            slots_.assign(capacity, SlotEntry{});
            slot_stamp_ = 0u;
        }
        if (++slot_stamp_ == 0u) {
            for (SlotEntry& entry : slots_) entry.stamp = 0u;
            slot_stamp_ = 1u;
        }
    }
    const std::uint32_t stamp = slot_stamp_;
    const auto slot_mask = static_cast<std::uint32_t>(slots_.size() - 1u);
    // The slot's entry, or the empty entry where it would go.
    const auto slot_entry = [&](std::uint32_t slot) -> SlotEntry& {
        auto at = static_cast<std::uint32_t>((std::uint64_t{slot} * 0x9E3779B97F4A7C15ull) >> 32u) & slot_mask;
        for (;;) {
            SlotEntry& entry = slots_[at];
            if (entry.stamp != stamp || entry.slot == slot) {
                return entry;
            }
            at = (at + 1u) & slot_mask;
        }
    };
    next_in_slot_.resize(last.block_count);
    used_.assign(last.block_count, 0u);
    for (std::uint32_t i = last.block_count; i != 0u; --i) {
        const std::uint32_t b = i - 1u;
        const std::uint32_t slot = last.blocks[b].slot;
        SlotEntry& entry = slot_entry(slot);
        next_in_slot_[b] = entry.stamp == stamp ? entry.first : NEBULA_NONE32;
        entry.stamp = stamp;
        entry.slot = slot;
        entry.first = b;
    }
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = list.blocks[b];
        const SlotEntry& found = slot_entry(block.slot);
        if (found.stamp != stamp) {
            continue;
        }
        const std::uint32_t camera_before = block.camera != NEBULA_NONE32 ? now.camera_before[block.camera] : NEBULA_NONE32;
        for (std::uint32_t p = found.first; p != NEBULA_NONE32; p = next_in_slot_[p]) {
            const NebulaFrameBlock& other = last.blocks[p];
            if (used_[p] != 0u || other.generation != block.generation || other.joint_count != block.joint_count ||
                other.model != block.model || other.calc_mode != block.calc_mode) {
                continue;
            }
            const std::uint32_t other_camera = other.camera != NEBULA_NONE32 ? other.camera : NEBULA_NONE32;
            if (other_camera != camera_before) {
                continue;
            }
            used_[p] = 1u;
            now.block_before[b] = p;
            break;
        }
    }

    // Items pair by identity, nth with nth: the rest of an item's data pairs through its pair.
    {
        // An open-addressed table at most half full, its entries emptied by the stamp: no allocation once grown.
        std::size_t capacity = 64u;
        while (capacity < std::size_t{last.item_count} * 2u) capacity *= 2u;
        if (item_table_.size() < capacity) {
            item_table_.assign(capacity, ItemEntry{});
            item_stamp_ = 0u;
        }
        if (++item_stamp_ == 0u) {
            for (ItemEntry& entry : item_table_) entry.stamp = 0u;
            item_stamp_ = 1u;
        }
        const std::uint32_t item_stamp = item_stamp_;
        const auto mask = static_cast<std::uint32_t>(capacity - 1u);
        // The item's identity's entry, or the empty entry where it would go.
        const auto entry_of = [&](const NebulaFrameItem& item) -> ItemEntry& {
            std::uint64_t h = item.slot;
            h = (h ^ item.generation) * 0x100000001B3ull;
            h = (h ^ item.part) * 0x100000001B3ull;
            auto at = static_cast<std::uint32_t>(h ^ (h >> 32u)) & mask;
            for (;;) {
                ItemEntry& entry = item_table_[at];
                if (entry.stamp != item_stamp ||
                    (entry.slot == item.slot && entry.generation == item.generation && entry.part == item.part)) {
                    return entry;
                }
                at = (at + 1u) & mask;
            }
        };
        next_item_.resize(last.item_count);
        for (std::uint32_t i = last.item_count; i != 0u; --i) {
            const NebulaFrameItem& item = last.items[i - 1u];
            ItemEntry& entry = entry_of(item);
            if (entry.stamp == item_stamp) {
                next_item_[i - 1u] = entry.head;
            } else {
                entry = ItemEntry{item_stamp, item.slot, item.generation, item.part, NEBULA_NONE32};
                next_item_[i - 1u] = NEBULA_NONE32;
            }
            entry.head = i - 1u;
        }
        for (std::uint32_t i = 0; i < list.item_count; ++i) {
            const NebulaFrameItem& item = list.items[i];
            ItemEntry& entry = entry_of(item);
            if (entry.stamp != item_stamp || entry.head == NEBULA_NONE32) {
                continue;
            }
            const std::uint32_t pair = entry.head;
            entry.head = next_item_[pair];  // a previous draw can be consumed only once
            const NebulaFrameItem& other = last.items[pair];
            // The textures may differ: they are discrete (a flipbook's next picture, an effect's texture pattern), shown as
            // this frame's between frames while the item's place, colours and vertices move.
            // A kept shape that changed is a new mesh that names the one before (NEBULA_ITEM_BEFORE_MESH): the same draw
            // whether it moved this step, the step before, or neither.
            const bool moved = (item.flags & NEBULA_ITEM_BEFORE_MESH) != 0u && (item.flags & NEBULA_ITEM_RING) == 0u && item.ring_count == other.mesh;
            if (item.pipeline != other.pipeline || (item.mesh != other.mesh && !moved) || item.matrix != other.matrix ||
                ((item.flags ^ other.flags) & ~static_cast<std::uint32_t>(NEBULA_ITEM_BEFORE_MESH)) != 0u ||
                item.source_hash != other.source_hash || now.block_before[item.block] != other.block) {
                continue;
            }
            if (((item.flags | other.flags) & NEBULA_ITEM_DISCRETE_VERTICES) != 0u) {
                continue;
            }
            now.item_before[i] = pair;
            if (now.constants_before[item.constants] == NEBULA_NONE32) {
                now.constants_before[item.constants] = other.constants;
            }
            if (now.view_before[item.view] == NEBULA_NONE32 &&
                list.views[item.view].orthographic == last.views[other.view].orthographic) {
                now.view_before[item.view] = other.view;
            }
            if (item.light_set != NEBULA_NONE32 && other.light_set != NEBULA_NONE32 &&
                now.light_set_before[item.light_set] == NEBULA_NONE32 &&
                same_follow(list, list.light_sets[item.light_set], last, last.light_sets[other.light_set])) {
                const auto camera = list.light_sets[item.light_set].camera_plus_one;
                const auto previous_camera = last.light_sets[other.light_set].camera_plus_one;
                const bool same_camera = camera == 0u ? previous_camera == 0u
                    : camera <= list.camera_count && now.camera_before[camera - 1u] != NEBULA_NONE32 &&
                      now.camera_before[camera - 1u] + 1u == previous_camera;
                if (same_camera) now.light_set_before[item.light_set] = other.light_set;
            }
        }
    }
}




void Pairing::prepare_motion(ListData& now, const ListData& before) {
    if (now.motion_ready) {
        return;
    }
    now.motion_ready = true;
    const NebulaFrameList& list = *now.list;
    const NebulaFrameList& last = *before.list;

    // Lists some steps apart (the ones between not drawn, or never made) are read over as many steps of motion.
    const std::uint32_t steps = list.game_frame > last.game_frame ? std::min(list.game_frame - last.game_frame, kMostStepsApart) : 1u;
    const float step_count = static_cast<float>(steps);
    const CameraCutLimits limits = camera_limits_over(CameraCutLimits{}, steps);
    const float move_before = camera_move_ * step_count;
    now.camera_motion.assign(list.camera_count, CameraMotion{});
    for (std::uint32_t c = 0; c < list.camera_count; ++c) {
        const Affine34 b = affine_of(list.cameras[c].view);
        if (now.camera_before[c] == NEBULA_NONE32) {
            camera_motion(nullptr, &b, 0.0f, limits, now.camera_motion[c]);
            continue;
        }
        const Affine34 a = affine_of(last.cameras[now.camera_before[c]].view);
        const bool scene = list.cameras[c].role == NEBULA_CAMERA_SCENE;
        camera_motion(&a, &b, scene ? move_before : 0.0f, limits, now.camera_motion[c]);
        if (scene && now.camera_motion[c].known) {
            // F3: the scene camera's cut is the snapshot's reading of its step (classify_camera_step: a turn past 30
            // degrees, a roll past 45 or across a pole, or a jump), one definition for the snapshot's shot and the motion.
            // A view that is no rigid pose, or one no pass gives a lens, keeps the motion's own reading of the matrices.
            CameraPose pose_a, pose_b;
            if (scene_camera_pose(last, now.camera_before[c], a, pose_a) && scene_camera_pose(list, c, b, pose_b)) {
                now.camera_motion[c].cut =
                    classify_camera_step(pose_a, pose_b, move_before, limits).reason != CutReason::None;
            }
        }
        if (now.cut && now.camera_motion[c].known) {
            now.camera_motion[c].cut = true;
        }
        if (scene) {
            camera_move_ = now.camera_motion[c].known && !now.cut ? now.camera_motion[c].moved / step_count : 0.0f;
            if (now.camera_motion[c].cut) {
                ++camera_cuts;
                game_cuts += now.cut ? 1u : 0u;
            }
        }
    }

    now.motion_first.assign(list.block_count, NEBULA_NONE32);
    now.motions.clear();
    now.eye_motions.clear();
    now.joint_motion.clear();
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = list.blocks[b];
        if ((block.flags & NEBULA_BLOCK_NO_MOTION) != 0u) {
            continue;
        }
        const std::uint32_t p = now.block_before[b];
        const NebulaFrameBlock* other = p != NEBULA_NONE32 ? &last.blocks[p] : nullptr;
        const auto first = static_cast<std::uint32_t>(now.joint_motion.size());

        if (block.camera == NEBULA_NONE32 || block.calc_mode == 1u) {
            // Eye-space joints: taken apart under the camera their draws are for; no pair holds still in the world.
            const std::uint32_t camera = now.block_camera[b];
            if (camera == NEBULA_NONE32 && other == nullptr) {
                continue;
            }
            static const CameraMotion kNoCamera{};
            const CameraMotion& motion = camera != NEBULA_NONE32 ? now.camera_motion[camera] : kNoCamera;
            const auto eye_first = static_cast<std::uint32_t>(now.eye_motions.size());
            bool snapped = false, flipped = false;
            for (std::uint32_t j = 0; j < block.joint_count; ++j) {
                const Affine34 bb = affine_of(block.joints + 3u * j);
                const Affine34 a = other != nullptr ? affine_of(other->joints + 3u * j) : bb;
                EyeMotion eye;
                eye_motion(other != nullptr ? &a : nullptr, bb, motion, camera == NEBULA_NONE32, eye);
                snapped = snapped || eye.snapped;
                flipped = flipped || eye.flipped;
                now.joint_motion.push_back(static_cast<std::uint32_t>(now.eye_motions.size()));
                now.eye_motions.push_back(eye);
            }
            // One verdict for the skeleton (A1.5): a joint that alone reads as a teleport (or a flip) is read so for every
            // joint of its block, or a fast spin or a Fluff ride tears a limb from the body that carries it.
            for (std::uint32_t k = eye_first; k < now.eye_motions.size(); ++k) {
                EyeMotion& eye = now.eye_motions[k];
                if (snapped && !eye.snapped && !eye.still) {
                    affine_motion(eye.world.b, eye.world.b, eye.world);
                    eye.still = true;
                    eye.snapped = true;
                } else if (!snapped && flipped && !eye.flipped && !eye.still) {
                    take_rotation_of_b(eye.world);
                    eye.flipped = true;
                }
                teleports += eye.snapped ? 1u : 0u;
                flips += eye.flipped ? 1u : 0u;
            }
            now.motion_first[b] = first;
            continue;
        }

        if (other == nullptr || (now.camera_motion[block.camera].known && now.camera_motion[block.camera].cut)) {
            continue;
        }
        // Each changed joint's motion and verdict, then one verdict for the skeleton (A1.5): a teleport of any joint (a
        // respawn, a reused slot, a warp) shows every joint at b, and a flip of any (a turn past 150 degrees in a step)
        // gives every moving joint b's rotation. Read joint by joint, a fast spin or a Fluff ride that carries one limb
        // past a limit snaps that limb while its parent and children still move: the skeleton tears for a picture.
        const auto motions_first = static_cast<std::uint32_t>(now.motions.size());
        bool teleported = false, flipped = false;
        for (std::uint32_t j = 0; j < block.joint_count && !teleported; ++j) {
            const float (*jb)[4] = block.joints + 3u * j;
            const float (*ja)[4] = other->joints + 3u * j;
            if (std::memcmp(ja, jb, 12u * sizeof(float)) == 0) {
                now.joint_motion.push_back(NEBULA_NONE32);
                continue;
            }
            const Affine34 a = affine_of(ja);
            const Affine34 bb = affine_of(jb);
            AffineMotion motion;
            affine_motion(a, bb, motion);
            const float (*v)[4] = list.cameras[block.camera].view;
            const float x = v[0][0] * jb[0][3] + v[0][1] * jb[1][3] + v[0][2] * jb[2][3] + v[0][3];
            const float y = v[1][0] * jb[0][3] + v[1][1] * jb[1][3] + v[1][2] * jb[2][3] + v[1][3];
            const float z = v[2][0] * jb[0][3] + v[2][1] * jb[1][3] + v[2][2] * jb[2][3] + v[2][3];
            const Plausibility plausible = plausibility(motion, std::sqrt(x * x + y * y + z * z));
            teleported = plausible == Plausibility::teleport;
            flipped = flipped || plausible == Plausibility::flip;
            now.joint_motion.push_back(static_cast<std::uint32_t>(now.motions.size()));
            now.motions.push_back(motion);
        }
        const auto moving = static_cast<std::uint32_t>(now.motions.size()) - motions_first;
        if (teleported || moving == 0u) {
            // The whole skeleton shows b: no joint of the block moves.
            teleports += teleported ? moving : 0u;
            now.motions.resize(motions_first);
            now.joint_motion.resize(first);
            continue;
        }
        if (flipped) {
            for (std::uint32_t k = motions_first; k < now.motions.size(); ++k) take_rotation_of_b(now.motions[k]);
            flips += moving;
        }
        now.motion_first[b] = first;
    }
}

}  // namespace galaxy::render::core
