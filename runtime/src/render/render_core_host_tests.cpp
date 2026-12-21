// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The host's frame core over synthetic frames: compose's rows, pairing by identity, joints between two frames. No GPU.
#include "render/core/compose.h"
#include "render/core/compose_reference.h"
#include "render/core/frame_core.h"

#include "galaxy/render/render_core.h"

#include <nebula_frame_list.h>
#include <nebula_model.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <new>
#include <vector>

// The largest single allocation while `g_watch_allocations` is set (P-343: the block table's size is checked by it).
namespace {
bool g_watch_allocations = false;
std::size_t g_largest_allocation = 0;
}  // namespace

void* operator new(std::size_t bytes) {
    if (g_watch_allocations && bytes > g_largest_allocation) {
        g_largest_allocation = bytes;
    }
    if (void* const block = std::malloc(bytes != 0u ? bytes : 1u)) {
        return block;
    }
    throw std::bad_alloc();
}

void operator delete(void* block) noexcept {
    std::free(block);
}

void operator delete(void* block, std::size_t) noexcept {
    std::free(block);
}

using namespace galaxy::render;
using namespace galaxy::render::core;
using namespace galaxy::render::core::reference;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

bool close_to(float a, float b, float eps = 1e-4f) {
    return std::fabs(a - b) <= eps * (1.0f + std::fabs(a) + std::fabs(b));
}

bool same_rows(const float (*a)[4], const float (*b)[4], unsigned rows, float eps = 1e-4f) {
    for (unsigned r = 0; r < rows; ++r) {
        for (unsigned c = 0; c < 4u; ++c) {
            if (!close_to(a[r][c], b[r][c], eps)) {
                return false;
            }
        }
    }
    return true;
}

using Rows = std::array<std::array<float, 4>, 3>;

Rows rotation_y(float radians, float tx, float ty, float tz, float scale = 1.0f) {
    const float c = std::cos(radians) * scale, s = std::sin(radians) * scale;
    return {{{c, 0.0f, s, tx}, {0.0f, scale, 0.0f, ty}, {-s, 0.0f, c, tz}}};
}

const float (*as_rows(const Rows& r))[4] {
    return reinterpret_cast<const float (*)[4]>(r.data());
}

void test_compose_joints_under_camera() {
    const std::array<Rows, 2> joints{rotation_y(0.3f, 10.0f, 20.0f, 30.0f), rotation_y(-0.7f, 1.0f, 2.0f, 3.0f, 2.0f)};
    const Rows view = rotation_y(0.5f, -100.0f, 0.0f, -500.0f);
    const std::uint32_t scale_free = 1u;  // joint 0 without scale, joint 1 scaled

    ComposeInput in;
    in.joints = reinterpret_cast<const float (*)[4]>(joints.data());
    in.scale_flags = &scale_free;
    in.joint_count = 2u;
    in.view = as_rows(view);

    std::array<std::array<float, 4>, 2u * kRowsPerMatrix> out{};
    compose_rows(in, reinterpret_cast<float (*)[4]>(out.data()));

    float expected[3][4];
    concat34(as_rows(view), as_rows(joints[0]), expected);
    check(same_rows(reinterpret_cast<const float (*)[4]>(out.data()), expected, 3u), "a joint's place is camera * joint");
    for (unsigned r = 0; r < 3u; ++r) {
        for (unsigned c = 0; c < 3u; ++c) {
            check(out[3u + r][c] == expected[r][c], "a scale-free joint's normal rows are its place");
        }
    }
    // A scaled joint's normal rows are the inverse transpose: normal rows dot place rows give the identity.
    const auto* place = out.data() + kRowsPerMatrix;
    const auto* normal = place + 3u;
    for (unsigned a = 0; a < 3u; ++a) {
        for (unsigned b = 0; b < 3u; ++b) {
            const float d = place[a][0] * normal[b][0] + place[a][1] * normal[b][1] + place[a][2] * normal[b][2];
            check(close_to(d, a == b ? 1.0f : 0.0f), "a scaled joint's normal rows invert its place");
        }
    }

    std::array<std::array<float, 4>, 2u * kRowsPerMatrix> world{};
    compose_world_rows(in, reinterpret_cast<float (*)[4]>(world.data()));
    check(same_rows(reinterpret_cast<const float (*)[4]>(world.data()), as_rows(joints[0]), 3u),
          "world rows have no camera");
}

