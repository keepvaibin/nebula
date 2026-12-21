// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// F5 in the walk (core/temporal_continuity.h): the upscaler's history (DLSS, FSR, XeSS, DLSS-RR) and the tracer's reset
// once a shot, on its first picture, never on each picture of a cut's step (four at 240 Hz), and the walk resets the
// renderer's temporal history only on that word (draw_walker.cpp walk_scene_begin).
#include "render/core/temporal_continuity.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

namespace {

using galaxy::render::CutReason;
using galaxy::render::core::TemporalContinuity;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

// Ten game frames at 240 Hz: four pictures each (t 0.25 .. 1), the game's camera cutting at frame 5 (each of its four
// pictures walks the cut list) and the schedule's reset (dropped steps) at frame 8.
void a_cut_step_resets_once_at_240_hz() {
    TemporalContinuity continuity;
    unsigned upscaler = 0u, rt = 0u, step5_upscaler = 0u, step5_rt = 0u, step8 = 0u;
    std::uint64_t shot_at_5 = 0u;
    for (std::uint32_t frame = 1u; frame <= 10u; ++frame) {
        for (int k = 1; k <= 4; ++k) {
            const bool cut = frame == 5u || frame == 8u;
            const TemporalContinuity::Resets resets =
                continuity.picture(frame, static_cast<float>(k) / 4.0f, cut, frame == 5u ? CutReason::GameCut : CutReason::Resume);
            upscaler += resets.upscaler ? 1u : 0u;
            rt += resets.rt ? 1u : 0u;
            if (frame == 5u) {
                step5_upscaler += resets.upscaler ? 1u : 0u;
                step5_rt += resets.rt ? 1u : 0u;
                check(k != 1 || (resets.upscaler && resets.rt), "the cut step's first picture resets both histories");
                check(k == 1 || (!resets.upscaler && !resets.rt), "the cut step's later pictures reset nothing");
                shot_at_5 = k == 1 ? resets.shot : shot_at_5;
                check(resets.shot == shot_at_5, "the four pictures of the cut step share its shot");
            }
            step8 += frame == 8u && resets.upscaler ? 1u : 0u;
            check(!resets.stale, "pictures in order are never stale");
        }
    }
    check(step5_upscaler == 1u && step5_rt == 1u, "F5: a cut's 240 Hz step resets DLSS/FSR/XeSS and the tracer once, not 4x");
    check(step8 == 1u, "a resume after dropped steps resets once");
    check(upscaler == 3u && rt == 3u, "three resets in ten steps: the first picture, the cut and the resume");
    check(continuity.upscaler_resets() == 3u && continuity.rt_resets() == 3u, "the trackers count three resets each");
}

// A cut list walked again a picture later (the game held the list: no new frame) is still the same shot.
void a_held_cut_list_is_one_shot() {
    TemporalContinuity continuity;
    (void)continuity.picture(1u, 1.0f, false, CutReason::None);
    unsigned resets = 0u;
    for (int i = 0; i < 6; ++i) {
        resets += continuity.picture(2u, 1.0f, true, CutReason::GameCut).upscaler ? 1u : 0u;
    }
    check(resets == 1u, "one cut list drawn six times resets once");
    check(!continuity.picture(3u, 1.0f, false, CutReason::None).upscaler, "the next list continues the shot");
    check(continuity.picture(4u, 1.0f, true, CutReason::GameCut).upscaler, "a later cut starts a new shot");
}

// A tracer started anew forgets: its next picture resets the tracer alone.
void a_started_tracer_resets_alone() {
    TemporalContinuity continuity;
    (void)continuity.picture(1u, 1.0f, false, CutReason::None);
    continuity.forget_rt();
    const TemporalContinuity::Resets resets = continuity.picture(2u, 1.0f, false, CutReason::None);
    check(resets.rt && !resets.upscaler, "a tracer started anew resets its own histories, not the upscaler's");
}

// The walk resets the renderer's temporal history only on the continuity's word (no other reset_temporal_history call in
// the walker, which reset on every picture of a cut list before F5).
void the_walk_resets_on_the_word() {
    std::ifstream file(GALAXY_DRAW_WALKER_CPP, std::ios::binary);
    std::stringstream text;
    text << file.rdbuf();
    const std::string source = text.str();
    check(!source.empty(), "draw_walker.cpp read");
    std::size_t calls = 0u, guarded = 0u;
    const std::string call = "renderer_.reset_temporal_history();";
    const std::string guard = "if (walk_resets_.upscaler) {";
    for (std::size_t at = source.find(call); at != std::string::npos; at = source.find(call, at + 1u)) {
        ++calls;
        const std::size_t before = source.rfind(guard, at);
        if (before != std::string::npos && source.find(';', before) == at + call.size() - 1u) {
            ++guarded;
        }
    }
    check(calls == 1u && guarded == 1u, "the walker resets the temporal history once, under walk_resets_.upscaler");
    check(source.find("continuity_.picture(") != std::string::npos, "the walker asks the continuity each scene picture");
}

}  // namespace

int main() {
    a_cut_step_resets_once_at_240_hz();
    a_held_cut_list_is_one_shot();
    a_started_tracer_resets_alone();
    the_walk_resets_on_the_word();
    if (failures != 0) {
        std::printf("temporal continuity: %d failed\n", failures);
        return 1;
    }
    std::printf("temporal continuity: all passed\n");
    return 0;
}
