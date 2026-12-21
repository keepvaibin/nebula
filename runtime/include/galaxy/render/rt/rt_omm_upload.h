// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The cook's opacity micromaps (a model's RTOM section, nebula_model.h; omm_bake.rs) taken to the tracer. Three parts:
//  - CookedMicromaps: each placed model mesh's section, by the mesh's id, as the registries place the model (any build:
//    header-only, so the Direct3D 11 registries link it; they fill it only where a tracer can run, kRtCompiledIn).
//  - choose_cooked_micromap: whether a mesh's structure takes its cooked micromap, and which (the plain or the refined
//    triangles' record, the one of the form the structure was built from). Never when a texture pack replaces any of
//    the model's maps: the micromap's states were made from the model's own maps (every map of the model, as a
//    texture-pattern clip may show any of them on a mesh), and a replaced map's alpha differs.
//  - MicromapUploads: a chosen micromap's bytes into a buffer of the tracer's (Backend::make_filled_buffer) and to the
//    geometry (Geometry::give_micromap) once the mesh's structure is built; the geometry builds the micromap and the
//    structure again over it.

#include "galaxy/render/rt/rt_backend.h"

#include <nebula_model.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace galaxy::render::rt {

class Geometry;

// One placed mesh's cooked micromaps: its model's RTOM section (shared by the model's meshes, checked whole by
// nebula_model_micromaps), the mesh's number in the model, and the name hashes of every texture record of the model (what a
// texture pack names a map by: nebula_model.h NebulaModelTexture name_hash's record).
struct CookedMicromapSource {
    std::shared_ptr<const std::vector<std::uint8_t>> section;
    std::shared_ptr<const std::vector<std::uint64_t>> maps;
    std::uint32_t mesh = 0u, mesh_count = 0u;
};

// The placed meshes' sources by mesh id. Any thread: the registries put a model's meshes as they place it and erase
// them as their ids are reclaimed; the render thread reads.
class CookedMicromaps {
public:
    void put(std::uint32_t mesh_id, CookedMicromapSource source) {
        const std::lock_guard guard(lock_);
        meshes_[mesh_id] = std::move(source);
    }
    void erase(std::uint32_t mesh_id) {
        const std::lock_guard guard(lock_);
        meshes_.erase(mesh_id);
    }
    // A copy (its section shared): what the caller reads stays alive though the mesh is erased meanwhile.
    [[nodiscard]] bool find(std::uint32_t mesh_id, CookedMicromapSource& out) const {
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
    void clear() {
        const std::lock_guard guard(lock_);
        meshes_.clear();
    }

private:
    mutable std::mutex lock_;
    std::unordered_map<std::uint32_t, CookedMicromapSource> meshes_;
};

// The process's store (one renderer at a time).
[[nodiscard]] inline CookedMicromaps& cooked_micromaps() {
    static CookedMicromaps store;
    return store;
}

// A model's section as the store keeps it, from a file nebula_model_view read: null where it has no RTOM or one that does not
// hold together (`bad` set then).
[[nodiscard]] inline std::shared_ptr<const std::vector<std::uint8_t>> cooked_micromap_section(const NebulaModelHeader& header,
                                                                                            std::uint32_t block_size,
                                                                                            std::uint32_t mesh_count, bool& bad) {
    NebulaModelMicromaps maps{};
    const NebulaModelMicromapsCheck check = nebula_model_micromaps(&header, block_size, mesh_count, &maps);
    bad = check == NEBULA_MODEL_RTOM_BAD;
    if (check != NEBULA_MODEL_RTOM_FINE) {
        return nullptr;
    }
    return std::make_shared<const std::vector<std::uint8_t>>(maps.bytes, maps.bytes + maps.size);
}

// What becomes of a mesh's cooked micromap.
enum class CookedMicromapPlan : std::uint8_t {
    Give,         // its bytes go to the structure
    None,         // the mesh has none (no section, no record for the form, or no triangles)
    Bad,          // its record does not hold together for the structure's triangles: refused, and said
    MapReplaced,  // a texture pack replaces one of the model's maps: the cooked states would cut the replaced art wrongly
    NoDevice,     // the device builds no micromaps
};

struct CookedMicromapChoice {
    CookedMicromapPlan plan = CookedMicromapPlan::None;
    std::span<const std::uint8_t> bytes;  // the micromap's, inside the source's section (Give)
    MicromapInput input{};                // its triangles and offsets; `buffer` the uploader's
    std::uint32_t tag = 0u;               // what it was made from: the model's maps and the form (never 0)
};

// The tag of a micromap made from `maps` for one form: FNV-1a over the name hashes and the form, never 0.
[[nodiscard]] inline std::uint32_t cooked_micromap_tag(std::span<const std::uint64_t> maps, bool refined) noexcept {
    std::uint32_t h = 2166136261u;
    const auto mix = [&h](std::uint64_t v) {
        for (unsigned i = 0; i < 8u; ++i) {
            h = (h ^ static_cast<std::uint32_t>((v >> (8u * i)) & 0xFFu)) * 16777619u;
        }
    };
    for (const std::uint64_t map : maps) {
        mix(map);
    }
    mix(refined ? 1u : 0u);
    return h != 0u ? h : 1u;
}

// Whether the structure of a mesh built from `triangles` triangles of its plain (`refined` false) or refined form takes
// its cooked micromap, and which record: the one laid out for exactly the structure's triangle count (each record's
// layout names its count: nebula_model_micromap), the form's record asked first. `replaced(name_hash)`: a texture pack
// replaces that map (asked for every map of the model).
[[nodiscard]] inline CookedMicromapChoice choose_cooked_micromap(const CookedMicromapSource* source, bool refined,
                                                                 std::uint32_t triangles, bool device_takes,
                                                                 const std::function<bool(std::uint64_t)>& replaced) {
    CookedMicromapChoice out;
    if (source == nullptr || source->section == nullptr || triangles == 0u) {
        return out;
    }
    const NebulaModelMicromaps maps{source->section->data(), static_cast<std::uint32_t>(source->section->size()), source->mesh_count};
    NebulaModelMicromap micromap{};
    NebulaModelMicromapsCheck check = nebula_model_micromap(&maps, source->mesh, refined ? 1 : 0, triangles, &micromap);
    bool record_refined = refined;
    if (check != NEBULA_MODEL_RTOM_FINE) {
        // The other form's record where it is the one of this count (a mesh whose curved form adds no triangles).
        NebulaModelMicromap other{};
        const NebulaModelMicromapsCheck other_check = nebula_model_micromap(&maps, source->mesh, refined ? 0 : 1, triangles, &other);
        // Else the form's own answer: none where the cook gave the form none (the other form's record, of another
        // count, is not this structure's), refused where the form's record does not fit.
        if (other_check == NEBULA_MODEL_RTOM_FINE) {
            check = other_check;
            micromap = other;
            record_refined = !refined;
        }
    }
    if (check == NEBULA_MODEL_RTOM_NONE) {
        return out;
    }
    if (check == NEBULA_MODEL_RTOM_BAD) {
        out.plan = CookedMicromapPlan::Bad;
        return out;
    }
    if (source->maps != nullptr && replaced) {
        for (const std::uint64_t map : *source->maps) {
            if (replaced(map)) {
                out.plan = CookedMicromapPlan::MapReplaced;
                return out;
            }
        }
    }
    if (!device_takes) {
        out.plan = CookedMicromapPlan::NoDevice;
        return out;
    }
    out.plan = CookedMicromapPlan::Give;
    out.bytes = std::span<const std::uint8_t>(source->section->data() + micromap.at, micromap.size);
    out.input.triangles = triangles;
    out.input.level = NEBULA_MODEL_RTOM_LEVEL;
    out.input.triangles_at = micromap.triangles_at;
    out.input.indices_at = micromap.indices_at;
    out.tag = source->maps != nullptr ? cooked_micromap_tag(*source->maps, record_refined) : cooked_micromap_tag({}, record_refined);
    return out;
}

// What the uploads did, since the start and in the last frame.
struct MicromapUploadStats {
    std::uint32_t waiting = 0u;         // queued, their meshes' structures not built yet
    std::uint64_t given = 0u;           // handed to the geometry
    std::uint64_t uploaded_bytes = 0u;  // into buffers of the tracer's
    std::uint64_t refused = 0u;         // the geometry took none (another micromap there, other triangles)
    std::uint64_t declined = 0u;        // decided as none (no record, a bad one, a replaced map, no device)
    std::uint64_t dropped = 0u;         // taken back from the geometry (drop_all)
    std::uint64_t no_memory = 0u;       // the device had no buffer for one
    std::uint32_t given_frame = 0u;     // in the last frame()
};

// Chosen micromaps waiting for their meshes' structures, then uploaded and given. Render thread.
class MicromapUploads {
public:
    MicromapUploads(Backend& backend, Geometry& geometry) noexcept : backend_(backend), geometry_(geometry) {}
    MicromapUploads(const MicromapUploads&) = delete;
    MicromapUploads& operator=(const MicromapUploads&) = delete;