void test_compose_envelope_and_billboard() {
    const std::array<Rows, 2> joints{rotation_y(0.0f, 10.0f, 0.0f, 0.0f), rotation_y(0.0f, 30.0f, 0.0f, 0.0f)};
    const std::array<Rows, 2> inverse{rotation_y(0.0f, 0.0f, 0.0f, 0.0f), rotation_y(0.0f, 0.0f, 0.0f, 0.0f)};
    const std::uint32_t scale_free = 3u;
    const NebulaModelDrawMatrix matrices[2]{{1u, 0u}, {0u, 1u}};
    const NebulaModelEnvelope envelopes[1]{{0u, 2u}};
    const NebulaModelMix mixes[2]{{0u, 0.25f}, {1u, 0.75f}};
    std::array<NebulaModelJoint, 2> model_joints{};
    model_joints[1].billboard = 1u;

    ModelTables tables;
    tables.joints = model_joints.data();
    tables.draw_matrices = matrices;
    tables.envelopes = envelopes;
    tables.mixes = mixes;
    tables.inverse_binds = reinterpret_cast<const float (*)[4]>(inverse.data());
    tables.draw_matrix_count = 2u;
    tables.joint_count = 2u;
    tables.has_billboard = true;

    ComposeInput in;
    in.joints = reinterpret_cast<const float (*)[4]>(joints.data());
    in.scale_flags = &scale_free;
    in.model = &tables;
    in.joint_count = 2u;
    check(draw_matrices_of(in) == 2u, "a model's draw matrices count");

    std::array<std::array<float, 4>, 2u * kRowsPerMatrix> out{};
    compose_rows(in, reinterpret_cast<float (*)[4]>(out.data()));
    check(close_to(out[0][3], 25.0f), "an envelope mixes its joints by weight");
    check(close_to(out[0][0], 1.0f), "an envelope of equal rotations keeps it");

    const auto* board = out.data() + kRowsPerMatrix;
    check(close_to(board[0][0], 1.0f) && board[0][1] == 0.0f && board[0][2] == 0.0f && board[1][0] == 0.0f &&
              close_to(board[1][1], 1.0f) && board[2][0] == 0.0f && close_to(board[2][2], 1.0f),
          "a billboard's place faces the eye, keeping its scale");
    check(close_to(board[0][3], 30.0f), "a billboard keeps its position");
}

