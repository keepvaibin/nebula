// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The draw walker's plans (render/core/walk_plan.h) over made-up lists: which target runs are drawn first and which scene
// depth clears wait for the next pass. No GPU: a lookup gives each pipeline's state word and
// each texture table's textures.
#include "render/core/frame_plan.h"
#include "render/core/walk_plan.h"
#include "render/core/walk_plan_shape.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

using namespace galaxy::render::core;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

constexpr std::uint32_t kTarget = 0x80000000u;  // TextureStore::kTargetBit
constexpr std::uint32_t kTargetA = kTarget | 1u, kTargetB = kTarget | 2u, kTargetC = kTarget | 3u;

// State words (nebula_model.h): depth test bit 10, its compare bits 11-13 (7 always), depth write bit 14, stencil 20-21.
constexpr std::uint32_t kNoDepth = 0u;
constexpr std::uint32_t kDepthTest = (1u << 10u) | (3u << 11u);
constexpr std::uint32_t kDepthWrite = (1u << 10u) | (7u << 11u) | (1u << 14u);
constexpr std::uint32_t kStencil = 1u << 20u;
// Pipelines 0..3 have those states.
const std::uint32_t pipeline_states[] = {kNoDepth, kDepthTest, kDepthWrite, kStencil};

// Table t names the textures tables[t].
const std::vector<std::vector<std::uint32_t>> tables = {{}, {kTargetA}, {kTargetB}, {5u, kTargetC}, {7u}};

struct Lookup {
    std::uint32_t state(std::uint32_t pipeline) const {
        const bool held = pipeline < std::size(pipeline_states);
        check(held, "a draw names a pipeline the test has");
        return held ? pipeline_states[pipeline] : kNoDepth;
    }
    template <class Fn>
    void textures(std::uint32_t table, Fn&& fn) const {
        for (const std::uint32_t texture : tables[table]) {
            fn(texture);
        }
    }
    static bool is_target(std::uint32_t texture) { return (texture & kTarget) != 0u; }
};

// A list being made: passes, and items each with a pipeline and a texture table.
struct List {
    std::vector<NebulaFramePass> passes;
    std::vector<NebulaFrameItem> items;
    NebulaFrameList list{};

    NebulaFramePass& pass(std::uint8_t kind, std::uint8_t layer = NEBULA_LAYER_SCREEN) {
        NebulaFramePass p{};
        p.kind = kind;
        p.layer = layer;
        passes.push_back(p);
        return passes.back();
    }
    // A draw pass of items, each {pipeline, table}.
    NebulaFramePass& draw(std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> drawn,
                          std::uint8_t layer = NEBULA_LAYER_SCREEN) {
        NebulaFramePass& p = pass(NEBULA_PASS_DRAW, layer);
        p.first_item = static_cast<std::uint32_t>(items.size());
        for (const auto& [pipeline, table] : drawn) {
            NebulaFrameItem item{};
            item.pipeline = pipeline;
            item.textures = table;
            items.push_back(item);
        }
        p.item_count = static_cast<std::uint32_t>(drawn.size());
        return p;
    }
    // A draw into a target that clears it first.
    NebulaFramePass& target(std::uint32_t texture, std::initializer_list<std::pair<std::uint32_t, std::uint32_t>> drawn) {
        NebulaFramePass& p = draw(drawn, NEBULA_LAYER_TARGET);
        p.target = texture;
        p.load = 1u;
        return p;
    }
    NebulaFramePass& clear(std::uint32_t channels, std::uint8_t layer = NEBULA_LAYER_SCREEN) {
        NebulaFramePass& p = pass(NEBULA_PASS_CLEAR, layer);
        p.clear_channels = static_cast<std::uint8_t>(channels);
        return p;
    }
    const NebulaFrameList& done() {
        list.passes = passes.data();
        list.pass_count = static_cast<std::uint32_t>(passes.size());
        list.items = items.data();
        list.item_count = static_cast<std::uint32_t>(items.size());
        return list;
    }
};

// The list's keys as its passes' kinds, states and tables give them (derive_pass_keys): what a list the game made states.
std::vector<std::uint32_t> keyed_keys;

const NebulaFrameList& keyed(List& l) {
    l.done();
    keyed_keys.clear();
    std::vector<std::uint32_t> reads, writes;
    for (std::uint32_t p = 0; p < l.list.pass_count; ++p) {
        derive_pass_keys(l.list, Lookup{}, p, reads, writes);
        NebulaFramePass& pass = l.passes[p];
        pass.first_key = static_cast<std::uint32_t>(keyed_keys.size());
        pass.read_count = static_cast<std::uint16_t>(reads.size());
        pass.write_count = static_cast<std::uint16_t>(writes.size());
        keyed_keys.insert(keyed_keys.end(), reads.begin(), reads.end());
        keyed_keys.insert(keyed_keys.end(), writes.begin(), writes.end());
    }
    l.list.pass_keys = keyed_keys.data();
    l.list.pass_key_count = static_cast<std::uint32_t>(keyed_keys.size());
    return l.list;
}

struct Planned {
    std::vector<PlannedRun> runs{PlannedRun{9u, 9u, 9u, true}};  // a plan replaces what was there
    std::uint32_t dropped = 0u;
    // The first pass of each run drawn, in the order drawn.
    [[nodiscard]] std::vector<std::uint32_t> firsts() const {
        std::vector<std::uint32_t> out;
        for (const PlannedRun& run : runs) {
            out.push_back(run.first);
        }
        return out;
    }
    [[nodiscard]] bool none_moved() const {
        return std::none_of(runs.begin(), runs.end(), [](const PlannedRun& run) { return run.moved; });
    }
};

Planned plan_of(List& l, bool bloom_off = false) {
    Planned out;
    out.dropped = plan_frame(keyed(l), out.runs, bloom_off);
    return out;
}

using Firsts = std::vector<std::uint32_t>;