    // Mesh `key`'s micromap, decided: a Give choice's bytes are copied (one queued before for the key replaced); any
    // other choice leaves the key none. Either way the key is decided until forgotten (decided()).
    void queue(std::uint64_t key, const CookedMicromapChoice& choice);
    [[nodiscard]] bool decided(std::uint64_t key) const noexcept { return decided_.contains(key); }
    // The key's queued micromap goes, and its decision (its mesh is forgotten, or wanted in another form).
    void forget(std::uint64_t key) noexcept;
    // Every micromap goes: the queued ones, and those given, from the geometry (Geometry::drop_micromap, their structures
    // built again without them); every decision with them. The number taken from the geometry.
    std::uint32_t drop_all();
    // While the frame's commands are recorded, after Geometry::frame: each queued micromap whose mesh's structure is built
    // is uploaded and given (at most `most_bytes` uploaded a frame, at least one); one whose mesh already holds a
    // micromap, or whose structure has other triangles, is dropped.
    void frame(std::uint64_t most_bytes = kMostBytesPerFrame);
    // Before the back end stops (it frees its buffers): nothing queued or held.
    void clear() noexcept;
    [[nodiscard]] bool queued(std::uint64_t key) const noexcept { return queue_.find(key) != queue_.end(); }
    [[nodiscard]] const MicromapUploadStats& stats() const noexcept { return stats_; }

    static constexpr std::uint64_t kMostBytesPerFrame = 8ull << 20u;

private:
    struct Waiting {
        std::vector<std::uint8_t> bytes;
        MicromapInput input{};
        std::uint32_t tag = 0u;
        std::uint64_t order = 0u;
    };
    Backend& backend_;
    Geometry& geometry_;
    std::unordered_map<std::uint64_t, Waiting> queue_;
    std::unordered_set<std::uint64_t> decided_, given_;
    std::vector<std::pair<std::uint64_t, std::uint32_t>> retired_;  // frame, a buffer no geometry took
    std::uint64_t next_order_ = 0u, frame_ = 0u;
    MicromapUploadStats stats_{};
};

}  // namespace galaxy::render::rt