// Envelopes sharing joints read each joint's product from the scratch: the same bits as making it at every mix, for the
// eye rows and then the world rows on the same scratch (as the walker calls them).
void test_compose_envelope_products_shared() {
    const std::array<Rows, 3> joints{rotation_y(0.3f, 10.0f, -4.0f, 7.0f), rotation_y(-1.1f, 3.0f, 2.0f, -9.0f, 1.7f),
                                     rotation_y(2.4f, -6.0f, 5.0f, 1.0f, 0.6f)};
    const std::array<Rows, 3> inverse{rotation_y(-0.2f, 1.0f, 0.5f, -2.0f), rotation_y(0.9f, -3.0f, 0.0f, 4.0f, 0.8f),
                                      rotation_y(-2.0f, 0.25f, -1.5f, 3.0f, 1.3f)};
    const Rows view = rotation_y(0.7f, -40.0f, 12.0f, -300.0f);
    const std::uint32_t scale_free = 1u;
    const NebulaModelDrawMatrix matrices[4]{{1u, 0u}, {1u, 1u}, {0u, 2u}, {1u, 2u}};
    const NebulaModelEnvelope envelopes[3]{{0u, 2u}, {2u, 3u}, {5u, 2u}};
    const NebulaModelMix mixes[7]{{0u, 0.375f}, {1u, 0.625f}, {1u, 0.2f}, {2u, 0.3f}, {0u, 0.5f}, {2u, 0.9f}, {1u, 0.1f}};
    std::array<NebulaModelJoint, 3> model_joints{};

    ModelTables tables;
    tables.joints = model_joints.data();
    tables.draw_matrices = matrices;
    tables.envelopes = envelopes;
    tables.mixes = mixes;
    tables.inverse_binds = reinterpret_cast<const float (*)[4]>(inverse.data());
    tables.draw_matrix_count = 4u;
    tables.joint_count = 3u;
    tables.has_weighted = true;

    ComposeInput plain;
    plain.joints = reinterpret_cast<const float (*)[4]>(joints.data());
    plain.scale_flags = &scale_free;
    plain.model = &tables;
    plain.joint_count = 3u;
    plain.view = as_rows(view);
    ComposeInput shared = plain;
    std::array<float, 3u * 12u> skin{};
    std::array<std::uint8_t, 3u> made{};
    shared.skin = reinterpret_cast<float (*)[4]>(skin.data());
    shared.skin_made = made.data();

    std::array<std::array<float, 4>, 4u * kRowsPerMatrix> a{}, b{};
    compose_rows(plain, reinterpret_cast<float (*)[4]>(a.data()));
    compose_rows(shared, reinterpret_cast<float (*)[4]>(b.data()));
    check(std::memcmp(a.data(), b.data(), sizeof(a)) == 0, "shared joint products give an envelope's eye rows bit for bit");
    check(made[0] == 1u && made[1] == 1u && made[2] == 1u, "every mixed joint's product is made");
    compose_world_rows(plain, reinterpret_cast<float (*)[4]>(a.data()));
    compose_world_rows(shared, reinterpret_cast<float (*)[4]>(b.data()));
    check(std::memcmp(a.data(), b.data(), sizeof(a)) == 0, "the world rows read the eye rows' products bit for bit");
}

struct ListStore {
    std::vector<Rows> joints;
    std::uint32_t scale_free = 0xFFFFFFFFu;
    std::vector<NebulaFrameBlock> blocks;
    std::vector<NebulaFrameItem> items;
    std::vector<NebulaFrameCamera> cameras;
    std::array<NebulaFrameView, 1> views{};
    std::array<NebulaFrameConstants, 1> constants{};
    NebulaFrameList list{};
    ListData data;

    void finish() {
        list.blocks = blocks.data();
        list.block_count = static_cast<std::uint32_t>(blocks.size());
        list.items = items.data();
        list.item_count = static_cast<std::uint32_t>(items.size());
        list.cameras = cameras.data();
        list.camera_count = static_cast<std::uint32_t>(cameras.size());
        list.views = views.data();
        list.view_count = 1u;
        list.constants = constants.data();
        list.constants_count = 1u;
        data.list = &list;
    }
};

NebulaFrameBlock block_of(const Rows& joint, const std::uint32_t* scale, std::uint32_t slot, std::uint32_t generation) {
    NebulaFrameBlock block{};
    block.joints = as_rows(joint);
    block.scale_flags = scale;
    block.joint_count = 1u;
    block.slot = slot;
    block.generation = generation;
    block.camera = 0u;
    block.normals_from = NEBULA_NONE32;
    return block;
}

NebulaFrameItem item_of(std::uint32_t block, std::uint32_t slot, std::uint32_t generation, std::uint32_t part) {
    NebulaFrameItem item{};
    item.block = block;
    item.slot = slot;
    item.generation = generation;
    item.part = part;
    item.light_set = NEBULA_NONE32;
    return item;
}

void fill_camera(ListStore& store, const Rows& view) {
    NebulaFrameCamera camera{};
    std::memcpy(camera.view, view.data(), sizeof(camera.view));
    camera.role = NEBULA_CAMERA_SCENE;
    store.cameras.push_back(camera);
}

