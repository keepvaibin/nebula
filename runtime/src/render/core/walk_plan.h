// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The draw walker's plans for a list, made once before its first walk (draw_walker.cpp RenderCore::walk_list): target
// passes drawn before the rest, and scene depth clears left for the next pass to make. Each reads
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
        if ((pass.clear_channels & 3u) != 0u) {
            add(writes, colour);
        }
        if ((pass.clear_channels & 4u) != 0u && frame) {
            add(writes, NEBULA_KEY_FRAME_DEPTH);
            add(writes, NEBULA_KEY_FRAME_STENCIL);
        }
        break;
    case NEBULA_PASS_COPY_FRAME:
        add(reads, NEBULA_KEY_FRAME_COLOR);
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

// Target passes drawn before the list's other passes: passes [first, end), and the SCENE_BEGIN they sit after in the
// list, or none.
struct EarlyTargets {
    std::uint32_t first = 0u, end = 0u, scene = NEBULA_NONE32;
};

// A target pass that clears and draws (load) in place: when nothing before it in the list wrote its target or reads it,
// and nothing it reads was written before it, its run is drawn first, before the frame's own passes.
template <class Lookup>
void plan_early_targets(const NebulaFrameList& list, const Lookup& lookup, std::vector<EarlyTargets>& out) {
    out.clear();
    bool any = false;
    for (std::uint32_t p = 0; p < list.pass_count && !any; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        any = pass.kind == NEBULA_PASS_DRAW && pass.layer == NEBULA_LAYER_TARGET && pass.load != 0u &&
              pass.over_frame_texture == 0u && pass.over_frame_depth == 0u;
    }
    if (!any) {
        return;
    }
    // Pictures made by the passes that stay in place, and the pictures their draws read, so far.
    std::vector<std::uint32_t> written, read, run_read;
    const auto has = [](const std::vector<std::uint32_t>& keys, std::uint32_t key) {
        return std::find(keys.begin(), keys.end(), key) != keys.end();
    };
    const auto note_reads = [&](const NebulaFramePass& pass, std::vector<std::uint32_t>& into) {
        const std::uint32_t end = pass.first_item + pass.item_count;
        for (std::uint32_t i = pass.first_item; i < end; ++i) {
            lookup.textures(list.items[i].textures, [&](std::uint32_t texture) {
                if (lookup.is_target(texture) && !has(into, texture)) {
                    into.push_back(texture);
                }
            });
        }
    };
    std::uint32_t scene = NEBULA_NONE32;
    for (std::uint32_t p = 0; p < list.pass_count;) {
        const NebulaFramePass& pass = list.passes[p];
        if (pass.kind == NEBULA_PASS_DRAW && pass.layer == NEBULA_LAYER_TARGET && pass.load != 0u) {
            // The run walk_list draws with the target open: through the next pass outside it, or the next target's start.
            std::uint32_t end = p + 1u;
            while (end < list.pass_count && list.passes[end].layer == NEBULA_LAYER_TARGET &&
                   !(list.passes[end].kind == NEBULA_PASS_DRAW && list.passes[end].load != 0u)) {
                ++end;
            }
            bool early = pass.over_frame_texture == 0u && pass.over_frame_depth == 0u && !has(written, pass.target) &&
                         !has(read, pass.target);
            run_read.clear();
            for (std::uint32_t q = p; q < end; ++q) {
                if (list.passes[q].kind == NEBULA_PASS_DRAW) {
                    note_reads(list.passes[q], run_read);
                } else if (list.passes[q].kind != NEBULA_PASS_CLEAR) {
                    early = false;
                }
            }
            for (const std::uint32_t key : run_read) {
                early = early && !has(written, key);
            }
            if (early) {
                out.push_back(EarlyTargets{p, end, scene});
            } else {
                written.push_back(pass.target);
                if (pass.over_frame_texture != 0u) {
                    written.push_back(pass.over_frame_texture);
                }
                if (pass.over_frame_depth != 0u) {
                    written.push_back(pass.over_frame_depth);
                }
                for (const std::uint32_t key : run_read) {
                    if (!has(read, key)) {
                        read.push_back(key);
                    }
                }
            }
            p = end;
            continue;
        }
        switch (pass.kind) {
        case NEBULA_PASS_DRAW:
            note_reads(pass, read);
            break;
        case NEBULA_PASS_COPY_FRAME:
        case NEBULA_PASS_TAKE_FRAME:
            written.push_back(pass.target);
            break;
        case NEBULA_PASS_SCENE_BEGIN:
            scene = p;
            break;
        case NEBULA_PASS_SCENE_END:
            scene = NEBULA_NONE32;
            break;
        default:
            break;
        }
        ++p;
    }
}

