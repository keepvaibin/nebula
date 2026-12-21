// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Camera-space model blocks must stay fixed in the world under camera rotation.
#include "render/core/compose_reference.h"
#include "render/core/frame_core.h"
#include <cstdio>
#include <cmath>
#include <cstring>
using namespace galaxy::render;
using namespace galaxy::render::core;
using namespace galaxy::render::core::reference;

// RenderCore::begin_walk_frame sizes a frame's ring rows from each block's model before the walk applies the operations of
// the lists left undrawn before it and then its own (core::IncomingModels). The model it sizes from must be the one the walk
// meets: lists registering, replacing, freeing and registering ids again, skipped in runs. The registry here keeps
// Registries::apply's rule (registries.cpp): each list's registrations in order, each placed over what its id held; a free
// leaves the model in place until its retirement. (Registries itself needs a device to link.)
struct TestRegistry {
    std::vector<GpuModel> models{GpuModel{}};
    void apply(const RegistryOps& ops) {
        for (const auto& [id, model] : ops.models) {
            if (models.size() <= id) models.resize(id + 1u);
            models[id] = model;
        }
    }
    [[nodiscard]] const GpuModel* model_if_held(std::uint32_t id) const { return id < models.size() ? &models[id] : nullptr; }
};

GpuModel model_of(std::uint32_t matrices) {
    GpuModel model;
    model.draw_matrices.resize(matrices);
    return model;
}

std::size_t matrices_of(const GpuModel* model) { return model != nullptr ? model->draw_matrices.size() : 0u; }

const GpuModel* preflight(const IncomingModels& incoming, const TestRegistry& registry, std::uint32_t id) {
    const GpuModel* model = incoming.incoming(id);
    return model != nullptr ? model : registry.model_if_held(id);
}

int incoming_models_test() {
    // A model first registered by an undrawn list, named by the next list with no registration of its own: before the fix
    // the lookup went to the registry, where id 5 was past the end (frame_core.h's assert; an index past models_ without it).
    {
        TestRegistry registry;
        RegistryOps skipped, own;
        skipped.models.emplace_back(5u, model_of(7u));
        const RegistryOps* deferred[] = {&skipped};
        IncomingModels incoming;
        incoming.gather(own, deferred, 1u);
        if (matrices_of(preflight(incoming, registry, 5u)) != 7u) return 41;
        IncomingModels own_only;
        own_only.gather(own, nullptr, 0u);
        if (preflight(own_only, registry, 5u) != nullptr) return 42;  // what the old lookup had: nothing to size from
    }
    // Replacement, several skipped lists, the list's own over them, one list registering an id twice, a larger count.
    {
        TestRegistry registry;
        RegistryOps first;
        first.models.emplace_back(3u, model_of(3u));
        registry.apply(first);
        RegistryOps a, b, own;
        a.models.emplace_back(3u, model_of(7u));
        b.models.emplace_back(3u, model_of(11u));
        b.models.emplace_back(4u, model_of(300u));
        const RegistryOps* deferred[] = {&a, &b};
        IncomingModels incoming;
        incoming.gather(own, deferred, 2u);
        if (matrices_of(preflight(incoming, registry, 3u)) != 11u) return 43;  // the newest undrawn list's
        if (matrices_of(preflight(incoming, registry, 4u)) != 300u) return 44;
        own.models.emplace_back(3u, model_of(9u));
        own.models.emplace_back(3u, model_of(13u));  // apply keeps a list's last
        incoming.gather(own, deferred, 2u);
        if (matrices_of(preflight(incoming, registry, 3u)) != 13u) return 45;
        if (preflight(incoming, registry, 99u) != nullptr) return 46;  // never held: none, never past the end
    }
    // Lists of random registrations and frees, each left undrawn or walked at random (at most eight waiting, as RenderCore's
    // kMostDeferredLists): at every walk the preflight's model for every id is the one the registry holds once the waiting
    // lists' operations and the list's own are applied in order.
    {
        TestRegistry registry;
        std::vector<RegistryOps> waiting;
        std::uint32_t seed = 0x9e3779b9u;
        const auto next = [&seed](std::uint32_t below) {
            seed = seed * 1664525u + 1013904223u;
            return (seed >> 8u) % below;
        };
        std::uint32_t walks = 0u, deferred_seen = 0u;
        for (std::uint32_t list = 0; list < 4000u; ++list) {
            RegistryOps own;
            for (std::uint32_t r = next(4u); r != 0u; --r) {
                own.models.emplace_back(1u + next(14u), model_of(1u + next(400u)));
            }
            for (std::uint32_t f = next(3u); f != 0u; --f) {
                own.freed_models.push_back(1u + next(14u));
            }
            if (waiting.size() < 8u && next(3u) != 0u) {
                waiting.push_back(std::move(own));  // left undrawn: its operations wait
                continue;
            }
            std::vector<const RegistryOps*> deferred;
            for (const RegistryOps& w : waiting) deferred.push_back(&w);
            deferred_seen += static_cast<std::uint32_t>(deferred.size());
            IncomingModels incoming;
            incoming.gather(own, deferred.data(), deferred.size());
            std::size_t expected[16];
            for (std::uint32_t id = 0; id < 16u; ++id) expected[id] = matrices_of(preflight(incoming, registry, id));
            for (const RegistryOps& w : waiting) registry.apply(w);
            registry.apply(own);
            waiting.clear();
            for (std::uint32_t id = 0; id < 16u; ++id) {
                if (matrices_of(registry.model_if_held(id)) != expected[id]) {
                    std::printf("incoming models: list %u id %u: preflight %zu, walk %zu\n", list, id, expected[id],
                                matrices_of(registry.model_if_held(id)));
                    return 47;
                }
            }
            ++walks;
        }
        if (walks < 500u || deferred_seen < 1000u) return 48;
        std::printf("incoming models: %u walks, %u undrawn lists' operations before them, preflight = walk for every id\n", walks,
                    deferred_seen);
    }
    return 0;
}

