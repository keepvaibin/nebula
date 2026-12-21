// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The compose pass (compose_rows.hlsl, R5.1 to R5.4) against the walk's CPU rows (draw_walker.cpp: joints_at, then
// compose_rows and compose_world_rows) on the WARP device, through ComposeRowsD3D12, the matrix ring's memory
// (gpu::UploadPlace::GpuWritable) and the walk's own packing (render/core/compose_plan.h). Every kind the pass makes,
// as the tours' models have them: blocks of one joint; many rigid joints; weighted (envelopes over inverse binds);
// billboard joints (turned whole and about Y); calc mode 1 (the view in the joints), whose motions are eye motions taken
// apart in the world, still or not. Scaled and scale-free joints, world rows, normal scales. At a step, between two
// steps, and a walk at a step of a list packed for its motions. At a step the place rows are the CPU's to the bit but
// for a billboard's roots; the normal rows divide on the device, so they are held to 1e-6 of their matrix's largest
// value, and the rows between steps (the device's sines) to 1e-5. A planted wrong camera row must be caught.
// Blocks that take another block's normal rows (the player's second view) have them from that block's jobs (R5.8).
// R5.7's cull bound (compose_plan.h joint_bound) on the CPU: through any view it holds, at every t, the sphere the walk
// tested on the CPU's rows; a bound of half the radius is caught.
// R6.1's light jobs: a set's world lights under its camera at t, as the walk took them into the view until R6.1 (the
// camera times the place, its turn times the direction); lights that follow the camera, and a set under no camera, are
// left as the walk wrote them.
#include "galaxy/render/compose_rows_d3d12.h"

#include "galaxy/render/affine.h"
#include "galaxy/render/compose_rows_shape.h"
#include "galaxy/render/frame_interpolation.h"
#include "galaxy/render/gpu_types.h"
#include "render/core/compose.h"
#include "render/core/compose_plan.h"
#include "render/core/compose_reference.h"
#include "barriers_d3d12.h"

#include <dxgi1_4.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <random>
#include <vector>

namespace {

using galaxy::render::Affine34;
using galaxy::render::AffineMotion;
using galaxy::render::CameraMotion;
using galaxy::render::EyeMotion;
using Microsoft::WRL::ComPtr;
namespace compose = galaxy::render::compose;
namespace core = galaxy::render::core;
namespace ref = galaxy::render::core::reference;

int failures = 0;

void expect(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << '\n';
        ++failures;
    }
}

// A turn about a random axis by up to `turn` radians, a stretch (1 on every axis for a scale-free one), a translation
// of up to `move`.
Affine34 joint_of(std::mt19937& random, bool scale_free, float turn = 3.1f, float move = 500.0f) {
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    std::uniform_real_distribution<float> stretch(0.4f, 2.5f);
    float axis[3] = {unit(random), unit(random), unit(random)};
    // A unit axis (a scale-free joint is a rotation to float precision, as the game's are: dual quaternions take it).
    const float length = std::max(std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]), 1e-3f);
    for (float& v : axis) v /= length;
    const float angle = unit(random) * turn;
    const float c = std::cos(angle), s = std::sin(angle), k = 1.0f - c;
    const float x = axis[0], y = axis[1], z = axis[2];
    const float r[3][3] = {{c + x * x * k, x * y * k - z * s, x * z * k + y * s},
                           {y * x * k + z * s, c + y * y * k, y * z * k - x * s},
                           {z * x * k - y * s, z * y * k + x * s, c + z * z * k}};
    const float sc[3] = {scale_free ? 1.0f : stretch(random), scale_free ? 1.0f : stretch(random),
                         scale_free ? 1.0f : stretch(random)};
    Affine34 m{};
    for (unsigned row = 0; row < 3u; ++row) {
        for (unsigned col = 0; col < 3u; ++col) m[row * 4u + col] = r[row][col] * sc[col];
        m[row * 4u + 3u] = unit(random) * move;
    }
    return m;
}

// One step of plausible motion after `m`: a small turn and move.
Affine34 nudge(std::mt19937& random, const Affine34& m) {
    return galaxy::render::affine_multiply(m, joint_of(random, true, 0.15f, 4.0f));
}

enum Kind : unsigned {
    kOneJoint, kRigid, kWeighted, kBillboard, kEyeRigid, kEyeWeighted, kEyeBillboard, kBaseRigid, kBaseWeighted, kEyeSpace,
    kSky, kKinds
};
const char* const kKindNames[kKinds] = {"one joint",       "rigid joints",     "weighted",     "billboard",
                                        "calc 1 rigid",    "calc 1 weighted",  "calc 1 billboard",
                                        "calc 2 rigid",    "calc 2 weighted",  "eye space",
                                        "sky"};

// A model's tables, as registries.cpp makes them.
struct Model {
    std::vector<NebulaModelJoint> joints;
    std::vector<NebulaModelDrawMatrix> draw_matrices;
    std::vector<NebulaModelEnvelope> envelopes;
    std::vector<NebulaModelMix> mixes;
    std::vector<float> inverse_binds;
    core::ModelTables tables;

    void table() {
        tables.joints = joints.data();
        tables.draw_matrices = draw_matrices.data();
        tables.envelopes = envelopes.data();
        tables.mixes = mixes.data();
        tables.inverse_binds = inverse_binds.empty() ? nullptr : reinterpret_cast<const float (*)[4]>(inverse_binds.data());
        tables.draw_matrix_count = static_cast<std::uint32_t>(draw_matrices.size());
        tables.joint_count = static_cast<std::uint32_t>(joints.size());
        tables.inverse_bind_count = static_cast<std::uint32_t>(inverse_binds.size() / 12u);
        tables.has_billboard = std::any_of(joints.begin(), joints.end(), [](const NebulaModelJoint& j) { return j.billboard != 0u; });
        tables.has_weighted = !envelopes.empty();
    }
};