// The copies the next list owes (owed_copies, owed_written): two split views in a stage with a mirror. The mirror draws into the
// capture's target; each view's scene reads it and then copies the frame into the same target.
void test_owed_copies() {
    const auto view = [](List& l, bool mirror) {
        if (mirror) {
            l.target(kTargetA, {{0u, 0u}});
        }
        l.draw({{0u, mirror ? 1u : 0u}});
        NebulaFramePass& copy = l.pass(NEBULA_PASS_COPY_FRAME);
        copy.target = kTargetA;
        copy.arg0 = NEBULA_COPY_LIST_ONLY;
    };
    std::vector<std::uint32_t> owed;
    {
        List l;
        view(l, true);  // 0 the mirror, 1 the scene, 2 the copy
        view(l, true);  // 3, 4, 5
        const Planned plan = plan_of(l);
        check(plan.dropped == 1u, "two views with a mirror: the first one's copy is dropped, the second mirror writes over it");
        owed_copies(l.list, plan.runs, owed);
        check(owed.empty(), "and nobody owes it: made in the next list it would lie over that list's first mirror");
    }
    {
        List l;
        view(l, false);  // 0 the scene, 1 the copy no pass reads
        const Planned plan = plan_of(l);
        owed_copies(l.list, plan.runs, owed);
        check(plan.dropped == 1u && owed == std::vector<std::uint32_t>{1u}, "a copy that is the list's last picture is owed");
        // The next list reaches a mirror: its mirror's picture takes the owed one's place before the scene reads it.
        List next;
        view(next, true);
        keyed(next);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> left{{kTargetA, 0u}, {kTargetB, 0u}};
        owed_written(next.list, next.list.passes[1], left);
        check(left.size() == 2u, "a pass that reads the key leaves the owed copy");
        owed_written(next.list, next.list.passes[0], left);
        check(left.size() == 1u && left[0].first == kTargetB, "a target drawn anew ends what was owed of its key, no other's");
        owed_written(next.list, next.list.passes[2], left);
        check(left.size() == 1u, "a copy ends its own key's alone");
    }
}