void test_pairing_by_identity() {
    ListStore before, now;
    before.joints = {rotation_y(0.0f, 0.0f, 0.0f, 0.0f), rotation_y(0.0f, 100.0f, 0.0f, 0.0f)};
    now.joints = {rotation_y(0.0f, 500.0f, 0.0f, 0.0f), rotation_y(0.0f, 10.0f, 0.0f, 0.0f), rotation_y(0.0f, 900.0f, 0.0f, 0.0f)};
    const Rows view = rotation_y(0.0f, 0.0f, 0.0f, -1000.0f);
    fill_camera(before, view);
    fill_camera(now, view);

    before.blocks = {block_of(before.joints[0], &before.scale_free, 7u, 1u), block_of(before.joints[1], &before.scale_free, 9u, 1u)};
    // A different order; slot 7 came back as a new life, so it isn't the same actor.
    now.blocks = {block_of(now.joints[0], &now.scale_free, 9u, 1u), block_of(now.joints[1], &now.scale_free, 7u, 1u),
                  block_of(now.joints[2], &now.scale_free, 7u, 2u)};
    before.items = {item_of(0u, 7u, 1u, 0u), item_of(1u, 9u, 1u, 0u), item_of(1u, 9u, 1u, 0u)};
    now.items = {item_of(1u, 7u, 1u, 0u), item_of(0u, 9u, 1u, 0u), item_of(0u, 9u, 1u, 0u), item_of(2u, 7u, 2u, 0u)};
    before.finish();
    now.finish();
    before.data.serial = 1u;
    now.data.serial = 2u;

    Pairing pairing;
    pairing.pair(before.data, nullptr);
    pairing.pair(now.data, &before.data);

    check(now.data.block_before[0] == 1u, "a block pairs by slot, wherever it is in the list");
    check(now.data.block_before[1] == 0u, "a block pairs by slot and generation");
    check(now.data.block_before[2] == NEBULA_NONE32, "a new generation has no pair");
    check(now.data.item_before[0] == 0u, "an item pairs by identity");
    check(now.data.item_before[1] == 1u && now.data.item_before[2] == 2u, "same identities pair nth with nth");
    check(now.data.item_before[3] == NEBULA_NONE32, "an item of a new generation has no pair");
    check(now.data.camera_before[0] == 0u, "cameras pair by role");
}

// P-343: a slot is an id a model takes once (Frame::newSlot), so slots run into the billions over a session; the block
// table holds the last list's blocks, not one entry a slot (indexed by slot, slot 4,000,000,000 asked for 32 GB).
void test_blocks_pair_by_slots_of_any_size() {
    ListStore before, now;
    before.joints = {rotation_y(0.0f, 0.0f, 0.0f, 0.0f), rotation_y(0.0f, 1.0f, 0.0f, 0.0f), rotation_y(0.0f, 2.0f, 0.0f, 0.0f)};
    now.joints = before.joints;
    const Rows view = rotation_y(0.0f, 0.0f, 0.0f, -1000.0f);
    fill_camera(before, view);
    fill_camera(now, view);
    before.blocks = {block_of(before.joints[0], &before.scale_free, 4000000000u, 1u),
                     block_of(before.joints[1], &before.scale_free, 9u, 1u),
                     block_of(before.joints[2], &before.scale_free, 4000000000u, 1u)};
    now.blocks = {block_of(now.joints[0], &now.scale_free, 9u, 1u), block_of(now.joints[1], &now.scale_free, 4000000000u, 1u),
                  block_of(now.joints[2], &now.scale_free, 4000000000u, 1u)};
    before.items = {item_of(0u, 9u, 1u, 0u)};
    now.items = {item_of(0u, 9u, 1u, 0u)};
    before.finish();
    now.finish();
    before.data.serial = 1u;
    now.data.serial = 2u;
    Pairing pairing;
    g_largest_allocation = 0u;
    g_watch_allocations = true;
    pairing.pair(now.data, &before.data);
    g_watch_allocations = false;
    check(g_largest_allocation < (std::size_t{1} << 20u), "pairing three blocks takes no allocation of 1 MB, whatever their slots");
    check(now.data.block_before[0] == 1u, "a block of a small slot pairs beside slot 4,000,000,000");
    check(now.data.block_before[1] == 0u && now.data.block_before[2] == 2u, "blocks of slot 4,000,000,000 pair nth with nth");

    // A session's run of lists, models new in every one (slots ever higher, as stage after stage makes them, to
    // 3,500,000,000): each pairs with the one before and with nothing of an earlier list (the table's stamp).
    std::uint32_t slot = 1u;
    ListStore lists[2];
    for (std::uint32_t n = 0; n < 70000u; ++n) {
        ListStore& next = lists[n % 2u];
        ListStore& last = lists[(n + 1u) % 2u];
        next = ListStore{};
        next.joints = {rotation_y(0.0f, 0.0f, 0.0f, 0.0f), rotation_y(0.0f, 1.0f, 0.0f, 0.0f)};
        fill_camera(next, view);
        const std::uint32_t kept = slot;
        slot += 50000u;
        next.blocks = {block_of(next.joints[0], &next.scale_free, kept, 1u), block_of(next.joints[1], &next.scale_free, slot, 1u)};
        next.items = {item_of(0u, kept, 1u, 0u)};
        next.finish();
        next.data.serial = n + 1u;
        pairing.pair(next.data, n == 0u ? nullptr : &last.data);
        if (n != 0u && (next.data.block_before[0] != 1u || next.data.block_before[1] != NEBULA_NONE32)) {
            check(false, "a run of lists of new slots pairs each with the one before only");
            return;
        }
    }
    check(true, "a run of lists of new slots pairs each with the one before only");
}

