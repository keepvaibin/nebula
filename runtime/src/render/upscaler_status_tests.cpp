// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the settings name as running (upscaler_status.h): each state a renderer goes through, in its order, and that what the old
// readout said of them (the configured engine, whatever became of it) is refused.
#include "galaxy/render/upscaler_status.h"

#include <atomic>
#include <cstdio>
#include <thread>

using namespace galaxy::render;

namespace {

bool expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAILED: %s\n", what);
    }
    return ok;
}

bool is(UpscalerState state, UpscalerReason reason, unsigned running, const char* what) {
    const UpscalerStatus s = upscaler_status();
    return expect(s.state == state && s.reason == reason && s.running() == running, what);
}

bool the_word_holds_every_field() {
    UpscalerStatus s;
    s.api = UpscalerApi::D3D11;
    s.requested = 6u;
    s.engine = 5u;
    s.state = UpscalerState::Failed;
    s.reason = UpscalerReason::BeingMade;
    s.denoiser = TracedDenoiser::MetalFx;
    s.denoiser_wanted = TracedDenoiser::RayReconstruction;
    s.denoiser_reason = UpscalerReason::Refused;
    s.render_height = 4320u;
    s.output_height = 8640u;
    return expect(unpack_upscaler_status(pack(s)) == s, "a snapshot comes back whole") &&
           expect(unpack_upscaler_status(0u) == UpscalerStatus{}, "and no word is nothing running");
}

bool a_temporal_one_from_start_to_end() {
    UpscalerReport report(UpscalerApi::Vulkan);
    report.cleared();
    bool ok = is(UpscalerState::Off, UpscalerReason::None, 0u, "before the first frame: nothing");
    report.frame(2u, 2u, false, true, true);
    ok &= is(UpscalerState::Making, UpscalerReason::BeingMade, 0u, "a worker makes it: not running");
    report.frame(2u, 2u, true, false, true);
    ok &= is(UpscalerState::Waiting, UpscalerReason::None, 0u, "made, and no scene through it yet: not running");
    report.scene(true, 720u, 1440u);
    ok &= is(UpscalerState::Running, UpscalerReason::None, 2u, "a scene went through it: running");
    const UpscalerStatus s = upscaler_status();
    ok &= expect(s.api == UpscalerApi::Vulkan && s.render_height == 720u && s.output_height == 1440u, "with its sizes");
    for (unsigned i = 0; i < UpscalerReport::kOfLate; ++i) {
        report.frame(2u, 2u, true, false, true);
        ok &= is(UpscalerState::Running, UpscalerReason::None, 2u, "a few frames without a scene change nothing");
    }
    report.frame(2u, 2u, true, false, true);
    ok &= is(UpscalerState::Waiting, UpscalerReason::None, 0u, "a menu of its own: it waits");
    report.scene(true, 720u, 1440u);
    report.frame(2u, 2u, true, false, true);
    ok &= is(UpscalerState::Running, UpscalerReason::None, 2u, "and runs again with the next scene");
    report.scene(false, 720u, 1440u);
    report.frame(2u, 2u, true, false, true);
    ok &= is(UpscalerState::Failed, UpscalerReason::Refused, 0u, "it refused the scene: not running");
    for (unsigned i = 0; i < 2u * UpscalerReport::kOfLate; ++i) {
        report.frame(2u, 2u, true, false, true);
    }
    ok &= is(UpscalerState::Failed, UpscalerReason::Refused, 0u, "and that is not forgotten in a menu");
    report.scene(true, 720u, 1440u);
    report.frame(2u, 2u, false, true, true);
    ok &= is(UpscalerState::Making, UpscalerReason::BeingMade, 0u, "a new size: the old one's frames say nothing of the new");
    report.frame(2u, 2u, false, false, true);
    ok &= is(UpscalerState::Failed, UpscalerReason::NotMade, 0u, "the driver refused to make it");
    report.frame(2u, 2u, true, false, true);
    ok &= is(UpscalerState::Waiting, UpscalerReason::None, 0u, "made after all");
    report.scene(true, 720u, 1440u);
    report.frame(0u, 0u, false, false, true);
    ok &= is(UpscalerState::Off, UpscalerReason::None, 0u, "turned off");
    report.frame(2u, 2u, true, false, true);
    report.scene(true, 720u, 1440u);
    report.cleared();
    ok &= is(UpscalerState::Off, UpscalerReason::None, 0u, "the device went: nothing runs");
    ok &= expect(upscaler_status() == UpscalerStatus{}, "and nothing of it is left");
    return ok;
}

