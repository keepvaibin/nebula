// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// A skinned mesh's cooked pose inputs (nebula_model.h SKN4, TANG, BNRM) and its model's bind tables (IBND, DMTX), kept by
// mesh id for the tracer's pose pass (render/rt/rt_pose_pass.h). Header-only, so the Direct3D 11 registries link it; they
// fill it only where a tracer can run (rt::kRtCompiledIn).
//
// The pose pass places each vertex as sum_k w_k * palette[j_k] * bind_from_draw[m] * p: `p` in its draw matrix's space as
// the mesh stores it (stream 0), `bind_from_draw[m]` its draw matrix's way into the bind space the weights blend in (a
// joint's draw matrix: the inverse of the joint's inverse bind; an envelope's: the bind space itself), `palette[j]` the
// frame's world_from_joint * joint_from_bind (IBND) of each joint.

#include <nebula_model.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace galaxy::render::rt {

// A model's bind tables, shared by its meshes: each joint's inverse bind (12 floats, row-major 3x4; identity for a joint
// the file gives none) and each draw matrix's kind and index.
struct PoseModelTables {
    std::shared_ptr<const std::vector<float>> inverse_binds;
    std::shared_ptr<const std::vector<NebulaModelDrawMatrix>> draw_matrices;
    std::uint32_t joint_count = 0u;
};

struct PoseStreams {
    std::shared_ptr<const std::vector<std::uint8_t>> weights;   // SKN4: 16 bytes a vertex
    std::shared_ptr<const std::vector<std::uint8_t>> tangents;  // TANG: 8 bytes a vertex; null where the mesh has none
    std::shared_ptr<const std::vector<std::uint8_t>> normals;   // BNRM: 8 bytes a vertex; null where the mesh has none
    PoseModelTables tables;
    std::uint32_t vertex_count = 0u;
};

class PoseStreamStore {
public:
    void put(std::uint32_t mesh_id, PoseStreams streams) {
        const std::lock_guard guard(lock_);
        meshes_[mesh_id] = std::move(streams);
    }
    void erase(std::uint32_t mesh_id) {
        const std::lock_guard guard(lock_);
        meshes_.erase(mesh_id);
    }
    // A copy (its bytes shared): alive though the mesh is erased meanwhile.
    [[nodiscard]] bool find(std::uint32_t mesh_id, PoseStreams& out) const {
        const std::lock_guard guard(lock_);
        const auto found = meshes_.find(mesh_id);
        if (found == meshes_.end()) {
            return false;
        }
        out = found->second;
        return true;
    }
    [[nodiscard]] std::size_t size() const {
        const std::lock_guard guard(lock_);
        return meshes_.size();
    }

private:
    mutable std::mutex lock_;
    std::unordered_map<std::uint32_t, PoseStreams> meshes_;
};

[[nodiscard]] inline PoseStreamStore& pose_streams() {
    static PoseStreamStore store;
    return store;
}

// The bind tables of a model nebula_model_view read (`view`, the file at `file`).
[[nodiscard]] inline PoseModelTables pose_model_tables(const void* file, const NebulaModelView& view) {
    PoseModelTables out;
    out.joint_count = view.joint_count;
    auto binds = std::make_shared<std::vector<float>>(std::size_t{view.joint_count} * 12u, 0.0f);
    for (std::uint32_t j = 0; j < view.joint_count; ++j) {
        float* row = binds->data() + std::size_t{j} * 12u;
        if (j < view.inverse_bind_count) {
            std::memcpy(row, static_cast<const std::uint8_t*>(file) + view.inverse_binds_at + std::size_t{j} * 48u, 48u);
        } else {
            row[0] = row[5] = row[10] = 1.0f;
        }
    }
    auto draws = std::make_shared<std::vector<NebulaModelDrawMatrix>>(view.draw_matrix_count);
    for (std::uint32_t d = 0; d < view.draw_matrix_count; ++d) {
        std::memcpy(&(*draws)[d], nebula_model_entry(file, view.draw_matrices_at, view.draw_matrix_stride, d), sizeof(NebulaModelDrawMatrix));
    }
    out.inverse_binds = std::move(binds);
    out.draw_matrices = std::move(draws);
    return out;
}

