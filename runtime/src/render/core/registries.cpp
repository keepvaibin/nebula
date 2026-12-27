// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/ambient_occlusion_objects.h"
#include "galaxy/render/program_table.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_omm_upload.h"
#include "galaxy/render/rt/rt_pose_streams.h"
#include "render/core/frame_core.h"
#include "render/core/made_normals.h"
#include "render/core/rt_mends.h"
#include "render/core/rt_mii.h"
#if defined(NEBULA_RT_HOST)
#include "render/core/rt_records.h"
#include "render/core/rt_spine.h"
#endif
#include "nebula_cooked_texture.h"

#include <nebula_cooked_texture.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>

namespace galaxy::render::core {

namespace {

// Mesh pages: the first 8 MB, each further one twice the largest held, up to 64 MB.
constexpr std::size_t kFirstArenaPage = 8ull << 20u;
constexpr std::size_t kArenaPage = 64ull << 20u;
constexpr std::size_t kSlotPage = 1ull << 20u;
constexpr std::size_t kSlotAlign = 256u;

template <typename T>
const T* at(const void* file, std::uint32_t offset) noexcept {
    return reinterpret_cast<const T*>(static_cast<const std::byte*>(file) + offset);
}

std::uint64_t hash_bytes(const void* data, std::size_t size, std::uint64_t hash = 14695981039346656037ull) noexcept {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash = (hash ^ p[i]) * 1099511628211ull;
    }
    return hash;
}

// A texture list's hash, eight bytes a step (three a texture), the bits mixed at the end so the low ones index a table.
std::uint64_t hash_textures(const NebulaFrameTexture* list, std::uint32_t count) noexcept {
    static_assert(sizeof(NebulaFrameTexture) == 24u);
    std::uint64_t hash = 14695981039346656037ull ^ count;
    const auto* p = reinterpret_cast<const std::byte*>(list);
    for (std::size_t i = 0; i < std::size_t{count} * 3u; ++i) {
        std::uint64_t word;
        std::memcpy(&word, p + i * 8u, 8u);
        hash = (hash ^ word) * 0x9E3779B97F4A7C15ull;
    }
    hash ^= hash >> 32u;
    hash *= 0xD6E8FEB86659FD93ull;
    return hash ^ (hash >> 32u);
}

// texture_table's last answers on this thread, by the list's hash: one stands while its registries are the same and
// none of their lists has been dropped since (Registries::tables_dropped_). Lists of more textures are not kept.
constexpr std::uint32_t kTableMemos = 64u;
constexpr std::uint32_t kTableMemoTextures = 8u;
struct TableMemo {
    std::uint64_t hash = 0u;
    std::uint64_t owner = 0u;
    std::uint64_t dropped = 0u;
    std::uint32_t id = 0u, count = 0u;
    NebulaFrameTexture list[kTableMemoTextures];
};
// Made by a thread's first texture_table: the threads that never ask hold nothing.
thread_local std::unique_ptr<std::array<TableMemo, kTableMemos>> t_table_memos;

std::atomic<std::uint64_t> s_registries_made{0u};

// A model mesh's surface: its triangles' areas summed in its own units, its list's index_count corners (index_bytes
// wide; each three of its vertices where it has no list). -1 where a corner names no vertex or the sum is not a number.
// A glowing part's thinness (rt_glue.cpp kRtGlowThinShare): a rail bent about a cube's corners has a square box and a
// strip's surface.
float mesh_area_of(const NebulaModelMesh& mesh, const std::byte* positions, const std::byte* indices, double* volume = nullptr) {
    const bool listed = indices != nullptr && mesh.index_count != 0u;
    const std::uint32_t corners = listed ? mesh.index_count : mesh.vertex_count;
    if (positions == nullptr || corners < 3u || (listed && mesh.index_bytes != 2u && mesh.index_bytes != 4u)) {
        return -1.0f;
    }
    const auto place = [&](std::uint32_t c, double p[3]) {
        std::uint32_t v = c;
        if (listed && mesh.index_bytes == 2u) {
            std::uint16_t s = 0u;
            std::memcpy(&s, indices + std::size_t{c} * 2u, 2u);
            v = s;
        } else if (listed) {
            std::memcpy(&v, indices + std::size_t{c} * 4u, 4u);
        }
        if (v >= mesh.vertex_count) {
            return false;
        }
        float f[3];
        std::memcpy(f, positions + std::size_t{v} * 12u, sizeof(f));
        for (unsigned r = 0; r < 3u; ++r) {
            p[r] = f[r];
        }
        return true;
    };
    double area = 0.0;
    for (std::uint32_t c = 0; c + 2u < corners; c += 3u) {
        double a[3], b[3], d[3];
        if (!place(c, a) || !place(c + 1u, b) || !place(c + 2u, d)) {
            return -1.0f;
        }
        const double u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w[3] = {d[0] - a[0], d[1] - a[1], d[2] - a[2]};
        const double x = u[1] * w[2] - u[2] * w[1], y = u[2] * w[0] - u[0] * w[2], z = u[0] * w[1] - u[1] * w[0];
        if (volume != nullptr) {
            *volume += (a[0] * x + a[1] * y + a[2] * z) / 6.0;  // under 0 where the triangles are wound the other way round
        }
        area += 0.5 * std::sqrt(x * x + y * y + z * z);
    }
    return std::isfinite(area) ? static_cast<float>(area) : -1.0f;
}

// A model mesh's spine (GpuMesh::spine): where its box is long (its longest side over kMeshSpineLong times the next) or its
// surface thin (under kMeshSpineThin of its longest side squared: a rail bent about a cube's corners), its vertices
// gathered by cell (core::rt_mesh_spine), each matrix's apart. Which meshes take one: frame_core.h mesh_wants_spine (a glowing room's too: its lamp fixtures), and
// every glowing mesh besides: the game scales some past what one lamp holds as they play (the RingBeamer's red ring,
// "beam", 26 x 89 x 89 in its own units, grown to some 1200 across), and a blended one has no light but its chain
// (rt_glue.cpp rt_scene_items: an area light is an opaque part's). The ring lit nothing (RTAAA-049).
core::RtSpine mesh_spine_of(const NebulaModelMesh& mesh, const std::byte* positions, const std::byte* matrices, float area,
                            bool glows) {
    float sides[3] = {mesh.max[0] - mesh.min[0], mesh.max[1] - mesh.min[1], mesh.max[2] - mesh.min[2]};
    std::sort(sides, sides + 3);
    if (positions == nullptr || mesh.vertex_count == 0u || !std::isfinite(sides[2]) || !(sides[2] > 0.0f) ||
        !(glows || mesh_wants_spine(sides, area, glows))) {
        return {};
    }
    return core::rt_mesh_spine(positions, mesh.single_matrix == NEBULA_MODEL_NONE ? matrices : nullptr, mesh.vertex_count,
                               mesh.min, sides[2]);
}

// A mesh's bounds under each of its draw matrices, for the occluders.
void object_slots_of(const NebulaModelMesh& mesh, const std::byte* positions, const std::byte* matrices,
                     std::vector<ao::ObjectSlot>& out, std::uint32_t& first, std::uint32_t& count) {
    first = static_cast<std::uint32_t>(out.size());
    if (mesh.vertex_count == 0u) {
        count = 0u;
        return;
    }
    std::map<std::uint32_t, ao::ObjectSlot> slots;
    for (std::uint32_t v = 0; v < mesh.vertex_count; ++v) {
        std::uint32_t matrix = mesh.single_matrix;
        if (mesh.single_matrix == NEBULA_MODEL_NONE) {
            std::memcpy(&matrix, matrices + 4u * v, 4u);
        }
        float p[3];
        std::memcpy(p, positions + 12u * v, sizeof(p));
        const auto [it, fresh] = slots.try_emplace(matrix * kRowsPerMatrix);
        ao::ObjectSlot& slot = it->second;
        if (fresh) {
            slot.row = matrix * kRowsPerMatrix;
            std::copy_n(p, 3u, slot.min);
            std::copy_n(p, 3u, slot.max);
        } else {
            for (unsigned c = 0; c < 3u; ++c) {
                slot.min[c] = std::min(slot.min[c], p[c]);
                slot.max[c] = std::max(slot.max[c], p[c]);
            }
        }
    }
    for (const auto& [row, slot] : slots) {
        out.push_back(slot);
    }
    count = static_cast<std::uint32_t>(out.size()) - first;
}

}  // namespace

std::uint64_t Registries::memory_bytes() noexcept {
    const std::lock_guard guard(lock_);
    std::uint64_t bytes = 0u;
    for (const Arena& arena : arenas_) {
        bytes += arena.bytes;
    }
    return bytes + slot_bytes_;
}

bool Registries::arena_memory(std::uint32_t index, gpu::Address& base, std::size_t& bytes) noexcept {
    const std::lock_guard guard(lock_);
    if (index >= arenas_.size() || !arenas_[index].memory) {
        return false;
    }
    base = arenas_[index].memory.gpu;
    bytes = arenas_[index].bytes;
    return true;
}

Registries::MemoryStats Registries::memory_stats() noexcept {
    const std::lock_guard guard(lock_);
    MemoryStats stats;
    for (const Arena& arena : arenas_) {
        if (!arena.memory) {
            continue;
        }
        ++stats.pages;
        stats.empty_pages += arena.live == 0u ? 1u : 0u;
        stats.page_bytes += arena.bytes;
        stats.local_bytes += arena.memory.local ? arena.bytes : 0u;
        stats.live_bytes += arena.bytes - arena.free_bytes;
    }
    stats.slot_bytes = slot_bytes_;
    stats.slots = next_slot_;
    return stats;
}

void Registries::initialize(gpu::Device* device, DeviceGate& gate) {
    device_ = device;
    gate_ = &gate;
    arenas_.clear();
    meshes_.assign(1u, GpuMesh{});
    models_.assign(1u, GpuModel{});
    tables_.clear();
    tables_.resize(1u);
    released_lists_.clear();
    slot_page_ = {};
    slot_page_used_ = 0u;
    slot_page_capacity_ = 0u;
    slot_bytes_ = 0u;
}

void Registries::shutdown() noexcept {
    arenas_.clear();
    meshes_.clear();
    models_.clear();
    tables_.clear();
    slot_pages_.clear();
    slot_page_ = {};
    device_ = nullptr;
}

