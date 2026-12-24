// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The pose pass's CPU parts (render/rt/rt_pose_pass.h).
#include "render/rt/rt_pose_pass.h"

#include "galaxy/math/continuous_motion.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace galaxy::render::rt {

namespace {

Affine34 entry_of(std::span<const float> table, std::size_t index) noexcept {
    Affine34 m{};
    std::copy_n(table.begin() + static_cast<std::ptrdiff_t>(index * kPoseEntryFloats), kPoseEntryFloats, m.begin());
    return m;
}

bool finite_all(const float* v, std::size_t n) noexcept {
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(v[i])) {
            return false;
        }
    }
    return true;
}

// The cofactors of a 3x3 (rows of a 3x4): its inverse transpose up to the determinant's scale and sign (rt_pose.hlsl).
void cofactors(const float m[12], float out[9]) noexcept {
    const float r[3][3] = {{m[0], m[1], m[2]}, {m[4], m[5], m[6]}, {m[8], m[9], m[10]}};
    const auto cross = [](const float a[3], const float b[3], float* c) {
        c[0] = a[1] * b[2] - a[2] * b[1];
        c[1] = a[2] * b[0] - a[0] * b[2];
        c[2] = a[0] * b[1] - a[1] * b[0];
    };
    cross(r[1], r[2], out);
    cross(r[2], r[0], out + 3);
    cross(r[0], r[1], out + 6);
}

}  // namespace

bool pose_palette(std::span<const float> joints, std::span<const float> inverse_binds, const Affine34& to_tracer, std::vector<float>& out) {
    out.clear();
    if (joints.size() % kPoseEntryFloats != 0u || joints.size() != inverse_binds.size() || joints.empty()) {
        return false;
    }
    const std::size_t count = joints.size() / kPoseEntryFloats;
    out.resize(joints.size());
    for (std::size_t j = 0; j < count; ++j) {
        const Affine34 placed = affine_multiply(to_tracer, affine_multiply(entry_of(joints, j), entry_of(inverse_binds, j)));
        std::copy(placed.begin(), placed.end(), out.begin() + static_cast<std::ptrdiff_t>(j * kPoseEntryFloats));
    }
    // A joint that is not a number (one of a body beside Beach Bowl's first eel, every picture) goes with the last one before
    // it that is, the first ones with the first that is: its vertices stay on the body. The pose pass put them at the tracer's
    // origin, and a triangle with one such corner was a sliver from the body to the middle of the world.
    const auto good = [&](std::size_t j) {
        return std::all_of(out.begin() + static_cast<std::ptrdiff_t>(j * kPoseEntryFloats),
                           out.begin() + static_cast<std::ptrdiff_t>((j + 1u) * kPoseEntryFloats), [](float v) { return std::isfinite(v); });
    };
    std::size_t last = 0u;
    while (last < count && !good(last)) {
        ++last;
    }
    for (std::size_t j = 0; j < count && last < count; ++j) {
        if (good(j)) {
            last = j;
            continue;
        }
        std::copy_n(out.begin() + static_cast<std::ptrdiff_t>(last * kPoseEntryFloats), kPoseEntryFloats,
                    out.begin() + static_cast<std::ptrdiff_t>(j * kPoseEntryFloats));
    }
    return true;
}

bool pose_bind_table(std::span<const NebulaModelDrawMatrix> draws, std::span<const float> inverse_binds, std::vector<float>& out) {
    out.clear();
    const std::size_t joints = inverse_binds.size() / kPoseEntryFloats;
    out.resize(draws.size() * kPoseEntryFloats);
    for (std::size_t d = 0; d < draws.size(); ++d) {
        Affine34 bind_from_draw = affine_identity();
        if (draws[d].weighted == 0u) {
            if (draws[d].index >= joints || !affine_inverse(entry_of(inverse_binds, draws[d].index), bind_from_draw)) {
                out.clear();
                return false;
            }
        }
        std::copy(bind_from_draw.begin(), bind_from_draw.end(), out.begin() + static_cast<std::ptrdiff_t>(d * kPoseEntryFloats));
    }
    return true;
}

std::uint64_t pose_hash(std::span<const float> palette) noexcept {
    std::uint64_t h = 14695981039346656037ull;
    for (const float f : palette) {
        std::uint32_t bits = 0u;
        std::memcpy(&bits, &f, 4u);
        for (unsigned i = 0; i < 4u; ++i) {
            h = (h ^ ((bits >> (8u * i)) & 0xFFu)) * 1099511628211ull;
        }
    }
    return h != 0u ? h : 1u;
}