void test_frame_plan() {
    {
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_SHOW);
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u} && plan.none_moved() && plan.dropped == 0u, "no target pass: the list's order");
    }
    {
        // A clean target run moves before the scene: its run goes through the target's clear.
        List l;
        l.pass(NEBULA_PASS_SCENE_BEGIN);
        l.target(kTargetA, {{0u, 0u}});
        l.clear(1u, NEBULA_LAYER_TARGET).target = kTargetA;
        l.draw({{0u, 1u}});  // the screen reads the target
        l.pass(NEBULA_PASS_SCENE_END);
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{1u, 0u, 3u, 4u}, "a clean target run is drawn before the scene it sat in");
        check(plan.runs[0].end == 3u && plan.runs[0].moved && plan.runs[0].scene == 0u, "whole, moved, with its scene's sky");
        check(!plan.runs[1].moved && !plan.runs[2].moved, "the scene's passes stay");
    }
    {
        // Two runs, the second reading the first's target, then a draw reading the second: the list's order.
        List l;
        l.target(kTargetA, {{0u, 0u}});
        l.target(kTargetB, {{0u, 1u}});
        l.draw({{0u, 2u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u, 2u} && plan.none_moved(), "a run after the run whose target it reads");
    }
    {
        // A target a screen draw read before the run: drawn first, the read would see the new picture.
        List l;
        l.draw({{0u, 1u}});
        l.target(kTargetA, {{0u, 0u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u} && plan.none_moved(), "a target read before its run stays after the read");
    }
    {
        // A run reading a picture copied from the frame before it.
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        l.draw({{0u, 2u}}, NEBULA_LAYER_SCREEN);
        l.target(kTargetA, {{0u, 2u}});  // reads B
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u, 3u, 2u} && plan.runs[2].moved, "a run reading a frame copy goes just after the copy");
    }
    {
        // A run with a native call inside it reads and writes the frame: it stays.
        List l;
        l.draw({{0u, 0u}});
        l.target(kTargetA, {{0u, 0u}});
        l.pass(NEBULA_PASS_NATIVE, NEBULA_LAYER_TARGET).target = kTargetA;
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u} && plan.none_moved(), "a run with a native call stays in place");
    }
    {
        // A target pass reading the open frame.
        List l;
        l.draw({{0u, 0u}});
        l.target(kTargetA, {{0u, 0u}}).over_frame_texture = kTargetC;
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u} && plan.none_moved(), "a run over the open frame stays in place");
    }
    {
        // A run reading a texture that is no target (an image): free to go first.
        List l;
        l.draw({{0u, 0u}});
        l.target(kTargetA, {{0u, 4u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{1u, 0u} && plan.runs[0].moved && plan.runs[0].scene == NEBULA_NONE32,
              "images do not hold a run in place");
    }
    {
        // A run reading the target of a run that moved before the scene goes just after it, still before the scene.
        List l;
        l.pass(NEBULA_PASS_SCENE_BEGIN);   // 0
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);  // 1
        l.target(kTargetA, {{0u, 0u}});    // 2
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);  // 3
        l.target(kTargetB, {{0u, 1u}});    // 4: reads A
        l.pass(NEBULA_PASS_SCENE_END);     // 5
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{2u, 4u, 0u, 1u, 3u, 5u}, "every pass kind's rule: a run after its own dependency");
    }
    {
        // A frame copy replaced before anything read it is not made; the second is.
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        l.draw({{0u, 2u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 2u, 3u} && plan.dropped == 1u, "a copy nothing reads is dropped");
    }
    {
        // A target's last picture of the list is kept: the frames after it read it.
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        l.target(kTargetA, {{0u, 0u}});
        const Planned plan = plan_of(l);
        check(plan.dropped == 0u && plan.runs.size() == 3u, "a target's last version stays");
    }
    {
        // The distortion capture (a list-only copy) that no pass of its list reads is not made (G10.16).
        List l;
        l.draw({{0u, 0u}});
        NebulaFramePass& copy = l.pass(NEBULA_PASS_COPY_FRAME);
        copy.target = kTargetB;
        copy.arg0 = NEBULA_COPY_LIST_ONLY;
        l.draw({{0u, 0u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 2u} && plan.dropped == 1u, "a list-only copy nothing in its list reads is dropped");
    }
    {
        // Read after it (the indirect models): made.
        List l;
        l.draw({{0u, 0u}});
        NebulaFramePass& copy = l.pass(NEBULA_PASS_COPY_FRAME);
        copy.target = kTargetB;
        copy.arg0 = NEBULA_COPY_LIST_ONLY;
        l.draw({{0u, 2u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u, 2u} && plan.dropped == 0u, "a list-only copy read after it is made");
    }
    {
        // Read before it (a screen blur reads the list before's): the next list's do too, so it is made.
        List l;
        l.draw({{0u, 2u}});
        NebulaFramePass& copy = l.pass(NEBULA_PASS_COPY_FRAME);
        copy.target = kTargetB;
        copy.arg0 = NEBULA_COPY_LIST_ONLY;
        l.draw({{0u, 0u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u, 2u} && plan.dropped == 0u, "a list-only copy its list reads before it is made");
    }
    {
        // Without the flag the same list keeps its copy: the frames after it may read it.
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        l.draw({{0u, 0u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 1u, 2u} && plan.dropped == 0u, "a copy for later lists stays");
    }
    {
        // A list-only copy replaced by a later copy for later lists is the plain rule's: that one stays, this one drops.
        List l;
        l.draw({{0u, 0u}});
        NebulaFramePass& copy = l.pass(NEBULA_PASS_COPY_FRAME);
        copy.target = kTargetB;
        copy.arg0 = NEBULA_COPY_LIST_ONLY;
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{0u, 2u} && plan.dropped == 1u, "a later plain copy is the last version");
    }
    {
        // A run whose target is drawn again from its start before anything read it.
        List l;
        l.target(kTargetA, {{0u, 0u}});
        l.target(kTargetA, {{0u, 0u}});
        l.draw({{0u, 1u}});
        const Planned plan = plan_of(l);
        check(plan.firsts() == Firsts{1u, 2u} && plan.dropped == 1u, "a target run drawn over whole before a read is dropped");
    }
    {
        // A draw's colour is part of what is there: a later write of another key keeps the draw.
        List l;
        l.draw({{0u, 0u}});
        l.clear(4u);  // the depth, not the colour
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);  // reads the clear
        l.pass(NEBULA_PASS_SHOW);
        const Planned plan = plan_of(l);
        check(plan.dropped == 0u, "a depth clear leaves the colour draws before it");
        List w;
        w.draw({{2u, 0u}});
        w.clear(1u);  // the colour
        w.pass(NEBULA_PASS_SHOW);
        const Planned whole = plan_of(w);
        check(whole.dropped == 0u, "the draw's depth write is the list's last: kept");
    }
}

// Lists of any passes, keys and reads: in the plan's order every pass reads the version the list's order gives it, every
// key ends at the list's last version, the runs are the list's runs each once, and a moved run touches no key of the
// frame.
void test_random_plans() {
    std::uint32_t seed = 0x2015u;
    const auto next = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 8u;
    };
    const std::uint32_t targets[] = {kTargetA, kTargetB, kTargetC};
    std::uint32_t failed = 0u, moved = 0u, dropped = 0u;
    for (std::uint32_t round = 0; round < 4000u; ++round) {
        List l;
        std::uint32_t open = 0u;  // the target the target layer draws into, 0 none
        const std::uint32_t count = 1u + next() % 16u;
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t pipeline = next() % 4u, table = next() % 5u;
            switch (next() % 12u) {
            case 0:
            case 1:
                open = targets[next() % 3u];
                l.target(open, {{0u, table}});
                if (next() % 4u == 0u) {
                    l.passes.back().over_frame_texture = targets[next() % 3u];
                }
                break;
            case 2:
                if (open != 0u) {
                    l.draw({{pipeline, table}}, NEBULA_LAYER_TARGET).target = open;
                    break;
                }
                [[fallthrough]];
            case 3:
            case 4:
                open = 0u;
                l.draw({{pipeline, table}, {next() % 4u, next() % 5u}},
                       static_cast<std::uint8_t>(next() % 2u != 0u ? NEBULA_LAYER_SCENE : NEBULA_LAYER_SCREEN));
                break;
            case 5:
                if (open != 0u && next() % 2u != 0u) {
                    l.clear(1u, NEBULA_LAYER_TARGET).target = open;  // a target's clear is its colour
                } else {
                    open = 0u;
                    const std::uint32_t kinds[4] = {1u, 4u, 5u, 8u};  // colour, depth, both, stencil
                    l.clear(kinds[next() % 4u]);
                }
                break;
            case 6:
                open = 0u;
                l.pass(NEBULA_PASS_COPY_FRAME).target = targets[next() % 3u];
                break;
            case 7:
                open = 0u;
                l.pass(NEBULA_PASS_TAKE_FRAME).target = targets[next() % 3u];
                break;
            case 8:
                open = 0u;
                l.pass(static_cast<std::uint8_t>(next() % 2u != 0u ? NEBULA_PASS_SCENE_BEGIN : NEBULA_PASS_SCENE_END));
                break;
            case 9:
                open = 0u;
                l.pass(static_cast<std::uint8_t>(next() % 2u != 0u ? NEBULA_PASS_SHOW : NEBULA_PASS_OPAQUE_END));
                break;
            case 10:
                open = 0u;
                l.pass(static_cast<std::uint8_t>(next() % 2u != 0u ? NEBULA_PASS_POST : NEBULA_PASS_BLOOM_NORMAL));
                break;
            default:
                if (open != 0u && next() % 2u != 0u) {
                    l.pass(NEBULA_PASS_NATIVE, NEBULA_LAYER_TARGET).target = open;
                } else {
                    open = 0u;
                    l.pass(NEBULA_PASS_NATIVE);
                }
                break;
            }
        }
        const NebulaFrameList& list = keyed(l);
        std::vector<PlannedRun> runs;
        dropped += plan_frame(list, runs);
        // Versions in the list's order: (writer + 1) per key; each pass's reads (and its partial writes' reads) as seen.
        struct Seen {
            std::uint32_t pass, key, version;
        };
        std::vector<std::pair<std::uint32_t, std::uint32_t>> now;  // key, version
        const auto version = [&](std::uint32_t key) -> std::uint32_t& {
            for (auto& kv : now) {
                if (kv.first == key) {
                    return kv.second;
                }
            }
            now.emplace_back(key, 0u);
            return now.back().second;
        };
        std::vector<Seen> seen;
        const auto walk = [&](std::uint32_t p, bool record, bool& ok) {
            const NebulaFramePass& pass = list.passes[p];
            const std::uint32_t* keys = list.pass_keys + pass.first_key;
            for (std::uint32_t k = 0; k < std::uint32_t{pass.read_count} + pass.write_count; ++k) {
                const bool write = k >= pass.read_count;
                if (!write || !writes_whole(pass, keys[k])) {
                    if (record) {
                        seen.push_back(Seen{p, keys[k], version(keys[k])});
                    } else {
                        const auto it = std::find_if(seen.begin(), seen.end(), [&](const Seen& s) {
                            return s.pass == p && s.key == keys[k];
                        });
                        ok = ok && it != seen.end() && it->version == version(keys[k]);
                    }
                }
            }
            for (std::uint32_t k = pass.read_count; k < std::uint32_t{pass.read_count} + pass.write_count; ++k) {
                version(keys[k]) = p + 1u;
            }
        };
        bool ok = true;
        for (std::uint32_t p = 0; p < list.pass_count; ++p) {
            walk(p, true, ok);
        }
        const auto final_list = now;
        now.clear();
        std::vector<std::uint8_t> drawn(list.pass_count, 0u);
        std::vector<PlannedRun> list_order;
        list_runs(list, list_order);
        for (const PlannedRun& run : runs) {
            ok = ok && std::any_of(list_order.begin(), list_order.end(),
                                   [&](const PlannedRun& r) { return r.first == run.first && r.end == run.end; });
            for (std::uint32_t p = run.first; p < run.end; ++p) {
                ok = ok && drawn[p] == 0u;
                drawn[p] = 1u;
                walk(p, false, ok);
                if (run.moved) {
                    const NebulaFramePass& pass = list.passes[p];
                    for (std::uint32_t k = 0; k < std::uint32_t{pass.read_count} + pass.write_count; ++k) {
                        ok = ok && !is_frame_key(list.pass_keys[pass.first_key + k]);
                    }
                }
            }
            moved += run.moved ? 1u : 0u;
        }
        for (const auto& kv : final_list) {
            ok = ok && (version(kv.first) == kv.second || !carried(list, kv.first));
        }
        if (!ok) {
            ++failed;
        }
    }
    check(failed == 0u, "random lists: every read sees its version in the plan's order, every key ends as the list ends");
    check(moved > 100u && dropped > 100u, "random lists: runs moved and passes dropped, so the checks above were met");
    std::printf("frame plan tests: 4000 random lists, %u runs moved, %u passes dropped, %u failed\n", moved, dropped, failed);
}