// The fullest page with room takes the range (the lowest index on a tie), and inside it the smallest free range that fits:
// the lightly filled pages drain as their models retire and give_back frees them. (A bump cursor that rewound only when a
// whole page emptied let one model that lived on pin the page's every freed byte, and a scene's worth of new models
// opened another 64 MB page.)
Registries::Placed Registries::place(std::size_t bytes) {
    bytes = (std::max<std::size_t>(bytes, 256u) + 255u) & ~std::size_t{255u};
    constexpr std::uint32_t kNone = ~0u;
    std::uint32_t chosen = kNone;
    std::size_t chosen_offset = 0u;
    for (std::uint32_t i = 0; i < arenas_.size(); ++i) {
        const Arena& arena = arenas_[i];
        if (!arena.memory || arena.free_bytes < bytes) {
            continue;
        }
        if (chosen != kNone && arena.free_bytes >= arenas_[chosen].free_bytes) {
            continue;
        }
        const std::map<std::size_t, std::size_t>::const_iterator end = arena.free.end();
        std::map<std::size_t, std::size_t>::const_iterator fit = end;
        for (auto it = arena.free.begin(); it != end; ++it) {
            if (it->second >= bytes && (fit == end || it->second < fit->second)) {
                fit = it;
            }
        }
        if (fit != end) {
            chosen = i;
            chosen_offset = fit->first;
        }
    }
    if (chosen != kNone) {
        Arena& arena = arenas_[chosen];
        const auto range = arena.free.find(chosen_offset);
        const std::size_t range_size = range->second;
        arena.free.erase(range);
        if (range_size > bytes) {
            arena.free.emplace(chosen_offset + bytes, range_size - bytes);
        }
        arena.free_bytes -= bytes;
        ++arena.live;
        Placed placed{arena.memory.cpu + chosen_offset, arena.memory.gpu + chosen_offset, chosen, chosen_offset, bytes};
        return placed;
    }
    // A new page, in the place of one given back when there is one (a page's index is held by what is placed in it only).
    auto index = static_cast<std::uint32_t>(arenas_.size());
    for (std::uint32_t i = 0; i < arenas_.size(); ++i) {
        if (!arenas_[i].memory && arenas_[i].live == 0u) {
            index = i;
            break;
        }
    }
    // Twice the largest page held (kFirstArenaPage when none), as large as the range needs, at most kArenaPage; a range
    // larger than that has a page of its own size.
    std::size_t page = kFirstArenaPage;
    for (const Arena& held : arenas_) {
        if (held.memory) page = std::max(page, held.bytes * 2u);
    }
    while (page < bytes && page < kArenaPage) page *= 2u;
    page = std::max(std::min(page, kArenaPage), bytes);
    // Geometry is written once, in order, and read by the GPU every frame it draws: video memory where the device maps it.
    gpu::UploadMemory memory = gpu::create_upload_memory(device_, page, "Nebula Meshes", gpu::UploadPlace::GpuLocal);
    if (!memory) {
        throw std::runtime_error("no memory for meshes");
    }
    if (index == arenas_.size()) {
        arenas_.emplace_back();
    }
    Arena& arena = arenas_[index];
    arena.memory = std::move(memory);
    arena.bytes = page;
    arena.free.clear();
    if (page > bytes) {
        arena.free.emplace(bytes, page - bytes);
    }
    arena.free_bytes = page - bytes;
    arena.live = 1u;
    Placed placed{arena.memory.cpu, arena.memory.gpu, index, 0u, bytes};
    return placed;
}

void Registries::fill(const Placed& placed, const void* source, std::size_t bytes) noexcept {
    std::memcpy(placed.cpu, source, bytes);
}

void Registries::give_back(std::uint32_t index, std::size_t offset, std::size_t size) {
    if (index >= arenas_.size() || !arenas_[index].memory || size == 0u) {
        return;
    }
    Arena& arena = arenas_[index];
    std::size_t start = offset;
    std::size_t length = size;
    const auto next = arena.free.lower_bound(offset);
    if (next != arena.free.begin()) {
        const auto previous = std::prev(next);
        if (previous->first + previous->second == start) {
            start = previous->first;
            length += previous->second;
            arena.free.erase(previous);
        }
    }
    if (next != arena.free.end() && offset + size == next->first) {
        length += next->second;
        arena.free.erase(next);
    }
    arena.free.emplace(start, length);
    arena.free_bytes += size;
    if (arena.live != 0u) {
        --arena.live;
    }
    if (arena.live != 0u) {
        return;
    }
    // The page is empty (the GPU is past everything that read it: reclaim runs after the retiring fence). A page of its own
    // for one large range, or a second empty one, gives its memory back; one empty page stays for the next scene.
    bool release = arena.bytes > kArenaPage;
    for (std::uint32_t other = 0; other < arenas_.size() && !release; ++other) {
        release = other != index && arenas_[other].memory && arenas_[other].live == 0u;
    }
    if (release) {
        arena.memory = {};
        arena.bytes = 0u;
        arena.free.clear();
        arena.free_bytes = 0u;
    }
}

std::uint32_t Registries::take_mesh_ids(std::uint32_t count) {
    if (count != 0u) {
        const auto run = free_mesh_runs_.find(count);
        if (run != free_mesh_runs_.end() && !run->second.empty()) {
            const std::uint32_t first = run->second.back();
            run->second.pop_back();
            return first;
        }
    }
    const std::uint32_t first = next_mesh_;
    next_mesh_ += count;
    return first;
}