// Many rigid joints: 6 joints, 8 draw matrices.
void rigid_model(Model& m) {
    m.joints.assign(6u, NebulaModelJoint{});
    for (std::uint32_t d = 0; d < 8u; ++d) m.draw_matrices.push_back({0u, d % 6u});
    m.table();
}

// Weighted: 5 joints; 3 rigid draw matrices and 4 envelopes of 2, 3, 5 and 2 joints (the last rigid where its worlds are).
void weighted_model(Model& m, std::mt19937& random) {
    m.joints.assign(5u, NebulaModelJoint{});
    for (std::uint32_t j = 0; j < 5u; ++j) {
        // Joint 3 scale free too: the fourth envelope (joints 0 and 3) is rigid where both worlds are (A1.2).
        const Affine34 bind = joint_of(random, j % 2u == 0u || j == 3u, 3.1f, 40.0f);
        m.inverse_binds.insert(m.inverse_binds.end(), bind.begin(), bind.end());
    }
    const std::uint32_t sizes[3] = {2u, 3u, 5u};
    for (std::uint32_t e = 0; e < 3u; ++e) {
        m.envelopes.push_back({static_cast<std::uint32_t>(m.mixes.size()), sizes[e]});
        float left = 1.0f;
        for (std::uint32_t i = 0; i < sizes[e]; ++i) {
            const float weight = i + 1u == sizes[e] ? left : left * 0.6f;
            left -= weight;
            m.mixes.push_back({(e + i * 2u) % 5u, weight});
        }
    }
    // A1.2: a fourth envelope, half each of two rigid joints turned up to 3.1 radians apart: it blends as dual quaternions
    // (the linear sum would shrink it), on the device as in the CPU's reference.
    m.envelopes.push_back({static_cast<std::uint32_t>(m.mixes.size()), 2u});
    m.mixes.push_back({0u, 0.5f});
    m.mixes.push_back({3u, 0.5f});
    for (std::uint32_t d = 0; d < 6u; ++d) m.draw_matrices.push_back(d % 2u == 0u ? NebulaModelDrawMatrix{0u, d % 5u} : NebulaModelDrawMatrix{1u, d / 2u});
    m.draw_matrices.push_back(NebulaModelDrawMatrix{1u, 3u});
    m.table();
}

// Billboards: 4 joints, none, whole, about Y, whole.
void billboard_model(Model& m) {
    m.joints.assign(4u, NebulaModelJoint{});
    const std::uint8_t kinds[4] = {0u, 1u, 2u, 1u};
    for (std::uint32_t j = 0; j < 4u; ++j) {
        m.joints[j].billboard = kinds[j];
        m.draw_matrices.push_back({0u, j});
    }
    m.table();
}

// The list: its blocks and what the walk reads of it, the cameras at both steps.
struct Scene {
    std::vector<Affine34> camera_a, camera_b;
    std::vector<CameraMotion> camera_motion;
    std::vector<NebulaFrameBlock> blocks;
    std::vector<Kind> kinds;
    std::vector<std::vector<float>> joints;           // each block's at the step
    std::vector<std::vector<std::uint32_t>> flags;    // each block's scale flags
    std::vector<const core::ModelTables*> models;
    NebulaFrameList list{};
    core::ListData now;
    // The list of the step before, for the calc-mode-2 blocks' bases (each one's pair has the same index).
    std::vector<NebulaFrameBlock> blocks_before;
    NebulaFrameList list_before{};
    core::ListData before;
    // The light sets: one under each camera and one under none, lights in the world but for every third.
    std::vector<NebulaFrameLightSet> light_sets;
    std::vector<NebulaFrameLight> lights;
    std::vector<std::uint32_t> light_follow;
};

