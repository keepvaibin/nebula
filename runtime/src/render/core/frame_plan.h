// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The frame's planner (FRAME-MODEL 2.15 landing 2): the order the walk draws a list's passes in and the passes it drops,
// from the keys each pass states it reads and writes (NebulaFramePass.first_key, nebula_frame_list.h), nothing else.
// Pure: a test plans a list with no GPU (frame_plan_tests.cpp), and draw_walker.cpp walks the plan.
//
//   Runs. A target pass that clears (load) and the passes after it into the same target, up to the next pass outside it
//   or the next target's start, are one run: the walk opens the target once for them. Every other pass is a run alone.
//   Versions. Each write of a key makes a new version of it; each read names the version current at its place in the
//   list. A write that may leave part of what was there (a draw, a colour clear that keeps the alpha) reads the version
//   before it too. A run depends on the runs whose versions it reads, on the runs that read a version it replaces, and
//   on the run that wrote that version.
//   Order. The list's order, except that a run that touches no key of the frame moves to just after the last run it
//   depends on (the list's start when none): the Mii faces, the added content's views, the shadow capture and every
//   other target drawn before the frame's passes need it, so none breaks the scene's pass. Every read still sees the
//   version the list's order gives it.
//   Dropping. A run whose every write makes a version nothing reads is dropped, unless it calls native code, shows, or
//   begins or ends the scene. The last version of each key stays (a target's last picture of a frame is read by the
//   frames after it, the frame's colour is shown), but the frame's depth and stencil's when the list's first touch of
//   them writes them whole: every list begins with the frame's clear, so nothing reads what a list leaves of them (the
//   HUD's depth clear before 2D draws that leave the depth alone is dropped). Nor a list-only copy's (list_only_copy)
//   when no pass of the list reads its target: its readers are the list's and the next one's before its own copy, and
//   the walk makes it for the next one where that reads it first (RenderCore::fill_unmade_copies).
//   An empty bloom. A bloom's hold and the normal bloom after it with nothing drawn between them are dropped together
//   (empty_bloom): the hold leaves the frame black over the scene it keeps aside, and the bloom of black puts the kept
//   scene back as it was. The game draws the bloom's objects there, and in many scenes none (P-319).
//   A bloom at no strength (the setting at 0 %). It is dropped with the objects drawn for it alone, as they are seen only in
//   the bloom, and so is a simple bloom (GitHub 93: on a slow card they cost their time with nothing to show).
//   Depth needs (plan_depth_needs). What the frame's depth and stencil are to each pass in the order drawn: used, their
//   contents needed later, dead from there on. A renderer whose pass ends write its attachments out stores them only
//   while needed (P-006).
//   Draws ordered at a camera (NebulaFrameSortRun). A real frame draws a pass's items in the list's order; an in-between
//   picture orders each sort run's entries again at its own view of the run's camera (ordered_ranges).

#include <nebula_frame_list.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace galaxy::render::core {

// One run of passes [first, end) in the plan; `scene` is the SCENE_BEGIN of the scene it sat in when it moved (its views
// take that scene's sky), or none; `moved` it is drawn somewhere else than its place in the list.
struct PlannedRun {
    std::uint32_t first = 0u, end = 0u;
    std::uint32_t scene = NEBULA_NONE32;
    bool moved = false;
};

// Pass `pass` writes `key` whole: nothing of the version before it is left (a clear of every channel, a target's start,
// a copy or a take of the frame).
inline bool writes_whole(const NebulaFramePass& pass, std::uint32_t key) noexcept {
    switch (pass.kind) {
    case NEBULA_PASS_CLEAR:
        if (key == NEBULA_KEY_FRAME_DEPTH) {
            return (pass.clear_channels & NEBULA_CLEAR_DEPTH) != 0u;
        }
        if (key == NEBULA_KEY_FRAME_STENCIL) {
            return (pass.clear_channels & (NEBULA_CLEAR_DEPTH | NEBULA_CLEAR_STENCIL)) != 0u;
        }
        return (pass.clear_channels & NEBULA_CLEAR_COLOR) != 0u;
    case NEBULA_PASS_DRAW:
        // A target's start clears it; the copies of the frame it makes over it are made whole.
        return (pass.load != 0u && key == pass.target) ||
               (key != 0u && (key == pass.over_frame_texture || key == pass.over_frame_depth));
    case NEBULA_PASS_COPY_FRAME:
    case NEBULA_PASS_COPY_DEPTH:
        return key == pass.target;
    case NEBULA_PASS_TAKE_FRAME:
        return key == pass.target || key == NEBULA_KEY_FRAME_COLOR;
    default:
        return false;
    }
}

