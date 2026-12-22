// G2.8 (I-003): a replay names the picture's own addresses (pass_replay.h): every kind of fix is written, and nothing
// else in the ops is. The culling rule's test is pass_cull_tests.cpp.
#include "render/core/pass_replay.h"

#include <cstdio>
#include <cstring>

namespace {

using galaxy::render::core::PassReplay;
using galaxy::render::core::ReplayFix;
using galaxy::render::core::ReplayFixKind;
using galaxy::render::core::ReplayTable;
namespace gpu = galaxy::render::gpu;

int g_failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        ++g_failures;
        std::fprintf(stderr, "FAILED: %s\n", what);
    }
}

// Rule 2: a record of three draws (a mesh draw, a ring draw with its motion stream, an indexed ring draw) and every fix.
struct Resolve {
    ReplayTable tables[2];
    gpu::Address view(std::uint32_t i) { return 0x1000u + i; }
    void material(std::uint32_t i, std::uint64_t& vertex, std::uint64_t& pixel) {
        vertex = 0x2000u + i;
        pixel = 0x3000u + i;
    }
    gpu::Address ring_vertices() { return 0x40000u; }
    gpu::Address ring_before(std::uint32_t item, gpu::Address own) { return own + 0x100000u + item; }
    gpu::Address ring_indices() { return 0x50000u; }
    gpu::Address shape_positions(std::uint32_t item) { return 0x70000u + item; }
    gpu::Address shape_before(std::uint32_t item) { return 0x80000u + item; }
    gpu::Address zero(std::uint32_t bytes) { return 0x60000u + bytes; }
    const ReplayTable& table(std::uint32_t slot) { return tables[slot]; }
};

void patch_check() {
    PassReplay replay;
    replay.ops.begin(~0u);
    auto fix = [&](ReplayFixKind kind, std::uint32_t index, std::uint32_t extra = 0u) {
        replay.fixes.push_back(ReplayFix{static_cast<std::uint32_t>(replay.ops.ops().size() - 1u), kind, index, extra});
    };
    replay.ops.set_rows(0x10u, 0x20u);
    replay.ops.set_draw_aux(0u);
    replay.ops.set_view(0xAAu);
    fix(ReplayFixKind::View, 3u);
    replay.ops.set_material(0xBBu, 0xCCu);
    fix(ReplayFixKind::Material, 7u);
    gpu::TextureArrays arrays;
    arrays.lists = 0xDDu;
    replay.ops.set_texture_arrays(arrays);
    fix(ReplayFixKind::Arrays, 1u);
    gpu::DrawRoot root;
    root.first_instance = 5u;
    root.table = 9u;
    root.maps = 10u;
    replay.ops.set_root(root);
    fix(ReplayFixKind::Root, 1u);
    replay.ops.set_stream(0u, {0x7777u, 64u, 12u});  // a mesh's own stream: not a fix
    replay.ops.set_stream(5u, {0xEEu, 16u, 0u});
    fix(ReplayFixKind::Zero, 16u);
    replay.ops.draw_indexed(36u, 2u, 0u, 0);
    replay.ops.set_draw_aux(1u);  // a new chunk: its rows op too
    replay.ops.set_stream(0u, {0xF0u, 64u, 16u});
    fix(ReplayFixKind::RingVertices, 32u);
    replay.ops.set_stream(1u, {0xF1u, 64u, 16u});
    fix(ReplayFixKind::RingBefore, 4u, 32u);
    replay.ops.set_indices(0xF2u, 12u, 4u);
    fix(ReplayFixKind::RingIndices, 0u);
    // A bound table's op (recorded by set_tables where the renderer has bound tables; this build has none of them).
    gpu::TextureArrays bound;
    bound.textures.ptr = 0x91u;
    bound.samplers.ptr = 0x92u;
    replay.ops.set_texture_arrays(bound);
    replay.ops.patchable_ops().back().kind = gpu::DrawOp::Kind::Tables;
    fix(ReplayFixKind::Tables, 0u);
    replay.ops.draw_indexed(3u, 1u, 0u, 0);
    replay.ops.finish();

    Resolve resolve;
    resolve.tables[0].textures.ptr = 0xA0u;
    resolve.tables[0].samplers.ptr = 0xA1u;
    resolve.tables[1].arrays.lists = 0xB0u;
    resolve.tables[1].arrays.textures.ptr = 0xB1u;
    resolve.tables[1].table = 41u;
    resolve.tables[1].maps = 42u;
    galaxy::render::core::patch_replay(replay, 0x111u, 0x222u, resolve);

    const auto& ops = replay.ops.ops();
    int rows = 0;
    for (const gpu::DrawOp& op : ops) {
        if (op.kind == gpu::DrawOp::Kind::Rows) {
            ++rows;
            check(op.a[0] == 0x111u && op.a[1] == 0x222u, "every chunk's rows op takes the picture's rows and instance table");
        }
    }
    check(rows == 2, "two chunks, two rows ops");
    const auto at = [&](std::uint32_t n) -> const gpu::DrawOp& { return ops[replay.fixes[n].op]; };
    check(at(0).a[0] == 0x1003u, "the view is the picture's");
    check(at(1).a[0] == 0x2007u && at(1).a[1] == 0x3007u, "the material is the picture's");
    check(at(2).a[2] == 0xB0u && at(2).a[0] == 0xB1u, "the texture arrays are the picture's");
    gpu::DrawRoot patched;
    std::memcpy(&patched, at(3).w, sizeof(patched));
    check(patched.table == 41u && patched.maps == 42u && patched.first_instance == 5u,
          "the root takes the picture's table and maps and keeps its instance");
    check(at(4).a[0] == 0x60010u, "the zero stream is the picture's");
    check(at(5).a[0] == 0x40020u, "the ring's vertices are the picture's");
    check(at(6).a[0] == 0x40020u + 0x100000u + 4u, "the ring's vertices before are the picture's");
    check(at(7).a[0] == 0x50000u, "the ring's indices are the picture's");
    check(at(8).a[0] == 0xA0u && at(8).a[1] == 0xA1u, "the bound tables are the picture's");
    bool mesh_kept = false;
    for (const gpu::DrawOp& op : ops) {
        mesh_kept = mesh_kept || (op.kind == gpu::DrawOp::Kind::Stream && op.a[0] == 0x7777u);
    }
    check(mesh_kept, "a mesh's own stream is left as recorded");
}

}  // namespace

int main() {
    patch_check();
    if (g_failures != 0) {
        std::fprintf(stderr, "pass replay: %d failed\n", g_failures);
        return 1;
    }
    std::printf("pass replay: passed\n");
    return 0;
}