void test_wide_identity_parts_do_not_alias_generations() {
    ListStore before, now;
    before.joints = {rotation_y(0.0f, 0.0f, 0.0f, 0.0f)};
    now.joints = before.joints;
    before.blocks = {block_of(before.joints[0], &before.scale_free, 1u, 1u)};
    now.blocks = {block_of(now.joints[0], &now.scale_free, 1u, 1u)};
    before.blocks[0].camera = now.blocks[0].camera = NEBULA_NONE32;
    before.items = {item_of(0u, 5u, 1u, 0x10000u), item_of(0u, 5u, 0x10001u, 0u)};
    now.items = {before.items[1], before.items[0], item_of(0u, 5u, 1u, 0u)};
    before.finish();
    now.finish();
    before.data.serial = 10;
    now.data.serial = 11;
    Pairing pairing;
    pairing.pair(now.data, &before.data);
    check(now.data.item_before[0] == 1u && now.data.item_before[1] == 0u && now.data.item_before[2] == NEBULA_NONE32,
          "all generation and part bits participate in identity pairing");
}

void test_joints_between_frames() {
    ListStore before, now;
    before.joints = {rotation_y(0.0f, 0.0f, 0.0f, 0.0f)};
    now.joints = {rotation_y(0.2f, 40.0f, 0.0f, 0.0f)};
    const Rows view = rotation_y(0.0f, 0.0f, 0.0f, -1000.0f);
    fill_camera(before, view);
    fill_camera(now, view);
    before.blocks = {block_of(before.joints[0], &before.scale_free, 3u, 1u)};
    now.blocks = {block_of(now.joints[0], &now.scale_free, 3u, 1u)};
    before.items = {item_of(0u, 3u, 1u, 0u)};
    now.items = {item_of(0u, 3u, 1u, 0u)};
    before.finish();
    now.finish();
    before.data.block_camera = {0u};
    now.data.block_camera = {0u};
    before.data.serial = 1u;
    now.data.serial = 2u;

    Pairing pairing;
    pairing.pair(before.data, nullptr);
    pairing.pair(now.data, &before.data);
    pairing.prepare_motion(now.data, before.data);
    check(now.data.motion_first[0] != NEBULA_NONE32, "a moving joint has a motion");
    if (now.data.motion_first[0] == NEBULA_NONE32) {
        return;
    }

    float rows[3][4];
    joints_at(now.data, now.blocks[0], 0u, 1.0f, nullptr, rows);
    check(same_rows(rows, as_rows(now.joints[0]), 3u), "at t = 1 a joint is this frame's");
    joints_at(now.data, now.blocks[0], 0u, 0.0f, nullptr, rows);
    check(same_rows(rows, as_rows(before.joints[0]), 3u), "at t = 0 a joint is the frame before's");
    joints_at(now.data, now.blocks[0], 0u, 0.5f, nullptr, rows);
    check(close_to(rows[0][3], 20.0f), "half way a joint's position is half way");
    check(close_to(rows[0][0], std::cos(0.1f)) && close_to(rows[0][2], std::sin(0.1f)),
          "half way a joint's rotation is half way");
}