Affine34 view(float yaw) {
    float c = std::cos(yaw), s = std::sin(yaw);
    return {c, 0, s, 0, 0, 1, 0, 0, -s, 0, c, 0};
}

int main() {
    auto a = view(0), b = view(.1f);
    Affine34 world = {1, 0, 0, 500, 0, 1, 0, 200, 0, 0, 1, -10000};
    auto ja = affine_multiply(a, world), jb = affine_multiply(b, world);
    NebulaFrameCamera ca{}, cb{};
    std::memcpy(ca.view, a.data(), 48);
    std::memcpy(cb.view, b.data(), 48);
    ca.role = cb.role = NEBULA_CAMERA_SCENE;
    NebulaFrameBlock ba{}, bb{};
    ba.joints = reinterpret_cast<const float (*)[4]>(ja.data());
    bb.joints = reinterpret_cast<const float (*)[4]>(jb.data());
    ba.joint_count = bb.joint_count = 1;
    ba.slot = bb.slot = 42;
    ba.generation = bb.generation = 1;
    ba.camera = bb.camera = 0;
    ba.calc_mode = bb.calc_mode = 1;
    NebulaFrameList la{}, lb{};
    la.cameras = &ca;
    lb.cameras = &cb;
    la.camera_count = lb.camera_count = 1;
    la.blocks = &ba;
    lb.blocks = &bb;
    la.block_count = lb.block_count = 1;
    ListData da{}, db{};
    da.list = &la;
    db.list = &lb;
    da.serial = 1;
    db.serial = 2;
    db.block_camera = {0};
    Pairing pairing;
    pairing.pair(db, &da);
    pairing.prepare_motion(db, da);
    auto camera = camera_at(db.camera_motion[0], .5f);
    auto expected = affine_multiply(camera, world);
    float out[3][4]{};
    joints_at(db, bb, 0, .5f, &camera, out);
    float error = 0;
    for (int i = 0; i < 12; ++i) {
        error = std::max(error, std::fabs((&out[0][0])[i] - expected[i]));
    }
    std::printf("camera-relative static model midpoint max error: %.6f\n", error);
    if (error > .02f) {
        return 1;
    }
    NebulaFrameItem ia{}, ib{};
    ia.slot = ib.slot = 7;
    ia.generation = ib.generation = 1;
    ia.flags = NEBULA_ITEM_RING;
    ib.flags = NEBULA_ITEM_RING | NEBULA_ITEM_DISCRETE_VERTICES;
    ia.light_set = ib.light_set = NEBULA_NONE32;
    NebulaFrameConstants constants{};
    NebulaFrameView frame_view{};
    la.items = &ia;
    lb.items = &ib;
    la.item_count = lb.item_count = 1;
    la.constants = lb.constants = &constants;
    la.constants_count = lb.constants_count = 1;
    la.views = lb.views = &frame_view;
    la.view_count = lb.view_count = 1;
    ListData discrete{};
    discrete.list = &lb;
    Pairing discrete_pair;
    discrete_pair.pair(discrete, &da);
    if (discrete.item_before[0] != NEBULA_NONE32 || discrete.camera_before[0] != 0u) {
        return 2;
    }
    ib.flags = NEBULA_ITEM_RING;
    ListData continuous{};
    continuous.list = &lb;
    Pairing continuous_pair;
    continuous_pair.pair(continuous, &da);
    if (continuous.item_before[0] != 0u) {
        return 3;
    }

    NebulaFrameItem duplicates[2] = {ia, ia};
    lb.items = duplicates;
    lb.item_count = 2;
    ListData duplicated{};
    duplicated.list = &lb;
    Pairing duplicate_pair;
    duplicate_pair.pair(duplicated, &da);
    if (duplicated.item_before[0] != 0u || duplicated.item_before[1] != NEBULA_NONE32) {
        return 4;
    }
    lb.items = &ib;
    lb.item_count = 1;
    ib.textures = 123;
    ListData flipbook{};
    flipbook.list = &lb;
    Pairing flipbook_pair;
    flipbook_pair.pair(flipbook, &da);
    if (flipbook.item_before[0] != 0u) {
        return 5;  // a texture change (a flipbook's next picture) keeps the pair
    }
    ib.mesh = ia.mesh + 16u;
    ListData switched{};
    switched.list = &lb;
    Pairing switched_pair;
    switched_pair.pair(switched, &da);
    if (switched.item_before[0] != NEBULA_NONE32) {
        return 21;  // another mesh is another draw
    }
    ib.mesh = ia.mesh;
    NebulaFrameCamera old_cameras[2] = {ca, ca};
    old_cameras[1].role = NEBULA_CAMERA_SHADOW;
    NebulaFrameCamera new_camera = old_cameras[1];
    la.cameras = old_cameras;
    la.camera_count = 2;
    lb.cameras = &new_camera;
    lb.camera_count = 1;
    la.block_count = lb.block_count = la.item_count = lb.item_count = 0;
    ListData shadow{};
    shadow.list = &lb;
    Pairing shadow_pair;
    shadow_pair.pair(shadow, &da);
    if (shadow.camera_before[0] != 1u) {
        return 6;
    }
    la.block_count = lb.block_count = la.item_count = lb.item_count = 1;
    ba.camera = bb.camera = NEBULA_NONE32;
    ib.textures = ia.textures;
    ia.light_set = ib.light_set = 0;
    NebulaFrameLightSet old_light{}, new_light{};
    old_light.camera_plus_one = 1;
    new_light.camera_plus_one = 1;
    la.light_sets = &old_light;
    lb.light_sets = &new_light;
    la.light_set_count = lb.light_set_count = 1;
    ListData wrong_light{};
    wrong_light.list = &lb;
    Pairing light_pair;
    light_pair.pair(wrong_light, &da);
    if (wrong_light.light_set_before[0] != NEBULA_NONE32) {
        return 7;
    }
    old_light.camera_plus_one = 2;
    ListData right_light{};
    right_light.list = &lb;
    Pairing right_pair;
    right_pair.pair(right_light, &da);
    if (right_light.light_set_before[0] != 0u) {
        return 8;
    }
    // Sets of different counts pair when the lights they share follow the camera alike.
    std::uint32_t follow_old = 3u, follow_new = 3u;
    old_light.count = 2u;
    new_light.count = 3u;
    la.light_follow = &follow_old;
    lb.light_follow = &follow_new;
    ListData grown_light{};
    grown_light.list = &lb;
    Pairing grown_pair;
    grown_pair.pair(grown_light, &da);
    if (grown_light.light_set_before[0] != 0u) {
        return 9;
    }
    follow_new = 1u;
    ListData moved_light{};
    moved_light.list = &lb;
    Pairing moved_pair;
    moved_pair.pair(moved_light, &da);
    if (moved_light.light_set_before[0] != NEBULA_NONE32) {
        return 10;
    }
    // A ring item pairs with the item of its own part number, never with the one that drew in its place.
    NebulaFrameItem parted[2] = {ia, ia};
    parted[1].part = 2;
    ib.part = 2;
    la.items = parted;
    la.item_count = 2;
    lb.items = &ib;
    lb.item_count = 1;
    ListData same_part{};
    same_part.list = &lb;
    Pairing part_pair;
    part_pair.pair(same_part, &da);
    if (same_part.item_before[0] != 1u) {
        return 11;
    }
    ib.part = 1;
    ListData other_part{};
    other_part.list = &lb;
    Pairing other_pair;
    other_pair.pair(other_part, &da);
    if (other_part.item_before[0] != NEBULA_NONE32) {
        return 12;
    }
    // Its vertices blend only when vertex count, index count and stride are the same.
    NebulaFrameItem ring_old{}, ring_new{};
    ring_old.flags = ring_new.flags = NEBULA_ITEM_RING;
    ring_old.mesh = ring_new.mesh = 24;
    ring_old.ring_count = ring_new.ring_count = 8;
    ring_old.count = ring_new.count = 18;
    if (!ring_shape_matches(ring_new, ring_old)) {
        return 13;
    }
    ring_new.ring_count = 10;
    if (ring_shape_matches(ring_new, ring_old)) {
        return 14;
    }
    ring_new.ring_count = 8;
    ring_new.count = 12;
    if (ring_shape_matches(ring_new, ring_old)) {
        return 15;
    }
    ring_new.count = 18;
    ring_new.mesh = 32;
    if (ring_shape_matches(ring_new, ring_old)) {
        return 16;
    }
    ring_new.mesh = 24;
    ring_old.flags = 0u;
    if (ring_shape_matches(ring_new, ring_old)) {
        return 17;
    }
    // OTHER-role cameras listed in another order pair by their view matrices; the game camera pairs by its role.
    {
        NebulaFrameCamera other_old[3] = {ca, ca, ca}, other_new[3] = {ca, ca, ca};
        other_old[0].role = NEBULA_CAMERA_SCENE;
        other_old[1].role = other_old[2].role = NEBULA_CAMERA_OTHER;
        other_new[0].role = NEBULA_CAMERA_SCENE;
        other_new[1].role = other_new[2].role = NEBULA_CAMERA_OTHER;
        other_old[1].view[0][3] = 100.0f;
        other_old[2].view[0][3] = 5000.0f;
        other_new[1].view[0][3] = 5000.5f;
        other_new[2].view[0][3] = 100.5f;
        la.cameras = other_old;
        la.camera_count = 3;
        lb.cameras = other_new;
        lb.camera_count = 3;
        la.block_count = lb.block_count = la.item_count = lb.item_count = 0;
        ListData swapped_cameras{};
        swapped_cameras.list = &lb;
        Pairing swapped_pair;
        swapped_pair.pair(swapped_cameras, &da);
        if (swapped_cameras.camera_before[0] != 0u || swapped_cameras.camera_before[1] != 2u ||
            swapped_cameras.camera_before[2] != 1u) {
            return 18;
        }
        // One view fewer: the one left pairs with the view it is nearest, the other old view stays unused.
        lb.camera_count = 2;
        other_new[1] = other_new[2];
        ListData fewer_cameras{};
        fewer_cameras.list = &lb;
        Pairing fewer_pair;
        fewer_pair.pair(fewer_cameras, &da);
        if (fewer_cameras.camera_before[0] != 0u || fewer_cameras.camera_before[1] != 1u) {
            return 19;
        }
        // Identical views pair in list order.
        other_old[1].view[0][3] = other_old[2].view[0][3] = 100.0f;
        other_new[1].view[0][3] = other_new[2].view[0][3] = 100.0f;
        lb.camera_count = 3;
        ListData same_cameras{};
        same_cameras.list = &lb;
        Pairing same_pair;
        same_pair.pair(same_cameras, &da);
        if (same_cameras.camera_before[1] != 1u || same_cameras.camera_before[2] != 2u) {
            return 20;
        }
    }
    // A run's lists as RenderCore::list_arrived links them: each list's before is the list that arrived just before it, so no two
    // lists share one before, and one Pairing pairs each list once, in order. Two blocks of one slot in every list: each pairs
    // with its own of the list before (the slot table's stamp, before->serial + 1, is new at each pairing), and pairing a list
    // again (a second walk of it) leaves its pairs as they were.
    {
        NebulaFrameBlock chain[4][2]{};
        NebulaFrameList lists[4]{};
        ListData data[4]{};
        Pairing run_pair;
        for (std::uint32_t n = 0; n < 4u; ++n) {
            for (std::uint32_t k = 0; k < 2u; ++k) {
                chain[n][k].slot = 9;
                chain[n][k].generation = 1;
                chain[n][k].joint_count = k + 1u;
                chain[n][k].camera = NEBULA_NONE32;
                chain[n][k].calc_mode = 1;
            }
            lists[n].blocks = chain[n];
            lists[n].block_count = 2;
            data[n].list = &lists[n];
            data[n].serial = n + 1u;
            run_pair.pair(data[n], n == 0u ? nullptr : &data[n - 1u]);
            if (n != 0u && (data[n].block_before[0] != 0u || data[n].block_before[1] != 1u)) {
                return 22;
            }
        }
        data[3].block_before[0] = data[3].block_before[1] = NEBULA_NONE32;
        run_pair.pair(data[3], &data[2]);
        if (data[3].block_before[0] != NEBULA_NONE32 || data[3].block_before[1] != NEBULA_NONE32) {
            return 23;
        }
    }
    // A1.5: one verdict for a skeleton. Three world joints 300 units before a still camera; one carried 1000 units in a step
    // (past its own reach, 0.5 x 300 + 200) is a teleport: the whole skeleton shows b, no joint torn from it. One turned 170
    // degrees is a flip: every moving joint takes b's turn, the body never spinning one way under a limb turned the other.
    {
        NebulaFrameCamera still{};
        still.role = NEBULA_CAMERA_SCENE;
        const float id[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        std::memcpy(still.view, id, 48);
        auto joint = [](float yaw, float x, float z) {
            float c = std::cos(yaw), s = std::sin(yaw);
            return Affine34{c, 0, s, x, 0, 1, 0, 0, -s, 0, c, z};
        };
        auto run = [&](const Affine34(&a)[3], const Affine34(&b)[3], ListData& out, Pairing& p,
                       std::uint32_t mode = 0u) {
            static NebulaFrameBlock sa{}, sb{};
            static NebulaFrameList qa{}, qb{};
            static ListData before{};
            static NebulaFrameCamera ca2{}, cb2{};
            ca2 = cb2 = still;
            sa = NebulaFrameBlock{};
            sb = NebulaFrameBlock{};
            sa.joints = reinterpret_cast<const float (*)[4]>(a[0].data());
            sb.joints = reinterpret_cast<const float (*)[4]>(b[0].data());
            sa.joint_count = sb.joint_count = 3;
            sa.slot = sb.slot = 77;
            sa.generation = sb.generation = 1;
            sa.camera = sb.camera = 0;
            sa.calc_mode = sb.calc_mode = mode;
            qa = NebulaFrameList{};
            qb = NebulaFrameList{};
            qa.cameras = &ca2;
            qb.cameras = &cb2;
            qa.camera_count = qb.camera_count = 1;
            qa.blocks = &sa;
            qb.blocks = &sb;
            qa.block_count = qb.block_count = 1;
            before = ListData{};
            before.list = &qa;
            before.serial = 1;
            out.list = &qb;
            out.serial = 2;
            out.block_camera = {0};
            p.pair(out, &before);
            p.prepare_motion(out, before);
        };
        Affine34 a3[3] = {joint(0, 0, -300), joint(0, 20, -300), joint(0, 40, -300)};
        Affine34 moved[3] = {joint(.1f, 10, -300), joint(.1f, 30, -300), joint(.1f, 50, -300)};
        ListData plain{};
        Pairing plain_pair;
        run(a3, moved, plain, plain_pair);
        if (plain.motion_first[0] == NEBULA_NONE32 || plain_pair.teleports != 0u || plain_pair.flips != 0u) {
            return 24;  // a skeleton that moves
        }
        Affine34 torn[3] = {joint(.1f, 10, -300), joint(.1f, 30, -300), joint(.1f, 1040, -300)};
        ListData tele{};
        Pairing tele_pair;
        run(a3, torn, tele, tele_pair);
        if (tele.motion_first[0] != NEBULA_NONE32 || !tele.motions.empty()) {
            return 25;  // every joint at b: none moves on its own
        }
        if (tele_pair.teleports == 0u) {
            return 26;
        }
        Affine34 spun[3] = {joint(.1f, 10, -300), joint(2.967f, 30, -300), joint(.1f, 50, -300)};
        ListData flip{};
        Pairing flip_pair;
        run(a3, spun, flip, flip_pair);
        if (flip.motion_first[0] == NEBULA_NONE32) {
            return 27;
        }
        for (std::uint32_t j = 0; j < 3u; ++j) {
            const std::uint32_t m = flip.joint_motion[flip.motion_first[0] + j];
            if (m == NEBULA_NONE32) {
                return 28;
            }
            const AffineMotion& motion = flip.motions[m];
            for (unsigned i = 0; i < 4u; ++i) {
                if (motion.qa[i] != motion.qb[i]) {
                    return 29;  // b's turn on every joint, the body's too
                }
            }
            if (motion.b[3] - motion.a[3] != 10.0f) {
                return 30;  // the translation still moves
            }
        }
        if (flip_pair.flips != 3u) {
            return 31;
        }
        // Eye-space joints (calc mode 1) take the same verdict: one snapped joint snaps all; one flipped flips all.
        ListData eye_tele{};
        Pairing eye_tele_pair;
        run(a3, torn, eye_tele, eye_tele_pair, 1u);
        if (eye_tele.motion_first[0] == NEBULA_NONE32) {
            return 32;
        }
        for (std::uint32_t j = 0; j < 3u; ++j) {
            const std::uint32_t m = eye_tele.joint_motion[eye_tele.motion_first[0] + j];
            if (m == NEBULA_NONE32 || !eye_tele.eye_motions[m].snapped) {
                return 33;
            }
        }
        ListData eye_flip{};
        Pairing eye_flip_pair;
        run(a3, spun, eye_flip, eye_flip_pair, 1u);
        for (std::uint32_t j = 0; j < 3u; ++j) {
            const std::uint32_t m = eye_flip.joint_motion[eye_flip.motion_first[0] + j];
            if (m == NEBULA_NONE32 || !eye_flip.eye_motions[m].flipped || eye_flip.eye_motions[m].snapped) {
                return 34;
            }
        }
    }
    if (const int failed = incoming_models_test(); failed != 0) {
        return failed;
    }
    std::puts("PASS: a block's model before the walk is the one the walk meets, with undrawn lists' operations waiting.");
    std::puts(
        "PASS: one verdict per skeleton: a teleport of one joint shows the whole skeleton at b, a flip turns every "
        "joint to b.");
    std::puts("PASS: a run's lists pair each with the one before it, once, the slot stamp new at each pairing.");
    std::puts("PASS: other-role cameras pair by the nearest view matrix, the game camera by its role.");
    std::puts("PASS: ring items pair by part number and blend vertices only at an unchanged shape.");
    std::puts("PASS: explicit light camera survives camera reorder and rejects the wrong camera.");
    std::puts("PASS: shadow camera identity, discrete texture changes, and one-use draw pairing.");
    std::puts("PASS: regenerated shadow topology stays discrete; its camera still pairs.");
    return 0;
}
