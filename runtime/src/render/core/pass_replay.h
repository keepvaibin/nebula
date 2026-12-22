// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// G2.8 (I-003, FRAME-MODEL 2.16 target 8): a draw pass recorded once per list, at the list's first picture, and replayed by
// its later pictures. A picture of a list differs from the list's other pictures in its rows (the compose pass writes them
// into the picture's own slice), its views, the materials blended at its t, its ring vertices, the target pictures its texture
// tables name and the zero stream's buffer; every one of these is an address an op holds, and the record keeps, beside the
// ops, which op holds which (ReplayFix). A later picture asks the walker for each one at its own t and writes it into the ops:
// no walk of the items, no culling, no pipeline or mesh lookups.
//
// Each API's own reuse of recorded commands was read first (Direct3D 12 bundles, Vulkan secondary command buffers, Metal
// indirect command buffers): each keeps the addresses a draw binds as they were recorded, and every draw here binds a view and
// a material of its own picture, so none of them replays a picture whose addresses moved. The ops are therefore kept as the
// walker's own plain words (draw_record.h) and handed to the encoder again: what a replay costs is a copy of a word per fix.
//
// What a record keeps is right at every t of its list:
// - an item is left out only when one of its view's side planes has its bound outside at both ends of the pair (t = 0 and
//   t = 1): the bound's centre moves on a line between them, so it is outside that plane all the way (culled_over_pair);
// - draws are joined into one only where their materials are the same at every t;
// - a pass whose order follows the picture's camera (a sort run) is not recorded: each picture walks it.
#include "render/core/draw_record.h"
#include "render/core/pass_cull.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace galaxy::render::core {

// What an op holds that a later picture names again.
enum class ReplayFixKind : std::uint8_t {
    View,         // a[0]: walk_view(index).address
    Material,     // a[0], a[1]: walk_material(index)
    RingVertices, // a[0]: the ring's vertices + index (the item's ring_at)
    RingBefore,   // a[0]: ring_item_before(index, the ring's vertices + extra)
    RingIndices,  // a[0]: the ring's indices
    Zero,         // a[0]: zero_stream(index)
    Arrays,       // the texture arrays of table record slot `index` (bindless)
    Tables,       // the bound tables of table record slot `index`
    Root,         // its DrawRoot's table and maps from table record slot `index`
    ShapePositions,  // a[0]: the kept shape item `index` is drawn from at this picture
    ShapeBefore,     // a[0]: where item `index`'s kept shape was on the picture before
};

struct ReplayFix {
    std::uint32_t op = 0u;
    ReplayFixKind kind = ReplayFixKind::View;
    std::uint32_t index = 0u;
    std::uint32_t extra = 0u;
};

// What a picture's resolver answers for one table: what the walker binds for it at this picture.
struct ReplayTable {
    gpu::TextureArrays arrays{};  // bindless
    gpu::Table textures{}, samplers{};  // bound tables
    std::uint32_t table = 0u, maps = 0u;  // DrawRoot::table and DrawRoot::maps
};

// The state a record was made under: a picture replays it only while all of it holds.
struct ReplayKey {
    std::uint64_t list = 0u, before = 0u;  // the lists' serials (ListData::serial; 0: none before)
    unsigned width = 0u, height = 0u;      // the frame map the pass draws in
    float sx = 0.0f, sy = 0.0f;
    unsigned variant = 0u;                 // the renderer's scene variant (the pipelines' target form)
    std::uint32_t settings = 0u;           // the pipelines' settings
    std::uint32_t flags = 0u;              // the walk's switches (RenderCore::replay_flags)
    float detail = 0.0f;                   // the eased detail level the far scenery's fades were chosen at (G10.15)
    // The tracer's say over the walk (RenderCore::rt_replay_state): the draws it leaves out, holds or redraws, and whether
    // its clear layer is still to be drawn. A record made as the tracer hid a beam, a sheet of water or the player's
    // stencil marks replayed the same once it stopped (tracing turned off, Clear off, the reference) or hid others (C5).
    std::uint64_t rt = 0u;
    [[nodiscard]] bool operator==(const ReplayKey&) const noexcept = default;
};

struct PassReplay {
    bool held = false;      // a record stands for this pass
    ReplayKey key{};
    gpu::DrawRecorder ops;
    std::vector<ReplayFix> fixes;
    std::vector<std::uint32_t> tables;   // the texture tables named, each once (ReplayFix::index of the table kinds)
    std::vector<std::uint32_t> states;   // the pipeline states drawn, each once (the renderer's note_scene_draw)
    struct Occluder {
        std::uint32_t block = 0u;
        std::uint32_t mesh = 0u;
    };
    std::vector<Occluder> occluders;     // the reflection's occlusion objects, in the order added
    std::uint32_t culled = 0u;           // the items left out
};

// The record's ops with this picture's addresses: `resolve` answers each kind (view(i), material(i, vertex, pixel),
// ring_vertices(), ring_before(item, own), ring_indices(), zero(bytes), table(slot)), and every Rows op takes the picture's
// rows and instance table.
template <class Resolve>
void patch_replay(PassReplay& replay, gpu::Address rows, gpu::Address instances, Resolve& resolve) {
    std::vector<gpu::DrawOp>& ops = replay.ops.patchable_ops();
    for (gpu::DrawOp& op : ops) {
        if (op.kind == gpu::DrawOp::Kind::Rows) {
            op.a[0] = rows;
            op.a[1] = instances;
        }
    }
    for (const ReplayFix& fix : replay.fixes) {
        gpu::DrawOp& op = ops[fix.op];
        switch (fix.kind) {
        case ReplayFixKind::View:
            op.a[0] = resolve.view(fix.index);
            break;
        case ReplayFixKind::Material:
            resolve.material(fix.index, op.a[0], op.a[1]);
            break;
        case ReplayFixKind::RingVertices:
            op.a[0] = resolve.ring_vertices() + fix.index;
            break;
        case ReplayFixKind::RingBefore:
            op.a[0] = resolve.ring_before(fix.index, resolve.ring_vertices() + fix.extra);
            break;
        case ReplayFixKind::RingIndices:
            op.a[0] = resolve.ring_indices();
            break;
        case ReplayFixKind::ShapePositions:
            op.a[0] = resolve.shape_positions(fix.index);
            break;
        case ReplayFixKind::ShapeBefore:
            op.a[0] = resolve.shape_before(fix.index);
            break;
        case ReplayFixKind::Zero:
            op.a[0] = resolve.zero(fix.index);
            break;
        case ReplayFixKind::Arrays: {
            const ReplayTable& t = resolve.table(fix.index);
            op.a[0] = t.arrays.textures.ptr;
            op.a[1] = t.arrays.samplers.ptr;
            op.a[2] = t.arrays.lists;
            op.a[3] = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(t.arrays.heap));
            break;
        }
        case ReplayFixKind::Tables: {
            const ReplayTable& t = resolve.table(fix.index);
            op.a[0] = t.textures.ptr;
            op.a[1] = t.samplers.ptr;
            break;
        }
        case ReplayFixKind::Root: {
            const ReplayTable& t = resolve.table(fix.index);
            gpu::DrawRoot root;
            std::memcpy(&root, op.w, sizeof(root));
            root.table = t.table;
            root.maps = t.maps;
            std::memcpy(op.w, &root, sizeof(root));
            break;
        }
        }
    }
}

}  // namespace galaxy::render::core