void make_scene(Scene& s, std::mt19937& random, const Model& rigid, const Model& weighted, const Model& billboard) {
    for (unsigned c = 0; c < 3u; ++c) {
        s.camera_a.push_back(joint_of(random, true));
        s.camera_b.push_back(nudge(random, s.camera_a.back()));
        CameraMotion m;
        galaxy::render::camera_motion(&s.camera_a.back(), &s.camera_b.back(), 0.0f, galaxy::render::CameraCutLimits{}, m);
        s.camera_motion.push_back(m);
    }
    // The third camera's motion is not known: its eye joints mix directly, not taken apart in the world.
    s.camera_motion[2].known = false;
    const std::uint32_t count = 140u;
    s.blocks.resize(count);
    s.kinds.resize(count);
    s.joints.resize(count);
    s.flags.resize(count);
    s.models.resize(count);
    s.blocks_before.assign(count, NebulaFrameBlock{});
    core::ListData& now = s.now;
    now.block_before.assign(count, NEBULA_NONE32);
    now.block_camera.resize(count);
    now.block_world_wanted.resize(count);
    now.motion_first.assign(count, NEBULA_NONE32);
    now.camera_motion = s.camera_motion;
    for (std::uint32_t b = 0; b < count; ++b) {
        const Kind kind = static_cast<Kind>(b % kKinds);
        const Model* model = kind == kRigid || kind == kEyeRigid || kind == kBaseRigid || kind == kSky ? &rigid
                             : kind == kWeighted || kind == kEyeWeighted || kind == kBaseWeighted ? &weighted
                             : kind == kBillboard || kind == kEyeBillboard || kind == kEyeSpace   ? &billboard
                                                                                                   : nullptr;
        // Calc mode 1's joints hold their camera's view; an eye-space block's are in the eye under no camera of its own,
        // held still under its pass's camera (every other one) or under none.
        const bool calc1 = kind >= kEyeRigid && kind <= kEyeBillboard;
        const bool eye_space = kind == kEyeSpace;
        const bool eye = calc1 || eye_space;
        const std::uint32_t joint_count = model != nullptr ? model->tables.joint_count : 1u;
        NebulaFrameBlock& block = s.blocks[b];
        block = NebulaFrameBlock{};
        block.flags = 0u;
        block.camera = eye_space ? NEBULA_NONE32 : b % 3u;
        block.calc_mode = calc1 ? 1u : kind == kBaseRigid || kind == kBaseWeighted ? 2u : 0u;
        if (kind == kSky) {
            block.flags |= NEBULA_BLOCK_AT_CAMERA;  // its centre in base's column 3, as Model.cpp writes it
        }
        if (block.calc_mode == 2u || kind == kSky) {
            // The base at the step and, but for every third block, a paired base of the step before.
            Affine34 base_b = joint_of(random, false, 2.0f, 30.0f);
            // A calc-mode-2 base turns far between steps (up to 90 degrees), as a planet's turning model does: taken at t
            // on a line the base would shrink half way; a sky's centre only moves.
            Affine34 base_a = kind == kSky ? nudge(random, base_b)
                                           : galaxy::render::affine_multiply(base_b, joint_of(random, true, 1.57f, 30.0f));
            if (kind == kSky) {
                for (unsigned r = 0; r < 3u; ++r) {
                    for (unsigned c = 0; c < 3u; ++c) base_b[r * 4u + c] = base_a[r * 4u + c] = 0.0f;
                }
            }
            std::memcpy(block.base, base_b.data(), sizeof(block.base));
            std::memcpy(s.blocks_before[b].base, base_a.data(), sizeof(block.base));
            now.block_before[b] = (b / kKinds) % 3u != 2u ? b : NEBULA_NONE32;
        }
        block.joint_count = joint_count;
        block.normals_from = NEBULA_NONE32;
        if (b >= kKinds && b % 13u == 4u) {
            // Its normal rows from the block of its kind a round before (Model.cpp normals_from): the same model's matrices.
            block.normals_from = b - kKinds;
        }
        if (b % 7u == 3u || b % 11u == 5u) {
            block.normal_scale[0] = 0.5f;
            block.normal_scale[1] = 2.0f;
            block.normal_scale[2] = 1.25f;
        }
        s.kinds[b] = kind;
        s.models[b] = model != nullptr ? &model->tables : nullptr;
        s.flags[b].assign(joint_count / 32u + 1u, 0u);
        now.block_camera[b] = eye_space ? ((b / kKinds) % 2u == 0u ? b % 3u : NEBULA_NONE32) : block.camera;
        const std::uint32_t held = now.block_camera[b];
        now.block_world_wanted[b] = b % 5u == 2u || b % 9u == 4u ? 1u : 0u;
        // The joints at both steps and their motions as pairing.cpp makes them.
        const bool moves = b % 6u != 1u;
        now.motion_first[b] = moves ? static_cast<std::uint32_t>(now.joint_motion.size()) : NEBULA_NONE32;
        for (std::uint32_t j = 0; j < joint_count; ++j) {
            const bool scale_free = (b + j) % 3u == 0u;
            if (scale_free) s.flags[b][j >> 5u] |= 1u << (j & 31u);
            Affine34 at_b, at_a;
            if (eye && held == NEBULA_NONE32) {
                at_a = joint_of(random, scale_free);
                at_b = nudge(random, at_a);
            } else if (eye) {
                const Affine34 world_a = joint_of(random, scale_free);
                at_a = galaxy::render::affine_multiply(s.camera_a[held], world_a);
                at_b = galaxy::render::affine_multiply(s.camera_b[held], nudge(random, world_a));
                if ((b + j) % 4u == 1u) {
                    at_a = at_b;  // held to the camera: the eye matrix did not change
                }
            } else {
                at_b = joint_of(random, scale_free);
                at_a = joint_of(random, scale_free);
            }
            s.joints[b].insert(s.joints[b].end(), at_b.begin(), at_b.end());
            if (!moves) continue;
            if (eye) {
                EyeMotion motion;
                // A joint of no match before (every fourth) is still in the world.
                static const CameraMotion kNoCamera{};
                galaxy::render::eye_motion((b + j) % 4u == 3u ? nullptr : &at_a, at_b,
                                           held != NEBULA_NONE32 ? s.camera_motion[held] : kNoCamera, held == NEBULA_NONE32,
                                           motion);
                now.joint_motion.push_back(static_cast<std::uint32_t>(now.eye_motions.size()));
                now.eye_motions.push_back(motion);
            } else if ((b + j) % 5u == 2u) {
                now.joint_motion.push_back(NEBULA_NONE32);  // this joint did not move
            } else {
                AffineMotion motion;
                galaxy::render::affine_motion(at_a, at_b, motion);
                now.joint_motion.push_back(static_cast<std::uint32_t>(now.motions.size()));
                now.motions.push_back(motion);
            }
        }
        block.joints = reinterpret_cast<const float (*)[4]>(s.joints[b].data());
        block.scale_flags = s.flags[b].data();
    }
    std::uniform_real_distribution<float> place(-900.0f, 900.0f);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    for (std::uint32_t c = 0; c <= s.camera_a.size(); ++c) {
        NebulaFrameLightSet set{};
        set.first = static_cast<std::uint32_t>(s.lights.size());
        set.count = 5u;
        set.follow_first = static_cast<std::uint32_t>(s.light_follow.size());
        set.camera_plus_one = c < s.camera_a.size() ? c + 1u : 0u;
        std::uint32_t follow = 0u;
        for (std::uint32_t l = 0; l < set.count; ++l) {
            NebulaFrameLight light{};
            for (float& v : light.color) v = 255.0f * (unit(random) * 0.5f + 0.5f);
            light.angle[0] = 1.0f;
            light.distance[0] = 1.0f;
            for (float& v : light.position) v = place(random);
            for (float& v : light.direction) v = unit(random);
            s.lights.push_back(light);
            follow |= l % 3u == 1u ? 1u << l : 0u;
        }
        s.light_follow.push_back(follow);
        s.light_sets.push_back(set);
    }
    s.list.light_sets = s.light_sets.data();
    s.list.lights = s.lights.data();
    s.list.light_follow = s.light_follow.data();
    s.list.light_set_count = static_cast<std::uint32_t>(s.light_sets.size());
    s.list.blocks = s.blocks.data();
    s.list.block_count = count;
    s.list.camera_count = static_cast<std::uint32_t>(s.camera_a.size());
    now.list = &s.list;
    s.list_before.blocks = s.blocks_before.data();
    s.list_before.block_count = count;
    s.before.list = &s.list_before;
}