std::uint64_t PoseHold::identity(std::uint64_t key, std::span<const float> palette, std::uint64_t frame) {
    Held& held = held_[key];
    held.seen = frame;
    bool within = held.hash != 0u && held.palette.size() == palette.size();
    for (std::size_t i = 0; within && i < palette.size(); ++i) {
        const bool place = i % 4u == 3u;  // row-major 3x4: the fourth of each row
        const float bound = place ? kPoseHoldPlace + kPoseHoldPlaceShare * std::abs(held.palette[i]) : kPoseHoldLinear;
        within = std::abs(palette[i] - held.palette[i]) <= bound;  // false for a value that is not a number
    }
    if (!within) {
        held.palette.assign(palette.begin(), palette.end());
        held.hash = pose_hash(palette);
    }
    return held.hash;
}

void PoseHold::forget_unseen(std::uint64_t frame, std::uint64_t frames) {
    for (auto it = held_.begin(); it != held_.end();) {
        it = frame - it->second.seen > frames ? held_.erase(it) : std::next(it);
    }
}

bool pose_vertex(const float position[3], const float normal[3], std::uint32_t draw, const std::uint8_t weights[kPoseWeightBytes],
                 std::span<const float> palette, std::span<const float> binds, float placed[3], float placed_normal[3]) noexcept {
    placed[0] = placed[1] = placed[2] = 0.0f;
    placed_normal[0] = placed_normal[1] = 0.0f;
    placed_normal[2] = 1.0f;
    const std::size_t joint_count = palette.size() / kPoseEntryFloats, draw_count = binds.size() / kPoseEntryFloats;
    std::uint16_t joint[4], weight[4];
    std::memcpy(joint, weights, 8u);
    std::memcpy(weight, weights + 8u, 8u);
    if (draw >= draw_count || !finite_all(position, 3u)) {
        return false;
    }
    const Affine34 bind_from_draw = entry_of(binds, draw);
    if (!finite_all(bind_from_draw.data(), 12u)) {
        return false;
    }
    // The weighted joints blended as rt_pose.hlsl blends them (A1.2): dual quaternions where they are rigid and of one
    // handedness, else the linear blend (galaxy/math/continuous_motion.h dqs_blend, which the shader follows step for step).
    Affine34 entries[4]{};
    const float* joints[4]{};
    float w[4]{};
    unsigned used = 0u;
    for (unsigned k = 0; k < 4u; ++k) {
        if (weight[k] == 0u) {
            continue;
        }
        if (joint[k] >= joint_count) {
            return false;
        }
        entries[used] = entry_of(palette, joint[k]);
        if (!finite_all(entries[used].data(), 12u)) {
            return false;
        }
        joints[used] = entries[used].data();
        w[used] = static_cast<float>(weight[k]) / 65535.0f;
        ++used;
    }
    float blended[12]{};
    (void)galaxy::math::dqs_blend(joints, w, used, blended);
    float bind[3];
    affine_transform_point(bind_from_draw, position, bind);
    Affine34 b{};
    std::copy_n(blended, 12u, b.begin());
    affine_transform_point(b, bind, placed);
    if (!finite_all(placed, 3u)) {
        placed[0] = placed[1] = placed[2] = 0.0f;
        return false;
    }
    float cb[9], cd[9];
    cofactors(blended, cb);
    cofactors(bind_from_draw.data(), cd);
    float nd[3];
    for (unsigned r = 0; r < 3u; ++r) {
        nd[r] = cd[r * 3u] * normal[0] + cd[r * 3u + 1u] * normal[1] + cd[r * 3u + 2u] * normal[2];
    }
    float n[3];
    for (unsigned r = 0; r < 3u; ++r) {
        n[r] = cb[r * 3u] * nd[0] + cb[r * 3u + 1u] * nd[1] + cb[r * 3u + 2u] * nd[2];
    }
    const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (std::isfinite(length) && length > 1e-15f) {
        for (unsigned r = 0; r < 3u; ++r) {
            placed_normal[r] = n[r] / length;
        }
    }
    return true;
}

PoseSchedule::PoseSchedule(std::uint64_t capacity) { reset(capacity); }

std::uint64_t PoseSchedule::slot_bytes(std::uint32_t vertices) noexcept {
    const std::uint64_t one = (std::uint64_t{vertices} * kPosedVertexBytes + 255u) / 256u * 256u;
    return 2u * one;
}

void PoseSchedule::reset(std::uint64_t capacity) {
    pages_ = RangePages{};
    capacity_ = capacity;
    if (capacity != 0u) {
        pages_.add_page(0u, capacity);
    }
    draws_.clear();
    retired_.clear();
}

