// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The gate in front of ray tracing (galaxy/render/rt/rt_active.h), tried with the stand-in back end: rt_active() is false
// until a back end started on a device that can trace with the setting on; a refused start allocates nothing; every piece
// the gate asks for matters; and stopping puts the gate down again.
#include "galaxy/render/rt/rt_active.h"

#include "galaxy/render/rt/rt_backend.h"
#include "render/rt/rt_backend_fake.h"

#include <iostream>

namespace {

using namespace galaxy::render;
using namespace galaxy::render::rt;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

RtCaps full() {
    RtCaps caps;
    caps.ray_queries = caps.acceleration_structures = caps.bindless = caps.shaders = caps.enabled = true;
    return caps;
}

// Nothing has asked for ray tracing: the gate is down, and a back end asked to start makes nothing.
bool the_gate_is_down_by_default() {
    set_rt_caps(RtCaps{});
    set_rt_wanted(false);
    bool ok = expect(kRtCompiledIn, "a desktop build holds the tracer");
    ok &= expect(!rt_active(), "no tracer, no setting, no device: not active");
    Backend backend;
    ok &= expect(!backend.start(nullptr), "a back end does not start with nothing asked");
    ok &= expect(!backend.started() && !rt_active(), "and nothing stays started");
    return ok;
}

// The setting off: a device that can trace still makes nothing (zero overhead).
bool the_setting_off_allocates_nothing() {
    fake::reset_log();
    set_rt_caps(full());
    set_rt_wanted(false);
    Backend backend;
    bool ok = expect(!backend.start(nullptr), "setting off: the start is refused");
    const fake::Log& log = fake::log();
    ok &= expect(log.pages == 0u && log.buffers == 0u && log.images == 0u && log.passes == 0u && log.builds == 0u &&
                     log.scenes == 0u && log.structures == 0u,
                 "setting off: no page, buffer, image, pass, build or structure was made");
    ok &= expect(!rt_active(), "setting off: not active");
    set_rt_caps(RtCaps{});
    return ok;
}

// The setting on, but the device lacks one thing the tracer needs (each of them in turn, and the build's shaders).
bool a_device_that_cannot_trace_allocates_nothing() {
    bool ok = true;
    set_rt_wanted(true);
    bool RtCaps::* const pieces[] = {&RtCaps::ray_queries, &RtCaps::acceleration_structures, &RtCaps::bindless, &RtCaps::shaders,
                                     &RtCaps::enabled};
    for (const auto piece : pieces) {
        fake::reset_log();
        RtCaps caps = full();
        caps.*piece = false;
        set_rt_caps(caps);
        Backend backend;
        ok &= expect(!backend.start(nullptr), "a device missing a piece: the start is refused");
        ok &= expect(!rt_active(), "a device missing a piece: not active");
        ok &= expect(fake::log().pages == 0u && fake::log().buffers == 0u && fake::log().images == 0u,
                     "a device missing a piece: nothing allocated");
    }
    set_rt_wanted(false);
    set_rt_caps(RtCaps{});
    return ok;
}

// Everything asked: the back end starts and the gate is up; the setting turned off puts it down while the back end stays;
// stopping puts it down for good.
bool the_gate_follows_the_start_the_setting_and_the_stop() {
    bool ok = true;
    {
        const fake::ScopedRtOn on;
        Backend backend;
        ok &= expect(!rt_active(), "before the start: not active");
        ok &= expect(backend.start(nullptr) && backend.started(), "device, setting and shaders: the back end starts");
        ok &= expect(rt_active(), "started: active");
        set_rt_wanted(false);
        ok &= expect(!rt_active(), "the setting turned off while started: not active");
        set_rt_wanted(true);
        ok &= expect(rt_active(), "the setting back on: active");
        set_rt_caps(RtCaps{});
        ok &= expect(!rt_active(), "the device's record gone: not active");
        set_rt_caps(full());
        backend.stop();
        ok &= expect(!rt_active() && !backend.started(), "stopped: not active");
        backend.stop();
        ok &= expect(!rt_active(), "a second stop changes nothing");
    }
    ok &= expect(!rt_active() && !rt_wanted(), "the scope put the setting back");
    return ok;
}

// A first start with the setting off: the back end starts for its pipelines alone, and nothing is ever traced by it.
bool made_ahead_it_draws_nothing() {
    bool ok = true;
    {
        const fake::ScopedRtOn on;
        set_rt_wanted(false);
        Backend refused;
        ok &= expect(!refused.start(nullptr), "the setting off: the start is refused");
        set_rt_ahead(true);
        Backend backend;
        ok &= expect(backend.start(nullptr) && backend.started(), "made ahead: the back end starts");
        ok &= expect(!rt_active() && !rt_will_trace(), "made ahead: not active, and no frame will be traced");
        ok &= expect(rt_makes_pipelines(), "made ahead: the raster's visibility forms are made too");
        backend.stop();
        set_rt_ahead(false);
        ok &= expect(!rt_makes_pipelines(), "the screen gone: nothing is made any more");
    }
    return ok;
}

// Turned on in play: the back end is started and the gate stays down while it warms (core/rt_warming.h), so no renderer takes a
// frame for a traced one; then one call puts it up.
bool the_gate_waits_for_the_warming() {
    bool ok = true;
    const fake::ScopedRtOn on;
    set_rt_warming(true);
    ok &= expect(!rt_warming(), "not warming before the back end is started");
    Backend backend;
    ok &= expect(backend.start(nullptr) && backend.started(), "the back end starts");
    ok &= expect(rt_warming() && !rt_active() && rt_will_trace(), "started and warming: not active, and known to come");
    set_rt_warming(false);
    ok &= expect(!rt_warming() && rt_active(), "warmed: active");
    return ok;
}

// Two back ends (a measuring run beside the renderer's): active until the last one stops, and a start that fails counts nothing.
bool two_back_ends_count() {
    bool ok = true;
    const fake::ScopedRtOn on;
    Backend first, second;
    ok &= expect(first.start(nullptr) && second.start(nullptr), "two start");
    first.stop();
    ok &= expect(rt_active(), "one stopped, one left: active");
    second.stop();
    ok &= expect(!rt_active(), "both stopped: not active");
    set_rt_wanted(false);
    Backend refused;
    ok &= expect(!refused.start(nullptr), "a refused start");
    refused.stop();
    set_rt_wanted(true);
    ok &= expect(!rt_active(), "a refused start and its stop leave the count at zero");
    Backend third;
    ok &= expect(third.start(nullptr) && rt_active(), "and the next start is counted once");
    return ok;
}

}  // namespace

int main() {
    bool ok = the_gate_is_down_by_default();
    ok &= the_setting_off_allocates_nothing();
    ok &= a_device_that_cannot_trace_allocates_nothing();
    ok &= the_gate_follows_the_start_the_setting_and_the_stop();
    ok &= made_ahead_it_draws_nothing();
    ok &= the_gate_waits_for_the_warming();
    ok &= two_back_ends_count();
    if (ok) {
        std::cout << "rt active tests passed\n";
    }
    return ok ? 0 : 1;
}