bool a_stand_in() {
    UpscalerReport report(UpscalerApi::D3D12);
    report.cleared();
    // DLSS chosen where it cannot run: FSR 3.1 in its place. The configured engine was named as running here.
    report.frame(3u, 2u, true, false, true);
    report.scene(true, 720u, 1440u);
    bool ok = is(UpscalerState::Running, UpscalerReason::NotHere, 2u, "FSR 3.1 runs where DLSS was chosen");
    ok &= expect(upscaler_status().requested == 3u, "and both are named");
    // Its files installed since: DLSS itself.
    report.frame(3u, 3u, true, false, true);
    ok &= is(UpscalerState::Waiting, UpscalerReason::None, 0u, "the other one's frames say nothing of it");
    report.scene(true, 720u, 1440u);
    ok &= is(UpscalerState::Running, UpscalerReason::None, 3u, "DLSS runs");
    report.cleared();
    return ok;
}

bool the_spatial_ones() {
    UpscalerReport report(UpscalerApi::D3D11);
    report.cleared();
    report.frame(1u, 0u, false, false, true);
    bool ok = is(UpscalerState::Waiting, UpscalerReason::None, 0u, "FSR 1 chosen, no picture enlarged yet");
    note_spatial_upscale(1u, 1080u, 2160u);
    report.frame(1u, 0u, false, false, true);
    ok &= is(UpscalerState::Running, UpscalerReason::None, 1u, "the post pass enlarged the last frame");
    ok &= expect(upscaler_status().render_height == 1080u && upscaler_status().output_height == 2160u, "with its sizes");
    // DLSS on Direct3D 11, which has none: FSR 1 is what is seen.
    note_spatial_upscale(1u, 1080u, 2160u);
    report.frame(3u, 0u, false, false, true);
    ok &= is(UpscalerState::Running, UpscalerReason::NotHere, 1u, "FSR 1 in DLSS's place");
    for (unsigned i = 0; i <= UpscalerReport::kOfLate; ++i) {
        report.frame(3u, 0u, false, false, true);
    }
    ok &= is(UpscalerState::Waiting, UpscalerReason::NotHere, 0u, "no picture enlarged of late: none runs");
    report.frame(2u, 2u, false, false, false);
    ok &= is(UpscalerState::Waiting, UpscalerReason::NotEnlarging, 0u, "a scene larger than the picture is not upscaled");
    report.cleared();
    return ok;
}

bool the_denoiser() {
    UpscalerReport report(UpscalerApi::Metal);
    report.cleared();
    report.frame(6u, 6u, true, false, true);
    report.denoiser(TracedDenoiser::Own, TracedDenoiser::MetalFx, UpscalerReason::BeingMade);
    report.scene(true, 720u, 1440u);
    UpscalerStatus s = upscaler_status();
    bool ok = expect(s.running() == 6u && s.denoiser == TracedDenoiser::Own && s.denoiser_wanted == TracedDenoiser::MetalFx &&
                         s.denoiser_reason == UpscalerReason::BeingMade, "MetalFX upscales while its denoiser is made");
    report.denoiser(TracedDenoiser::MetalFx, TracedDenoiser::MetalFx, UpscalerReason::BeingMade);
    s = upscaler_status();
    ok &= expect(s.denoiser == TracedDenoiser::MetalFx && s.denoiser_reason == UpscalerReason::None, "then denoises, and no reason is left");
    report.cleared();
    return ok;
}

// Every snapshot read is one that was published: the sizes always belong to the engine beside them.
bool no_reader_sees_two_frames() {
    UpscalerReport report(UpscalerApi::D3D12);
    report.cleared();
    std::atomic<bool> done{false};
    std::atomic<unsigned> torn{0u}, seen{0u};
    std::thread reader([&] {
        while (!done.load()) {
            const UpscalerStatus s = upscaler_status();
            if (s.running() != 0u) {
                seen.fetch_add(1u);
                torn.fetch_add(s.output_height == s.running() * 1000u && s.render_height == s.running() * 500u ? 0u : 1u);
            }
        }
    });
    for (unsigned i = 0; i < 200000u || (seen.load() == 0u && i < 20000000u); ++i) {
        const unsigned engine = 2u + i % 3u;
        report.frame(engine, engine, true, false, true);
        report.scene(true, engine * 500u, engine * 1000u);
    }
    done.store(true);
    reader.join();
    report.cleared();
    return expect(seen.load() > 0u && torn.load() == 0u, "a snapshot is of one frame");
}

}  // namespace

int main() {
    bool ok = the_word_holds_every_field();
    ok &= a_temporal_one_from_start_to_end();
    ok &= a_stand_in();
    ok &= the_spatial_ones();
    ok &= the_denoiser();
    ok &= no_reader_sees_two_frames();
    std::puts(ok ? "upscaler status tests passed" : "upscaler status tests FAILED");
    return ok ? 0 : 1;
}
