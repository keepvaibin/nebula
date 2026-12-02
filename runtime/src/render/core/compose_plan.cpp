// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/compose_plan.h"

#include "galaxy/render/compose_rows_shape.h"

#include <cstring>
#include <unordered_map>

namespace galaxy::render::core {

namespace {

bool scale_free(const std::uint32_t* flags, std::uint32_t joint) noexcept {
    return (flags[joint >> 5u] >> (joint & 31u) & 1u) != 0u;
}

std::uint32_t draw_matrices(const NebulaFrameBlock& block, const ModelTables* model) noexcept {
    return model != nullptr ? model->draw_matrix_count : block.joint_count;
}

// A block's joint j at the picture's time, as joints_at takes it: none (the joint at the step), a world motion (15
// rows), or an eye motion: still (its last rows, 3), else moving (15), and split (the camera at t times it).
struct JointMotion {
    const AffineMotion* motion = nullptr;
    bool still = false;
    bool split = false;
};

JointMotion joint_motion_of(const ListData& now, const NebulaFrameBlock& block, std::uint32_t b, std::uint32_t j,
                            bool moving) noexcept {
    JointMotion out;
    if (!moving || now.motion_first[b] == NEBULA_NONE32) {
        return out;  // a list not yet paired has no motion tables
    }
    const std::uint32_t first = now.motion_first[b];
    const std::uint32_t at = now.joint_motion[first + j];
    if (block.calc_mode == 1u) {
        const EyeMotion& eye = now.eye_motions[at];
        out.motion = &eye.world;
        out.still = eye.still;
        out.split = eye.split && now.block_camera[b] != NEBULA_NONE32;
    } else if (at != NEBULA_NONE32) {
        out.motion = &now.motions[at];
    }
    return out;
}

std::uint32_t motion_rows(const JointMotion& m) noexcept {
    return m.motion == nullptr ? 0u : m.still ? 3u : compose::kMotionRows;
}

}  // namespace

std::uint32_t select_compose(ListData& now, const std::vector<const ModelTables*>& models) {
    const NebulaFrameList& list = *now.list;
    now.gpu_block.assign(list.block_count, 0u);
    std::uint32_t count = 0u;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = list.blocks[b];
        if ((block.flags & NEBULA_BLOCK_GPU_ROWS) == 0u || block.camera == NEBULA_NONE32 || block.calc_mode > 1u ||
            block.normals_from != NEBULA_NONE32 || block.joint_count == 0u) {
            continue;
        }
        const ModelTables* model = models[b];
        if (model != nullptr &&
            (model->joint_count != block.joint_count || (model->has_weighted && model->inverse_binds == nullptr))) {
            continue;
        }
        now.gpu_block[b] = 1u;
        ++count;
    }
    for (std::uint32_t i = 0; i < list.item_count && count != 0u; ++i) {
        const std::uint32_t b = list.items[i].block;
        if ((list.items[i].flags & NEBULA_ITEM_REFLECT_AO) != 0u && b < list.block_count && now.gpu_block[b] != 0u) {
            now.gpu_block[b] = 0u;
            --count;
        }
    }
    for (std::uint32_t b = 0; b < list.block_count && count != 0u; ++b) {
        const std::uint32_t from = list.blocks[b].normals_from;
        if (from != NEBULA_NONE32 && from < list.block_count && now.gpu_block[from] != 0u) {
            now.gpu_block[from] = 0u;
            --count;
        }
    }
    return count;
}