void test_teleport_shows_this_frame() {
    ListStore before, now;
    before.joints = {rotation_y(0.0f, 0.0f, 0.0f, 0.0f)};
    now.joints = {rotation_y(0.0f, 90000.0f, 0.0f, 0.0f)};
    const Rows view = rotation_y(0.0f, 0.0f, 0.0f, -1000.0f);
    fill_camera(before, view);
    fill_camera(now, view);
    before.blocks = {block_of(before.joints[0], &before.scale_free, 3u, 1u)};
    now.blocks = {block_of(now.joints[0], &now.scale_free, 3u, 1u)};
    before.finish();
    now.finish();
    before.data.block_camera = {0u};
    now.data.block_camera = {0u};
    before.data.serial = 1u;
    now.data.serial = 2u;

    Pairing pairing;
    pairing.pair(before.data, nullptr);
    pairing.pair(now.data, &before.data);
    pairing.prepare_motion(now.data, before.data);
    check(now.data.motion_first[0] == NEBULA_NONE32, "a teleport has no motion: the block shows this frame at every t");
    check(pairing.teleports == 1u, "a teleport is counted");
}

void test_eye_space_world_rows() {
    const Affine34 world = {1, 0, 0, 500, 0, 1, 0, 200, 0, 0, 1, -10000};
    for (const float yaw : {0.0f, .1f, 1.0f}) {
        const float c = std::cos(yaw), s = std::sin(yaw);
        const Affine34 view = {c, 0, s, 50, 0, 1, 0, -10, -s, 0, c, 30};
        const Affine34 eye = affine_multiply(view, world);
        Affine34 inverse;
        check(affine_inverse(view, inverse), "camera is invertible");
        std::uint32_t flags = 1u;
        ComposeInput in;
        in.joints = reinterpret_cast<const float (*)[4]>(eye.data());
        in.scale_flags = &flags;
        in.joint_count = 1;
        in.world_view = reinterpret_cast<const float (*)[4]>(inverse.data());
        float rows[6][4]{};
        compose_world_rows(in, rows);
        check(same_rows(rows, reinterpret_cast<const float (*)[4]>(world.data()), 3u),
              "eye-space model world texture coordinates stay fixed as the camera rotates");
    }
}

// F3 and F5 on the lists themselves: one scene camera and its perspective view, named by a pass as the scene's.
struct SceneList {
    NebulaFrameCamera camera{};
    NebulaFrameView view{};
    NebulaFramePass pass{};
    NebulaFrameList list{};
    // `yaw` and `roll` in degrees, the eye at `x` along the world's x.
    SceneList(float yaw, float roll, float x, std::uint32_t frame, std::uint32_t epoch, bool scene = true) {
        const float y = yaw * 3.14159265f / 180.0f, r = roll * 3.14159265f / 180.0f;
        const float cy = std::cos(y), sy = std::sin(y), cr = std::cos(r), sr = std::sin(r);
        // world -> eye: the roll about the eye's z after the yaw about the world's y, then the eye moved to x.
        const float yaw_rows[3][3] = {{cy, 0.0f, sy}, {0.0f, 1.0f, 0.0f}, {-sy, 0.0f, cy}};
        const float roll_rows[3][3] = {{cr, -sr, 0.0f}, {sr, cr, 0.0f}, {0.0f, 0.0f, 1.0f}};
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                float sum = 0.0f;
                for (int k = 0; k < 3; ++k) sum += roll_rows[i][k] * yaw_rows[k][j];
                camera.view[i][j] = sum;
            }
            camera.view[i][3] = -camera.view[i][0] * x;
        }
        camera.role = NEBULA_CAMERA_SCENE;
        view.fov_y = 1.0f;
        view.near_z = 10.0f;
        view.far_z = 100000.0f;
        view.orthographic = scene ? 0u : 1u;
        pass.kind = NEBULA_PASS_DRAW;
        pass.scene_camera = 0u;
        pass.scene_view = 0u;
        list.cameras = &camera;
        list.camera_count = 1u;
        list.views = &view;
        list.view_count = 1u;
        list.passes = &pass;
        list.pass_count = 1u;
        list.game_frame = frame;
        list.camera_epoch = epoch;
    }
    SceneList(const SceneList&) = delete;
};