// The plan of a list keyed as the game keys it, and its depth needs; `dropped` the passes the plan drops.
std::vector<std::uint8_t> depth_of(List& l, std::uint32_t* dropped = nullptr) {
    const NebulaFrameList& list = keyed(l);
    std::vector<PlannedRun> runs;
    const std::uint32_t d = plan_frame(list, runs);
    if (dropped != nullptr) {
        *dropped = d;
    }
    std::vector<std::uint8_t> out{7u, 7u, 7u};  // a plan replaces what was there
    plan_depth_needs(list, runs, out);
    return out;
}

// The frame's colour written whole by the list's first touch (written_whole_first): what the list before left of it
// is read by nothing, so a renderer may leave its multisampled colour unstored where the scene ends (P-006).
void test_colour_first() {
    {
        List l;
        l.clear(5u);                             // the colour and the depth
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);
        check(written_whole_first(keyed(l), NEBULA_KEY_FRAME_COLOR), "a list opening with the colour's clear");
    }
    {
        List l;
        l.clear(4u);                             // the depth alone
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);  // the colour drawn over what the list before left
        check(!written_whole_first(keyed(l), NEBULA_KEY_FRAME_COLOR), "a draw before any colour clear reads it");
        check(written_whole_first(keyed(l), NEBULA_KEY_FRAME_DEPTH), "the depth is written whole first");
    }
    {
        List l;
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetA;  // a copy reads the colour before its clear
        l.clear(5u);
        check(!written_whole_first(keyed(l), NEBULA_KEY_FRAME_COLOR), "a copy before the clear reads it");
    }
    {
        List l;
        l.pass(NEBULA_PASS_SHOW);
        check(!written_whole_first(keyed(l), NEBULA_KEY_FRAME_COLOR), "a list that never writes it keeps it");
    }
}