namespace {

PipelineEntry entry_of(const NebulaPipelineDesc& desc, const NebulaLayoutInput* inputs) {
    PipelineEntry entry{desc, {}, program_reads_world(desc.vertex), program_lit(desc.pixel)};
    if (desc.input_count != 0u) {
        entry.inputs.assign(inputs, inputs + desc.input_count);
    }
    for (const NebulaLayoutInput& input : entry.inputs) {
        if (input.semantic == NEBULA_INPUT_MATRIX && input.stream == 0u && input.format == 3u) {
            entry.matrix_at = input.offset;
        }
    }
    return entry;
}

// A pipeline's identity: its description and its inputs, field by field.
std::uint64_t pipeline_hash(const NebulaPipelineDesc& desc, const NebulaLayoutInput* inputs) {
    const std::uint64_t head[] = {desc.vertex, desc.pixel, (std::uint64_t{desc.state} << 32u) | desc.input_count, desc.position_stride};
    std::uint64_t hash = hash_bytes(head, sizeof(head));
    for (std::uint32_t i = 0; i < desc.input_count; ++i) {
        const std::uint64_t word[] = {(std::uint64_t{inputs[i].semantic} << 16u) | (std::uint64_t{inputs[i].stream} << 8u) | inputs[i].format,
                                      (std::uint64_t{inputs[i].offset} << 32u) | inputs[i].stride};
        hash = hash_bytes(word, sizeof(word), hash);
    }
    return hash;
}

bool same_pipeline(const PipelineEntry& entry, const NebulaPipelineDesc& desc, const NebulaLayoutInput* inputs) {
    if (entry.desc.vertex != desc.vertex || entry.desc.pixel != desc.pixel || entry.desc.state != desc.state ||
        entry.desc.input_count != desc.input_count || entry.desc.position_stride != desc.position_stride) {
        return false;
    }
    for (std::uint32_t i = 0; i < desc.input_count; ++i) {
        const NebulaLayoutInput& a = entry.inputs[i];
        const NebulaLayoutInput& b = inputs[i];
        if (a.semantic != b.semantic || a.stream != b.stream || a.format != b.format || a.offset != b.offset || a.stride != b.stride) {
            return false;
        }
    }
    return true;
}

// A record section's entries, by the stride the file wrote (FRAME-MODEL 2.7.2: a field added at a record's end is
// read past).
template <class T>
const T& entry(const void* file, std::uint32_t offset, std::uint32_t stride, std::uint32_t index) noexcept {
    return *static_cast<const T*>(nebula_model_entry(file, offset, stride, index));
}
template <class T>
void entries(const void* file, std::uint32_t offset, std::uint32_t stride, std::uint32_t count, std::vector<T>& out) {
    out.resize(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        out[i] = entry<T>(file, offset, stride, i);
    }
}

// The forms of material `material` (FORM, nebula_model.h NebulaModelFormEntry) that read a map: as the first stage's
// colour, as its painted reflection (`environment`, the material's slot: RtLook::environment) or in any other way (one
// that takes only a map's alpha): its surface record reads its maps by them (rt_glue.cpp rt_record_of). Each
// map's place in the draw's texture table (the form's map numbers, FTEX, in order: Material.cpp builds the table so)
// and, for an alpha-tested form, its one compare. A test the program makes by itself (NEBULA_FORM_ALPHA_PROGRAM) is
// none here: a ray meets that draw whole.
void form_maps_of(const void* file, const NebulaModelView& view, std::uint32_t material, std::uint8_t environment,
                  std::vector<FormMap>& out, std::uint32_t& first, std::uint32_t& count) {
    first = static_cast<std::uint32_t>(out.size());
    count = 0u;
    if (material >= view.material_count) {
        return;
    }
    const auto& matl = entry<NebulaModelMatl>(file, view.materials_at, view.material_stride, material);
    const auto* maps = at<std::uint8_t>(file, view.maps_at);
    for (std::uint32_t f = matl.first_form; f < matl.first_form + matl.form_count && f < view.form_count; ++f) {
        const auto& form = entry<NebulaModelFormEntry>(file, view.forms_at, view.form_stride, f);
        FormMap found{form.vertex, form.pixel};
        for (std::uint32_t k = 0; k < form.texture_count && k < 0xFFu && form.first_texture + k < view.maps_size; ++k) {
            const std::uint8_t slot = maps[form.first_texture + k];
            if (slot < 8u && found.entries[slot] == 0xFFu) {
                found.entries[slot] = static_cast<std::uint8_t>(k);
            }
            if (slot == form.base_slot && form.base_slot != 0xFFu && found.map == 0xFFu) {  // NEBULA_NONE8: no map is its colour
                found.map = static_cast<std::uint8_t>(k);
            }
            if (slot == environment && environment != 0xFFu && found.environment == 0xFFu) {
                found.environment = static_cast<std::uint8_t>(k);
            }
        }
        if (!found.names_a_map()) {
            continue;
        }
        const bool tested = found.map != 0xFFu && form.kind == NEBULA_FORM_KIND_ALPHA_TESTED &&
                            form.alpha_mode >= NEBULA_FORM_ALPHA_GREATER && form.alpha_mode <= NEBULA_FORM_ALPHA_LEQUAL;
        found.cutoff = tested ? form.alpha_cutoff : 0.0f;
        found.alpha = static_cast<std::uint8_t>(tested ? form.alpha_mode : NEBULA_FORM_ALPHA_NONE);
        found.holed = form.alpha_mode != NEBULA_FORM_ALPHA_NONE;
        out.push_back(found);
        ++count;
    }
}

// RTMT's record (rt_measure.rs RTMT_BYTES) as the item table's words (RtLook, rt_record.h). The section is optional: a
// model without it, one whose records are fewer than its materials or shorter than this reader's, gives none (`out`
// empty).
constexpr std::uint32_t kRtProgramHeadBytes = 112u, kRtProgramStageBytes = 20u;  // rt_measure.rs RTMT_PROGRAM_HEAD_BYTES, RTMT_STAGE_BYTES
constexpr std::uint32_t kRtProgramOtherShift = 20u, kRtProgramOtherOwn = 1u << 19u;  // rt_measure.rs RTMT_PROGRAM_OTHER_*
constexpr std::uint32_t kRtProgramRecordOnly = 1u << 18u;                            // rt_measure.rs RTMT_PROGRAM_RECORD_ONLY
constexpr std::uint32_t kRtProgramMark = 0x50u;                                   // rt_measure.rs RTMT_PROGRAM_MARK
constexpr std::uint32_t kRtWarpBytes = 32u;                                       // rt_measure.rs RTMT_WARP_BYTES
constexpr std::uint32_t kRtProgramValuesAt = 20u;  // the program head's word 5: its registers, constants, material and ambient colours
void rt_looks_of(const void* file, const NebulaModelView& view, const std::vector<std::string>& names, std::vector<RtLook>& out) {
    out.clear();
    const auto& header = *static_cast<const NebulaModelHeader*>(file);
    const NebulaModelSection* rtmt = nebula_model_section(&header, NEBULA_MODEL_SECTION('R', 'T', 'M', 'T'));
    if (rtmt == nullptr || rtmt->stride < kRtmtBytes || rtmt->count < view.material_count ||
        std::uint64_t{rtmt->at} + std::uint64_t{rtmt->stride} * view.material_count > header.size) {
        return;
    }
    out.resize(view.material_count);
    for (std::uint32_t m = 0; m < view.material_count; ++m) {
        const auto* record = at<std::uint8_t>(file, rtmt->at + m * rtmt->stride);
        RtLook& look = out[m];
        // Its colour program (stage count, byte 1; its first byte, 48): whole, after the records and in the section.
        std::uint32_t program_at = 0u;
        std::memcpy(&program_at, record + 48u, sizeof(program_at));
        const std::uint64_t programs_from = std::uint64_t{rtmt->at} + std::uint64_t{rtmt->stride} * view.material_count;
        const std::uint64_t program_end = std::uint64_t{program_at} + kRtProgramHeadBytes + std::uint64_t{record[1]} * kRtProgramStageBytes;
        // Its head names its stage count and carries the mark (an older pak's stage copies have neither).
        std::uint32_t head = 0u;
        const bool inside = record[1] != 0u && program_at >= programs_from && (program_at & 3u) == 0u &&
                            program_end <= std::uint64_t{rtmt->at} + rtmt->size;
        if (inside) {
            std::memcpy(&head, at<std::uint8_t>(file, program_at), sizeof(head));
        }
        const bool programmed = inside && (head & 255u) == record[1] && head >> 24u == kRtProgramMark;
        std::uint8_t mended[kRtmtBytes];
        look.record_only = programmed && (head & kRtProgramRecordOnly) != 0u;
        look.pipe = programmed && !look.record_only && m < names.size() && rt_is_pipe(names[m], record);
        if (look.pipe) {
            std::memcpy(mended, record, sizeof(mended));
            rt_pipe_mend(mended, at<std::uint32_t>(file, program_at + kRtProgramValuesAt));
            record = mended;
        }
        rt_look_of_record(record, look);
        look.program_at = programmed ? program_at : 0u;
        // Its other coordinate (rt_measure.rs RTMT_PROGRAM_OTHER_SHIFT, bits 20-23 from 1; bit 19 the mesh's own).
        if (look.program_at != 0u && !look.record_only) {
            look.other_coord = static_cast<std::uint8_t>(head >> kRtProgramOtherShift & 15u);
            look.other_own = look.other_coord != 0u && (head & kRtProgramOtherOwn) != 0u;
        }
        // Its warp's block after its stages (rt_measure.rs warp), whole in the section; else no warp.
        if (look.warp_coord != 0u &&
            (look.program_at == 0u || look.record_only || look.warp_matrix == 0u || program_end + kRtWarpBytes > std::uint64_t{rtmt->at} + rtmt->size)) {
            look.warp_coord = 0u;
            look.warp_matrix = 0u;
        }
        if (look.warp_coord != 0u) {
            std::uint32_t warp_head = 0u;
            std::memcpy(&warp_head, at<std::uint8_t>(file, static_cast<std::uint32_t>(program_end)), sizeof(warp_head));
            look.warp_map = static_cast<std::uint8_t>(warp_head & 7u);
        }
        // The row its glow's colour comes from, as cooked (the program head's values): what the game's change to that
        // row is measured against (rt_record.h rt_live_glow).
        if (look.program_at != 0u && !look.record_only && look.glow[3] != 0.0f) {
            const auto* values = at<std::uint32_t>(file, look.program_at + kRtProgramValuesAt);
            look.glow_cooked_known = rt_row_colour(values, look.glow_source & 31u, look.glow_cooked);
        }
    }
}

// RTGN (model_write.rs rt_gains): a record a mesh (its first gain word, how many: 0 none), then a u32 a vertex. The
// words go to the GPU after the model's geometry, for the tracer; a section that does not fit is read as none.
struct RtGains {
    const std::uint32_t* records = nullptr;
    const std::uint32_t* words = nullptr;
    std::uint32_t word_count = 0u;
};
RtGains rt_gains_of(const void* file, const NebulaModelView& view) {
    RtGains out;
    const auto& header = *static_cast<const NebulaModelHeader*>(file);
    const NebulaModelSection* rtgn = nebula_model_section(&header, NEBULA_MODEL_SECTION('R', 'T', 'G', 'N'));
    if (rtgn == nullptr || rtgn->stride != 8u || rtgn->count != view.mesh_count || (rtgn->at & 3u) != 0u ||
        std::uint64_t{rtgn->at} + rtgn->size > header.size || std::uint64_t{rtgn->count} * 8u > rtgn->size) {
        return out;
    }
    out.records = at<std::uint32_t>(file, rtgn->at);
    out.words = at<std::uint32_t>(file, rtgn->at + rtgn->count * 8u);
    out.word_count = (rtgn->size - rtgn->count * 8u) / 4u;
    return out;
}

// The cook's opacity micromaps (RTOM, nebula_model.h nebula_model_micromaps) and the name hashes of every texture record
// of the model (what a texture pack replaces a map by: NebulaTexture name_hash), for the tracer (rt_omm_upload.h). A
// section that does not hold together is said once a model and read as none.
struct CookedMicromapsOfModel {
    std::shared_ptr<const std::vector<std::uint8_t>> section;
    std::shared_ptr<const std::vector<std::uint64_t>> maps;
};
CookedMicromapsOfModel cooked_micromaps_of(const void* file, const NebulaModelView& view) {
    CookedMicromapsOfModel out;
    const auto& header = *static_cast<const NebulaModelHeader*>(file);
    bool bad = false;
    out.section = rt::cooked_micromap_section(header, header.size, view.mesh_count, bad);
    if (bad) {
        std::cerr << "[models] a model's opacity micromaps (RTOM) do not hold together: the tracer takes none of them\n";
    }
    if (out.section == nullptr) {
        return out;
    }
    auto maps = std::make_shared<std::vector<std::uint64_t>>();
    maps->reserve(view.texture_count);
    for (std::uint32_t t = 0; t < view.texture_count; ++t) {
        const auto& texture = entry<NebulaModelTexture>(file, view.textures_at, view.texture_stride, t);
        if (texture.record_at == 0u || std::uint64_t{texture.record_at} + sizeof(NebulaTexture) > header.size) {
            continue;
        }
        NebulaTexture record{};
        std::memcpy(&record, at<std::byte>(file, texture.record_at), sizeof(record));
        if (record.name_hash != 0u) {
            maps->push_back(record.name_hash);
        }
    }
    std::sort(maps->begin(), maps->end());
    maps->erase(std::unique(maps->begin(), maps->end()), maps->end());
    out.maps = std::move(maps);
    return out;
}

// Where the gains lie in a model's placed bytes: after its geometry, on 16 bytes.
std::size_t rt_gains_offset(const NebulaModelView& view) noexcept {
    return (std::size_t{view.geometry_size} + 15u) & ~std::size_t{15u};
}

// The colour programs (RTMT after its records, rt_measure.rs program): the bytes from `from` in the file, `size` of
// them; none (size 0) where the section has no program or does not fit.
struct RtPrograms {
    std::uint32_t from = 0u, size = 0u;
};
RtPrograms rt_programs_of(const void* file, const NebulaModelView& view) {
    const auto& header = *static_cast<const NebulaModelHeader*>(file);
    const NebulaModelSection* rtmt = nebula_model_section(&header, NEBULA_MODEL_SECTION('R', 'T', 'M', 'T'));
    if (rtmt == nullptr || rtmt->stride < kRtmtBytes || rtmt->count < view.material_count || (rtmt->at & 3u) != 0u ||
        std::uint64_t{rtmt->at} + rtmt->size > header.size) {
        return {};
    }
    const std::uint64_t from = std::uint64_t{rtmt->at} + std::uint64_t{rtmt->stride} * rtmt->count;
    if (from >= std::uint64_t{rtmt->at} + rtmt->size || (from & 3u) != 0u) {
        return {};
    }
    return {static_cast<std::uint32_t>(from), static_cast<std::uint32_t>(std::uint64_t{rtmt->at} + rtmt->size - from)};
}

// Where the programs lie in a model's placed bytes: after its gains (or its geometry), on 16 bytes.
std::size_t rt_programs_offset(const void* file, const NebulaModelView& view) {
    const RtGains gains = rt_gains_of(file, view);
    const std::size_t before = gains.word_count != 0u ? rt_gains_offset(view) + std::size_t{gains.word_count} * 4u : std::size_t{view.geometry_size};
    return (before + 15u) & ~std::size_t{15u};
}

// The end of a model's geometry, gains and colour programs in its placed bytes.
std::size_t rt_programs_end(const void* file, const NebulaModelView& view) {
    const RtGains gains = rt_gains_of(file, view);
    const RtPrograms programs = rt_programs_of(file, view);
    if (programs.size != 0u) {
        return rt_programs_offset(file, view) + programs.size;
    }
    return gains.word_count != 0u ? rt_gains_offset(view) + std::size_t{gains.word_count} * 4u : std::size_t{view.geometry_size};
}

// The cook's cutout states (the model's RTOM section, whole: each micromap's offset in it is the record's) where a
// tracer can run; none in a build without one, or where the section does not hold together (cooked_micromaps_of says so).
NebulaModelMicromaps rt_states_of(const void* file, const NebulaModelView& view) {
    NebulaModelMicromaps maps{};
    if constexpr (rt::kRtCompiledIn) {
        const auto& header = *static_cast<const NebulaModelHeader*>(file);
        if (nebula_model_micromaps(&header, header.size, view.mesh_count, &maps) != NEBULA_MODEL_RTOM_FINE) {
            maps = NebulaModelMicromaps{};
        }
    }
    return maps;
}

// Where the states lie in a model's placed bytes: after its programs (or gains, or geometry), on 16 bytes.
std::size_t rt_states_offset(const void* file, const NebulaModelView& view) {
    return (rt_programs_end(file, view) + 15u) & ~std::size_t{15u};
}

// The end of a model's geometry, gains, colour programs and cutout states in its placed bytes.
std::size_t rt_states_end(const void* file, const NebulaModelView& view) {
    const NebulaModelMicromaps states = rt_states_of(file, view);
    return states.size != 0u ? rt_states_offset(file, view) + states.size : rt_programs_end(file, view);
}

// A mesh the game gives no normals has its attribute stream a second time for the tracer, with normals made from its faces
// (made_normals.h): after the states, on 16 bytes, mesh by mesh; so has level ground whose own normals lean at its rims
// (NEBULA_MESH_LEVEL). How many bytes mesh `mesh`'s takes; 0 for every other that has its own, for one that bends (its vertices
// stand in their matrices' spaces, not in one), and in a build without a tracer.
constexpr std::size_t kAttributeBytes = 24u;
std::size_t rt_made_bytes(const NebulaModelMesh& mesh) noexcept {
    if constexpr (rt::kRtCompiledIn) {
        const bool wants = (mesh.attributes & NEBULA_MESH_NORMAL) == 0u || (mesh.attributes & NEBULA_MESH_LEVEL) != 0u;
        const bool made = wants && mesh.attributes_at != 0u && mesh.positions_at != 0u &&
                          mesh.indices_at != 0u && mesh.single_matrix != NEBULA_MODEL_NONE;
        return made ? std::size_t{std::max(mesh.vertex_count, mesh.refined_vertex_count)} * kAttributeBytes : 0u;
    } else {
        static_cast<void>(mesh);
        return 0u;
    }
}
std::size_t rt_made_offset(const void* file, const NebulaModelView& view) {
    return (rt_states_end(file, view) + 15u) & ~std::size_t{15u};
}

// A model's placed bytes: its geometry, its gains, its colour programs, its cutout states and its made normals where it has
// them.
std::size_t model_bytes(const void* file, const NebulaModelView& view) {
    std::size_t made = 0u;
    for (std::uint32_t m = 0; m < view.mesh_count; ++m) {
        made += rt_made_bytes(entry<NebulaModelMesh>(file, view.meshes_at, view.mesh_stride, m));
    }
    return made != 0u ? rt_made_offset(file, view) + made : rt_states_end(file, view);
}

// The attribute streams with made normals into the placed bytes (`cpu`: their first byte). The curved form's corners past
// the plain mesh's are met by its own triangles, so the two forms' are made one by one: the plain one's first, whose
// vertices both share.
void fill_made_normals(std::byte* cpu, const void* file, const NebulaModelView& view) {
    if (cpu == nullptr) {
        return;
    }
    std::byte* to = nullptr;
    for (std::uint32_t m = 0; m < view.mesh_count; ++m) {
        const auto& mesh = entry<NebulaModelMesh>(file, view.meshes_at, view.mesh_stride, m);
        const std::size_t bytes = rt_made_bytes(mesh);
        if (bytes == 0u) {
            continue;
        }
        if (to == nullptr) {
            to = cpu + rt_made_offset(file, view);
        }
        std::memcpy(to, at<std::byte>(file, mesh.attributes_at), bytes);
        const auto put = [&](std::uint32_t from, std::uint32_t vertices, std::uint32_t indices_at, std::uint32_t count) {
            const auto* words = at<std::byte>(file, indices_at);
            const auto* places = at<std::byte>(file, mesh.positions_at);
            const auto* own = at<std::byte>(file, mesh.attributes_at);
            const auto index = [&](std::uint32_t n) {
                std::uint32_t v = 0u;  // 16 or 32 bits, little-endian
                std::memcpy(&v, words + std::size_t{n} * mesh.index_bytes, mesh.index_bytes == 2u ? 2u : 4u);
                return v;
            };
            const auto normals = (mesh.attributes & NEBULA_MESH_LEVEL) == 0u ? made_normals(places, vertices, index, count)
                                                                            : level_normals(places, vertices, index, count, [&](std::uint32_t v) {
                                                                                  std::array<float, 3> n;
                                                                                  std::memcpy(n.data(), own + std::size_t{v} * kAttributeBytes, sizeof(n));
                                                                                  return n;
                                                                              });
            for (std::uint32_t v = from; v < vertices; ++v) {
                std::memcpy(to + std::size_t{v} * kAttributeBytes, normals[v].data(), sizeof(normals[v]));
            }
        };
        put(0u, mesh.vertex_count, mesh.indices_at, mesh.index_count);
        if (mesh.refined_index_count != 0u && mesh.refined_vertex_count > mesh.vertex_count) {
            put(mesh.vertex_count, mesh.refined_vertex_count, mesh.refined_indices_at, mesh.refined_index_count);
        }
        to += bytes;
    }
}

// Mesh `m`'s cutout states for its form of `triangles` triangles (`refined`: its curved form): the byte of the first
// in the section, or none. The record of the form asked first, then the other form's where it is the one of that count
// (rt_omm_upload.h choose_cooked_micromap's rule: a mesh whose curved form adds no triangles).
bool rt_states_at(const NebulaModelMicromaps& states, std::uint32_t m, bool refined, std::uint32_t triangles, std::uint32_t& at) {
    NebulaModelMicromap micromap{};
    if (states.size == 0u || triangles == 0u) {
        return false;
    }
    if (nebula_model_micromap(&states, m, refined ? 1 : 0, triangles, &micromap) != NEBULA_MODEL_RTOM_FINE &&
        nebula_model_micromap(&states, m, refined ? 0 : 1, triangles, &micromap) != NEBULA_MODEL_RTOM_FINE) {
        return false;
    }
    at = micromap.at;
    return true;
}

// The gains, the colour programs, the cutout states and the made normals into the placed bytes (`cpu`: their first byte).
void fill_gains(std::byte* cpu, const void* file, const NebulaModelView& view) {
    const RtGains gains = rt_gains_of(file, view);
    if (gains.word_count != 0u && cpu != nullptr) {
        std::memcpy(cpu + rt_gains_offset(view), gains.words, std::size_t{gains.word_count} * 4u);
    }
    const RtPrograms programs = rt_programs_of(file, view);
    if (programs.size != 0u && cpu != nullptr) {
        std::memcpy(cpu + rt_programs_offset(file, view), at<std::byte>(file, programs.from), programs.size);
    }
    const NebulaModelMicromaps states = rt_states_of(file, view);
    if (states.size != 0u && cpu != nullptr) {
        std::memcpy(cpu + rt_states_offset(file, view), states.bytes, states.size);
    }
    fill_made_normals(cpu, file, view);
}

// A name of the file's NAME section, lower case as the game hashes it (ModelData.cpp hashName); empty where the offset
// is outside the section or the name runs past its end.
std::string lower_name_at(const void* file, const NebulaModelView& view, std::uint32_t name_at) {
    if (name_at < view.names_at || name_at - view.names_at >= view.names_size) {
        return {};
    }
    const char* from = at<char>(file, name_at);
    const std::size_t most = view.names_size - (name_at - view.names_at);
    const std::size_t length = static_cast<std::size_t>(std::find(from, from + most, '\0') - from);
    if (length == most) {
        return {};
    }
    std::string out(from, length);
    for (char& c : out) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return out;
}

#if defined(NEBULA_RT_HOST)
// A model's number in the surfaces' section (its SURF) and the images a material's map numbers show, with their names'
// hashes. False: a model without a number, or no such material.
struct MaterialMaps {
    std::uint64_t model = 0u;
    std::array<std::uint64_t, 8> images{};
    std::array<std::uint64_t, 8> names{};
};
bool material_maps(const void* file, const NebulaModelView& view, std::uint32_t material, MaterialMaps& out) {
    const auto& header = *static_cast<const NebulaModelHeader*>(file);
    const NebulaModelSection* const surf = nebula_model_section(&header, NEBULA_MODEL_SECTION('S', 'U', 'R', 'F'));
    if (surf == nullptr || surf->size < sizeof(std::uint64_t) || std::uint64_t{surf->at} + surf->size > header.size ||
        material >= view.material_count) {
        return false;
    }
    std::memcpy(&out.model, at<std::byte>(file, surf->at), sizeof(out.model));
    const auto& matl = entry<NebulaModelMatl>(file, view.materials_at, view.material_stride, material);
    for (std::uint32_t n = 0; n < out.images.size() && n < matl.slot_count && matl.first_slot + n < view.slot_count; ++n) {
        const std::uint32_t texture = entry<NebulaModelSlot>(file, view.slots_at, view.slot_stride, matl.first_slot + n).texture;
        if (texture >= view.texture_count) {
            continue;
        }
        const std::uint32_t record = entry<NebulaModelTexture>(file, view.textures_at, view.texture_stride, texture).record_at;
        if (std::uint64_t{record} + sizeof(NebulaTexture) <= header.size) {
            out.images[n] = at<NebulaTexture>(file, record)->image_id;
            out.names[n] = at<NebulaTexture>(file, record)->name_hash;
        }
    }
    return true;
}
#endif

// A material's cooked record (rt_records.h): found by the model's number in the surfaces' section (its SURF) and the
// material's, its maps by the images the material's map numbers show. None: a model or a pak without them, and a
// material whose record reads a finished picture (acquire_pictures gives its meshes that one).
RtRecordUse surface_of([[maybe_unused]] const void* file, [[maybe_unused]] const NebulaModelView& view,
                       [[maybe_unused]] std::uint32_t material) {
#if defined(NEBULA_RT_HOST)
    MaterialMaps maps;
    if (!material_maps(file, view, material, maps)) {
        return {};
    }
    return rt_surfaces().use_of(maps.model, material, maps.images);
#else
    return {};
#endif
}

// What a model's file says, with no device involved.
void read_model(const void* file, const NebulaModelView& view, GpuModel& model, std::vector<GpuMesh>& meshes) {
    const auto& header = *static_cast<const NebulaModelHeader*>(file);
    if (view.draw_matrix_count != 0u) {
        entries(file, view.draw_matrices_at, view.draw_matrix_stride, view.draw_matrix_count, model.draw_matrices);
    }
    if (view.envelope_count != 0u) {
        entries(file, view.envelopes_at, view.envelope_stride, view.envelope_count, model.envelopes);
    }
    if (view.mix_count != 0u) {
        entries(file, view.mixes_at, view.mix_stride, view.mix_count, model.mixes);
    }
    if (view.joint_count != 0u) {
        entries(file, view.joints_at, view.joint_stride, view.joint_count, model.joints);
        if (view.envelope_count != 0u) {
            const auto* binds = at<float>(file, view.inverse_binds_at);
            model.inverse_binds.assign(binds, binds + 12u * view.inverse_bind_count);
        }
    }
    model.tables.draw_matrix_count = view.draw_matrix_count;
    model.tables.joint_count = view.joint_count;
    model.tables.inverse_bind_count = static_cast<std::uint32_t>(model.inverse_binds.size() / 12u);
    model.tables.has_billboard = (header.flags & NEBULA_MODEL_HAS_BILLBOARD) != 0u;
    model.tables.has_weighted = std::any_of(model.draw_matrices.begin(), model.draw_matrices.end(),
                                            [](const NebulaModelDrawMatrix& matrix) { return matrix.weighted != 0u; });
    model.mesh_count = view.mesh_count;
    model.material_names.resize(view.material_count);
    model.material_hashes.resize(view.material_count);
    model.material_light_masks.resize(view.material_count);
    for (std::uint32_t m = 0; m < view.material_count; ++m) {
        const auto& matl = entry<NebulaModelMatl>(file, view.materials_at, view.material_stride, m);
        model.material_hashes[m] = matl.name_hash;
        model.material_light_masks[m] = std::uint32_t{matl.light_masks[0]} | std::uint32_t{matl.light_masks[1]} << 8u |
                                         std::uint32_t{matl.light_masks[2]} << 16u | std::uint32_t{matl.light_masks[3]} << 24u;
        model.material_names[m] = lower_name_at(file, view, matl.name_at);
    }
    if (const RtPrograms programs = rt_programs_of(file, view); programs.size >= 4u) {
        model.programs.resize(programs.size / 4u);
        std::memcpy(model.programs.data(), at<std::byte>(file, programs.from), model.programs.size() * 4u);
        model.programs_from = programs.from;
    }

    std::vector<RtLook> looks;
    rt_looks_of(file, view, model.material_names, looks);
    // A crystal the game draws in two hulls (rt_near_hull): the near one takes the stone's look and record, the far one is left out.
    std::vector<std::uint32_t> stands_for(view.material_count, NEBULA_MODEL_NONE);
#if defined(NEBULA_RT_HOST)  // the ray tracer's alone: a program without it (Direct3D 11) has no rt_records.h
    for (std::uint32_t far_ = 0; far_ < view.mesh_count; ++far_) {
        const auto& stone = entry<NebulaModelMesh>(file, view.meshes_at, view.mesh_stride, far_);
        if (stone.material >= looks.size() || looks[stone.material].hidden || stands_for[stone.material] != NEBULA_MODEL_NONE ||
            !rt_is_gem(looks[stone.material].look, looks[stone.material].index)) {
            continue;
        }
        const auto hull = [&](const NebulaModelMesh& mesh) {
            RtHull h{{mesh.min[0], mesh.min[1], mesh.min[2]}, {mesh.max[0], mesh.max[1], mesh.max[2]}, mesh.index_count, 0.0};
            mesh_area_of(mesh, at<std::byte>(file, mesh.positions_at), mesh.indices_at != 0u ? at<std::byte>(file, mesh.indices_at) : nullptr, &h.volume);
            return h;
        };
        const RtHull walls = hull(stone);
        bool hollow = false;
        for (std::uint32_t in = 0; !hollow && in < view.mesh_count; ++in) {
            const auto& inner = entry<NebulaModelMesh>(file, view.meshes_at, view.mesh_stride, in);
            hollow = in != far_ && inner.material < looks.size() && looks[inner.material].hidden && rt_inner_wall(walls, hull(inner));
        }
        if (hollow) {
            looks[stone.material].optics = (looks[stone.material].optics & ~0xFF00u) | kRtGemHollow;
            continue;
        }
        for (std::uint32_t near_ = 0; near_ < view.mesh_count; ++near_) {
            const auto& sheen = entry<NebulaModelMesh>(file, view.meshes_at, view.mesh_stride, near_);
            if (sheen.material < looks.size() && looks[sheen.material].hidden && stands_for[sheen.material] == NEBULA_MODEL_NONE &&
                sheen.index_count == stone.index_count && rt_near_hull(walls, hull(sheen))) {
                stands_for[sheen.material] = stone.material;
                looks[sheen.material] = looks[stone.material];
                looks[stone.material].hidden = true;
                break;
            }
        }
    }
#endif
    meshes.resize(view.mesh_count);
    for (std::uint32_t m = 0; m < view.mesh_count; ++m) {
        const auto& mesh = entry<NebulaModelMesh>(file, view.meshes_at, view.mesh_stride, m);
        GpuMesh& gpu_mesh = meshes[m];
        gpu_mesh.vertex_count = mesh.vertex_count;
        gpu_mesh.refined_vertex_count = mesh.refined_vertex_count;
        gpu_mesh.index_count = mesh.index_count;
        gpu_mesh.refined_index_count = mesh.refined_index_count;
        gpu_mesh.refined_bow = std::isfinite(mesh.refined_bow) && mesh.refined_bow > 0.0f ? mesh.refined_bow : 0.0f;
        gpu_mesh.further_stride = mesh.further_stride;
        gpu_mesh.later = rt_later_coordinates(mesh);
        gpu_mesh.single_matrix = mesh.single_matrix;
        gpu_mesh.index_bytes = mesh.index_bytes;
        std::copy_n(mesh.min, 3u, gpu_mesh.min);
        std::copy_n(mesh.max, 3u, gpu_mesh.max);
        gpu_mesh.area = mesh_area_of(mesh, at<std::byte>(file, mesh.positions_at),
                                     mesh.indices_at != 0u ? at<std::byte>(file, mesh.indices_at) : nullptr);
        gpu_mesh.spine = mesh_spine_of(mesh, at<std::byte>(file, mesh.positions_at),
                                       mesh.matrices_at != 0u ? at<std::byte>(file, mesh.matrices_at) : nullptr, gpu_mesh.area,
                                       mesh.material < looks.size() && looks[mesh.material].glow[3] != 0.0f);
        // A town's lit windows, one mesh in one joint's space: its panes, each a lamp (rt_panes.h).
        if (mesh.positions_at != 0u && mesh.single_matrix != NEBULA_MODEL_NONE && mesh.material < looks.size() &&
            looks[mesh.material].glow[3] < 0.0f && core::glow_scattered(mesh.min, mesh.max, gpu_mesh.area)) {
            gpu_mesh.panes = core::rt_glow_panes(at<std::byte>(file, mesh.positions_at),
                                                 mesh.attributes_at != 0u ? at<std::byte>(file, mesh.attributes_at) : nullptr, 24u,
                                                 mesh.vertex_count, mesh.indices_at != 0u ? at<std::byte>(file, mesh.indices_at) : nullptr,
                                                 mesh.index_count, mesh.index_bytes);
        }
        // Its shape as a cone of light (a spotlight's flat cone: Kingfin's eyes, Megaleg's beam), from the file's
        // positions (three floats a vertex, as mesh_area_of reads them); the tracer places it by its draw's matrix.
        if (mesh.positions_at != 0u) {
            gpu_mesh.cone = rt_cone_shape_of(reinterpret_cast<const unsigned char*>(at<std::byte>(file, mesh.positions_at)),
                                             mesh.vertex_count, 12u, mesh.min, mesh.max);
        }
        object_slots_of(mesh, at<std::byte>(file, mesh.positions_at),
                        mesh.matrices_at != 0u ? at<std::byte>(file, mesh.matrices_at) : nullptr, model.object_slots,
                        gpu_mesh.object_slots_first, gpu_mesh.object_slots_count);
        form_maps_of(file, view, mesh.material, mesh.material < looks.size() ? looks[mesh.material].environment : std::uint8_t{0xFFu},
                     model.form_maps, gpu_mesh.form_maps_first, gpu_mesh.form_maps_count);
        if (mesh.material < looks.size()) {
            gpu_mesh.look = looks[mesh.material];
        }
        gpu_mesh.material = mesh.material < view.material_count ? mesh.material : NEBULA_MODEL_NONE;
        const bool stands = mesh.material < stands_for.size() && stands_for[mesh.material] != NEBULA_MODEL_NONE;
        gpu_mesh.surface = surface_of(file, view, stands ? stands_for[mesh.material] : mesh.material);
        if (mesh.material < view.material_count) {
            const std::uint32_t flags = entry<NebulaModelMatl>(file, view.materials_at, view.material_stride, mesh.material).flags;
            gpu_mesh.wrap = flags >> NEBULA_MATL_WRAP_SHIFT;
            gpu_mesh.opaque_material = (flags & 1u) == 0u;
            gpu_mesh.fades = static_cast<std::uint8_t>((flags & NEBULA_MATL_FADES_MASK) >> NEBULA_MATL_FADES_SHIFT);
        }
    }
}

}  // namespace