// A clear of the scene's depth that no later pass of the list reads or writes (the HUD's, before 2D draws that leave
// depth alone) is only seen by what comes after the list: the renderer may clear it as the next pass opens instead
// (defer_scene_depth_clear).
template <class Lookup>
void plan_late_depth_clears(const NebulaFrameList& list, const Lookup& lookup, std::vector<std::uint32_t>& out) {
    out.clear();
    const auto leaves_depth = [&](const NebulaFramePass& pass) {
        const std::uint32_t end = pass.first_item + pass.item_count;
        for (std::uint32_t i = pass.first_item; i < end; ++i) {
            const std::uint32_t state = lookup.state(list.items[i].pipeline);
            const bool depth = (state & (1u << 10u)) != 0u &&
                               (((state >> 11u) & 7u) != 7u || (state & (1u << 14u)) != 0u);  // a test, or a write
            if (depth || ((state >> 20u) & 3u) != 0u) {
                return false;
            }
        }
        return true;
    };
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& clear = list.passes[p];
        if (clear.kind != NEBULA_PASS_CLEAR || clear.layer == NEBULA_LAYER_TARGET || (clear.clear_channels & 4u) == 0u) {
            continue;
        }
        bool late = true;
        for (std::uint32_t q = p + 1u; q < list.pass_count && late; ++q) {
            const NebulaFramePass& pass = list.passes[q];
            if (pass.layer == NEBULA_LAYER_TARGET) {
                late = false;
            } else if (pass.kind == NEBULA_PASS_CLEAR && (pass.clear_channels & 4u) != 0u) {
                break;  // the whole depth again
            } else if (pass.kind == NEBULA_PASS_DRAW) {
                late = leaves_depth(pass);
            } else if (pass.kind != NEBULA_PASS_CLEAR && pass.kind != NEBULA_PASS_SHOW) {
                late = false;
            }
        }
        if (late) {
            out.push_back(p);
        }
    }
}

// What each pass of the list asks of the frame's depth and stencil (its scene depth: never a texture target's own).
enum : std::uint8_t {
    kDepthUsed = 1u,    // the pass reads or writes them (a draw's test or write, a stencil use, a reading of the frame's depth)
    kDepthNeeded = 2u,  // their contents during the pass are read later: by this pass, a later one, or the list after
    kDepthDies = 4u,    // at this pass or a later one of the list they are no longer needed
};

// Each pass's kDepth* bits. A whole clear of the depth ends what came before it. A late clear (plan_late_depth_clears)
// the renderer makes as the next pass needing the depth opens (`deferred`) leaves nothing needed after it, in this list
// or the next; one made where it stands leaves its depth for the next list. The scene's end reads the depth where the
// renderer's antialiasing or upscaling reads it (`scene_end_reads`). Draw.post, draw.native, the bloom and the opaque
// end's occlusion read it.
template <class Lookup>
void plan_scene_depth(const NebulaFrameList& list, const Lookup& lookup, const std::vector<std::uint32_t>& late_clears,
                      bool deferred, bool scene_end_reads, std::vector<std::uint8_t>& out) {
    out.assign(list.pass_count, 0u);
    const auto touches = [&](const NebulaFramePass& pass) {
        const std::uint32_t end = pass.first_item + pass.item_count;
        for (std::uint32_t i = pass.first_item; i < end; ++i) {
            const std::uint32_t state = lookup.state(list.items[i].pipeline);
            const bool depth = (state & (1u << 10u)) != 0u &&
                               (((state >> 11u) & 7u) != 7u || (state & (1u << 14u)) != 0u);  // a test, or a write
            if (depth || ((state >> 20u) & 3u) != 0u) {
                return true;
            }
        }
        return false;
    };
    const auto late = [&](std::uint32_t p) {
        return deferred && std::find(late_clears.begin(), late_clears.end(), p) != late_clears.end();
    };
    std::vector<std::uint8_t> kill(list.pass_count, 0u);
    std::uint32_t last_kill = NEBULA_NONE32;
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        bool used = false;
        switch (pass.kind) {
        case NEBULA_PASS_DRAW:
            used = pass.layer == NEBULA_LAYER_TARGET ? pass.over_frame_depth != 0u : touches(pass);
            break;
        case NEBULA_PASS_CLEAR:
            kill[p] = pass.layer != NEBULA_LAYER_TARGET && (pass.clear_channels & 4u) != 0u ? 1u : 0u;
            if (kill[p] != 0u) {
                last_kill = p;
            }
            break;
        case NEBULA_PASS_OPAQUE_END:
        case NEBULA_PASS_BLOOM_HOLD:
        case NEBULA_PASS_BLOOM_NORMAL:
        case NEBULA_PASS_BLOOM_SIMPLE:
        case NEBULA_PASS_POST:
        case NEBULA_PASS_NATIVE:
            used = true;
            break;
        case NEBULA_PASS_SCENE_END:
            used = scene_end_reads;
            break;
        default:
            break;
        }
        out[p] = used ? kDepthUsed : 0u;
    }
    // Needed as the list ends: what the next list may read, unless the last clear waits for it.
    const bool carry = last_kill == NEBULA_NONE32 || !late(last_kill);
    bool needed_at = carry;      // the contents as pass p + 1 begins are needed
    bool dies = !carry;
    for (std::uint32_t p = list.pass_count; p-- != 0u;) {
        const bool used = (out[p] & kDepthUsed) != 0u;
        const bool needed = used || (!late(p) && needed_at);
        dies = dies || !needed;
        out[p] |= (needed ? kDepthNeeded : 0u) | (dies ? kDepthDies : 0u);
        needed_at = used || (kill[p] == 0u && needed_at);
    }
}

}  // namespace galaxy::render::core