void test_depth_needs() {
    {
        // A frame as the game makes it (HoneyBeeKingdomGalaxy): the scene, a copy for the refraction and its draws, the
        // scene's end, the HUD's depth clear and its 2D draws.
        List l;
        l.clear(5u);                          // 0
        l.pass(NEBULA_PASS_SCENE_BEGIN);      // 1
        l.draw({{2u, 0u}, {1u, 0u}}, NEBULA_LAYER_SCENE);  // 2
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetA;  // 3
        l.draw({{1u, 1u}}, NEBULA_LAYER_SCENE);  // 4
        l.pass(NEBULA_PASS_SCENE_END);        // 5
        l.clear(4u);                          // 6: nothing reads it
        l.draw({{0u, 0u}});                   // 7
        l.pass(NEBULA_PASS_SHOW);             // 8
        std::uint32_t dropped = 0u;
        const auto d = depth_of(l, &dropped);
        check(d.size() == 9u, "one entry a pass");
        check(dropped == 1u && d[6] == 0u, "the HUD's depth clear nothing reads is dropped, and has no needs");
        const auto needed = [&](std::uint32_t p) { return (d[p] & kDepthNeeded) != 0u; };
        const auto dies = [&](std::uint32_t p) { return (d[p] & kDepthDies) != 0u; };
        check(needed(0) && needed(2) && needed(3) && needed(4) && needed(5), "the depth is needed through the scene's end");
        check(!needed(7) && !needed(8), "after the scene's end nothing needs it, the next list neither (it clears first)");
        check(dies(0) && dies(4), "and it dies later in the list");
        check((d[2] & kDepthUsed) != 0u && (d[3] & kDepthUsed) == 0u && (d[7] & kDepthUsed) == 0u &&
              (d[5] & kDepthUsed) != 0u && (d[0] & kDepthUsed) == 0u,
              "draws testing it and the scene's end use it; a colour copy, 2D draws and a whole clear do not");
    }
    {
        // A list whose first touch of the depth is a draw: it reads what the list before left, so each list leaves it.
        List l;
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);  // 0
        l.draw({{0u, 0u}});                      // 1: 2D
        l.clear(4u);                             // 2: the depth alone, the colour drawn before it kept
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);  // 3
        l.clear(4u);                             // 4: the last version, carried
        std::uint32_t dropped = 0u;
        const auto d = depth_of(l, &dropped);
        check(dropped == 0u, "a carried depth's last clear stays");
        check((d[0] & kDepthNeeded) != 0u, "a depth write is needed by itself");
        check((d[1] & kDepthNeeded) == 0u && (d[1] & kDepthDies) != 0u, "between the last use and a whole clear it is dead");
        check((d[2] & kDepthNeeded) != 0u && (d[3] & kDepthNeeded) != 0u && (d[4] & kDepthNeeded) != 0u,
              "a clear and its readers need it");
        check((d[4] & kDepthDies) == 0u, "carried: the next list may read it");
    }
    {
        // A target pass reading the frame's depth, a post program, a native call, the opaque end: each uses it; the bloom
        // does not.
        List l;
        l.target(kTargetA, {{0u, 0u}}).over_frame_depth = kTargetB;  // 0
        l.pass(NEBULA_PASS_POST);                                     // 1
        l.pass(NEBULA_PASS_NATIVE);                                   // 2
        l.pass(NEBULA_PASS_OPAQUE_END);                               // 3
        l.pass(NEBULA_PASS_BLOOM_NORMAL);                             // 4
        const auto d = depth_of(l);
        check((d[0] & d[1] & d[2] & d[3] & kDepthUsed) != 0u, "over-frame depth, post, native and the opaque end read it");
        check((d[4] & kDepthUsed) == 0u, "the bloom does not");
    }
    {
        // The stencil's clear (P-239): a use of the store (the depth stays); a depth test after it keeps the clear.
        List l;
        l.clear(5u);                             // 0
        l.draw({{3u, 0u}}, NEBULA_LAYER_SCENE);  // 1: stencil
        l.clear(8u);                             // 2
        l.draw({{3u, 0u}}, NEBULA_LAYER_SCENE);  // 3: stencil
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);  // 4: depth test
        l.pass(NEBULA_PASS_SHOW);                // 5
        std::uint32_t dropped = 0u;
        const auto d = depth_of(l, &dropped);
        check(dropped == 0u, "a stencil clear a later stencil use reads stays");
        check((d[2] & kDepthUsed) != 0u && (d[2] & kDepthNeeded) != 0u, "a stencil clear uses the store: the depth stays");
        check((d[5] & kDepthNeeded) == 0u, "nothing after the last test needs it");
        const NebulaFramePass& clear = l.passes[2];
        check(clear.write_count == 1u && l.list.pass_keys[clear.first_key] == NEBULA_KEY_FRAME_STENCIL &&
              writes_whole(clear, NEBULA_KEY_FRAME_STENCIL) && !writes_whole(clear, NEBULA_KEY_FRAME_DEPTH),
              "a stencil clear writes the stencil whole and nothing else");
    }
    {
        // A stencil clear nothing reads is dropped; so is a depth clear cleared again before use.
        List l;
        l.clear(5u);                             // 0
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);  // 1
        l.clear(4u);                             // 2: cleared again before use
        l.clear(4u);                             // 3
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);  // 4
        l.clear(8u);                             // 5: nothing reads it
        l.draw({{0u, 0u}});                      // 6
        std::uint32_t dropped = 0u;
        const auto d = depth_of(l, &dropped);
        check(dropped == 2u && d[2] == 0u && d[5] == 0u, "dead depth and stencil clears are dropped");
        check((d[3] & kDepthNeeded) != 0u, "the clear read after stays");
    }
    {
        List l;
        l.clear(1u);
        l.clear(4u, NEBULA_LAYER_TARGET).target = kTargetA;
        l.pass(NEBULA_PASS_SHOW);
        const NebulaFrameList& list = keyed(l);
        check(l.passes[1].write_count == 0u && carried(list, NEBULA_KEY_FRAME_DEPTH),
              "a target's depth clear is not the frame's; a list that never touches the depth carries it");
    }
}

// Lists recorded from tours (--diagnostics frame-plans, walk_plan_shape.h): each list's plans made again equal the plans
// written beside it. E4 rewrites the planners; a plan that changes on a real list is seen here, and the fixture is
// written again only with the change's reason in its commit (ledger P-044).
struct Recorded {
    std::vector<NebulaFramePass> passes;
    std::vector<std::uint32_t> keys;  // the passes' stated keys ("k" lines)
    bool keyed = false;
    std::vector<NebulaFrameItem> items;
    std::vector<std::uint32_t> states;
    std::vector<std::vector<std::uint32_t>> reads;
    NebulaFrameList list{};
};

struct RecordedLookup {
    const Recorded& r;
    std::uint32_t state(std::uint32_t pipeline) const { return r.states[pipeline]; }
    template <class Fn>
    void textures(std::uint32_t table, Fn&& fn) const {
        for (const std::uint32_t texture : r.reads[table]) {
            fn(texture);
        }
    }
    static bool is_target(std::uint32_t texture) { return (texture & kTarget) != 0u; }
};

// One fixture file: its lists, each checked; the count of lists checked.
std::uint32_t test_recorded_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string line, wanted;
    Recorded r;
    std::uint32_t lists = 0u;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::istringstream words(line);
        std::string head;
        words >> head;
        if (head == "list") {
            r = Recorded{};
            wanted.clear();
            words >> r.list.game_frame;
        } else if (head == "p") {
            unsigned kind = 0, layer = 0, load = 0, clear = 0, count = 0;
            NebulaFramePass pass{};
            words >> kind >> layer >> load >> clear >> pass.target >> pass.over_frame_texture >> pass.over_frame_depth >> count;
            pass.kind = static_cast<std::uint8_t>(kind);
            pass.layer = static_cast<std::uint8_t>(layer);
            pass.load = static_cast<std::uint8_t>(load);
            pass.clear_channels = static_cast<std::uint8_t>(clear);
            pass.first_item = static_cast<std::uint32_t>(r.items.size());
            pass.item_count = count;
            r.passes.push_back(pass);
        } else if (head == "i") {
            std::uint32_t run = 0u, state = 0u, texture = 0u;
            words >> run >> state;
            std::vector<std::uint32_t> reads;
            while (words >> texture) {
                reads.push_back(texture);
            }
            for (std::uint32_t k = 0; k < run; ++k) {
                NebulaFrameItem item{};
                item.pipeline = static_cast<std::uint32_t>(r.states.size());
                item.textures = item.pipeline;
                r.states.push_back(state);
                r.reads.push_back(reads);
                r.items.push_back(item);
            }
        } else if (head == "k") {
            NebulaFramePass& pass = r.passes.back();
            pass.first_key = static_cast<std::uint32_t>(r.keys.size());
            std::string word;
            bool writes = false;
            while (words >> word) {
                if (word == "-") {
                    writes = true;
                    continue;
                }
                r.keys.push_back(static_cast<std::uint32_t>(std::stoul(word)));
                ++(writes ? pass.write_count : pass.read_count);
            }
            r.keyed = true;
        } else if (head == "plan") {
            wanted += line + "\n";
        } else if (head == "end") {
            std::uint32_t counted = 0u;
            for (const NebulaFramePass& pass : r.passes) {
                counted += pass.item_count;
            }
            check(counted == r.items.size(), "a recorded list's item runs add up to its passes' items");
            r.list.passes = r.passes.data();
            r.list.items = r.items.data();
            r.list.pass_count = static_cast<std::uint32_t>(r.passes.size());
            r.list.item_count = static_cast<std::uint32_t>(r.items.size());
            r.list.pass_keys = r.keys.data();
            r.list.pass_key_count = static_cast<std::uint32_t>(r.keys.size());
            const RecordedLookup lookup{r};
            // The keys each pass states are the ones derived from its kind, states and tables (FRAME-MODEL 2.15 landing 1).
            check(r.keyed, "a recorded list states its passes' keys");
            std::vector<std::uint32_t> reads, writes;
            for (std::uint32_t p = 0; p < r.list.pass_count && r.keyed; ++p) {
                derive_pass_keys(r.list, lookup, p, reads, writes);
                if (!stated_keys_are(r.list, p, reads, writes)) {
                    std::printf("FAIL: %s, list of frame %u: pass %u states other keys than its kind, states and tables give\n",
                                path.filename().string().c_str(), r.list.game_frame, p);
                    ++failures;
                }
            }
            std::vector<PlannedRun> runs;
            std::vector<std::uint8_t> depth;
            const std::uint32_t dropped = plan_frame(r.list, runs);
            plan_depth_needs(r.list, runs, depth);
            std::string made;
            write_plans(runs, dropped, depth, made);
            if (made != wanted) {
                std::printf("FAIL: %s, list of frame %u: plans made\n%swritten\n%s", path.filename().string().c_str(),
                            r.list.game_frame, made.c_str(), wanted.c_str());
                ++failures;
            }
            ++lists;
        }
    }
    return lists;
}