struct Device {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    std::uint64_t fenced = 0u;
};

bool make_device(Device& d) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    D3D12_COMMAND_QUEUE_DESC qd{};
    return SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) && SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) &&
           SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&d.device))) &&
           SUCCEEDED(d.device->CreateCommandQueue(&qd, IID_PPV_ARGS(&d.queue))) &&
           SUCCEEDED(d.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&d.allocator))) &&
           SUCCEEDED(d.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, d.allocator.Get(), nullptr,
                                                 IID_PPV_ARGS(&d.list))) &&
           SUCCEEDED(d.list->Close()) && SUCCEEDED(d.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&d.fence)));
}

// The worst difference of `gpu` from `cpu` over a matrix's `count` floats: exact (0), or relative to the matrix's largest
// value (at least 1). A value that the sum makes small from large terms (an envelope's translations) is held to the
// size of its matrix, not to its own.
float worst(const float* gpu, const float* cpu, std::size_t count) {
    float scale = 1.0f, out = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        scale = std::max(scale, std::fabs(cpu[i]));
    }
    for (std::size_t i = 0; i < count; ++i) {
        out = std::max(out, std::fabs(gpu[i] - cpu[i]) / scale);
    }
    return out;
}

// The condition number of a place's 3 x 3 part (infinity norm, at least 1): an inverse transpose's relative error is the
// place's times it, so a normal's difference is held to its place's precision, not to how well its matrix is made.
float condition(const float* place) {
    double a[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) a[r][c] = place[r * 4 + c];
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (det == 0.0) {
        return 1.0f;
    }
    double inv[3][3];
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            const int r1 = (c + 1) % 3, r2 = (c + 2) % 3, c1 = (r + 1) % 3, c2 = (r + 2) % 3;
            inv[r][c] = (a[r1][c1] * a[r2][c2] - a[r1][c2] * a[r2][c1]) / det;
        }
    }
    double norm = 0.0, inverse = 0.0;
    for (int r = 0; r < 3; ++r) {
        norm = std::max(norm, std::fabs(a[r][0]) + std::fabs(a[r][1]) + std::fabs(a[r][2]));
        inverse = std::max(inverse, std::fabs(inv[r][0]) + std::fabs(inv[r][1]) + std::fabs(inv[r][2]));
    }
    return static_cast<float>(std::max(1.0, norm * inverse));
}

struct Result {
    float place[kKinds]{};   // each kind's place rows' worst difference
    float normal[kKinds]{};  // its normal rows'
    float light = 0.0f;      // the world lights' rows' worst difference
    float held_light = 0.0f; // the lights that follow the camera, or under no camera: any change
    std::uint32_t light_jobs = 0u;
    std::uint32_t jobs = 0u;
    std::uint32_t shared_normals = 0u;  // blocks whose normal rows are another's
    bool ran = false;

    [[nodiscard]] static bool weighted_kind(unsigned k) { return k == kWeighted || k == kEyeWeighted || k == kBaseWeighted; }
    [[nodiscard]] float worst_place(bool billboards) const {
        float out = 0.0f;
        for (unsigned k = 0; k < kKinds; ++k) {
            if (billboards == (k == kBillboard || k == kEyeBillboard || k == kEyeSpace) && !weighted_kind(k)) out = std::max(out, place[k]);
        }
        return out;
    }
    // A1.2: an envelope's place rows blend as dual quaternions where its joints are rigid (the device's roots and
    // divisions: held to 1e-5 of the matrix's largest value, as the rows between steps are).
    [[nodiscard]] float worst_weighted_place() const {
        float out = 0.0f;
        for (unsigned k = 0; k < kKinds; ++k) {
            if (weighted_kind(k)) out = std::max(out, place[k]);
        }
        return out;
    }
    [[nodiscard]] float worst_normal() const { return *std::max_element(normal, normal + kKinds); }
};

