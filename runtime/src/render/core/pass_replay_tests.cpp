// G2.8 (I-003): the recorded pass's two rules, checked against what a picture does.
// 1. An item a record leaves out is outside the view at every t of the pair: cameras turning and moving as camera_at moves
//    them (slerp of the turn, the eye on a line), spheres around them, each culled one checked at 257 moments of the pair.
//    Without the stray (path_stray) some culled sphere is seen between the ends: the check would catch a record that left
//    it out.
// 2. A replay names the picture's own addresses: every kind of fix is written, and nothing else in the ops is.
#include "render/core/pass_replay.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <random>

namespace {

using galaxy::render::core::culled_over_pair;
using galaxy::render::core::PassReplay;
using galaxy::render::core::path_stray;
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

using Quat = std::array<double, 4>;  // x, y, z, w
using Mat3 = std::array<double, 9>;

Quat axis_angle(const double* axis, double angle) {
    const double s = std::sin(angle * 0.5);
    return {axis[0] * s, axis[1] * s, axis[2] * s, std::cos(angle * 0.5)};
}
Quat multiply(const Quat& a, const Quat& b) {
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
Mat3 matrix(const Quat& q) {
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    return {1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),
            2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
            2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y)};
}
// camera_at's turn: the slerp between the ends' rotations.
Quat slerp(const Quat& a, const Quat& b, double t) {
    double dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    Quat bb = b;
    if (dot < 0) {
        dot = -dot;
        for (double& v : bb) v = -v;
    }
    dot = std::min(dot, 1.0);
    const double theta = std::acos(dot);
    double wa = 1 - t, wb = t;
    if (theta > 1e-9) {
        wa = std::sin((1 - t) * theta) / std::sin(theta);
        wb = std::sin(t * theta) / std::sin(theta);
    }
    Quat q{};
    double norm = 0;
    for (unsigned i = 0; i < 4u; ++i) {
        q[i] = a[i] * wa + bb[i] * wb;
        norm += q[i] * q[i];
    }
    for (double& v : q) v /= std::sqrt(norm);
    return q;
}
// The eye's space: R (p - e).
void to_eye(const Quat& q, const double* eye, const double* p, float* out) {
    const Mat3 r = matrix(q);
    const double d[3] = {p[0] - eye[0], p[1] - eye[1], p[2] - eye[2]};
    for (unsigned i = 0; i < 3u; ++i) {
        out[i] = static_cast<float>(r[i * 3] * d[0] + r[i * 3 + 1] * d[1] + r[i * 3 + 2] * d[2]);
    }
}

// Rule 1. `use_stray`: false is the planted fault (the record's test with the stray left out).
int culled_seen(bool use_stray, int& culled_count) {
    std::mt19937 random(0x6228u);
    std::uniform_real_distribution<double> unit(-1.0, 1.0);
    std::uniform_real_distribution<double> part(0.0, 1.0);
    // A perspective view's side planes as prepare_walk makes them (x and y against w = -z, with the slack).
    const float a = 1.2f, c = 2.0f;
    const float xs = a * 0.01f + 0.01f, ys = c * 0.01f + 0.01f;
    const float sides[4][3] = {{a, 0.0f, -1.0f - xs}, {-a, 0.0f, -1.0f - xs}, {0.0f, c, -1.0f - ys}, {0.0f, -c, -1.0f - ys}};
    float planes[16];
    for (unsigned k = 0; k < 4u; ++k) {
        planes[k * 4] = sides[k][0];
        planes[k * 4 + 1] = sides[k][1];
        planes[k * 4 + 2] = sides[k][2];
        planes[k * 4 + 3] = std::sqrt(sides[k][0] * sides[k][0] + sides[k][1] * sides[k][1] + sides[k][2] * sides[k][2]);
    }
    int seen = 0;
    culled_count = 0;
    for (int n = 0; n < 100000; ++n) {
        double axis[3] = {unit(random), unit(random), unit(random)};
        const double length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]) + 1e-12;
        for (double& v : axis) v /= length;
        double axis2[3] = {unit(random), unit(random), unit(random)};
        const double length2 = std::sqrt(axis2[0] * axis2[0] + axis2[1] * axis2[1] + axis2[2] * axis2[2]) + 1e-12;
        for (double& v : axis2) v /= length2;
        const double turn = part(random) * 0.8;  // up to 46 degrees in one step
        const Quat q0 = axis_angle(axis2, part(random) * 6.283);
        const Quat q1 = multiply(axis_angle(axis, turn), q0);
        const double move = part(random) * part(random) * 40.0;
        const double e0[3] = {unit(random) * 5, unit(random) * 5, unit(random) * 5};
        const double e1[3] = {e0[0] + unit(random) * move, e0[1] + unit(random) * move, e0[2] + unit(random) * move};
        const double moved = std::sqrt((e1[0] - e0[0]) * (e1[0] - e0[0]) + (e1[1] - e0[1]) * (e1[1] - e0[1]) +
                                       (e1[2] - e0[2]) * (e1[2] - e0[2]));
        const double p[3] = {unit(random) * 120, unit(random) * 120, unit(random) * 120};
        const float radius = static_cast<float>(part(random) * part(random) * 20.0);
        float c0[3], c1[3];
        to_eye(q0, e0, p, c0);
        to_eye(q1, e1, p, c1);
        const float farthest = std::max(std::sqrt(c0[0] * c0[0] + c0[1] * c0[1] + c0[2] * c0[2]),
                                   std::sqrt(c1[0] * c1[0] + c1[1] * c1[1] + c1[2] * c1[2]));
        // The turn as the walker takes it from CameraMotion (turn_degrees, the angle between the ends' rotations).
        double dot = 0;
        for (unsigned i = 0; i < 4u; ++i) dot += q0[i] * q1[i];
        const float turned = static_cast<float>(2.0 * std::acos(std::min(1.0, std::fabs(dot))));
        const float stray = use_stray ? path_stray(turned, static_cast<float>(moved), farthest) : 0.0f;
        if (!culled_over_pair(planes, c0, c1, radius, stray)) {
            continue;
        }
        ++culled_count;
        // Culled: outside the view (one plane or another) at every moment of the pair.
        for (int s = 0; s <= 256; ++s) {
            const double t = s / 256.0;
            const Quat q = slerp(q0, q1, t);
            const double e[3] = {e0[0] + (e1[0] - e0[0]) * t, e0[1] + (e1[1] - e0[1]) * t, e0[2] + (e1[2] - e0[2]) * t};
            float at[3];
            to_eye(q, e, p, at);
            bool outside = false;
            for (unsigned k = 0; k < 4u && !outside; ++k) {
                outside = galaxy::render::core::outside_plane(planes + k * 4u, at, radius);
            }
            if (!outside) {
                ++seen;
                break;
            }
        }
    }
    return seen;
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
    int culled = 0;
    const int seen = culled_seen(true, culled);
    std::printf("pass replay: %d culled over the pair, %d seen between the ends\n", culled, seen);
    check(culled > 1000, "the pairs cull enough spheres to check the rule");
    check(seen == 0, "a sphere culled over the pair is outside the view at every moment of it");
    int culled_plain = 0;
    const int seen_plain = culled_seen(false, culled_plain);
    std::printf("pass replay without the stray: %d culled, %d seen between the ends\n", culled_plain, seen_plain);
    check(seen_plain > 0, "the ends alone are not enough: the stray is what keeps a culled sphere unseen");
    patch_check();
    if (g_failures != 0) {
        std::fprintf(stderr, "pass replay: %d failed\n", g_failures);
        return 1;
    }
    std::printf("pass replay: passed\n");
    return 0;
}
