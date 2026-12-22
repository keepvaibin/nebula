// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "render/core/compose_plan.h"

#include "galaxy/render/compose_rows_shape.h"

#include <algorithm>
#include <cmath>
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

// A block's joint j at the picture's time, as the reference's joints_at takes it: none (the joint at the step), a world motion (15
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
    if (block.camera == NEBULA_NONE32 || block.calc_mode == 1u) {
        const EyeMotion& eye = now.eye_motions[at];
        out.motion = &eye.world;
        out.still = eye.still;
        out.split = eye.split && now.block_camera[b] != NEBULA_NONE32;
    } else if (at != NEBULA_NONE32) {
        out.motion = &now.motions[at];
    }
    return out;
}

// The block whose normal rows block b's eye rows take (NEBULA_FRAME_BLOCK normals_from: the player's second view), and how
// many of its draw matrices: none (0) where either is not the pass's.
std::uint32_t normal_source(const ListData& now, const std::vector<const ModelTables*>& models, std::uint32_t b,
                            std::uint32_t& count) noexcept {
    const NebulaFrameList& list = *now.list;
    const std::uint32_t from = list.blocks[b].normals_from;
    count = 0u;
    if (from == NEBULA_NONE32 || from >= list.block_count || from == b || now.gpu_block[from] == 0u) {
        return NEBULA_NONE32;
    }
    count = std::min(draw_matrices(list.blocks[b], models[b]), draw_matrices(list.blocks[from], models[from]));
    return from;
}

// A sky centred on each picture's camera (calc mode 0 under a camera; its world rows stay the game's).
bool at_camera(const NebulaFrameBlock& block) noexcept {
    return (block.flags & NEBULA_BLOCK_AT_CAMERA) != 0u && block.calc_mode == 0u && block.camera != NEBULA_NONE32;
}

// The paired block of the step before whose base a moving calc-mode-2 block mixes at t, or null.
const NebulaFrameBlock* base_pair(const ListData& now, const ListData* before, bool moving, std::uint32_t b) noexcept {
    if (!moving || before == nullptr) {
        return nullptr;
    }
    const std::uint32_t pair = now.block_before[b];
    return pair != NEBULA_NONE32 ? &before->list->blocks[pair] : nullptr;
}

std::uint32_t motion_rows(const JointMotion& m) noexcept {
    return m.motion == nullptr ? 0u : m.still ? 3u : compose::kMotionRows;
}

// Light l of set s is in the world (its follow bit clear) and the set names one of the list's cameras.
bool world_light(const NebulaFrameList& list, const NebulaFrameLightSet& set, std::uint32_t l) noexcept {
    return set.camera_plus_one != 0u && set.camera_plus_one <= list.camera_count &&
           (list.light_follow[set.follow_first + l / 32u] >> (l % 32u) & 1u) == 0u;
}

}  // namespace

std::uint32_t world_lights(const NebulaFrameList& list) noexcept {
    std::uint32_t count = 0u;
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        for (std::uint32_t l = 0; l < list.light_sets[s].count; ++l) {
            count += world_light(list, list.light_sets[s], l) ? 1u : 0u;
        }
    }
    return count;
}

std::size_t compose_inputs_bound(const NebulaFrameList& list, const std::vector<const GpuModel*>& models) noexcept {
    std::size_t jobs = 0u, records = 0u, mixes = 0u, motions = 0u, binds = 0u, bases = 0u;
    std::vector<const GpuModel*> bound_models;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = list.blocks[b];
        if (block.calc_mode > 2u || block.joint_count == 0u) {
            continue;  // select_compose leaves it out
        }
        const GpuModel* model = b < models.size() ? models[b] : nullptr;
        const std::size_t matrices = model != nullptr
            ? std::max<std::size_t>(model->draw_matrices.size(), model->tables.draw_matrix_count) : block.joint_count;
        jobs += matrices * 3u;  // its eye job, its world job and a shared normal job (normal_source) for each
        records += block.joint_count;
        motions += std::size_t{block.joint_count} * compose::kMotionRows;
        bases += 3u + compose::kMotionRows;
        if (model != nullptr) {
            for (const NebulaModelDrawMatrix& matrix : model->draw_matrices) {
                if (matrix.weighted != 0u && matrix.index < model->envelopes.size()) {
                    mixes += model->envelopes[matrix.index].mix_count;
                }
            }
            bound_models.push_back(model);
        }
    }
    // Inverse binds, once a model, as pack_compose places them.
    std::sort(bound_models.begin(), bound_models.end());
    bound_models.erase(std::unique(bound_models.begin(), bound_models.end()), bound_models.end());
    for (const GpuModel* model : bound_models) {
        binds += std::max<std::size_t>(model->inverse_binds.size() / 12u, model->tables.inverse_bind_count) * 3u;
    }
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        jobs += list.light_sets[s].count;  // world_lights at most
    }
    const std::size_t rows = jobs * compose::kJobRows + records * compose::kRecordRows + mixes + motions + binds + bases;
    return rows * 16u;
}