inline bool is_frame_key(std::uint32_t key) noexcept {
    return key == NEBULA_KEY_FRAME_COLOR || key == NEBULA_KEY_FRAME_DEPTH || key == NEBULA_KEY_FRAME_STENCIL;
}

// The list's last version of `key` may be read after it: always, but for the frame's depth and stencil when the list's
// first touch of them writes them whole (each list then does the same, so none reads what the one before left).
// The list's first touch of `key` writes it whole: nothing reads what the list before left of it.
inline bool written_whole_first(const NebulaFrameList& list, std::uint32_t key) noexcept {
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        const std::uint32_t* keys = list.pass_keys + pass.first_key;
        for (std::uint32_t k = 0; k < pass.read_count; ++k) {
            if (keys[k] == key) {
                return false;
            }
        }
        for (std::uint32_t k = pass.read_count; k < std::uint32_t{pass.read_count} + pass.write_count; ++k) {
            if (keys[k] == key) {
                return writes_whole(pass, key);
            }
        }
    }
    return false;
}

inline bool carried(const NebulaFrameList& list, std::uint32_t key) noexcept {
    if (key != NEBULA_KEY_FRAME_DEPTH && key != NEBULA_KEY_FRAME_STENCIL) {
        return true;
    }
    return !written_whole_first(list, key);
}

// A frame copy whose picture only its list and the next one's passes before its own copy read (NEBULA_COPY_LIST_ONLY).
inline bool list_only_copy(const NebulaFramePass& pass) noexcept {
    return pass.kind == NEBULA_PASS_COPY_FRAME && (pass.arg0 & NEBULA_COPY_LIST_ONLY) != 0u;
}

// A pass of the list reads `key` (its stated reads).
inline bool read_in_list(const NebulaFrameList& list, std::uint32_t key) noexcept {
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        const std::uint32_t* keys = list.pass_keys + pass.first_key;
        for (std::uint32_t k = 0; k < pass.read_count; ++k) {
            if (keys[k] == key) {
                return true;
            }
        }
    }
    return false;
}

// 2D: the list may go undrawn (a frame rate under the game's 60 leaves its picture unshown, RenderCore::render_frame_on_thread):
// every picture it copies or takes from the frame for its own passes, none for the lists after it alone (the pause screen's
// capture, which the lists after it read: that list is drawn). A list-only copy's later reader is the next list, which makes
// the copy itself where its list's is unmade.
inline bool may_go_undrawn(const NebulaFrameList& list) noexcept {
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        const bool copies = pass.kind == NEBULA_PASS_COPY_FRAME || pass.kind == NEBULA_PASS_COPY_DEPTH ||
                            pass.kind == NEBULA_PASS_TAKE_FRAME;
        if (copies && !list_only_copy(pass) && !read_in_list(list, pass.target)) {
            return false;
        }
    }
    return true;
}

// The list's last version of `key` is a list-only copy's that no pass of the list reads: it is not carried.
inline bool unread_list_only(const NebulaFrameList& list, std::uint32_t key) noexcept {
    for (std::uint32_t p = list.pass_count; p-- > 0u;) {
        const NebulaFramePass& pass = list.passes[p];
        const std::uint32_t* keys = list.pass_keys + pass.first_key;
        for (std::uint32_t k = pass.read_count; k < std::uint32_t{pass.read_count} + pass.write_count; ++k) {
            if (keys[k] == key) {
                return list_only_copy(pass) && pass.target == key && !read_in_list(list, key);
            }
        }
    }
    return false;
}

// A run of passes the planner may drop when nothing reads what it writes.
inline bool droppable(const NebulaFramePass& pass) noexcept {
    return pass.kind == NEBULA_PASS_DRAW || pass.kind == NEBULA_PASS_CLEAR || pass.kind == NEBULA_PASS_COPY_FRAME ||
           pass.kind == NEBULA_PASS_COPY_DEPTH ||
           pass.kind == NEBULA_PASS_TAKE_FRAME;
}

// A draw pass that draws nothing: no items, no target start and no copy of the frame.
inline bool draws_nothing(const NebulaFramePass& pass) noexcept {
    return pass.kind == NEBULA_PASS_DRAW && pass.item_count == 0u && pass.load == 0u && pass.over_frame_texture == 0u &&
           pass.over_frame_depth == 0u;
}