void Registries::place_model(std::uint32_t id, const LiveModel& live, GpuModel model, std::vector<GpuMesh>& meshes, const Placed& placed) {
    const NebulaModelView& view = live.view;
    model.first_mesh = live.first_mesh;
    model.arena = placed.arena;
    model.arena_offset = placed.offset;
    model.arena_size = placed.size;
    const auto stream = [&](std::uint32_t offset) -> gpu::Address {
        return offset != 0u ? placed.gpu + (offset - view.geometry_at) : gpu::Address{0u};
    };
    const RtGains gains = rt_gains_of(live.file, view);
    const RtPrograms programs = rt_programs_of(live.file, view);
    const NebulaModelMicromaps states = rt_states_of(live.file, view);
    // Only a build that can hold a tracer keeps the micromaps (Direct3D 11 and Android never read them).
    const CookedMicromapsOfModel micromaps = rt::kRtCompiledIn ? cooked_micromaps_of(live.file, view) : CookedMicromapsOfModel{};
    // The skinned meshes' pose inputs (SKN4, TANG, BNRM and the model's bind tables) for the tracer's pose pass.
    const rt::PoseModelTables pose_tables = rt::kRtCompiledIn ? rt::pose_model_tables(live.file, view) : rt::PoseModelTables{};
    bool pose_said = false;
    std::size_t made_at = rt_made_offset(live.file, view);
    for (std::uint32_t m = 0; m < view.mesh_count; ++m) {
        const auto& mesh = entry<NebulaModelMesh>(live.file, view.meshes_at, view.mesh_stride, m);
        GpuMesh& gpu_mesh = meshes[m];
        if (micromaps.section != nullptr) {
            rt::cooked_micromaps().put(live.first_mesh + m, {micromaps.section, micromaps.maps, m, view.mesh_count});
        }
        if constexpr (rt::kRtCompiledIn) {
            if (mesh.single_matrix == NEBULA_MODEL_NONE) {
                rt::PoseStreams streams;
                const std::uint32_t stored = std::max(mesh.vertex_count, mesh.refined_vertex_count);
                const rt::PoseStreamsCheck check = rt::pose_streams_of(
                    live.file, static_cast<const NebulaModelHeader*>(live.file)->size, view, pose_tables, m, stored, streams);
                if (check == rt::PoseStreamsCheck::Fine) {
                    rt::pose_streams().put(live.first_mesh + m, std::move(streams));
                } else if (check == rt::PoseStreamsCheck::Bad && !pose_said) {
                    pose_said = true;
                    std::cerr << "[models] a model's pose streams (SKN4, TANG, BNRM) do not hold together: its skinned meshes are posed "
                                 "by their draw matrices\n";
                }
            }
        }
        gpu_mesh.positions = stream(mesh.positions_at);
        gpu_mesh.billboard = mesh.billboard;
        gpu_mesh.attributes = stream(mesh.attributes_at);
        if (const std::size_t bytes = rt_made_bytes(mesh); bytes != 0u && placed.gpu != 0u) {
            gpu_mesh.made_attributes = placed.gpu + made_at;
            made_at += bytes;
        }
        gpu_mesh.matrices = stream(mesh.matrices_at);
        gpu_mesh.further = stream(mesh.further_at);
        gpu_mesh.indices = stream(mesh.indices_at);
        gpu_mesh.refined_indices = stream(mesh.refined_indices_at);
        if (gains.word_count != 0u && placed.gpu != 0u) {
            const std::uint32_t first = gains.records[m * 2u], count = gains.records[m * 2u + 1u];
            if (count != 0u && std::uint64_t{first} + count <= gains.word_count) {
                gpu_mesh.gains = placed.gpu + rt_gains_offset(view) + std::size_t{first} * 4u;
                gpu_mesh.gain_count = count;
            }
        }
        if (programs.size != 0u && placed.gpu != 0u && !gpu_mesh.look.record_only && gpu_mesh.look.program_at >= programs.from &&
            gpu_mesh.look.program_at < std::uint64_t{programs.from} + programs.size) {
            gpu_mesh.program = placed.gpu + rt_programs_offset(live.file, view) + (gpu_mesh.look.program_at - programs.from);
        }
        if (states.size != 0u && placed.gpu != 0u) {
            std::uint32_t at_plain = 0u, at_refined = 0u;
            if (rt_states_at(states, m, false, mesh.index_count / 3u, at_plain)) {
                gpu_mesh.cutout_states = placed.gpu + rt_states_offset(live.file, view) + at_plain;
            }
            if (mesh.refined_index_count != 0u && rt_states_at(states, m, true, mesh.refined_index_count / 3u, at_refined)) {
                gpu_mesh.refined_cutout_states = placed.gpu + rt_states_offset(live.file, view) + at_refined;
            }
        }
        gpu_mesh.arena = placed.arena;
        gpu_mesh.model = id;
        incoming_.meshes.emplace_back(live.first_mesh + m, gpu_mesh);
    }
    incoming_.models.emplace_back(id, std::move(model));
}