std::uint32_t select_compose(ListData& now, const std::vector<const ModelTables*>& models) {
    const NebulaFrameList& list = *now.list;
    now.gpu_block.assign(list.block_count, 0u);
    std::uint32_t count = 0u;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = list.blocks[b];
        if (block.calc_mode > 2u || block.joint_count == 0u) {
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
    return count;
}

void pack_compose(ListData& now, const ListData* before, bool moving, const std::vector<const ModelTables*>& models,
                  const std::vector<std::uint32_t>& rows, const std::vector<std::uint32_t>& world,
                  const std::vector<std::uint32_t>& lights, const std::vector<std::uint8_t>* pinned) {
    const NebulaFrameList& list = *now.list;
    const auto moves = [&](std::uint32_t b) {
        return moving && (pinned == nullptr || b >= pinned->size() || (*pinned)[b] == 0u);
    };
    // The sections' sizes: jobs; joint records (kRecordRows a joint of every block); mixes; motions; inverse binds,
    // once a model; calc-mode-2 bases (the step's, then where the block is paired and moving the step before's).
    std::uint32_t jobs = 0u, records = 0u, mixes = 0u, motions = 0u, binds = 0u, bases = 0u;
    std::unordered_map<const ModelTables*, std::uint32_t> bind_at;
    bool inverses = false;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        if (now.gpu_block[b] == 0u) continue;
        const NebulaFrameBlock& block = list.blocks[b];
        const ModelTables* model = models[b];
        const std::uint32_t matrices = draw_matrices(block, model);
        jobs += matrices * (now.block_world_wanted[b] != 0u ? 2u : 1u);
        std::uint32_t shared = 0u;
        static_cast<void>(normal_source(now, models, b, shared));
        jobs += shared;
        inverses = inverses || (block.calc_mode == 1u && now.block_world_wanted[b] != 0u);
        records += block.joint_count;
        if (block.calc_mode == 2u || at_camera(block)) {
            bases += base_pair(now, before, moves(b), b) != nullptr ? 3u + compose::kMotionRows : 3u;
        }
        for (std::uint32_t j = 0; j < block.joint_count; ++j) {
            motions += motion_rows(joint_motion_of(now, block, b, j, moves(b)));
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
    jobs += world_lights(list);
    const std::uint32_t records_at = jobs * compose::kJobRows;
    const std::uint32_t mixes_at = records_at + records * compose::kRecordRows;
    const std::uint32_t motions_at = mixes_at + mixes;
    const std::uint32_t binds_at = motions_at + motions;
    const std::uint32_t bases_at = binds_at + binds;
    const std::uint32_t inputs_end = bases_at + bases;
    // The camera rows, from the walk's cameras (write_compose_cameras): each camera, then each one's inverse.
    const std::uint32_t inverses_at = list.camera_count * 3u;
    now.compose_jobs = jobs;
    now.compose_inverses = inverses;
    const std::uint32_t sky_cameras_at = list.camera_count * (inverses ? 6u : 3u);  // write_compose_cameras
    now.compose_inputs.assign(std::size_t{inputs_end} * 4u, 0.0f);
    auto* out = reinterpret_cast<float (*)[4]>(now.compose_inputs.data());
    auto* job_out = reinterpret_cast<compose::Job*>(now.compose_inputs.data());
    std::uint32_t record = records_at, mix = mixes_at, motion = motions_at, base = bases_at;
    for (const auto& [model, at] : bind_at) {
        std::memcpy(out[binds_at + at], model->inverse_binds, std::size_t{model->inverse_bind_count} * 48u);
    }
    // Each block's first eye job and how many jobs a draw matrix takes (one, two with world rows): a block that takes
    // another's normal rows copies that block's eye jobs.
    std::vector<std::uint32_t> eye_first(list.block_count, compose::kNone);
    compose::Job* const jobs_begin = job_out;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        if (now.gpu_block[b] == 0u) continue;
        const NebulaFrameBlock& block = list.blocks[b];
        const ModelTables* model = models[b];
        const std::uint32_t camera = now.block_camera[b];
        // A calc-mode-2 block's base at the step, then where the block is paired and moving the motion from the paired
        // step's base to it (taken at t as a joint's: turned on the sphere, not mixed on a line, A1.4); a sky's centre the
        // same way.
        std::uint32_t base_row = compose::kNone;
        bool base_moving = false;
        if (block.calc_mode == 2u || at_camera(block)) {
            base_row = base;
            std::memcpy(out[base], block.base, 48u);
            base += 3u;
            if (const NebulaFrameBlock* pair = base_pair(now, before, moves(b), b); pair != nullptr) {
                Affine34 from{}, to{};
                std::memcpy(from.data(), pair->base, 48u);
                std::memcpy(to.data(), block.base, 48u);
                AffineMotion turn;
                affine_motion(from, to, turn);
                compose::pack_motion(turn, out + base);
                base += compose::kMotionRows;
                base_moving = true;
            }
        }
        // The block's joint records: where its joint at t comes from, then the joint at the step.
        const std::uint32_t first_record = record;
        for (std::uint32_t j = 0; j < block.joint_count; ++j, record += compose::kRecordRows) {
            const JointMotion m = joint_motion_of(now, block, b, j, moves(b));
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
        eye_first[b] = static_cast<std::uint32_t>(job_out - jobs_begin);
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
            job.flags = (flag ? compose::kJobScaleFree : 0u) | (base_moving ? compose::kJobBaseMoving : 0u);
            job.base_row = block.calc_mode == 2u ? base_row : compose::kNone;
            std::memcpy(job.normal_scale, block.normal_scale, sizeof(block.normal_scale));
            // The eye rows: calc modes 0 and 2 take the camera at t; calc mode 1's joints hold their view, and an
            // eye-space block's joints are in the eye already.
            compose::Job eye = job;
            eye.out_row = rows[b] + d * kRowsPerMatrix;
            eye.camera_row = block.calc_mode != 1u && block.camera != NEBULA_NONE32 ? block.camera * 3u : compose::kNone;
            if (at_camera(block)) {
                eye.base_row = base_row;
                eye.flags |= compose::kJobAtCamera;
                eye.camera_row = sky_cameras_at + block.camera * 3u;
            }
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
    // A block that takes another's normal rows (the CPU's copy until R5.8): its eye jobs write their place alone, and its
    // source's eye job for each draw matrix writes its normal into the block's rows, the same job but for its row.
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        std::uint32_t shared = 0u;
        const std::uint32_t from = now.gpu_block[b] != 0u ? normal_source(now, models, b, shared) : NEBULA_NONE32;
        if (from == NEBULA_NONE32) {
            continue;
        }
        const std::uint32_t stride = now.block_world_wanted[b] != 0u ? 2u : 1u;
        const std::uint32_t from_stride = now.block_world_wanted[from] != 0u ? 2u : 1u;
        for (std::uint32_t d = 0; d < shared; ++d) {
            jobs_begin[eye_first[b] + d * stride].flags |= compose::kJobPlaceOnly;
            compose::Job normal = jobs_begin[eye_first[from] + d * from_stride];
            normal.out_row = rows[b] + d * kRowsPerMatrix;
            normal.flags |= compose::kJobNormalOnly;
            *job_out++ = normal;
        }
    }
    // The world lights: each set's under its camera, in the rows the walk writes after its header.
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        const NebulaFrameLightSet& set = list.light_sets[s];
        for (std::uint32_t l = 0; l < set.count; ++l) {
            if (!world_light(list, set, l)) {
                continue;
            }
            compose::Job light;
            light.out_row = lights[s] + kLightSetHeaderRows + kRowsPerLight * l;
            light.camera_row = (set.camera_plus_one - 1u) * 3u;
            light.flags = compose::kJobLight;
            *job_out++ = light;
        }
    }
}

std::array<float, 4> joint_bound(const AffineMotion* motion, const float (*joint)[4], bool billboard, const float lo[3],
                                 const float hi[3]) noexcept {
    // The rounding of the turn's rebuild from its quaternion and of the products, on the radius.
    constexpr float kSlack = 1.0f + 1.0f / 4096.0f;
    const auto length = [](const float* v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); };
    const auto frobenius = [](const float* m, unsigned stride) {
        float sum = 0.0f;
        for (unsigned r = 0; r < 3u; ++r) {
            for (unsigned c = 0; c < 3u; ++c) sum += m[r * stride + c] * m[r * stride + c];
        }
        return std::sqrt(sum);
    };
    float centre[3], half[3];
    for (unsigned k = 0; k < 3u; ++k) {
        centre[k] = (lo[k] + hi[k]) * 0.5f;
        half[k] = (hi[k] - lo[k]) * 0.5f;
    }
    // A point of the box is the centre's offset plus at most |half| more; a 3x3 part stretches it by at most its
    // Frobenius norm, which a billboard's turn keeps (the columns' lengths) and which on a mix's line is at most the
    // larger end's (a turn times the stretch keeps the stretch's norm).
    const float reach = length(half), offset = length(centre);
    std::array<float, 4> out{};
    if (motion == nullptr) {
        const float* m = &joint[0][0];
        const float stretch = frobenius(m, 4u);
        for (unsigned r = 0; r < 3u; ++r) {
            out[r] = billboard ? m[r * 4u + 3u]
                               : m[r * 4u + 3u] + m[r * 4u] * centre[0] + m[r * 4u + 1u] * centre[1] + m[r * 4u + 2u] * centre[2];
        }
        out[3] = stretch * (billboard ? offset + reach : reach) * kSlack;
    } else {
        const float* a = motion->a.data();
        const float* b = motion->b.data();
        float stretch = std::max(frobenius(a, 4u), frobenius(b, 4u));
        if (motion->rigid) {
            stretch = std::max({stretch, frobenius(motion->stretch_a, 3u), frobenius(motion->stretch_b, 3u)});
        }
        float move[3];
        for (unsigned r = 0; r < 3u; ++r) {
            out[r] = (a[r * 4u + 3u] + b[r * 4u + 3u]) * 0.5f;
            move[r] = b[r * 4u + 3u] - a[r * 4u + 3u];
        }
        out[3] = (length(move) * 0.5f + stretch * (offset + reach)) * kSlack;
    }
    if (!std::isfinite(out[0] + out[1] + out[2] + out[3])) {
        out[3] = -1.0f;
    }
    return out;
}