// A draw pass over the scene as it stands: not a target's start, and no copy of the frame with it.
inline bool draws_on_scene(const NebulaFramePass& pass) noexcept {
    return pass.kind == NEBULA_PASS_DRAW && pass.layer == NEBULA_LAYER_SCENE && pass.load == 0u && pass.over_frame_texture == 0u &&
           pass.over_frame_depth == 0u;
}

// The passes [bloom, end) make a bloom that adds nothing: a hold, passes that draw nothing and the normal bloom that ends it,
// or with `bloom_off` (no strength) a hold, its objects and the normal bloom, or a simple bloom alone. 0 when pass `bloom`
// does not begin one.
inline std::uint32_t empty_bloom(const NebulaFrameList& list, std::uint32_t bloom, bool bloom_off) noexcept {
    if (bloom < list.pass_count && bloom_off && list.passes[bloom].kind == NEBULA_PASS_BLOOM_SIMPLE) {
        return bloom + 1u;
    }
    if (bloom >= list.pass_count || list.passes[bloom].kind != NEBULA_PASS_BLOOM_HOLD) {
        return 0u;
    }
    std::uint32_t p = bloom + 1u;
    while (p < list.pass_count && (draws_nothing(list.passes[p]) || (bloom_off && draws_on_scene(list.passes[p])))) {
        ++p;
    }
    return p < list.pass_count && list.passes[p].kind == NEBULA_PASS_BLOOM_NORMAL ? p + 1u : 0u;
}

// Whether the traced picture leaves out all a bloom would take: pass `bloom` holds the scene, every draw up to the normal bloom that
// ends it is one `left_out(item)` names, and there is one. The hold, the black it leaves and the way back are then for nothing: in
// Beach Bowl and Sea Slide a dive turned this bloom on, and its full-size pictures were all made in that frame.
template <typename LeftOut>
[[nodiscard]] bool bloom_left_out(const NebulaFrameList& list, std::uint32_t bloom, LeftOut&& left_out) {
    if (bloom >= list.pass_count || list.passes[bloom].kind != NEBULA_PASS_BLOOM_HOLD) {
        return false;
    }
    std::uint32_t p = bloom + 1u, draws = 0u;
    for (; p < list.pass_count && (draws_nothing(list.passes[p]) || draws_on_scene(list.passes[p])); ++p) {
        const NebulaFramePass& pass = list.passes[p];
        for (std::uint32_t i = pass.first_item; i < pass.first_item + pass.item_count; ++i, ++draws) {
            if (!left_out(i)) {
                return false;
            }
        }
    }
    return draws != 0u && p < list.pass_count && list.passes[p].kind == NEBULA_PASS_BLOOM_NORMAL;
}

// How the walker does a NEBULA_PASS_TAKE_FRAME: the frame trades places with a picture shown long before, and the next draw fills
// that one whole.
enum class FrameTake : std::uint8_t {
    Trade,  // as said
    Copy,   // the draw that fills it is left out (`left_out(item)`): the frame stays, and a later pass reads the picture taken
    Leave,  // left out, and nothing reads it: the frame stays as it is
};

// By trade with its draw left out, the picture shown long before stayed the frame: with the camera under water, where the tracer
// hides the game's filter, the traced scene stood 5 drawn frames late (3 with no upscaler), so each time the camera crossed the
// water's face the picture sprang back or ahead by as many, and a cut to a shot under water showed that many black ones.
template <typename LeftOut>
[[nodiscard]] FrameTake frame_take(const NebulaFrameList& list, std::uint32_t take, LeftOut&& left_out) {
    std::uint32_t p = take + 1u;
    while (p < list.pass_count && draws_nothing(list.passes[p])) {
        ++p;
    }
    if (p >= list.pass_count || list.passes[p].kind != NEBULA_PASS_DRAW || list.passes[p].layer == NEBULA_LAYER_TARGET ||
        list.passes[p].item_count == 0u || !left_out(list.passes[p].first_item)) {
        return FrameTake::Trade;
    }
    const std::uint32_t key = list.passes[take].target;
    const std::uint32_t filled = list.passes[p].first_item;
    // Read by more than the draw left out: by another item of its pass, or by a pass after it, until it is written again.
    for (std::uint32_t i = filled + 1u; i < list.passes[p].first_item + list.passes[p].item_count; ++i) {
        if (!left_out(i)) {
            return FrameTake::Copy;
        }
    }
    for (++p; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        const std::uint32_t* keys = list.pass_keys + pass.first_key;
        for (std::uint32_t k = 0; k < pass.read_count; ++k) {
            if (keys[k] == key) {
                return FrameTake::Copy;
            }
        }
        for (std::uint32_t k = pass.read_count; k < std::uint32_t{pass.read_count} + pass.write_count; ++k) {
            if (keys[k] == key && writes_whole(pass, key)) {
                return FrameTake::Leave;
            }
        }
    }
    return FrameTake::Leave;
}