// Outside the gate: a picture is registered with the texture store, which takes it.
std::vector<Registries::MadeSurface> Registries::acquire_pictures([[maybe_unused]] const void* file) {
    std::vector<MadeSurface> out;
#if defined(NEBULA_RT_HOST)
    const auto& header = *static_cast<const NebulaModelHeader*>(file);
    NebulaModelView view{};
    if (nebula_model_view(file, header.size, &view).fault != NEBULA_MODEL_FINE) {
        return out;  // model_register says why
    }
    for (std::uint32_t material = 0u; material < view.material_count; ++material) {
        MaterialMaps maps;
        if (!material_maps(file, view, material, maps)) {
            break;
        }
        const RtPictures::Found found = pictures_.find(maps.model, material);
        if (found.picture == 0u) {
            continue;
        }
        MadeSurface one;
        one.material = material;
        const RtRecordUse plain = rt_surfaces().use_of(maps.model ^ kRtPlainModel, material, maps.images);
        if (!pictures_.acquire(found.picture)) {
            one.surface = plain;  // the drawn picture, as before there was a finished one
            out.push_back(one);
            continue;
        }
        one.made.picture = found.picture;
        one.made.plain = plain;
        for (std::uint32_t n = 0u; n < maps.names.size(); ++n) {
            if ((found.sources >> n & 1u) != 0u) {
                if (one.made.source_count < kRtMadeSources) {
                    one.made.sources[one.made.source_count] = maps.names[n];
                }
                ++one.made.source_count;
            }
        }
        std::array<std::uint64_t, kRtMadeMap + 1u> images{};
        std::copy(maps.images.begin(), maps.images.end(), images.begin());
        images[kRtMadeMap] = found.picture;
        one.surface = rt_surfaces().use_of(maps.model, material, images);
        if (one.made.source_count == 1u && one.surface.record != RtRecordUse::kNoRecord && plain.record != RtRecordUse::kNoRecord &&
            only_the_picture_differs(rt_surfaces().record(one.surface.record), rt_surfaces().record(plain.record))) {
            one.clean_of = maps.images[static_cast<std::size_t>(std::countr_zero(found.sources))];
        }
        out.push_back(one);
    }
#endif
    return out;
}