void pack_compose(ListData& now, bool moving, const std::vector<const ModelTables*>& models,
                  const std::vector<std::uint32_t>& rows, const std::vector<std::uint32_t>& world) {
    const NebulaFrameList& list = *now.list;
    // The sections' sizes: jobs; joint records (kRecordRows a joint of every block); mixes; motions; inverse binds,
    // once a model.
    std::uint32_t jobs = 0u, records = 0u, mixes = 0u, motions = 0u, binds = 0u;
    std::unordered_map<const ModelTables*, std::uint32_t> bind_at;
    bool inverses = false;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        if (now.gpu_block[b] == 0u) continue;
        const NebulaFrameBlock& block = list.blocks[b];
        const ModelTables* model = models[b];
        const std::uint32_t matrices = draw_matrices(block, model);
        jobs += matrices * (now.block_world_wanted[b] != 0u ? 2u : 1u);
        inverses = inverses || (block.calc_mode == 1u && now.block_world_wanted[b] != 0u);
        records += block.joint_count;
        for (std::uint32_t j = 0; j < block.joint_count; ++j) {
            motions += motion_rows(joint_motion_of(now, block, b, j, moving));
        }
        if (model != nullptr && model->has_weighted) {
            for (std::uint32_t d = 0; d < matrices; ++d) {
                if (model->draw_matrices[d].weighted != 0u) {
                    mixes += model->envelopes[model->draw_matrices[d].index].mix_count;
                }
            }
            if (bind_at.emplace(model, binds).second) {
                binds += model->inverse_bind_count * 3u;
            }
        }
    }
    const std::uint32_t records_at = jobs * compose::kJobRows;
    const std::uint32_t mixes_at = records_at + records * compose::kRecordRows;
    const std::uint32_t motions_at = mixes_at + mixes;
    const std::uint32_t binds_at = motions_at + motions;
    const std::uint32_t inputs_end = binds_at + binds;
    // The camera rows, from the walk's cameras (write_compose_cameras): each camera, then each one's inverse.
    const std::uint32_t inverses_at = list.camera_count * 3u;
    now.compose_jobs = jobs;
    now.compose_inverses = inverses;
    now.compose_inputs.assign(std::size_t{inputs_end} * 4u, 0.0f);
    auto* out = reinterpret_cast<float (*)[4]>(now.compose_inputs.data());
    auto* job_out = reinterpret_cast<compose::Job*>(now.compose_inputs.data());
    std::uint32_t record = records_at, mix = mixes_at, motion = motions_at;
    for (const auto& [model, at] : bind_at) {
        std::memcpy(out[binds_at + at], model->inverse_binds, std::size_t{model->inverse_bind_count} * 48u);
    }
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        if (now.gpu_block[b] == 0u) continue;
        const NebulaFrameBlock& block = list.blocks[b];
        const ModelTables* model = models[b];
        const std::uint32_t camera = now.block_camera[b];
        // The block's joint records: where its joint at t comes from, then the joint at the step.
        const std::uint32_t first_record = record;
        for (std::uint32_t j = 0; j < block.joint_count; ++j, record += compose::kRecordRows) {
            const JointMotion m = joint_motion_of(now, block, b, j, moving);
            compose::Record head;
            if (m.motion != nullptr) {
                head.motion_row = motion;
                head.still = m.still ? 1u : 0u;
                if (m.still) {
                    std::memcpy(out[motion], m.motion->b.data(), 48u);
                } else {
                    compose::pack_motion(*m.motion, out + motion);
                }
                motion += motion_rows(m);
            }
            head.eye_camera_row = m.split ? camera * 3u : compose::kNone;
            std::memcpy(out[record], &head, sizeof(head));
            std::memcpy(out[record + 1u], block.joints + 3u * j, 48u);
        }
        const std::uint32_t matrices = draw_matrices(block, model);
        for (std::uint32_t d = 0; d < matrices; ++d) {
            const bool weighted = model != nullptr && model->draw_matrices[d].weighted != 0u;
            const std::uint32_t index = model != nullptr ? model->draw_matrices[d].index : d;
            compose::Job job;
            bool flag = true;
            if (weighted) {
                const NebulaModelEnvelope& envelope = model->envelopes[index];
                job.source_row = mix;
                job.mix_count = envelope.mix_count;
                for (std::uint32_t i = 0; i < envelope.mix_count; ++i, ++mix) {
                    const NebulaModelMix& m = model->mixes[envelope.first_mix + i];
                    compose::Mix row;
                    row.record_row = first_record + m.joint * compose::kRecordRows;
                    row.inverse_row = binds_at + bind_at[model] + m.joint * 3u;
                    row.weight = m.weight;
                    std::memcpy(out[mix], &row, sizeof(row));
                    flag = flag && scale_free(block.scale_flags, m.joint);
                }
            } else {
                job.source_row = first_record + index * compose::kRecordRows;
                flag = scale_free(block.scale_flags, index);
            }
            job.flags = flag ? compose::kJobScaleFree : 0u;
            std::memcpy(job.normal_scale, block.normal_scale, sizeof(block.normal_scale));
            // The eye rows: calc mode 0 takes the camera at t; calc mode 1's joints hold their view.
            compose::Job eye = job;
            eye.out_row = rows[b] + d * kRowsPerMatrix;
            eye.camera_row = block.calc_mode == 0u ? block.camera * 3u : compose::kNone;
            if (!weighted && model != nullptr && model->has_billboard) {
                const std::uint8_t kind = model->joints[index].billboard;
                eye.flags |= kind == 1u ? compose::kJobBillboard : kind == 2u ? compose::kJobBillboardY : 0u;
            }
            *job_out++ = eye;
            if (now.block_world_wanted[b] != 0u) {
                // The world rows: calc mode 1's joints less the view of the picture (draw_walker.cpp's eye_to_world).
                job.out_row = world[b] + d * kRowsPerMatrix;
                const bool inverse = block.calc_mode == 1u && camera != NEBULA_NONE32;
                job.camera_row = inverse ? inverses_at + camera * 3u : compose::kNone;
                *job_out++ = job;
            }
        }
    }
}

std::size_t compose_camera_rows(const ListData& now) noexcept {
    return std::size_t{now.list->camera_count} * (now.compose_inverses ? 6u : 3u);
}

void write_compose_cameras(const ListData& now, const std::vector<Affine34>& cameras, float (*out)[4]) noexcept {
    const std::uint32_t count = now.list->camera_count;
    for (std::uint32_t c = 0; c < count; ++c) {
        std::memcpy(out[c * 3u], cameras[c].data(), 48u);
    }
    if (!now.compose_inverses) {
        return;
    }
    static constexpr Affine34 kIdentity{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    for (std::uint32_t c = 0; c < count; ++c) {
        Affine34 inverse{};
        if (!affine_inverse(cameras[c], inverse)) {
            inverse = kIdentity;
        }
        std::memcpy(out[(count + c) * 3u], inverse.data(), 48u);
    }
}

}  // namespace galaxy::render::core