// The keys a run reads of the versions before it (its own passes' reads of keys it has not written yet, and its partial
// writes' keys) and the keys it writes (each with whether its first write of it is whole).
struct RunKeys {
    std::vector<std::uint32_t> reads;
    std::vector<std::uint32_t> writes;
    std::vector<std::uint8_t> whole;  // per write
};

inline void run_keys(const NebulaFrameList& list, std::uint32_t first, std::uint32_t end, RunKeys& out) {
    out.reads.clear();
    out.writes.clear();
    out.whole.clear();
    const auto has = [](const std::vector<std::uint32_t>& keys, std::uint32_t key) {
        return std::find(keys.begin(), keys.end(), key) != keys.end();
    };
    for (std::uint32_t p = first; p < end; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        const std::uint32_t* keys = list.pass_keys + pass.first_key;
        for (std::uint32_t k = 0; k < pass.read_count; ++k) {
            if (!has(out.writes, keys[k]) && !has(out.reads, keys[k])) {
                out.reads.push_back(keys[k]);
            }
        }
        for (std::uint32_t k = 0; k < pass.write_count; ++k) {
            const std::uint32_t key = keys[pass.read_count + k];
            if (has(out.writes, key)) {
                continue;
            }
            const bool whole = writes_whole(pass, key);
            if (!whole && !has(out.reads, key)) {
                out.reads.push_back(key);
            }
            out.writes.push_back(key);
            out.whole.push_back(whole ? 1u : 0u);
        }
    }
}

// The list's runs in its order.
inline void list_runs(const NebulaFrameList& list, std::vector<PlannedRun>& out) {
    out.clear();
    for (std::uint32_t p = 0; p < list.pass_count;) {
        const NebulaFramePass& pass = list.passes[p];
        std::uint32_t end = p + 1u;
        if (pass.kind == NEBULA_PASS_DRAW && pass.layer == NEBULA_LAYER_TARGET && pass.load != 0u) {
            while (end < list.pass_count && list.passes[end].layer == NEBULA_LAYER_TARGET &&
                   list.passes[end].target == pass.target &&
                   !(list.passes[end].kind == NEBULA_PASS_DRAW && list.passes[end].load != 0u)) {
                ++end;
            }
        }
        out.push_back(PlannedRun{p, end, NEBULA_NONE32, false});
        p = end;
    }
}