void Registries::give_pictures(const std::vector<MadeSurface>& made, std::vector<GpuMesh>& meshes) {
    for (GpuMesh& mesh : meshes) {
        for (const MadeSurface& one : made) {
            if (mesh.material == one.material) {
                mesh.surface = one.surface;
                mesh.made = one.made;
            }
        }
    }
}

void Registries::give_clean(const std::vector<MadeSurface>& made, GpuModel& model) {
    for (const MadeSurface& one : made) {
        if (one.clean_of != 0u) {
            model.clean.emplace_back(one.clean_of, one.made.picture);
        }
    }
}

void Registries::note_picture([[maybe_unused]] std::uint32_t texture, [[maybe_unused]] const NebulaTextureImage& image) {
    if constexpr (rt::kRtCompiledIn) {
        if (const NebulaTexture* const record = image.format == NEBULA_TEXTURE_IMAGE ? nebula_texture_record(image.bytes) : nullptr) {
            clean_pictures_.note(texture, record->image_id, record->name_hash);
        }
    }
}

void Registries::forget_picture([[maybe_unused]] std::uint32_t texture) {
    if constexpr (rt::kRtCompiledIn) {
        clean_pictures_.forget(texture);
    }
}

std::uint32_t Registries::model_register(const void* file, std::uint32_t* first_mesh) {
    const std::vector<MadeSurface> pictures = acquire_pictures(file);
    return gate_->use([&] {
        const auto& header = *static_cast<const NebulaModelHeader*>(file);
        NebulaModelView view{};
        if (const NebulaModelCheck check = nebula_model_view(file, header.size, &view); check.fault != NEBULA_MODEL_FINE) {
            // The game reads the same view first and stops a load it cannot read (ModelData.cpp): not reached by it.
            char section[5];
            nebula_model_section_text(check.what, section);
            std::cerr << "[models] a model file the renderer cannot read (fault " << check.fault << ", " << section
                      << "): not drawn\n";
            if (first_mesh != nullptr) {
                *first_mesh = 0u;
            }
            return std::uint32_t{0u};
        }
        GpuModel model;
        std::vector<GpuMesh> meshes;
        read_model(file, view, model, meshes);
        give_pictures(pictures, meshes);
        give_clean(pictures, model);

        // Its bytes are written before its meshes are told: the next list's hand-over takes them (take_ops, another thread),
        // and ray tracing builds their structures as they come, before any list draws them.
        Placed placed{};
        if (view.geometry_size != 0u) {
            {
                const std::lock_guard guard(lock_);
                placed = place(model_bytes(file, view));
            }
            fill(placed, at<std::byte>(file, view.geometry_at), view.geometry_size);
            fill_gains(placed.cpu, file, view);
        }
        std::uint32_t id;
        {
            const std::lock_guard guard(lock_);
            if (!free_models_.empty()) {
                id = free_models_.back();
                free_models_.pop_back();
            } else {
                id = next_model_++;
            }
            const LiveModel live{file, take_mesh_ids(view.mesh_count), view};
            live_models_[id] = live;
            if (!pictures.empty()) {
                model_pictures_[id] = pictures;
            }
            place_model(id, live, std::move(model), meshes, placed);
            if (first_mesh != nullptr) {
                *first_mesh = live.first_mesh;
            }
        }
        return id;
    });
}

void Registries::model_free(std::uint32_t model) {
    const auto hold = gate_->hold();
    const std::lock_guard guard(lock_);
    live_models_.erase(model);
    incoming_.freed_models.push_back(model);
    if (const auto made = model_pictures_.find(model); made != model_pictures_.end()) {
        for (const MadeSurface& one : made->second) {
            pictures_.release(one.made.picture);
        }
        model_pictures_.erase(made);
    }
}

void Registries::place_mesh(std::uint32_t id, const LiveMesh& live) {
    const std::size_t standing_at = std::size_t{live.vertex_bytes} + std::size_t{live.index_count} * 4u;
    const std::size_t bytes = standing_at + live.standing_bytes;
    const Placed placed = place(bytes);
    fill(placed, live.bytes.get(), bytes);
    GpuMesh gpu_mesh;
    gpu_mesh.positions = placed.gpu;
    gpu_mesh.indices = live.index_count != 0u ? placed.gpu + live.vertex_bytes : gpu::Address{0u};
    gpu_mesh.vertex_count = live.stride != 0u ? live.vertex_bytes / live.stride : 0u;
    gpu_mesh.index_count = live.index_count;
    gpu_mesh.site_stride = live.stride;
    if (live.standing_bytes != 0u) {
        gpu_mesh.standing_positions = placed.gpu + standing_at;
        gpu_mesh.standing_attributes = gpu_mesh.standing_positions + std::size_t{gpu_mesh.vertex_count} * kStandingPlaceBytes;
    }
    gpu_mesh.arena = placed.arena;
    gpu_mesh.arena_offset = placed.offset;
    gpu_mesh.arena_size = placed.size;
    incoming_.meshes.emplace_back(id, gpu_mesh);
}