enum class PoseStreamsCheck : std::uint8_t { None, Fine, Bad };

// Mesh `mesh`'s pose inputs, `vertices` of them wanted (its stored vertices, refined included): Fine with `out` filled
// when it has an SKN4 stream of at least that many vertices whose every joint is one of the model's and whose weights sum
// to 65535, and its TANG and BNRM streams (each optional) of the same count; None without SKN4 (a mesh of one matrix);
// Bad for streams that do not hold together (said by the caller, read as none).
[[nodiscard]] inline PoseStreamsCheck pose_streams_of(const void* file, std::uint32_t block_size, const NebulaModelView& view,
                                                      const PoseModelTables& tables, std::uint32_t mesh, std::uint32_t vertices,
                                                      PoseStreams& out) {
    const auto* header = static_cast<const NebulaModelHeader*>(file);
    NebulaModelMeshStream skin{}, tangents{}, normals{};
    const NebulaModelMicromapsCheck s =
        nebula_model_mesh_stream(header, block_size, NEBULA_MODEL_SECTION('S', 'K', 'N', '4'), view.mesh_count, NEBULA_MODEL_SKN4_ITEM, mesh, &skin);
    if (s == NEBULA_MODEL_RTOM_NONE) {
        return PoseStreamsCheck::None;
    }
    const NebulaModelMicromapsCheck t =
        nebula_model_mesh_stream(header, block_size, NEBULA_MODEL_SECTION('T', 'A', 'N', 'G'), view.mesh_count, NEBULA_MODEL_TANG_ITEM, mesh, &tangents);
    const NebulaModelMicromapsCheck n =
        nebula_model_mesh_stream(header, block_size, NEBULA_MODEL_SECTION('B', 'N', 'R', 'M'), view.mesh_count, NEBULA_MODEL_BNRM_ITEM, mesh, &normals);
    if (s == NEBULA_MODEL_RTOM_BAD || t == NEBULA_MODEL_RTOM_BAD || n == NEBULA_MODEL_RTOM_BAD || vertices == 0u || skin.count < vertices ||
        (t == NEBULA_MODEL_RTOM_FINE && tangents.count != skin.count) || (n == NEBULA_MODEL_RTOM_FINE && normals.count != skin.count) ||
        tables.joint_count == 0u) {
        return PoseStreamsCheck::Bad;
    }
    for (std::uint32_t v = 0; v < skin.count; ++v) {
        std::uint16_t joints[4], weights[4];
        std::memcpy(joints, skin.bytes + std::size_t{v} * 16u, 8u);
        std::memcpy(weights, skin.bytes + std::size_t{v} * 16u + 8u, 8u);
        std::uint32_t sum = 0u;
        for (unsigned k = 0; k < 4u; ++k) {
            if (weights[k] != 0u && joints[k] >= tables.joint_count) {
                return PoseStreamsCheck::Bad;
            }
            sum += weights[k];
        }
        if (sum != 65535u) {
            return PoseStreamsCheck::Bad;
        }
    }
    out = PoseStreams{};
    out.weights = std::make_shared<const std::vector<std::uint8_t>>(skin.bytes, skin.bytes + std::size_t{skin.count} * 16u);
    if (t == NEBULA_MODEL_RTOM_FINE) {
        out.tangents = std::make_shared<const std::vector<std::uint8_t>>(tangents.bytes, tangents.bytes + std::size_t{tangents.count} * 8u);
    }
    if (n == NEBULA_MODEL_RTOM_FINE) {
        out.normals = std::make_shared<const std::vector<std::uint8_t>>(normals.bytes, normals.bytes + std::size_t{normals.count} * 8u);
    }
    out.tables = tables;
    out.vertex_count = skin.count;
    return PoseStreamsCheck::Fine;
}

}  // namespace galaxy::render::rt