// The runs drawn, in the order drawn, into `out`; the count of passes dropped. `bloom_off`: the bloom's setting is 0 %.
inline std::uint32_t plan_frame(const NebulaFrameList& list, std::vector<PlannedRun>& out, bool bloom_off = false) {
    out.clear();
    std::uint32_t dropped = 0u;
    std::vector<PlannedRun> runs;
    list_runs(list, runs);
    const std::size_t n = runs.size();
    std::vector<RunKeys> keys(n);
    for (std::size_t r = 0; r < n; ++r) {
        run_keys(list, runs[r].first, runs[r].end, keys[r]);
    }

    // Dropping, from the list's end: a key's version is needed while a kept run after it reads it, or it is the last
    // and carried.
    std::vector<std::uint8_t> kept(n, 1u);
    // Each bloom's runs that adds nothing (each of its passes is a run alone) before anything else: nothing reads what they write.
    for (std::size_t r = 0; r < n;) {
        const std::uint32_t end = empty_bloom(list, runs[r].first, bloom_off);
        if (end == 0u) {
            ++r;
            continue;
        }
        for (; r < n && runs[r].first < end; ++r) {
            kept[r] = 0u;
            dropped += runs[r].end - runs[r].first;
        }
    }
    {
        std::vector<std::uint32_t> unneeded;  // keys whose version at this point nothing after reads
        for (const std::uint32_t key : {std::uint32_t{NEBULA_KEY_FRAME_DEPTH}, std::uint32_t{NEBULA_KEY_FRAME_STENCIL}}) {
            if (!carried(list, key)) {
                unneeded.push_back(key);
            }
        }
        for (std::uint32_t p = 0; p < list.pass_count; ++p) {
            const NebulaFramePass& pass = list.passes[p];
            if (list_only_copy(pass) && std::find(unneeded.begin(), unneeded.end(), pass.target) == unneeded.end() &&
                unread_list_only(list, pass.target)) {
                unneeded.push_back(pass.target);
            }
        }
        const auto needed = [&](std::uint32_t key) {
            return std::find(unneeded.begin(), unneeded.end(), key) == unneeded.end();
        };
        for (std::size_t r = n; r-- > 0u;) {
            if (kept[r] == 0u) {
                continue;
            }
            const RunKeys& k = keys[r];
            bool can_drop = !k.writes.empty();
            for (std::uint32_t p = runs[r].first; p < runs[r].end && can_drop; ++p) {
                can_drop = droppable(list.passes[p]);
            }
            for (const std::uint32_t key : k.writes) {
                can_drop = can_drop && !needed(key);
            }
            if (can_drop) {
                kept[r] = 0u;
                dropped += runs[r].end - runs[r].first;
                continue;
            }
            for (std::size_t w = 0; w < k.writes.size(); ++w) {
                if (k.whole[w] != 0u && needed(k.writes[w])) {
                    unneeded.push_back(k.writes[w]);
                }
            }
            for (const std::uint32_t key : k.reads) {
                unneeded.erase(std::remove(unneeded.begin(), unneeded.end(), key), unneeded.end());
            }
        }
    }

    // Each kept run's dependencies, by versions, in the list's order.
    struct KeyState {
        std::uint32_t key;
        std::uint32_t writer;                // the run that wrote the version now, or none
        std::vector<std::uint32_t> readers;  // the runs that read it
    };
    std::vector<KeyState> states;
    const auto state_of = [&](std::uint32_t key) -> KeyState& {
        for (KeyState& s : states) {
            if (s.key == key) {
                return s;
            }
        }
        states.push_back(KeyState{key, NEBULA_NONE32, {}});
        return states.back();
    };
    std::vector<std::vector<std::uint32_t>> needs(n);
    for (std::size_t r = 0; r < n; ++r) {
        if (kept[r] == 0u) {
            continue;
        }
        std::vector<std::uint32_t>& on = needs[r];
        for (const std::uint32_t key : keys[r].reads) {
            KeyState& s = state_of(key);
            if (s.writer != NEBULA_NONE32) {
                on.push_back(s.writer);
            }
            s.readers.push_back(static_cast<std::uint32_t>(r));
        }
        for (const std::uint32_t key : keys[r].writes) {
            KeyState& s = state_of(key);
            if (s.writer != NEBULA_NONE32) {
                on.push_back(s.writer);
            }
            for (const std::uint32_t reader : s.readers) {
                if (reader != r) {
                    on.push_back(reader);
                }
            }
            s.writer = static_cast<std::uint32_t>(r);
            s.readers.clear();
        }
    }

    // Order: each kept run in the list's order, a run touching no key of the frame placed just after the last run it
    // depends on.
    std::vector<std::uint32_t> order;  // runs, in the order drawn
    std::uint32_t scene = NEBULA_NONE32;
    std::vector<std::uint32_t> scene_of(n, NEBULA_NONE32);
    for (std::size_t r = 0; r < n; ++r) {
        const NebulaFramePass& head = list.passes[runs[r].first];
        if (head.kind == NEBULA_PASS_SCENE_BEGIN) {
            scene = runs[r].first;
        } else if (head.kind == NEBULA_PASS_SCENE_END) {
            scene = NEBULA_NONE32;
        }
        scene_of[r] = scene;
        if (kept[r] == 0u) {
            continue;
        }
        bool frame = false;
        for (const std::uint32_t key : keys[r].reads) {
            frame = frame || is_frame_key(key);
        }
        for (const std::uint32_t key : keys[r].writes) {
            frame = frame || is_frame_key(key);
        }
        const bool movable = !frame && head.layer == NEBULA_LAYER_TARGET;
        if (!movable) {
            order.push_back(static_cast<std::uint32_t>(r));
            continue;
        }
        std::size_t at = 0u;  // just after the last run it depends on
        for (std::size_t o = 0; o < order.size(); ++o) {
            if (std::find(needs[r].begin(), needs[r].end(), order[o]) != needs[r].end()) {
                at = o + 1u;
            }
        }
        order.insert(order.begin() + static_cast<std::ptrdiff_t>(at), static_cast<std::uint32_t>(r));
    }
    out.reserve(order.size());
    for (std::size_t o = 0; o < order.size(); ++o) {
        PlannedRun run = runs[order[o]];
        // Moved: drawn before a run that sits before it in the list.
        run.moved = o + 1u < order.size() && order[o + 1u] < order[o];
        for (std::size_t q = o + 1u; q < order.size() && !run.moved; ++q) {
            run.moved = order[q] < order[o];
        }
        run.scene = run.moved ? scene_of[order[o]] : NEBULA_NONE32;
        out.push_back(run);
    }
    return dropped;
}