// An empty bloom (frame_plan.h, P-319): a hold and the normal bloom after it with nothing drawn between are dropped
// together; a bloom object, a native call or a target started between them keeps both, and so does a hold alone.
void test_empty_bloom() {
    {
        List l;
        l.clear(5u);                                // 0
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);     // 1
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 2
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 3
        l.draw({{0u, 0u}});                         // 4
        l.pass(NEBULA_PASS_SHOW);                   // 5
        const Planned p = plan_of(l);
        check(p.dropped == 2u && p.firsts() == Firsts({0u, 1u, 4u, 5u}), "a hold and its normal bloom, nothing between: dropped");
    }
    {
        List l;
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 0
        l.pass(NEBULA_PASS_DRAW, NEBULA_LAYER_SCENE);  // 1: no items
        l.pass(NEBULA_PASS_DRAW, NEBULA_LAYER_SCENE);  // 2: no items
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 3
        l.pass(NEBULA_PASS_SHOW);                   // 4
        const Planned p = plan_of(l);
        check(p.dropped == 4u && p.firsts() == Firsts({4u}), "passes between that draw nothing: the bloom dropped with them");
    }
    {
        List l;
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 0
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);     // 1: a bloom object
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 2
        l.pass(NEBULA_PASS_SHOW);                   // 3
        const Planned p = plan_of(l);
        check(p.dropped == 0u && p.firsts() == Firsts({0u, 1u, 2u, 3u}), "a bloom object between: the bloom stays");
    }
    {
        List l;
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 0
        l.pass(NEBULA_PASS_NATIVE);                 // 1
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 2
        l.pass(NEBULA_PASS_SHOW);                   // 3
        check(plan_of(l).dropped == 0u, "a native call between: the bloom stays");
    }
    {
        List l;
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 0
        l.pass(NEBULA_PASS_DRAW, NEBULA_LAYER_SCENE).load = 1u;  // 1: a start that clears
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 2
        l.pass(NEBULA_PASS_SHOW);                   // 3
        check(plan_of(l).dropped == 0u, "a pass that clears between: the bloom stays");
    }
    {
        List l;
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 0
        l.pass(NEBULA_PASS_SHOW);                   // 1
        check(plan_of(l).dropped == 0u, "a hold with no normal bloom after it: kept");
        List s;
        s.pass(NEBULA_PASS_BLOOM_HOLD);             // 0
        s.pass(NEBULA_PASS_BLOOM_SIMPLE);           // 1
        s.pass(NEBULA_PASS_SHOW);                   // 2
        check(plan_of(s).dropped == 0u, "a simple bloom after a hold: kept");
    }
    // A traced picture that leaves out all a bloom would take leaves the bloom out too (bloom_left_out: a dive in Beach Bowl); one object it
    // shows, nothing at all, another ending or a clear between keeps it.
    {
        List l;
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);     // 0: items 0
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 1
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);     // 2: a sea's bloom
        l.draw({{3u, 0u}}, NEBULA_LAYER_SCENE);     // 3: another
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 4
        const NebulaFrameList list = keyed(l);
        const std::uint32_t first = list.passes[2].first_item, second = list.passes[3].first_item;
        check(first != second && bloom_left_out(list, 1u, [&](std::uint32_t i) { return i == first || i == second; }), "all left out: no bloom");
        check(!bloom_left_out(list, 1u, [&](std::uint32_t i) { return i == first; }), "one of them shown: the bloom stays");
        check(!bloom_left_out(list, 0u, [](std::uint32_t) { return true; }) && !bloom_left_out(list, 4u, [](std::uint32_t) { return true; }), "asked at the hold alone");
        List none;
        none.pass(NEBULA_PASS_BLOOM_HOLD);
        none.pass(NEBULA_PASS_BLOOM_NORMAL);
        check(!bloom_left_out(keyed(none), 0u, [](std::uint32_t) { return true; }), "nothing drawn: the plan's to drop (empty_bloom)");
        List cleared;
        cleared.pass(NEBULA_PASS_BLOOM_HOLD);
        cleared.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);
        cleared.pass(NEBULA_PASS_DRAW, NEBULA_LAYER_SCENE).load = 1u;
        cleared.pass(NEBULA_PASS_BLOOM_NORMAL);
        check(!bloom_left_out(keyed(cleared), 0u, [](std::uint32_t) { return true; }), "a clear between: the bloom stays");
    }
    // The frame taken for a draw that fills it whole (the camera's filter under water): with that draw left out, the frame stays. Traded
    // all the same, a picture shown 5 drawn frames before stood there (Beach Bowl: each crossing of the water's face jumped by as many).
    {
        List l;
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);              // 0
        l.pass(NEBULA_PASS_TAKE_FRAME).target = kTargetB;    // 1
        l.pass(NEBULA_PASS_DRAW);                            // 2: draws nothing
        l.draw({{1u, 2u}});                                  // 3: the filter, reads the picture taken
        l.draw({{3u, 0u}});                                  // 4: the next thing on the screen
        const NebulaFrameList list = keyed(l);
        const std::uint32_t filter = list.passes[3].first_item;
        const auto filter_hidden = [&](std::uint32_t i) { return i == filter; };
        check(frame_take(list, 1u, filter_hidden) == FrameTake::Leave, "the draw that fills it left out: the frame stays");
        check(frame_take(list, 1u, [](std::uint32_t) { return false; }) == FrameTake::Trade, "drawn: the pictures trade places");
        check(frame_take(list, 1u, [&](std::uint32_t i) { return i == filter + 1u; }) == FrameTake::Trade, "a later draw left out: they trade");
        List read;
        read.pass(NEBULA_PASS_TAKE_FRAME).target = kTargetB;
        read.draw({{1u, 2u}});
        read.draw({{3u, 2u}});
        check(frame_take(keyed(read), 0u, [](std::uint32_t i) { return i == 0u; }) == FrameTake::Copy, "read by a later pass too: a copy, and the frame stays");
        List again;
        again.pass(NEBULA_PASS_TAKE_FRAME).target = kTargetB;
        again.draw({{1u, 2u}});
        again.pass(NEBULA_PASS_TAKE_FRAME).target = kTargetB;
        again.draw({{3u, 2u}});
        check(frame_take(keyed(again), 0u, [](std::uint32_t i) { return i == 0u; }) == FrameTake::Leave, "taken again before it is read: the first is for nothing");
        List last;
        last.pass(NEBULA_PASS_TAKE_FRAME).target = kTargetB;
        check(frame_take(keyed(last), 0u, [](std::uint32_t) { return true; }) == FrameTake::Trade, "nothing drawn after it: as the game said");
    }
    // The bloom at 0 %: gone with its objects, and a simple one too; what is drawn around it and after it stays.
    {
        List l;
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);     // 0
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 1
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);     // 2: a bloom object
        l.pass(NEBULA_PASS_DRAW, NEBULA_LAYER_SCENE);  // 3: no items
        l.draw({{3u, 0u}}, NEBULA_LAYER_SCENE);     // 4: another
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 5
        l.draw({{2u, 0u}}, NEBULA_LAYER_SCENE);     // 6
        l.pass(NEBULA_PASS_BLOOM_SIMPLE);           // 7
        l.draw({{0u, 0u}});                         // 8
        l.pass(NEBULA_PASS_SHOW);                   // 9
        const Planned off = plan_of(l, true);
        check(off.dropped == 6u && off.firsts() == Firsts({0u, 6u, 8u, 9u}), "the bloom at 0 %: both blooms dropped, with the objects of the first");
        const Planned on = plan_of(l);
        check(on.dropped == 0u && on.firsts().size() == 10u, "the bloom on: all of it drawn");
    }
    for (const bool start : {false, true}) {
        List l;
        l.pass(NEBULA_PASS_BLOOM_HOLD);             // 0
        l.draw({{1u, 0u}}, NEBULA_LAYER_SCENE);     // 1
        if (start) {
            l.pass(NEBULA_PASS_DRAW, NEBULA_LAYER_SCENE).load = 1u;  // 2: a start that clears
        } else {
            l.pass(NEBULA_PASS_NATIVE);             // 2
        }
        l.pass(NEBULA_PASS_BLOOM_NORMAL);           // 3
        l.pass(NEBULA_PASS_SHOW);                   // 4
        check(plan_of(l, true).dropped == 0u, "the bloom at 0 %, a native call or a clear between: the bloom stays");
    }
}

