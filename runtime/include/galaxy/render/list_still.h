// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
// Telling a picture that repeats the one before it (G10.13, M-034): a refresh missed while the screen shows the same
// picture before and after is one no player sees (galaxy/pacing.h Picture::still_run). Judged from what the frame list
// draws, so a moving overlay over a black load (the scenario select, the star pointer, a loading mark: all drawn by the
// list) keeps its misses. Only while a closed wipe covers the screen or a scene loads: in play no list is read twice.
// A wrong answer can only be "moving": the same picture told moving counts its misses as a player's.
#include "nebula_frame_list.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace galaxy::render {

// A hash of bytes, eight at a time, each mixed in with a multiply and a shift; the length is mixed in too.
class DrawsHash {
public:
    void add(const void* data, std::size_t bytes) noexcept {
        const auto* at = static_cast<const unsigned char*>(data);
        if (at == nullptr) {
            bytes = 0u;
        }
        std::size_t i = 0u;
        std::uint64_t word = 0u;
        for (; i + 8u <= bytes; i += 8u) {
            std::memcpy(&word, at + i, 8u);
            mix(word);
        }
        word = 0u;
        if (i < bytes) {
            std::memcpy(&word, at + i, bytes - i);
        }
        mix(word);
        mix(static_cast<std::uint64_t>(bytes));
    }
    template <class T>
    void value(const T& v) noexcept {
        add(&v, sizeof(v));
    }
    [[nodiscard]] std::uint64_t result() const noexcept { return h_; }

private:
    void mix(std::uint64_t word) noexcept {
        h_ = (h_ ^ word) * 0x9E3779B97F4A7C15ull;
        h_ ^= h_ >> 31u;
    }
    std::uint64_t h_ = 0xCBF29CE484222325ull;
};

// Everything of a list a walk reads, by content: the arrays, and what a block's and a constants' pointers name (the
// pointers themselves are left out, as are the fields between that hold nothing, the world's step count, and the host's
// own game_frame and released).
[[nodiscard]] inline std::uint64_t list_draws_hash(const NebulaFrameList& l) noexcept {
    DrawsHash h;
    for (std::uint32_t i = 0u; i < l.pass_count; ++i) {
        const NebulaFramePass& p = l.passes[i];
        h.add(&p, offsetof(NebulaFramePass, reserved));
        h.add(&p.over_frame_texture, sizeof(NebulaFramePass) - offsetof(NebulaFramePass, over_frame_texture));
    }
    h.value(l.pass_count);
    h.add(l.items, sizeof(NebulaFrameItem) * l.item_count);
    h.add(l.views, sizeof(NebulaFrameView) * l.view_count);
    h.add(l.cameras, sizeof(NebulaFrameCamera) * l.camera_count);
    for (std::uint32_t i = 0u; i < l.block_count; ++i) {
        const NebulaFrameBlock& b = l.blocks[i];
        h.add(&b.model, offsetof(NebulaFrameBlock, normals_from) + sizeof(b.normals_from) - offsetof(NebulaFrameBlock, model));
        h.add(b.joints, sizeof(float[4]) * 3u * b.joint_count);
        h.add(b.scale_flags, sizeof(std::uint32_t) * ((b.joint_count + 31u) / 32u));
    }
    h.value(l.block_count);
    h.add(l.light_sets, sizeof(NebulaFrameLightSet) * l.light_set_count);
    h.add(l.lights, sizeof(NebulaFrameLight) * l.light_count);
    h.add(l.light_follow, sizeof(std::uint32_t) * l.light_follow_count);
    for (std::uint32_t i = 0u; i < l.constants_count; ++i) {
        const NebulaFrameConstants& c = l.constants[i];
        h.value(c.slot);
        h.value(c.vertex_rows);
        h.value(c.pixel_rows);
        if (c.slot == NEBULA_NONE32) {  // else the registered slot's rows: nothing of the list's to read
            h.add(c.rows, sizeof(float[4]) * (std::size_t{c.vertex_rows} + c.pixel_rows));
        }
        h.add(c.coord_rows, sizeof(std::uint32_t) * c.coord_row_count);
        h.value(c.flags);
        h.value(c.instance);  // step 3's new path (FRAME-MODEL 2.11): the instance and ambient pair named, the draw's own sources
        h.value(c.ambient);
        h.add(c.sources, sizeof(NebulaFrameSource) * c.source_count);
        h.value(c.source_count);
        h.value(c.camera);
    }
    h.value(l.constants_count);
    h.add(l.sources, sizeof(NebulaFrameSource) * l.source_count);  // the instances' sources written with this list
    h.value(l.source_count);
    h.add(l.source_values, sizeof(float[4]) * l.source_value_count);
    h.value(l.source_value_count);
    h.add(l.ambients, sizeof(float[4]) * 2u * l.ambient_count);
    h.value(l.ambient_count);
    h.add(l.ring_vertices, static_cast<std::size_t>(l.ring_vertex_bytes));
    h.add(l.ring_indices, sizeof(std::uint32_t) * l.ring_index_count);
    h.add(l.instance_rows, sizeof(float[4]) * l.instance_row_count);
    h.value(l.flags);
    h.value(l.camera_epoch);
    h.value(l.sky_up_known);
    h.add(l.sky_up, sizeof(l.sky_up));
    h.add(l.water_point, sizeof(l.water_point));
    h.add(l.water_up, sizeof(l.water_up));
    return h.result();
}

// A list that runs code of its own at each picture (draw.native, draw.post): what it shows is not in its bytes.
[[nodiscard]] inline bool list_draws_by_itself(const NebulaFrameList& l) noexcept {
    if (l.native_call_count != 0u) {
        return true;
    }
    for (std::uint32_t i = 0u; i < l.pass_count; ++i) {
        if (l.passes[i].kind == NEBULA_PASS_POST || l.passes[i].kind == NEBULA_PASS_NATIVE) {
            return true;
        }
    }
    return false;
}

// The lists as they arrive, and the run of the same picture each belongs to.
class ListStill {
public:
    // `covered`: a closed wipe covers the screen or a scene loads. `changed`: something outside the list's bytes changes
    // what it shows (an image written again, a movie frame). The run the list's picture belongs to: lists with the same
    // number other than 0 draw the same picture, with nothing else between them; 0: its picture is a moving one, or
    // not known.
    [[nodiscard]] std::uint64_t arrive(const NebulaFrameList* list, bool covered, bool changed) noexcept {
        if (list == nullptr || !covered) {
            known_ = false;
            ++run_;
            return 0u;
        }
        const std::uint64_t hash = list_draws_hash(*list);
        const bool same = known_ && hash == hash_ && !changed && !list_draws_by_itself(*list);
        known_ = true;
        hash_ = hash;
        if (!same) {
            ++run_;
            return 0u;
        }
        return run_;
    }

private:
    std::uint64_t hash_ = 0u;
    std::uint64_t run_ = 1u;
    bool known_ = false;
};

}  // namespace galaxy::render