// F3 in the pairing: the scene camera's cut is classify_camera_step's, a turn past 30 degrees or a roll past 45 in one
// step, and a smaller turn is one step of motion.
void test_pairing_reads_camera_turns() {
    struct Case {
        float yaw, roll;
        bool cut;
        const char* what;
    };
    const Case cases[] = {
        {20.0f, 0.0f, false, "a 20 degree turn in one step is motion, not a cut"},
        {40.0f, 0.0f, true, "F3: a 40 degree turn in one step is a cut (classify_camera_step)"},
        {0.0f, 50.0f, true, "F3: a 50 degree roll in one step is a cut"},
        {0.0f, 30.0f, false, "a 30 degree roll in one step is motion"},
    };
    for (const Case& c : cases) {
        SceneList a(0.0f, 0.0f, 0.0f, 1u, 0u), b(c.yaw, c.roll, 0.0f, 2u, 0u);
        ListData da{}, db{};
        da.list = &a.list;
        db.list = &b.list;
        da.serial = 1u;
        db.serial = 2u;
        Pairing pairing;
        pairing.pair(da, nullptr);
        pairing.pair(db, &da);
        pairing.prepare_motion(db, da);
        check(db.camera_motion.size() == 1u && db.camera_motion[0].known, "the scene camera pairs");
        check(db.camera_motion[0].cut == c.cut && pairing.camera_cuts == (c.cut ? 1u : 0u) && pairing.game_cuts == 0u, c.what);
    }
}