float view_stretch(const Affine34& view) noexcept {
    float largest = 0.0f;
    for (unsigned i = 0; i < 3u; ++i) {
        float sum = 0.0f;
        for (unsigned j = 0; j < 3u; ++j) {
            const float* a = view.data() + i * 4u;
            const float* b = view.data() + j * 4u;
            sum += std::fabs(a[0] * b[0] + a[1] * b[1] + a[2] * b[2]);
        }
        largest = std::max(largest, sum);
    }
    return std::sqrt(largest) * (1.0f + 1.0f / 4096.0f);
}

std::size_t compose_camera_rows(const ListData& now) noexcept {
    return std::size_t{now.list->camera_count} * (now.compose_inverses ? 9u : 6u);
}

void write_compose_cameras(const ListData& now, const std::vector<Affine34>& cameras, float (*out)[4], const float* sky_tilt) noexcept {
    const std::uint32_t count = now.list->camera_count;
    const std::uint32_t sky_cameras_at = count * (now.compose_inverses ? 6u : 3u);
    for (std::uint32_t c = 0; c < count; ++c) {
        std::memcpy(out[c * 3u], cameras[c].data(), 48u);
        Affine34 sky = cameras[c];
        for (unsigned r = 0; sky_tilt != nullptr && r < 3u; ++r) {
            for (unsigned k = 0; k < 3u; ++k) {
                sky[r * 4u + k] = cameras[c][r * 4u] * sky_tilt[k] + cameras[c][r * 4u + 1u] * sky_tilt[3u + k] +
                                  cameras[c][r * 4u + 2u] * sky_tilt[6u + k];
            }
        }
        std::memcpy(out[sky_cameras_at + c * 3u], sky.data(), 48u);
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