// The list-only copies the next list owes (draw_walker.cpp makes each where that list reads it before its own): those not drawn
// that were the list's last picture of their key. One left out because a later pass writes the key whole, a second split view's
// mirror say, is owed by none: made again, it would lie over the picture the next list has drawn by then.
inline void owed_copies(const NebulaFrameList& list, const std::vector<PlannedRun>& runs, std::vector<std::uint32_t>& out) {
    out.clear();
    std::vector<std::uint8_t> drawn(list.pass_count, 0u);
    for (const PlannedRun& run : runs) {
        std::fill(drawn.begin() + run.first, drawn.begin() + run.end, std::uint8_t{1});
    }
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        if (drawn[p] != 0u || !list_only_copy(list.passes[p])) {
            continue;
        }
        bool last = true;
        for (std::uint32_t q = p + 1u; q < list.pass_count && last; ++q) {
            const NebulaFramePass& pass = list.passes[q];
            const std::uint32_t* const writes = list.pass_keys + pass.first_key + pass.read_count;
            last = drawn[q] == 0u || std::find(writes, writes + pass.write_count, list.passes[p].target) == writes + pass.write_count;
        }
        if (last) {
            out.push_back(p);
        }
    }
}

// The owed copies {key, channels} that `pass` leaves nothing of: it writes their key whole.
inline void owed_written(const NebulaFrameList& list, const NebulaFramePass& pass,
                         std::vector<std::pair<std::uint32_t, std::uint32_t>>& owed) {
    const std::uint32_t* const writes = list.pass_keys + pass.first_key + pass.read_count;
    for (std::uint32_t k = 0; k < pass.write_count && !owed.empty(); ++k) {
        if (writes_whole(pass, writes[k])) {
            owed.erase(std::remove_if(owed.begin(), owed.end(), [&](const auto& o) { return o.first == writes[k]; }), owed.end());
        }
    }
}

// What the frame's depth and stencil are to a pass (plan_depth_needs): one store, kept or dropped together.
enum : std::uint8_t {
    kDepthUsed = 1u,    // the pass reads them, or writes part of them (a draw's test or write, a stencil use, a stencil clear)
    kDepthNeeded = 2u,  // their contents during the pass are read later: by this pass, a later one, or the list after
    kDepthDies = 4u,    // at this pass or a later one they are no longer needed
};

// Each pass's kDepth* bits, in the plan's order (`runs`, plan_frame); a dropped pass has none. A whole clear of both ends
// what came before it.
inline void plan_depth_needs(const NebulaFrameList& list, const std::vector<PlannedRun>& runs, std::vector<std::uint8_t>& out) {
    out.assign(list.pass_count, 0u);
    std::vector<std::uint32_t> order;
    std::vector<std::uint8_t> kill;
    for (const PlannedRun& run : runs) {
        for (std::uint32_t p = run.first; p < run.end; ++p) {
            const NebulaFramePass& pass = list.passes[p];
            const std::uint32_t* keys = list.pass_keys + pass.first_key;
            bool used = false;
            unsigned whole = 0u;
            for (std::uint32_t k = 0; k < std::uint32_t{pass.read_count} + pass.write_count; ++k) {
                const std::uint32_t key = keys[k];
                if (key != NEBULA_KEY_FRAME_DEPTH && key != NEBULA_KEY_FRAME_STENCIL) {
                    continue;
                }
                if (k >= pass.read_count && writes_whole(pass, key)) {
                    ++whole;
                } else {
                    used = true;
                }
            }
            // Writing one of the two whole leaves the other: a part of the store.
            used = used || whole == 1u;
            out[p] = used ? kDepthUsed : 0u;
            order.push_back(p);
            kill.push_back(!used && whole == 2u ? 1u : 0u);
        }
    }
    const bool carry = carried(list, NEBULA_KEY_FRAME_DEPTH) || carried(list, NEBULA_KEY_FRAME_STENCIL);
    bool needed_at = carry;  // the contents as the next pass drawn begins are needed
    bool dies = !carry;
    for (std::size_t o = order.size(); o-- != 0u;) {
        const std::uint32_t p = order[o];
        const bool used = (out[p] & kDepthUsed) != 0u;
        const bool needed = used || needed_at;
        dies = dies || !needed;
        out[p] = static_cast<std::uint8_t>(out[p] | (needed ? kDepthNeeded : 0u) | (dies ? kDepthDies : 0u));
        needed_at = used || (kill[o] == 0u && needed_at);
    }
}