bool PoseSchedule::name(std::uint64_t key, std::uint32_t vertices, std::uint64_t hash, std::uint64_t frame, PoseStep& out) {
    if (frame != frame_) {
        frame_ = frame;
        posed_ = skipped_ = 0u;
    }
    out = PoseStep{};
    if (vertices == 0u) {
        return false;
    }
    auto found = draws_.find(key);
    if (found != draws_.end() && found->second.vertices != vertices) {
        // Another vertex count under the key (a form wanted since): placed anew.
        retired_.emplace_back(frame, found->second.range);
        draws_.erase(found);
        found = draws_.end();
    }
    if (found == draws_.end()) {
        const Range range = pages_.take(slot_bytes(vertices));
        if (!range) {
            return false;
        }
        Draw draw;
        draw.range = range;
        draw.vertices = vertices;
        found = draws_.emplace(key, draw).first;
    }
    Draw& draw = found->second;
    draw.named_frame = frame;
    const std::uint64_t half = slot_bytes(vertices) / 2u;
    if (draw.posed && draw.hash == hash) {
        // Its pose as last posed: its vertices stand where they are, and they did not move.
        out.pose = false;
        out.write_at = out.prev_at = draw.range.offset + draw.current * half;
        ++skipped_;
        return true;
    }
    draw.hash_before = draw.hash;
    draw.current_before = draw.current;
    draw.posed_before = draw.posed;
    out.pose = true;
    out.first = !draw.posed;
    const std::uint32_t previous = draw.current;
    draw.current = draw.posed ? previous ^ 1u : 0u;
    out.write_at = draw.range.offset + draw.current * half;
    out.prev_at = draw.posed ? draw.range.offset + previous * half : out.write_at;
    draw.hash = hash;
    draw.posed = true;
    ++posed_;
    return true;
}

void PoseSchedule::not_posed(std::uint64_t key) noexcept {
    const auto found = draws_.find(key);
    if (found == draws_.end()) {
        return;
    }
    Draw& draw = found->second;
    draw.hash = draw.hash_before;
    draw.current = draw.current_before;
    draw.posed = draw.posed_before;
    --posed_;
}

void PoseSchedule::end_frame(std::uint64_t frame) {
    for (auto it = draws_.begin(); it != draws_.end();) {
        if (frame - it->second.named_frame > Geometry::kFramesToForget) {
            retired_.emplace_back(frame, it->second.range);
            it = draws_.erase(it);
        } else {
            ++it;
        }
    }
    std::erase_if(retired_, [&](const std::pair<std::uint64_t, Range>& entry) {
        if (frame <= entry.first + kFramesToRelease) {
            return false;
        }
        pages_.give_back(entry.second);
        return true;
    });
}

ParticleQuads::ParticleQuads(std::uint32_t least) : least_(std::max(least, 1u)) { resize(least_); }

void ParticleQuads::resize(std::uint32_t capacity) {
    capacity_ = capacity;
    positions_.resize(std::size_t{capacity} * 18u, 0.0f);
    indices_.resize(std::size_t{capacity} * kParticleFaces * 3u);
    for (std::uint32_t q = 0; q < capacity; ++q) {
        for (std::uint32_t f = 0; f < kParticleFaces; ++f) {
            const bool turned = (f ^ f >> 1u ^ f >> 2u) % 2u == 0u;  // every face wound alike: its front the side seen from inside
            for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                indices_[(std::size_t{q} * kParticleFaces + f) * 3u + (turned && axis != 0u ? 3u - axis : axis)] = q * 6u + axis * 2u + (f >> axis & 1u);
            }
        }
    }
}

void ParticleQuads::update(std::span<const ParticleQuad> live) {
    live_ = static_cast<std::uint32_t>(live.size());
    std::uint32_t room = capacity_;
    while (room < live_) {
        room *= 2u;
    }
    roomy_ = room / 2u >= least_ && live_ <= room / 4u ? roomy_ + 1u : 0u;
    if (roomy_ >= kFramesToShrink) {
        room /= 2u;
        roomy_ = 0u;
    }
    if (room != capacity_) {
        resize(room);
    }
    for (std::uint32_t q = 0; q < live_; ++q) {
        std::memcpy(positions_.data() + std::size_t{q} * 18u, live[q].points, sizeof(live[q].points));
    }
    for (std::uint32_t q = live_; q < capacity_; ++q) {
        float* points = positions_.data() + std::size_t{q} * 18u;
        for (unsigned c = 1; c < 6u; ++c) {
            std::copy_n(points, 3u, points + c * 3u);
        }
    }
}

bool ParticleQuads::collapsed(std::uint32_t slot) const noexcept {
    if (slot >= capacity_) {
        return false;
    }
    const float* points = positions_.data() + std::size_t{slot} * 18u;
    for (unsigned c = 1; c < 6u; ++c) {
        if (std::memcmp(points, points + c * 3u, 12u) != 0) {
            return false;
        }
    }
    return true;
}

TriangleInput ParticleQuads::input(gpu::Address positions, gpu::Address indices) const noexcept {
    TriangleInput in;
    in.positions = positions;
    in.position_stride = 12u;
    in.vertex_count = capacity_ * 6u;
    in.indices = indices;
    in.index_count = capacity_ * kParticleFaces * 3u;
    in.index_bytes = 4u;
    in.once = true;
    return in;
}

}  // namespace galaxy::render::rt