// The scene's list through the pass at `t`, packed with its motions when `packed_moving`, the walk between two steps
// when `moving`; against the walk's CPU rows. `plant`: one row the pass reads is moved, which the compare must catch: a
// camera row (kPlantCamera) or a calc-mode-2 block's base (kPlantBase).
enum Plant : unsigned { kPlantNone, kPlantCamera, kPlantBase };
Result run(Device& d, galaxy::render::ComposeRowsD3D12& pass, Scene& s, bool packed_moving, bool moving, float t, Plant plant) {
    Result result;
    core::ListData& now = s.now;
    const NebulaFrameList& list = s.list;
    // The walk's rows, as prepare_walk places them.
    std::vector<std::uint32_t> rows(list.block_count), world(list.block_count);
    std::uint32_t total = 0u;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const std::uint32_t matrices = s.models[b] != nullptr ? s.models[b]->draw_matrix_count : s.blocks[b].joint_count;
        rows[b] = total;
        total += matrices * core::kRowsPerMatrix;
        world[b] = now.block_world_wanted[b] != 0u ? total : rows[b];
        total += now.block_world_wanted[b] != 0u ? matrices * core::kRowsPerMatrix : 0u;
    }
    // The light sets' rows after the blocks', as the walk places them: a header, then four rows a light.
    std::vector<std::uint32_t> light_rows(list.light_set_count);
    for (std::uint32_t l = 0; l < list.light_set_count; ++l) {
        light_rows[l] = total;
        total += core::light_set_rows(list.light_sets[l].count);
    }
    expect(core::select_compose(now, s.models) == list.block_count, "every block of the scene is the pass's");
    core::pack_compose(now, &s.before, packed_moving, s.models, rows, world, light_rows);
    result.jobs = now.compose_jobs;
    {
        // The bound the frame's estimate counts before the walk packs (compose_inputs_bound): never under the packing.
        std::vector<const core::ModelTables*> distinct(s.models.begin(), s.models.end());
        std::sort(distinct.begin(), distinct.end());
        distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
        distinct.erase(std::remove(distinct.begin(), distinct.end(), nullptr), distinct.end());
        std::vector<core::GpuModel> held(distinct.size());
        for (std::size_t i = 0; i < distinct.size(); ++i) {
            const core::ModelTables& tables = *distinct[i];
            core::GpuModel& g = held[i];
            g.draw_matrices.assign(tables.draw_matrices, tables.draw_matrices + tables.draw_matrix_count);
            std::uint32_t envelopes = 0u;
            for (const NebulaModelDrawMatrix& m : g.draw_matrices) {
                if (m.weighted != 0u) envelopes = std::max(envelopes, m.index + 1u);
            }
            if (envelopes != 0u) g.envelopes.assign(tables.envelopes, tables.envelopes + envelopes);
            if (tables.inverse_bind_count != 0u) {
                g.inverse_binds.assign(&tables.inverse_binds[0][0], &tables.inverse_binds[0][0] + std::size_t{tables.inverse_bind_count} * 12u);
            }
            g.tables = tables;
        }
        std::vector<const core::GpuModel*> gpu(list.block_count, nullptr);
        for (std::uint32_t b = 0; b < list.block_count; ++b) {
            const auto at = std::lower_bound(distinct.begin(), distinct.end(), s.models[b]);
            if (s.models[b] != nullptr && at != distinct.end() && *at == s.models[b]) gpu[b] = &held[static_cast<std::size_t>(at - distinct.begin())];
        }
        expect(core::compose_inputs_bound(list, gpu) >= now.compose_inputs.size() * sizeof(float),
               "the inputs' bound holds the packing (the frame's estimate counts it where the kept region has no room)");
    }
    result.light_jobs = core::world_lights(list);

    std::vector<Affine34> cameras(list.camera_count);
    for (std::uint32_t c = 0; c < list.camera_count; ++c) {
        cameras[c] = moving ? galaxy::render::camera_at(s.camera_motion[c], t) : s.camera_b[c];
    }
    const std::size_t ring_bytes = std::size_t{16} << 20u;
    galaxy::render::gpu::UploadMemory ring = galaxy::render::gpu::create_upload_memory(
        d.device.Get(), ring_bytes, "compose test ring", galaxy::render::gpu::UploadPlace::GpuWritable);
    expect(ring && ring.writable, "the ring's memory takes the pass's writes");
    if (!ring || !ring.writable) {
        return result;
    }
    std::memset(ring.cpu, 0, ring_bytes);
    // The walk's rows at row 7 (not 0: the pass adds rows_at), its cameras after them; the list's inputs at 8 MB (the
    // ring's kept region past its segments), as the walk places them.
    const std::uint32_t rows_at = 7u;
    const std::uint32_t cameras_at = rows_at + total + 3u;
    const std::uint32_t inputs_at = static_cast<std::uint32_t>((ring_bytes / 2u) / 16u);
    auto* ring_rows = reinterpret_cast<float (*)[4]>(ring.cpu);
    const std::size_t packed_rows = now.compose_inputs.size() / 4u;
    expect((cameras_at + core::compose_camera_rows(now)) <= inputs_at && (inputs_at + packed_rows) * 16u <= ring_bytes,
           "the test's ring holds the inputs");
    std::memcpy(ring_rows[inputs_at], now.compose_inputs.data(), now.compose_inputs.size() * sizeof(float));
    core::write_compose_cameras(now, cameras, ring_rows + cameras_at);
    // The walk's light rows (each light at the step, in its own space).
    for (std::uint32_t l = 0; l < list.light_set_count; ++l) {
        const NebulaFrameLightSet& set = list.light_sets[l];
        std::memcpy(ring_rows[rows_at + light_rows[l] + core::kLightSetHeaderRows], list.lights + set.first,
                    std::size_t{set.count} * sizeof(NebulaFrameLight));
    }
    if (plant == kPlantCamera) {
        ring_rows[cameras_at][3] += 25.0f;  // the first camera 5 % of the scene's size to the side
    } else if (plant == kPlantBase) {
        // The first job's base with a calc-mode-2 block's, moved as far: the base at the step, or for a moving base the
        // step's end of its motion (the motion's b, three rows past its a), which is what the pass reads between steps.
        const auto* jobs = reinterpret_cast<const compose::Job*>(now.compose_inputs.data());
        for (std::uint32_t j = 0; j < now.compose_jobs; ++j) {
            if (jobs[j].base_row != compose::kNone) {
                const bool motion = moving && (jobs[j].flags & compose::kJobBaseMoving) != 0u;
                ring_rows[inputs_at + jobs[j].base_row + (motion ? 6u : 0u)][3] += 25.0f;
                break;
            }
        }
    }
    compose::Constants constants;
    constants.job_count = now.compose_jobs;
    constants.inputs_at = inputs_at;
    constants.cameras_at = cameras_at;
    constants.rows_at = rows_at;
    constants.moving = moving ? 1u : 0u;
    constants.t = moving ? t : 1.0f;

    auto* resource = static_cast<ID3D12Resource*>(galaxy::render::gpu::raw(ring.buffer));
    d.allocator->Reset();
    d.list->Reset(d.allocator.Get(), nullptr);
    galaxy::render::ComposeRowsD3D12::begin_submission(d.list.Get(), resource);
    pass.record(d.list.Get(), resource, ring.gpu, constants);
    expect(SUCCEEDED(d.list->Close()), "the pass's list closes");
    ID3D12CommandList* lists[] = {d.list.Get()};
    d.queue->ExecuteCommandLists(1u, lists);
    d.queue->Signal(d.fence.Get(), ++d.fenced);
    while (d.fence->GetCompletedValue() < d.fenced) {
        if (d.device->GetDeviceRemovedReason() != S_OK) {
            expect(false, "the device stays alive");
            return result;
        }
        SwitchToThread();
    }

    // The CPU's rows, as the walk made them until R5.8 (compose_reference.h).
    std::vector<float> joints_t;
    std::vector<std::vector<float>> eye_rows(list.block_count);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const NebulaFrameBlock& block = s.blocks[b];
        const Kind kind = s.kinds[b];
        ref::ComposeInput in;
        in.joints = block.joints;
        in.scale_flags = block.scale_flags;
        in.model = s.models[b];
        in.joint_count = block.joint_count;
        in.normal_scale = block.normal_scale;
        const std::uint32_t camera = now.block_camera[b];
        if (block.calc_mode != 1u && block.camera != NEBULA_NONE32) {
            in.view = reinterpret_cast<const float (*)[4]>(cameras[block.camera].data());
        }
        float base_at[3][4];
        if (block.calc_mode == 2u || kind == kSky) {
            std::memcpy(base_at, block.base, sizeof(base_at));
            if (moving && now.block_before[b] != NEBULA_NONE32) {
                // The base at t as compose_plan.cpp hands it on: the motion between the two bases, taken at t.
                Affine34 a{}, c{};
                std::memcpy(a.data(), s.blocks_before[now.block_before[b]].base, sizeof(base_at));
                std::memcpy(c.data(), block.base, sizeof(base_at));
                galaxy::render::AffineMotion motion;
                galaxy::render::affine_motion(a, c, motion);
                const Affine34 at_t = galaxy::render::affine_motion_at(motion, t);
                std::memcpy(base_at, at_t.data(), sizeof(base_at));
            }
            if (block.calc_mode == 2u) {
                in.base = base_at;
            }
        }
        // A sky's eye rows: its joints less its centre at t, under the camera's turn alone (NEBULA_BLOCK_AT_CAMERA).
        std::vector<float> sky_joints;
        Affine34 turn{};
        if (moving && now.motion_first[b] != NEBULA_NONE32) {
            joints_t.resize(std::size_t{block.joint_count} * 12u);
            auto* at = reinterpret_cast<float (*)[4]>(joints_t.data());
            ref::joints_at(now, block, b, t, camera != NEBULA_NONE32 ? &cameras[camera] : nullptr, at);
            in.joints = at;
        }
        const std::uint32_t matrices = ref::draw_matrices_of(in);
        std::vector<float> cpu(std::size_t{matrices} * core::kRowsPerMatrix * 4u);
        ref::ComposeInput eye_in = in;
        if (kind == kSky) {
            sky_joints.assign(&in.joints[0][0], &in.joints[0][0] + std::size_t{block.joint_count} * 12u);
            for (std::uint32_t j = 0; j < block.joint_count; ++j) {
                for (unsigned r = 0; r < 3u; ++r) sky_joints[j * 12u + r * 4u + 3u] -= base_at[r][3];
            }
            turn = cameras[block.camera];
            turn[3] = turn[7] = turn[11] = 0.0f;
            eye_in.joints = reinterpret_cast<const float (*)[4]>(sky_joints.data());
            eye_in.view = reinterpret_cast<const float (*)[4]>(turn.data());
        }
        ref::compose_rows(eye_in, reinterpret_cast<float (*)[4]>(cpu.data()));
        const auto compare = [&](std::uint32_t at, const std::vector<float>& want) {
            for (std::uint32_t m = 0; m < matrices; ++m) {
                const float* gpu = ring_rows[rows_at + at + m * core::kRowsPerMatrix];
                const float* expected = want.data() + m * core::kRowsPerMatrix * 4u;
                result.place[kind] = std::max(result.place[kind], worst(gpu, expected, 12u));
                result.normal[kind] =
                    std::max(result.normal[kind], worst(gpu + 12u, expected + 12u, 12u) / condition(expected));
            }
        };
        if (block.normals_from != NEBULA_NONE32) {
            // The source block's normal rows over its own, as the walk copied them.
            const std::vector<float>& from = eye_rows[block.normals_from];
            for (std::uint32_t m = 0; m < matrices && (m + 1u) * core::kRowsPerMatrix * 4u <= from.size(); ++m) {
                std::memcpy(cpu.data() + (m * core::kRowsPerMatrix + 3u) * 4u, from.data() + (m * core::kRowsPerMatrix + 3u) * 4u,
                            12u * sizeof(float));
            }
            ++result.shared_normals;
        }
        compare(rows[b], cpu);
        eye_rows[b] = cpu;
        if (now.block_world_wanted[b] != 0u) {
            ref::ComposeInput world_in = in;
            Affine34 eye_to_world{};
            if (block.calc_mode == 1u && camera != NEBULA_NONE32 && galaxy::render::affine_inverse(cameras[camera], eye_to_world)) {
                world_in.world_view = reinterpret_cast<const float (*)[4]>(eye_to_world.data());
            }
            std::vector<float> world_rows(cpu.size());
            ref::compose_world_rows(world_in, reinterpret_cast<float (*)[4]>(world_rows.data()));
            compare(world[b], world_rows);
        }
    }
    // The lights: a world light's place and direction under its set's camera (affine_transform_point, and the camera's
    // turn alone for the direction), the rest as the walk wrote them.
    for (std::uint32_t l = 0; l < list.light_set_count; ++l) {
        const NebulaFrameLightSet& set = list.light_sets[l];
        for (std::uint32_t n = 0; n < set.count; ++n) {
            NebulaFrameLight want = list.lights[set.first + n];
            const bool follows = (list.light_follow[set.follow_first] >> n & 1u) != 0u;
            if (set.camera_plus_one != 0u && !follows) {
                const Affine34& view = cameras[set.camera_plus_one - 1u];
                Affine34 turn = view;
                turn[3] = turn[7] = turn[11] = 0.0f;
                const NebulaFrameLight at = want;
                galaxy::render::affine_transform_point(view, at.position, want.position);
                galaxy::render::affine_transform_point(turn, at.direction, want.direction);
            }
            const float* gpu = ring_rows[rows_at + light_rows[l] + core::kLightSetHeaderRows + core::kRowsPerLight * n];
            const float off = worst(gpu, reinterpret_cast<const float*>(&want), 16u);
            if (set.camera_plus_one != 0u && !follows) {
                result.light = std::max(result.light, off);
            } else {
                result.held_light = std::max(result.held_light, off);
            }
        }
    }
    result.ran = true;
    return result;
}