std::uint32_t Registries::mesh_register(const NebulaFrameMesh& mesh) {
    return gate_->use([&] {
        const std::size_t index_bytes = std::size_t{mesh.index_count} * 4u;
        LiveMesh live;
        const std::uint32_t vertices = mesh.stride != 0u ? mesh.vertex_bytes / mesh.stride : 0u;
        if (mesh.kind == NEBULA_MESH_STANDING && mesh.stride == kStandingStride && vertices != 0u && mesh.index_count >= 3u) {
            live.standing_bytes = vertices * (kStandingPlaceBytes + kStandingAttributeBytes);
        }
        live.bytes = std::make_unique<std::byte[]>(std::size_t{mesh.vertex_bytes} + index_bytes + live.standing_bytes);
        std::memcpy(live.bytes.get(), mesh.vertices, mesh.vertex_bytes);
        if (mesh.index_count != 0u) {
            std::memcpy(live.bytes.get() + mesh.vertex_bytes, mesh.indices, index_bytes);
        }
        if (live.standing_bytes != 0u) {
            standing_streams(static_cast<const std::byte*>(mesh.vertices), vertices, live.bytes.get() + mesh.vertex_bytes + index_bytes);
        }
        live.vertex_bytes = mesh.vertex_bytes;
        live.stride = mesh.stride;
        live.index_count = mesh.index_count;
        const std::lock_guard guard(lock_);
        const std::uint32_t id = take_mesh_ids(1u);
        place_mesh(id, live);
        live_meshes_[id] = std::move(live);
        return id;
    });
}

void Registries::mesh_free(std::uint32_t mesh) {
    const auto hold = gate_->hold();
    const std::lock_guard guard(lock_);
    if (auto node = live_meshes_.extract(mesh); !node.empty()) {
        freed_live_meshes_.insert(std::move(node));
    }
    incoming_.freed_meshes.push_back(mesh);
}

void Registries::place_slot(const float (*rows)[4], std::uint32_t vertex_rows, std::uint32_t pixel_rows,
                            const NebulaModelRowSource* sources) {
    const auto take = [this](std::size_t bytes) {
        bytes = (std::max<std::size_t>(bytes, 16u) + kSlotAlign - 1u) & ~(kSlotAlign - 1u);
        if (!slot_page_ || slot_page_used_ + bytes > slot_page_capacity_) {
            slot_page_capacity_ = std::max(bytes, kSlotPage);
            slot_page_ = gpu::create_upload_memory(device_, slot_page_capacity_, "Nebula Material Slots");
            if (!slot_page_) {
                throw std::runtime_error("no memory for material slots");
            }
            slot_pages_.push_back(slot_page_);
            slot_page_used_ = 0u;
            slot_bytes_ += slot_page_capacity_;
        }
        const std::size_t at = slot_page_used_;
        slot_page_used_ += bytes;
        return at;
    };
    const std::size_t vertex_at = take(std::size_t{vertex_rows} * 16u);
    gpu::UploadMemory vertex_page = slot_page_;
    std::memcpy(vertex_page.cpu + vertex_at, rows, std::size_t{vertex_rows} * 16u);
    const std::size_t pixel_at = take(std::size_t{pixel_rows} * 16u);
    std::memcpy(slot_page_.cpu + pixel_at, rows + vertex_rows, std::size_t{pixel_rows} * 16u);

    StaticSlot slot;
    slot.vertex_rows = vertex_page.gpu + vertex_at;
    slot.pixel_rows = slot_page_.gpu + pixel_at;
    slot.cpu = &rows[0][0];  // the record's copy (material_register_locked, restart): kept for the registries' life
    slot.sources = sources;
    incoming_.slots.push_back(slot);
}

void Registries::lose_device() noexcept {
    const std::lock_guard guard(lock_);
    arenas_.clear();
    retired_.clear();
    held_freed_models_.clear();
    held_freed_meshes_.clear();
    freed_live_meshes_.clear();
    slot_pages_.clear();
    slot_page_ = {};
    slot_page_used_ = 0u;
    slot_page_capacity_ = 0u;
    slot_bytes_ = 0u;
    incoming_ = RegistryOps{};
    no_table_ = TextureTable{};
    device_ = nullptr;
}

void Registries::restart(gpu::Device* device) {
    const std::lock_guard guard(lock_);
    device_ = device;
    meshes_.assign(1u, GpuMesh{});
    models_.assign(1u, GpuModel{});
    slots_.clear();
    pipelines_.clear();
    tables_.clear();
    tables_.resize(1u);
    released_lists_.clear();
    clean_pictures_.clear();

    for (const auto& [id, live] : live_models_) {
        const NebulaModelView& view = live.view;
        GpuModel model;
        std::vector<GpuMesh> meshes;
        read_model(live.file, view, model, meshes);
        if (const auto made = model_pictures_.find(id); made != model_pictures_.end()) {
            give_pictures(made->second, meshes);  // the texture store made the pictures again under their ids
            give_clean(made->second, model);
        }
        const Placed placed = view.geometry_size != 0u ? place(model_bytes(live.file, view)) : Placed{};
        place_model(id, live, std::move(model), meshes, placed);
        if (view.geometry_size != 0u) {
            fill(placed, at<std::byte>(live.file, view.geometry_at), view.geometry_size);
            fill_gains(placed.cpu, live.file, view);
        }
    }
    for (const auto& [id, live] : live_meshes_) {
        place_mesh(id, live);
    }

    // Slots, pipelines and tables take their places in id order.
    std::vector<const SlotRecord*> records(next_slot_, nullptr);
    for (const auto& [hash, bucket] : slot_by_hash_) {
        for (const SlotRecord& record : bucket) {
            records[record.id] = &record;
        }
    }
    for (const SlotRecord* record : records) {
        place_slot(reinterpret_cast<const float (*)[4]>(record->cpu.get()), record->vertex_rows, record->pixel_rows, record->sources.get());
    }
    for (const PipelineEntry& entry : all_pipelines_) {
        incoming_.pipelines.push_back(entry);
    }
    std::vector<const TableKey*> keys(next_table_, nullptr);
    for (const auto& [hash, bucket] : table_by_hash_) {
        for (const TableKey& key : bucket) {
            keys[key.id] = &key;
        }
    }
    for (std::uint32_t id = 1u; id < next_table_; ++id) {
        TextureTable& table = incoming_.tables.emplace_back();
        if (keys[id] != nullptr) {
            table.count = keys[id]->count;
            table.list = keys[id]->list;
        }
    }
}

std::uint32_t Registries::material_register(const float (*rows)[4], std::uint32_t vertex_rows, std::uint32_t pixel_rows) {
    return gate_->use([&] { return material_register_locked(rows, vertex_rows, pixel_rows); });
}

std::uint32_t Registries::material_form_register(const float (*rows)[4], const NebulaModelRowSource* sources, std::uint32_t vertex_rows,
                                                 std::uint32_t pixel_rows) {
    return gate_->use([&] { return material_register_locked(rows, vertex_rows, pixel_rows, sources); });
}

std::uint32_t Registries::material_register_locked(const float (*rows)[4], std::uint32_t vertex_rows, std::uint32_t pixel_rows,
                                                   const NebulaModelRowSource* sources) {
    const std::size_t count = std::size_t{vertex_rows} + pixel_rows;
    std::uint64_t hash = hash_bytes(rows, count * 16u, (std::uint64_t{vertex_rows} << 32u) ^ pixel_rows);
    if (sources != nullptr) {
        hash = hash_bytes(sources, count * sizeof(NebulaModelRowSource), hash ^ 0x5CB0A11Du);
    }
    const std::lock_guard guard(lock_);
    auto& bucket = slot_by_hash_[hash];
    for (const SlotRecord& record : bucket) {
        if (record.vertex_rows == vertex_rows && record.pixel_rows == pixel_rows && (record.sources != nullptr) == (sources != nullptr) &&
            std::memcmp(record.cpu.get(), rows, count * 16u) == 0 &&
            (sources == nullptr || std::memcmp(record.sources.get(), sources, count * sizeof(NebulaModelRowSource)) == 0)) {
            return record.id;
        }
    }
    const std::uint32_t id = next_slot_++;
    // Compares read the rows back from the mapped page's copy kept here: the page is write-combined. The slot points
    // at this copy too (StaticSlot::cpu): it lives as long as the registries.
    SlotRecord record;
    record.vertex_rows = vertex_rows;
    record.pixel_rows = pixel_rows;
    record.id = id;
    record.cpu = std::make_unique<float[]>(std::max<std::size_t>(count, 1u) * 4u);
    std::memcpy(record.cpu.get(), rows, count * 16u);
    if (sources != nullptr) {
        record.sources = std::make_unique<NebulaModelRowSource[]>(std::max<std::size_t>(count, 1u));
        std::memcpy(record.sources.get(), sources, count * sizeof(NebulaModelRowSource));
    }
    place_slot(reinterpret_cast<const float (*)[4]>(record.cpu.get()), vertex_rows, pixel_rows, record.sources.get());
    bucket.push_back(std::move(record));
    return id;
}

std::uint32_t Registries::pipeline_register(const NebulaPipelineDesc& desc, const NebulaLayoutInput* inputs) {
    const std::uint64_t hash = pipeline_hash(desc, inputs);
    const std::lock_guard guard(lock_);
    auto& bucket = pipeline_by_hash_[hash];
    for (const std::uint32_t id : bucket) {
        if (same_pipeline(all_pipelines_[id], desc, inputs)) {
            return id;
        }
    }
    const std::uint32_t id = static_cast<std::uint32_t>(all_pipelines_.size());
    all_pipelines_.push_back(entry_of(desc, inputs));
    registered_pipelines_.store(static_cast<std::uint32_t>(all_pipelines_.size()), std::memory_order_release);
    incoming_.pipelines.push_back(all_pipelines_.back());
    bucket.push_back(id);
    return id;
}

// Pipelines.bin's format (nebula_frame_list.h NEBULA_PIPELINE_FILE_MAGIC).
void Registries::write_pipeline_list(const std::filesystem::path& path) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    const std::lock_guard guard(lock_);
    const auto put = [&out](const void* bytes, std::size_t size) { out.write(static_cast<const char*>(bytes), static_cast<std::streamsize>(size)); };
    const std::uint32_t count = static_cast<std::uint32_t>(all_pipelines_.size());
    const std::uint32_t reserved = 0u;
    put(NEBULA_PIPELINE_FILE_MAGIC, 8u);
    put(&count, 4u);
    put(&reserved, 4u);
    for (const PipelineEntry& entry : all_pipelines_) {
        const NebulaPipelineDesc& desc = entry.desc;
        put(&desc.vertex, 8u);
        put(&desc.pixel, 8u);
        put(&desc.state, 4u);
        put(&desc.input_count, 4u);
        put(&desc.position_stride, 4u);
        put(entry.inputs.data(), entry.inputs.size() * sizeof(NebulaLayoutInput));
    }
}

std::uint64_t Registries::make_serial() noexcept {
    return s_registries_made.fetch_add(1u, std::memory_order_relaxed) + 1u;
}

