// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The draw walker's plans for a list, made once before its first walk (draw_walker.cpp RenderCore::walk_list): scene
// depth clears left for the next pass to make, and what each pass asks of the scene's depth (the order and the passes
// dropped are frame_plan.h's); and the keys a pass's kind, states and tables give, to check the list's stated ones. Each reads
// the list and only what a Lookup says of it, so a test plans a list with no GPU (walk_plan_tests.cpp):
//   std::uint32_t state(std::uint32_t pipeline) const   the pipeline's state word (NEBULA_STATE_*, nebula_model.h)
//   void textures(std::uint32_t table, Fn fn) const     fn(texture) for each texture the table names
//   bool is_target(std::uint32_t texture) const         the texture is a target a pass draws into

#include <nebula_frame_list.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace galaxy::render::core {

// Pass p's keys as the host derives them from its kind, its items' pipeline states and the targets their tables name
// (nebula_frame_list.h, keys), each once: what the list states (NebulaFramePass.first_key; Frame::passKeys) as sets.
template <class Lookup>
void derive_pass_keys(const NebulaFrameList& list, const Lookup& lookup, std::uint32_t p, std::vector<std::uint32_t>& reads,
                      std::vector<std::uint32_t>& writes) {
    reads.clear();
    writes.clear();
    const auto add = [](std::vector<std::uint32_t>& keys, std::uint32_t key) {
        if (std::find(keys.begin(), keys.end(), key) == keys.end()) {
            keys.push_back(key);
        }
    };
    const NebulaFramePass& pass = list.passes[p];
    const bool frame = pass.target == 0u;
    const std::uint32_t colour = frame ? static_cast<std::uint32_t>(NEBULA_KEY_FRAME_COLOR) : pass.target;
    switch (pass.kind) {
    case NEBULA_PASS_DRAW: {
        if (pass.over_frame_texture != 0u) {
            add(reads, NEBULA_KEY_FRAME_COLOR);
            add(writes, pass.over_frame_texture);
        }
        if (pass.over_frame_depth != 0u) {
            add(reads, NEBULA_KEY_FRAME_DEPTH);
            add(writes, pass.over_frame_depth);
        }
        add(writes, colour);
        const std::uint32_t end = pass.first_item + pass.item_count;
        for (std::uint32_t i = pass.first_item; i < end; ++i) {
            lookup.textures(list.items[i].textures, [&](std::uint32_t texture) {
                if (lookup.is_target(texture)) {
                    add(reads, texture);
                }
            });
            if (!frame) {
                continue;
            }
            const std::uint32_t state = lookup.state(list.items[i].pipeline);
            if ((state & (1u << 10u)) != 0u && ((state >> 11u) & 7u) != 7u) {
                add(reads, NEBULA_KEY_FRAME_DEPTH);
            }
            if (((state >> 20u) & 3u) != 0u) {
                add(reads, NEBULA_KEY_FRAME_STENCIL);
            }
            if ((state & (1u << 14u)) != 0u) {
                add(writes, NEBULA_KEY_FRAME_DEPTH);
            }
            if (((state >> 22u) & 3u) != 0u || (state & (1u << 26u)) != 0u) {
                add(writes, NEBULA_KEY_FRAME_STENCIL);
            }
        }
        break;
    }
    case NEBULA_PASS_CLEAR:
        if ((pass.clear_channels & NEBULA_CLEAR_COLOR) != 0u) {
            add(writes, colour);
        }
        if ((pass.clear_channels & NEBULA_CLEAR_DEPTH) != 0u && frame) {
            add(writes, NEBULA_KEY_FRAME_DEPTH);
        }
        if ((pass.clear_channels & (NEBULA_CLEAR_DEPTH | NEBULA_CLEAR_STENCIL)) != 0u && frame) {
            add(writes, NEBULA_KEY_FRAME_STENCIL);
        }
        break;
    case NEBULA_PASS_COPY_FRAME:
        add(reads, NEBULA_KEY_FRAME_COLOR);
        add(writes, pass.target);
        break;
    case NEBULA_PASS_COPY_DEPTH:
        add(reads, NEBULA_KEY_FRAME_DEPTH);
        add(writes, pass.target);
        break;
    case NEBULA_PASS_TAKE_FRAME:
        add(reads, NEBULA_KEY_FRAME_COLOR);
        add(writes, pass.target);
        add(writes, NEBULA_KEY_FRAME_COLOR);
        break;
    case NEBULA_PASS_OPAQUE_END:
        add(reads, NEBULA_KEY_FRAME_DEPTH);
        break;
    case NEBULA_PASS_SCENE_END:
    case NEBULA_PASS_POST:
        add(reads, NEBULA_KEY_FRAME_COLOR);
        add(reads, NEBULA_KEY_FRAME_DEPTH);
        add(writes, NEBULA_KEY_FRAME_COLOR);
        break;
    case NEBULA_PASS_BLOOM_HOLD:
    case NEBULA_PASS_BLOOM_NORMAL:
    case NEBULA_PASS_BLOOM_SIMPLE:
        add(reads, NEBULA_KEY_FRAME_COLOR);
        add(writes, NEBULA_KEY_FRAME_COLOR);
        break;
    case NEBULA_PASS_SHOW:
        add(reads, NEBULA_KEY_FRAME_COLOR);
        break;
    case NEBULA_PASS_NATIVE:
        for (std::uint32_t key = NEBULA_KEY_FRAME_COLOR; key <= NEBULA_KEY_FRAME_STENCIL; ++key) {
            add(reads, key);
            add(writes, key);
        }
        break;
    default:
        break;
    }
}

// The keys pass p states equal `reads` and `writes` as sets.
inline bool stated_keys_are(const NebulaFrameList& list, std::uint32_t p, std::vector<std::uint32_t> reads,
                            std::vector<std::uint32_t> writes) {
    const NebulaFramePass& pass = list.passes[p];
    if (pass.read_count != reads.size() || pass.write_count != writes.size() ||
        std::size_t{pass.first_key} + pass.read_count + pass.write_count > list.pass_key_count) {
        return false;
    }
    std::vector<std::uint32_t> stated_reads(list.pass_keys + pass.first_key, list.pass_keys + pass.first_key + pass.read_count);
    std::vector<std::uint32_t> stated_writes(list.pass_keys + pass.first_key + pass.read_count,
                                             list.pass_keys + pass.first_key + pass.read_count + pass.write_count);
    std::sort(reads.begin(), reads.end());
    std::sort(writes.begin(), writes.end());
    std::sort(stated_reads.begin(), stated_reads.end());
    std::sort(stated_writes.begin(), stated_writes.end());
    return reads == stated_reads && writes == stated_writes;
}

}  // namespace galaxy::render::core