// A lookup that notes a pipeline or table it does not hold being asked for.
struct ShapeLookup {
    mutable bool asked_past = false;
    std::uint32_t state(std::uint32_t pipeline) const {
        if (pipeline >= sizeof(pipeline_states) / sizeof(pipeline_states[0])) {
            asked_past = true;
            return 0u;
        }
        return pipeline_states[pipeline];
    }
    template <class Fn>
    void textures(std::uint32_t table, Fn&& fn) const {
        if (table >= tables.size()) {
            asked_past = true;
            return;
        }
        for (const std::uint32_t texture : tables[table]) {
            fn(texture);
        }
    }
    static bool is_target(std::uint32_t texture) { return (texture & kTarget) != 0u; }
};

// A list's shape (walk_plan_shape.h) reads the items of its draw passes only: a bloom or post pass's first_item is an
// instance row and a native pass's a native call, not an item; here they name items whose pipeline and table no lookup
// holds, as a row past the items does in a run (the walk's lookup would stop the game on them).
void test_plan_shape() {
    List l;
    l.draw({{1u, 1u}});
    l.pass(NEBULA_PASS_BLOOM_NORMAL).first_item = 1u;
    l.passes.back().item_count = 1u;
    l.pass(NEBULA_PASS_POST).first_item = 2u;
    l.passes.back().item_count = 1u;
    l.pass(NEBULA_PASS_NATIVE).first_item = 1u;
    l.passes.back().item_count = 2u;
    NebulaFrameItem none{};
    none.pipeline = 99u;
    none.textures = 99u;
    l.items.push_back(none);
    l.items.push_back(none);
    const NebulaFrameList& list = keyed(l);
    const ShapeLookup lookup;
    std::string text;
    write_plan_shape(list, lookup, {}, 0u, {}, text);
    check(!lookup.asked_past, "a list's shape asks nothing of a bloom, post or native pass's first_item");
    check(text.find("p 7 2 0 0 0 0 0 0\nk") != std::string::npos && text.find("p 11 2 0 0 0 0 0 0\nk") != std::string::npos &&
              text.find("p 12 2 0 0 0 0 0 0\nk") != std::string::npos,
          "a bloom, post or native pass's shape has no items");
    check(text.find("p 0 2 0 0 0 0 0 1\ni 1 ") != std::string::npos, "a draw pass's shape has its items");
}

void test_recorded_lists() {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(WALK_PLAN_FIXTURES)) {
        if (entry.path().extension() == ".txt") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    std::uint32_t lists = 0u;
    for (const std::filesystem::path& file : files) {
        lists += test_recorded_file(file);
    }
    check(!files.empty() && lists >= 20u, "the recorded tours' lists are there (at least 20)");
    std::printf("walk plan tests: %u recorded lists from %u tours\n", lists, static_cast<unsigned>(files.size()));
}

}  // namespace