void report(const char* what, const Result& r) {
    std::cerr << "[compose-test] " << what << " (" << r.jobs << " jobs):";
    for (unsigned k = 0; k < kKinds; ++k) {
        std::cerr << ' ' << kKindNames[k] << ' ' << r.place[k] << '/' << r.normal[k] << ';';
    }
    std::cerr << '\n';
}

void check(Device& d, galaxy::render::ComposeRowsD3D12& pass, const char* barriers) {
    std::mt19937 random(20261201u);
    Model rigid, weighted, billboard;
    rigid_model(rigid);
    weighted_model(weighted, random);
    billboard_model(billboard);
    Scene scene;
    make_scene(scene, random, rigid, weighted, billboard);
    std::uint32_t still = 0u, still_split = 0u, split = 0u, mixed = 0u;
    for (const EyeMotion& m : scene.now.eye_motions) {
        still += m.still && !m.split ? 1u : 0u;
        still_split += m.still && m.split ? 1u : 0u;
        split += m.split && !m.still ? 1u : 0u;
        mixed += !m.split && !m.still ? 1u : 0u;
    }
    expect(still != 0u && still_split != 0u && split != 0u && mixed != 0u,
           "the scene's eye motions are still (in the eye and in the world), taken apart, and mixed directly");

    std::cerr << "[compose-test] " << barriers << " barriers (place/normal worst by kind)\n";
    const Result step = run(d, pass, scene, false, false, 1.0f, kPlantNone);
    report("step", step);
    std::cerr << "[compose-test] lights: " << step.light_jobs << " world lights, worst " << step.light << ", held "
              << step.held_light << '\n';
    expect(step.light_jobs == 9u, "each set under a camera has a light job a world light (3 cameras, 3 world lights)");
    expect(step.ran && step.light <= 1e-6f, "a world light's place and direction are the camera's times the light's");
    expect(step.ran && step.held_light == 0.0f, "a light that follows the camera, or under no camera, is left as written");
    expect(step.ran && step.worst_place(false) == 0.0f, "at a step the pass's place rows are the CPU's to the bit");
    expect(step.ran && step.worst_place(true) <= 1e-6f, "at a step a billboard's place rows are the CPU's (device roots)");
    expect(step.ran && step.worst_weighted_place() <= 1e-5f, "at a step an envelope's place rows are the CPU's dual quaternions");
    expect(step.ran && step.worst_normal() <= 1e-6f, "at a step the pass's normal rows are the CPU's (device division)");
    expect(step.shared_normals != 0u, "blocks take another block's normal rows");
    const Result after = run(d, pass, scene, true, false, 1.0f, kPlantNone);
    report("step, packed moving", after);
    expect(after.ran && after.worst_place(false) == 0.0f && after.worst_place(true) <= 1e-6f && after.worst_normal() <= 1e-6f,
           "a walk at a step of a list packed for its motions takes the joints at the step");
    const Result between = run(d, pass, scene, true, true, 0.37f, kPlantNone);
    report("between", between);
    expect(between.ran && between.worst_place(false) <= 1e-5f && between.worst_place(true) <= 1e-5f &&
               between.worst_weighted_place() <= 1e-5f && between.worst_normal() <= 1e-5f,
           "between two steps the pass's rows are the CPU's at joints_at (device sines)");
    const Result planted = run(d, pass, scene, false, false, 1.0f, kPlantCamera);
    expect(planted.ran && planted.worst_place(false) > 1e-3f, "a planted wrong camera row is caught");
    expect(planted.ran && planted.light > 1e-3f, "a planted wrong camera row is caught in the lights");
    const Result planted_base = run(d, pass, scene, true, true, 0.37f, kPlantBase);
    const float base_worst = std::max(planted_base.place[kBaseRigid], planted_base.place[kBaseWeighted]);
    expect(planted_base.ran && base_worst > 1e-3f, "a planted wrong calc-mode-2 base is caught");
    std::cerr << "[compose-test] planted camera " << planted.worst_place(false) << ", base " << base_worst << '\n';
}

}  // namespace