std::uint32_t Registries::texture_table(const NebulaFrameTexture* list, std::uint32_t count) {
    const std::size_t bytes = std::size_t{count} * sizeof(NebulaFrameTexture);
    const std::uint64_t hash = hash_textures(list, count);
    // Read before the lookup: a drop after it leaves this answer's memo unused, never wrong.
    const std::uint64_t dropped = tables_dropped_.load(std::memory_order_acquire);
    if (t_table_memos == nullptr) {
        t_table_memos = std::make_unique<std::array<TableMemo, kTableMemos>>();
    }
    TableMemo& memo = (*t_table_memos)[hash % kTableMemos];
    if (memo.hash == hash && memo.owner == serial_ && memo.dropped == dropped && memo.count == count &&
        (bytes == 0u || std::memcmp(memo.list, list, bytes) == 0)) {
        return memo.id;
    }
    std::uint32_t id = 0u;
    {
        const std::lock_guard guard(lock_);
        auto& bucket = table_by_hash_[hash];
        const auto found = std::find_if(bucket.begin(), bucket.end(), [&](const TableKey& key) {
            return key.count == count && std::memcmp(key.list.data(), list, bytes) == 0;
        });
        if (found != bucket.end()) {
            id = found->id;
        } else {
            id = next_table_++;
            TableKey& key = bucket.emplace_back();
            key.id = id;
            key.count = count;
            key.list.assign(list, list + count);
            index_table(key, hash);
            TextureTable& table = incoming_.tables.emplace_back();
            table.count = count;
            table.list = key.list;
        }
    }
    if (count <= kTableMemoTextures) {
        memo.hash = hash;
        memo.owner = serial_;
        memo.dropped = dropped;
        memo.id = id;
        memo.count = count;
        if (bytes != 0u) {
            std::memcpy(memo.list, list, bytes);
        }
    }
    return id;
}

RegistryOps Registries::take_ops() {
    const std::lock_guard guard(lock_);
    return std::exchange(incoming_, RegistryOps{});
}

void Registries::apply(RegistryOps& ops, std::uint64_t submitted_fence) {
    for (auto& [id, model] : ops.models) {
        if (models_.size() <= id) {
            models_.resize(id + 1u);
        }
        GpuModel& placed = models_[id];
        placed = std::move(model);
        placed.tables.joints = placed.joints.data();
        placed.tables.draw_matrices = placed.draw_matrices.data();
        placed.tables.envelopes = placed.envelopes.data();
        placed.tables.mixes = placed.mixes.data();
        placed.tables.inverse_binds = reinterpret_cast<const float (*)[4]>(placed.inverse_binds.data());
        for (const auto& [image, picture] : placed.clean) {
            clean_pictures_.add(image, picture);
        }
    }
    for (const auto& [id, mesh] : ops.meshes) {
        if (meshes_.size() <= id) {
            meshes_.resize(id + 1u);
        }
        meshes_[id] = mesh;
    }
    slots_.insert(slots_.end(), ops.slots.begin(), ops.slots.end());
    pipelines_.insert(pipelines_.end(), ops.pipelines.begin(), ops.pipelines.end());
    for (const TextureTable& table : ops.tables) {
        tables_.push_back(std::make_unique<TextureTable>(table));
    }
    // The last list has walked for good: what it freed retires now, at the work submitted so far.
    for (const std::uint32_t id : held_freed_models_) {
        const GpuModel& model = models_[id];
        retired_.push_back({submitted_fence, model.arena, id, model.first_mesh, model.mesh_count, model.arena_size != 0u,
                            model.arena_offset, model.arena_size});
        for (std::uint32_t m = 0; m < model.mesh_count; ++m) {
            meshes_[model.first_mesh + m].leaving = true;
        }
        for (const auto& [image, picture] : model.clean) {
            clean_pictures_.remove(image, picture);
        }
    }
    for (const std::uint32_t id : held_freed_meshes_) {
        GpuMesh& mesh = meshes_[id];
        retired_.push_back({submitted_fence, mesh.arena, 0u, id, 1u, mesh.arena_size != 0u, mesh.arena_offset, mesh.arena_size});
        mesh.leaving = true;
    }
    if (!held_freed_meshes_.empty()) {
        const std::lock_guard guard(lock_);
        for (const std::uint32_t id : held_freed_meshes_) {
            freed_live_meshes_.erase(id);
        }
    }
    held_freed_models_ = std::move(ops.freed_models);
    held_freed_meshes_ = std::move(ops.freed_meshes);
    ops = RegistryOps{};
}

void Registries::reclaim(std::uint64_t completed_fence) {
    if (retired_.empty()) {
        return;
    }
    const std::lock_guard guard(lock_);
    std::erase_if(retired_, [&](const Retired& retired) {
        if (retired.fence > completed_fence) {
            return false;
        }
        if (retired.has_geometry) {
            give_back(retired.arena, retired.arena_offset, retired.arena_size);
        }
        for (std::uint32_t m = 0; m < retired.mesh_count; ++m) {
            meshes_[retired.first_mesh + m] = GpuMesh{};
            if constexpr (rt::kRtCompiledIn) {
                rt::cooked_micromaps().erase(retired.first_mesh + m);  // the id is free for another mesh
                rt::pose_streams().erase(retired.first_mesh + m);
            }
        }
        if (retired.mesh_count != 0u) {
            free_mesh_runs_[retired.mesh_count].push_back(retired.first_mesh);
        }
        if (retired.model != 0u) {
            models_[retired.model] = GpuModel{};
            free_models_.push_back(retired.model);
        }
        return true;
    });
}

void Registries::index_table(const TableKey& key, std::uint64_t hash) {
    for (std::uint32_t i = 0; i < key.count; ++i) {
        const std::uint32_t texture = key.list[i].texture;
        if (std::any_of(key.list.begin(), key.list.begin() + i,
                        [&](const NebulaFrameTexture& earlier) { return earlier.texture == texture; })) {
            continue;  // named twice in the list: indexed once
        }
        std::vector<TableRef>& refs = tables_by_texture_[texture];
        // A list that has doubled sheds the tables dropped through another texture (amortized: each ref is looked at
        // once per doubling).
        if (refs.size() >= 16u && std::has_single_bit(refs.size())) {
            std::erase_if(refs, [&](const TableRef& ref) { return !table_listed(ref); });
        }
        refs.push_back({hash, key.id});
    }
}

bool Registries::table_listed(const TableRef& ref) const {
    const auto bucket = table_by_hash_.find(ref.hash);
    return bucket != table_by_hash_.end() &&
           std::any_of(bucket->second.begin(), bucket->second.end(), [&](const TableKey& key) { return key.id == ref.id; });
}

void Registries::forget_textures(std::span<const std::uint32_t> freed, std::vector<gpu::Table>& retired) {
    if (freed.empty()) {
        return;
    }
    std::vector<std::uint32_t> dropped;
    {
        const std::lock_guard guard(lock_);
        for (const std::uint32_t texture : freed) {
            const auto refs = tables_by_texture_.find(texture);
            if (refs == tables_by_texture_.end()) {
                continue;
            }
            for (const TableRef& ref : refs->second) {
                const auto bucket = table_by_hash_.find(ref.hash);
                if (bucket == table_by_hash_.end()) {
                    continue;
                }
                const auto key = std::find_if(bucket->second.begin(), bucket->second.end(),
                                              [&](const TableKey& k) { return k.id == ref.id; });
                if (key == bucket->second.end()) {
                    continue;  // dropped already, through another of its textures
                }
                dropped.push_back(key->id);
                bucket->second.erase(key);
                if (bucket->second.empty()) {
                    table_by_hash_.erase(bucket);
                }
            }
            tables_by_texture_.erase(refs);
        }
        if (!dropped.empty()) {
            tables_dropped_.fetch_add(1u, std::memory_order_release);
        }
    }
    for (const std::uint32_t id : dropped) {
        if (id < tables_.size() && tables_[id] != nullptr) {
            if (tables_[id]->list_place.valid()) {
                released_lists_.push_back(tables_[id]->list_place);
            }
            if (!tables_[id]->bound.has_target && tables_[id]->textures.ptr != 0u) {
                retired.push_back(tables_[id]->textures);
            }
            tables_[id].reset();
        }
    }
}

void Registries::retire_idle_tables(std::uint64_t frame, std::vector<gpu::Table>& retired, std::uint64_t idle_frames) {
    for (const std::unique_ptr<TextureTable>& entry : tables_) {
        TextureTable* const table = entry.get();
        if (table == nullptr || table->retired || frame < table->last_frame || frame - table->last_frame <= idle_frames) {
            continue;
        }
        // A table holding a target lives for one frame (texture_table_for): its set is the renderer's to recycle.
        if (!table->bound.has_target && table->textures.ptr != 0u) {
            retired.push_back(table->textures);
        }
        table->textures = {};
        table->samplers = {};
        table->bound = {};
        if (table->list_place.valid()) {
            released_lists_.push_back(table->list_place);
        }
        table->list_place = {};
        std::vector<std::uint32_t>().swap(table->list_pairs);
        table->lists = 0u;
        table->list_first = 0u;
        table->walk_stamp = ~0ull;
        table->textures_revision = ~0ull;
        table->samplers_generation = 0u;
        std::vector<std::uint32_t>().swap(table->sampler_slots);
        table->retired = true;
        ++table_retirements_;
    }
}

std::string Registries::bad_id(const NebulaFrameList& list) const {
    const auto past = [](const char* what, std::uint32_t id, std::size_t count) {
        return std::string(what) + " " + std::to_string(id) + " of " + std::to_string(count);
    };
    for (std::uint32_t i = 0; i < list.item_count; ++i) {
        const NebulaFrameItem& item = list.items[i];
        if ((item.flags & (NEBULA_ITEM_RING | NEBULA_ITEM_INSTANCES)) == 0u && item.mesh >= meshes_.size()) {
            return past("mesh", item.mesh, meshes_.size());
        }
        if (item.pipeline >= pipelines_.size()) {
            return past("pipeline", item.pipeline, pipelines_.size());
        }
    }
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        if (list.blocks[b].model != 0u && list.blocks[b].model >= models_.size()) {
            return past("model", list.blocks[b].model, models_.size());
        }
    }
    for (std::uint32_t c = 0; c < list.constants_count; ++c) {
        if (list.constants[c].slot != NEBULA_NONE32 && list.constants[c].slot >= slots_.size()) {
            return past("material slot", list.constants[c].slot, slots_.size());
        }
    }
    return {};
}

Registries::TableCounts Registries::table_counts() const noexcept {
    TableCounts counts;
    counts.retirements = table_retirements_;
    for (const std::unique_ptr<TextureTable>& table : tables_) {
        if (table != nullptr) {
            ++(table->retired ? counts.retired : counts.live);
        }
    }
    return counts;
}

std::span<const ao::ObjectSlot> Registries::object_slots(const GpuMesh& mesh) const noexcept {
    if (mesh.object_slots_count == 0u) {
        return {};
    }
    return std::span<const ao::ObjectSlot>(models_[mesh.model].object_slots)
        .subspan(mesh.object_slots_first, mesh.object_slots_count);
}

}  // namespace galaxy::render::core