// Draws ordered at a camera (R7.2, P-254): a sort run's entries in the game's order with no view; at a picture's view by
// rank, then far first, then the game's order; a run not whole in its pass keeps the game's order.
using Ranges = std::vector<std::pair<std::uint32_t, std::uint32_t>>;

Ranges ranges_of(const NebulaFrameList& list, std::uint32_t pass, const float* view) {
    std::vector<ItemRange> out{ItemRange{9u, 9u}};  // replaced
    OrderScratch scratch;
    ordered_ranges(list, pass, [view](std::uint32_t) { return view; }, out, scratch);
    Ranges ranges;
    for (const ItemRange& range : out) {
        ranges.emplace_back(range.first, range.end);
    }
    return ranges;
}

void test_sort_order() {
    List l;
    l.draw({{1u, 0u}, {1u, 0u}});                                             // pass 0: items 0-1
    l.draw({{1u, 0u}, {1u, 0u}, {1u, 0u}, {1u, 0u}, {1u, 0u}, {1u, 0u}});  // pass 1: items 2-7
    const NebulaFrameList& list = l.done();
    std::vector<NebulaFrameSortEntry> entries = {
        {3u, 1u, 0u, {0.0f, 0.0f, -10.0f}, 0.0f},
        {4u, 2u, 0u, {0.0f, 0.0f, -30.0f}, 0.0f},
        {6u, 1u, 0u, {0.0f, 0.0f, -20.0f}, 0.0f},
    };
    std::vector<NebulaFrameSortRun> runs = {{1u, 0u, 0u, 3u}};
    NebulaFrameCamera camera{};
    l.list.cameras = &camera;
    l.list.camera_count = 1u;
    const auto set = [&] {
        l.list.sort_entries = entries.data();
        l.list.sort_entry_count = static_cast<std::uint32_t>(entries.size());
        l.list.sort_runs = runs.data();
        l.list.sort_run_count = static_cast<std::uint32_t>(runs.size());
    };
    set();
    const float ahead[12] = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};    // looks down -z
    const float behind[12] = {-1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f};  // turned round
    check(ranges_of(list, 1u, nullptr) == Ranges{{2u, 8u}}, "a real frame draws a sort run in the game's order, one range");
    check(ranges_of(list, 0u, ahead) == Ranges{{0u, 2u}}, "a pass with no sort run is drawn as listed");
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 3u}, {4u, 7u}, {3u, 4u}, {7u, 8u}},
          "a picture's view orders a run's entries far first, the items around it in place");
    check(ranges_of(list, 1u, behind) == Ranges{{2u, 4u}, {6u, 7u}, {4u, 6u}, {7u, 8u}},
          "a camera turned round orders the entries the other way");
    entries[1].rank = 1u;
    set();
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 3u}, {6u, 7u}, {3u, 6u}, {7u, 8u}}, "a higher rank is drawn after, whatever its depth");
    entries[1].rank = 0u;
    entries[0].bias = 20.0f;  // 10 + 20 = 30, as far as entry 1
    set();
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 8u}}, "a bias adds to the depth; equal depths keep the game's order");
    entries[0].bias = 0.0f;
    entries[0].point[2] = std::numeric_limits<float>::quiet_NaN();
    set();
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 3u}, {4u, 7u}, {3u, 4u}, {7u, 8u}}, "a point that is no number is drawn nearest");
    entries[0].point[2] = -10.0f;
    entries[1].first_item = 5u;  // a gap: not one entry after another
    set();
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 8u}}, "a run whose entries are not one after another keeps the game's order");
    entries[1].first_item = 4u;
    entries[2].item_count = 3u;  // past the pass's end
    set();
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 8u}}, "a run past its pass's end keeps the game's order");
    entries[2].item_count = 1u;
    runs[0].camera = 1u;  // no such camera
    set();
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 8u}}, "a run under a camera the list lacks keeps the game's order");
    runs[0].camera = 0u;
    runs[0].pass = 0u;
    set();
    check(ranges_of(list, 1u, ahead) == Ranges{{2u, 8u}} && ranges_of(list, 0u, ahead) == Ranges{{0u, 2u}},
          "a run named for another pass orders nothing");
    check(ranges_of(list, 2u, ahead).empty(), "a pass the list lacks draws nothing");
}

// 2D: a list goes undrawn only where nothing it copies from the frame is for the lists after it alone.
void test_undrawn() {
    {
        List l;
        l.draw({{0u, 0u}});
        check(may_go_undrawn(keyed(l)), "a list that copies nothing may go undrawn");
    }
    {
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        l.draw({{0u, 2u}});
        check(may_go_undrawn(keyed(l)), "a copy its own list reads (a lens flare's) lets it go undrawn");
    }
    {
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_COPY_FRAME).target = kTargetB;
        l.draw({{0u, 0u}});
        check(!may_go_undrawn(keyed(l)), "a copy for the lists after it alone (the pause screen's capture) keeps it drawn");
    }
    {
        List l;
        l.draw({{0u, 0u}});
        l.pass(NEBULA_PASS_COPY_DEPTH).target = kTargetB;
        check(!may_go_undrawn(keyed(l)), "a depth copy no pass of it reads keeps it drawn");
        List t;
        t.draw({{0u, 0u}});
        t.pass(NEBULA_PASS_TAKE_FRAME).target = kTargetB;
        t.draw({{0u, 2u}});
        check(may_go_undrawn(keyed(t)), "a frame taken and read in its list lets it go undrawn");
    }
    {
        List l;
        l.draw({{0u, 0u}});
        NebulaFramePass& copy = l.pass(NEBULA_PASS_COPY_FRAME);
        copy.target = kTargetB;
        copy.arg0 = NEBULA_COPY_LIST_ONLY;
        l.draw({{0u, 0u}});
        check(may_go_undrawn(keyed(l)), "a list-only copy (the next list makes its own) lets it go undrawn");
    }
}

int main() {
    test_undrawn();
    test_frame_plan();
    test_owed_copies();
    test_random_plans();
    test_sort_order();
    test_depth_needs();
    test_colour_first();
    test_plan_shape();
    test_empty_bloom();
    test_recorded_lists();
    if (failures == 0) {
        std::printf("walk plan tests: all pass\n");
    }
    return failures == 0 ? 0 : 1;
}