// The bound against the sphere item_culled made from the CPU's rows (the draw matrix's place at t: the joint mixed as
// joints_at mixes it, then compose_rows under the view, a billboard's turn included): still and moving joints, scaled
// and not, the turns of the billboard model's joints (none, whole, about Y), each in a turn of a view and a scaled one.
// It holds when that sphere lies inside the bound's, to the rounding of the two centres.
void check_bound() {
    std::mt19937 random(0x52357u);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    Model board;
    billboard_model(board);
    float worst_gap = -1e30f;
    unsigned cases = 0u, caught = 0u;
    for (unsigned n = 0; n < 3000u; ++n) {
        const bool scale_free = n % 3u == 0u;
        const Affine34 a = joint_of(random, scale_free);
        const Affine34 b = n % 4u == 0u ? a : n % 4u == 1u ? nudge(random, a) : joint_of(random, scale_free);
        AffineMotion motion;
        galaxy::render::affine_motion(a, b, motion);
        const bool still = n % 5u == 0u;
        const std::uint32_t joint = (n / 5u) % 4u;
        float lo[3], hi[3];
        for (unsigned k = 0; k < 3u; ++k) {
            const float centre = unit(random) * 60.0f, half = std::fabs(unit(random)) * (n % 7u == 0u ? 0.5f : 80.0f);
            lo[k] = centre - half;
            hi[k] = centre + half;
        }
        const std::array<float, 4> bound = core::joint_bound(still ? nullptr : &motion, reinterpret_cast<const float (*)[4]>(b.data()),
                                                             board.joints[joint].billboard != 0u, lo, hi);
        expect(bound[3] >= 0.0f, "a finite joint has a bound");
        for (unsigned s = 0; s <= 8u; ++s) {
            const float t = static_cast<float>(s) / 8.0f;
            const Affine34 at = still ? b : galaxy::render::affine_motion_at(motion, t);
            Affine34 view = joint_of(random, true);
            if (s % 3u == 2u) {
                const float scale = 0.5f + std::fabs(unit(random)) * 2.0f;
                for (unsigned i = 0; i < 12u; ++i) view[i] *= scale;
            }
            std::vector<float> joints(4u * 12u, 0.0f);
            for (std::uint32_t j = 0; j < 4u; ++j) {
                joints[j * 12u] = joints[j * 12u + 5u] = joints[j * 12u + 10u] = 1.0f;
            }
            std::memcpy(joints.data() + joint * 12u, at.data(), sizeof(float) * 12u);
            const std::uint32_t flags = 0u;
            ref::ComposeInput in;
            in.joints = reinterpret_cast<const float (*)[4]>(joints.data());
            in.scale_flags = &flags;
            in.model = &board.tables;
            in.joint_count = 4u;
            in.view = reinterpret_cast<const float (*)[4]>(view.data());
            float rows[4u * core::kRowsPerMatrix][4];
            ref::compose_rows(in, rows);
            // item_culled's sphere from the CPU's rows.
            const float (*place)[4] = rows + joint * core::kRowsPerMatrix;
            float centre[3], radius = 0.0f;
            for (unsigned r = 0; r < 3u; ++r) {
                float extent = 0.0f;
                float value = place[r][3];
                for (unsigned c = 0; c < 3u; ++c) {
                    value += place[r][c] * (lo[c] + hi[c]) * 0.5f;
                    extent += std::fabs(place[r][c]) * (hi[c] - lo[c]) * 0.5f;
                }
                centre[r] = value;
                radius += extent * extent;
            }
            radius = std::sqrt(radius);
            // The bound through the view, as item_culled takes it.
            float seen[3], apart = 0.0f, size = 0.0f;
            for (unsigned r = 0; r < 3u; ++r) {
                seen[r] = view[r * 4u + 3u] + view[r * 4u] * bound[0] + view[r * 4u + 1u] * bound[1] + view[r * 4u + 2u] * bound[2];
                apart += (seen[r] - centre[r]) * (seen[r] - centre[r]);
                size += seen[r] * seen[r] + centre[r] * centre[r];
            }
            apart = std::sqrt(apart);
            const float reach = bound[3] * core::view_stretch(view);
            const float rounding = 4e-6f * (std::sqrt(size) + reach);
            const float gap = apart + radius - reach - rounding;
            worst_gap = std::max(worst_gap, gap / (reach + 1.0f));
            caught += apart + radius - reach * 0.5f - rounding > 0.0f ? 1u : 0u;
            ++cases;
            if (still) {
                break;
            }
        }
    }
    std::cout << "[bound-test] " << cases << " cases: worst gap " << worst_gap << " of the radius; half radius caught in "
              << caught << '\n';
    expect(worst_gap <= 0.0f, "the bound holds the CPU rows' sphere at every t");
    expect(caught * 4u > cases, "a bound of half the radius is caught");
}

int main() {
    check_bound();
    Device d;
    if (!make_device(d)) {
        std::cerr << "FAILED: WARP device\n";
        return 1;
    }
    galaxy::render::ComposeRowsD3D12 pass;
    expect(pass.initialize(d.device.Get()), "the pass's pipeline is made");
    if (pass.ready()) {
        check(d, pass, "legacy");
        // The enhanced barriers' path, where the device has them (renderer_d3d12.cpp chooses it so).
        ComPtr<ID3D12Device10> device10;
        D3D12_FEATURE_DATA_D3D12_OPTIONS12 options{};
        if (SUCCEEDED(d.device.As(&device10)) &&
            SUCCEEDED(d.device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &options, sizeof(options))) &&
            options.EnhancedBarriersSupported) {
            galaxy::render::BarrierPath::device = device10.Get();
            check(d, pass, "enhanced");
            galaxy::render::BarrierPath::device = nullptr;
        }
    }
    expect(d.device->GetDeviceRemovedReason() == S_OK, "the device stays alive");
    if (failures != 0) {
        std::cerr << "compose_rows_tests: " << failures << " failed\n";
        return 1;
    }
    std::cout << "compose_rows_tests: pass\n";
    return 0;
}
