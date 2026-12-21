// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The tracer's gate on the builds that hold no tracer (Direct3D 11 and Android, spec row 14): rt_active.h is compiled with
// the build's own macro (NEBULA_GPU_D3D11 or __ANDROID__, set by the test's target), so the answer is a constant false at
// compile time, whatever the device's record or the setting say, and no tracer source is needed to link.
#include "galaxy/render/rt/rt_active.h"

#include <iostream>

namespace {

using namespace galaxy::render;
using namespace galaxy::render::rt;

static_assert(!kRtCompiledIn, "this build holds no tracer");
static_assert(!rt_active(), "rt_active() is a constant false here");
static_assert(!rt_wanted(), "and so is the setting");
static_assert(!rt_start_allowed("test"), "and no back end may start");

}  // namespace

int main() {
    RtCaps caps;
    caps.ray_queries = caps.acceleration_structures = caps.bindless = caps.shaders = caps.enabled = true;
    set_rt_caps(caps);   // (rt_caps.cpp: the record is still kept)
    set_rt_wanted(true);  // a no-op here
    note_backend_started();
    const bool ok = !rt_active() && !rt_wanted() && !rt_start_allowed("test");
    if (!ok) {
        std::cerr << "FAILED: a build without a tracer must never be active\n";
        return 1;
    }
    std::cout << "rt compiled-out tests passed\n";
    return 0;
}