// Items [first, end) of the list, drawn in order.
struct ItemRange {
    std::uint32_t first = 0u, end = 0u;
};

struct OrderScratch {
    std::vector<std::uint32_t> order;
    std::vector<float> depth;
};

// A draw pass's items as the ranges drawn, in order: the list's, except that each sort run of the pass is ordered at
// `view_of(camera)` (the 12 floats of the run's camera's view at the picture, or null for the game's order): by rank,
// then far first by the depth of the entry's point along the view plus its bias, then in the game's order. A run whose
// entries are not one after another inside the pass keeps the game's order.
template <class ViewOf>
inline void ordered_ranges(const NebulaFrameList& list, std::uint32_t pass_index, ViewOf&& view_of, std::vector<ItemRange>& out,
                           OrderScratch& scratch) {
    out.clear();
    if (pass_index >= list.pass_count) {
        return;
    }
    const NebulaFramePass& pass = list.passes[pass_index];
    const std::uint64_t end = std::uint64_t{pass.first_item} + pass.item_count;
    std::uint32_t at = pass.first_item;
    const auto push = [&](std::uint32_t first, std::uint32_t last) {
        if (first >= last) {
            return;
        }
        if (!out.empty() && out.back().end == first) {
            out.back().end = last;
            return;
        }
        out.push_back(ItemRange{first, last});
    };
    for (std::uint32_t r = 0; r < list.sort_run_count; ++r) {
        const NebulaFrameSortRun& run = list.sort_runs[r];
        if (run.pass != pass_index || run.entry_count == 0u ||
            std::uint64_t{run.first_entry} + run.entry_count > list.sort_entry_count) {
            continue;
        }
        const NebulaFrameSortEntry* entries = list.sort_entries + run.first_entry;
        std::uint64_t next = entries[0].first_item;
        bool whole = entries[0].first_item >= at;
        for (std::uint32_t k = 0; k < run.entry_count && whole; ++k) {
            whole = entries[k].first_item == next;
            next += entries[k].item_count;
        }
        if (!whole || next > end) {
            continue;
        }
        push(at, entries[0].first_item);
        std::vector<std::uint32_t>& order = scratch.order;
        order.resize(run.entry_count);
        for (std::uint32_t k = 0; k < run.entry_count; ++k) {
            order[k] = k;
        }
        const float* view = run.camera < list.camera_count ? view_of(run.camera) : nullptr;
        if (view != nullptr) {
            std::vector<float>& depths = scratch.depth;
            depths.resize(run.entry_count);
            for (std::uint32_t k = 0; k < run.entry_count; ++k) {
                const NebulaFrameSortEntry& e = entries[k];
                const float depth = -(view[8] * e.point[0] + view[9] * e.point[1] + view[10] * e.point[2] + view[11]) + e.bias;
                depths[k] = depth == depth ? depth : -std::numeric_limits<float>::infinity();  // a NaN orders as nearest
            }
            std::stable_sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
                if (entries[a].rank != entries[b].rank) {
                    return entries[a].rank < entries[b].rank;
                }
                return depths[a] > depths[b];
            });
        }
        for (const std::uint32_t k : order) {
            push(entries[k].first_item, entries[k].first_item + entries[k].item_count);
        }
        at = static_cast<std::uint32_t>(next);
    }
    push(at, static_cast<std::uint32_t>(end));
}

}  // namespace galaxy::render::core