// F5 and F3 in the render core's continuity (render_core.h PictureContinuity): a snapshot per list with a 3D scene, a
// shot per cut (the game's, a turn it did not call one, a resume), and one history reset per shot however many pictures
// its step shows.
void test_picture_continuity_resets_once_per_shot() {
    PictureContinuity continuity;
    unsigned resets = 0u;
    const auto pictures = [&](const WorldSnapshot* step, unsigned count) {
        unsigned here = 0u;
        for (unsigned p = 1u; p <= count; ++p) {
            const ShotTransition shot = continuity.picture(step, static_cast<float>(p) / static_cast<float>(count));
            here += shot.reset ? 1u : 0u;
        }
        resets += here;
        return here;
    };
    SceneList first(0.0f, 0.0f, 0.0f, 1u, 0u);
    const auto s1 = continuity.arrive(first.list);
    check(s1 != nullptr && s1->shot_id() == 1u && s1->cut_reason() == CutReason::FirstStep, "the first list's step begins shot 1");
    check(pictures(s1.get(), 1u) == 1u, "the first picture resets the history");
    check(continuity.last().step_index == 1u && continuity.last().shot_id == 1u && continuity.last().t == 1.0f,
          "the picture request names its step, t and shot");

    SceneList second(10.0f, 0.0f, 0.0f, 2u, 0u);
    const auto s2 = continuity.arrive(second.list);
    check(s2 != nullptr && s2->shot_id() == 1u && s2->cut_reason() == CutReason::None, "a small turn continues the shot");
    check(pictures(s2.get(), 4u) == 0u, "the four pictures of a step in the same shot reset nothing");
    check(!PictureContinuity::shots_differ(s1.get(), s2.get()), "two steps of one shot do not part their pair");

    SceneList game_cut(10.0f, 0.0f, 0.0f, 3u, 1u);
    const auto s3 = continuity.arrive(game_cut.list);
    check(s3 != nullptr && s3->shot_id() == 2u && s3->cut_reason() == CutReason::GameCut, "the game's cut begins shot 2");
    check(pictures(s3.get(), 4u) == 1u, "F5: a cut's step at 240 Hz (four pictures) resets the history once");
    check(continuity.last().t == 1.0f && continuity.last().shot_id == 2u && continuity.last().cut_reason == CutReason::GameCut,
          "the last picture of the step is its t = 1, of shot 2");

    SceneList turned(100.0f, 0.0f, 0.0f, 4u, 1u);
    const auto s4 = continuity.arrive(turned.list);
    check(s4 != nullptr && s4->shot_id() == 3u && s4->cut_reason() == CutReason::CameraRotation,
          "F3: a 90 degree turn the game did not call a cut begins shot 3");
    check(PictureContinuity::shots_differ(s3.get(), s4.get()), "the turn parts the pair of lists");
    check(pictures(s4.get(), 4u) == 1u, "F5: the turn's four pictures reset the history once");

    SceneList flat(0.0f, 0.0f, 0.0f, 5u, 1u, false);
    check(continuity.arrive(flat.list) == nullptr, "a list with no 3D scene makes no snapshot");
    check(pictures(nullptr, 4u) == 0u, "its pictures reset nothing");

    SceneList back(100.0f, 0.0f, 0.0f, 6u, 1u);
    const auto s6 = continuity.arrive(back.list);
    check(s6 != nullptr && s6->cut_reason() == CutReason::Resume && s6->shot_id() == 4u,
          "the next 3D step after one with no scene is a resume, shot 4");
    check(pictures(s6.get(), 2u) == 1u, "the resume resets once");

    SceneList again(100.0f, 0.0f, 0.0f, 6u, 1u);
    check(continuity.arrive(again.list) == nullptr, "a step not past the last snapshot's makes none");

    SceneList jumped(100.0f, 0.0f, 50000.0f, 7u, 1u);
    const auto s7 = continuity.arrive(jumped.list);
    check(s7 != nullptr && s7->cut_reason() == CutReason::CameraMove, "a jump of the eye the game did not call a cut is one");
    check(pictures(s7.get(), 4u) == 1u, "the jump resets once");

    continuity.forget();
    SceneList after(100.0f, 0.0f, 50000.0f, 8u, 1u);
    const auto s8 = continuity.arrive(after.list);
    check(s8 != nullptr && s8->cut_reason() == CutReason::FirstStep, "after the history is forgotten the next step begins a shot");
    check(pictures(s8.get(), 4u) == 1u, "and its first picture resets");
    check(resets == 6u && continuity.resets() == 6u, "six shots, six resets: never one per picture");

    CameraPose pose;
    check(!list_scene_pose(flat.list, pose) && list_scene_pose(jumped.list, pose) && std::fabs(pose.eye[0] - 50000.0) < 1.0,
          "the scene pose is the scene camera's, its eye where the view puts it");
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // Exhaust the comparison/logic combinations and representative reference extremes. A proof must never
    // label a potentially rejecting alpha test as uniformly passing, for any input alpha in the byte range.
    const auto compare = [](unsigned op, unsigned a, unsigned r) {
        switch (op) {
        case 0: return false; case 1: return a < r; case 2: return a == r; case 3: return a <= r;
        case 4: return a > r; case 5: return a != r; case 6: return a >= r; default: return true;
        }
    };
    unsigned proved = 0;
    for (unsigned c0=0; c0<8; ++c0) for (unsigned c1=0; c1<8; ++c1) for (unsigned op=0; op<4; ++op) {
        if (!nebula_alpha_test_always(c0,c1,op)) continue;
        ++proved;
        for (unsigned a=0; a<256; ++a) for (unsigned r0 : {0u,127u,255u}) for (unsigned r1 : {0u,127u,255u}) {
            const bool x=compare(c0,a,r0), y=compare(c1,a,r1);
            check(op==0 ? x&&y : op==1 ? x||y : op==2 ? x!=y : x==y,
                  "pixel shading proof preserves every passing alpha sample");
        }
    }
    check(proved == 20u, "all constant truth-table cases are recognized");
    test_eye_space_world_rows();
    test_compose_joints_under_camera();
    test_compose_envelope_and_billboard();
    test_compose_envelope_products_shared();
    test_pairing_by_identity();
    test_blocks_pair_by_slots_of_any_size();
    test_wide_identity_parts_do_not_alias_generations();
    test_joints_between_frames();
    test_teleport_shows_this_frame();
    test_pairing_reads_camera_turns();
    test_picture_continuity_resets_once_per_shot();
    if (failures != 0) {
        std::printf("%d failed\n", failures);
        return 1;
    }
    return 0;
}
