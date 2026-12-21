// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// AMD's and Intel's low latency through the one pacer (render/vendor_latency.h), on a stand-in vendor: nothing happens
// while none is bound; bound, Streamline's sleep and markers reach it in the frame's order; Off marks without sleeping;
// an incomplete table binds nothing; the words name the vendor.
#include "galaxy/render/render_config.h"
#include "galaxy/render/vendor_latency.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

using galaxy::math::LatencyMode;
using galaxy::math::LatencyStage;
using galaxy::math::LatencyVendor;
namespace vl = galaxy::render::vendor_latency;

int s_failures = 0;
void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++s_failures;
    }
}

struct Stand {
    std::vector<std::string> calls;
};

bool stand_mode(void* self, LatencyMode mode) {
    static_cast<Stand*>(self)->calls.push_back(mode == LatencyMode::Off ? "mode off" : mode == LatencyMode::On ? "mode on" : "mode boost");
    return true;
}
void stand_sleep(void* self, std::uint64_t frame) { static_cast<Stand*>(self)->calls.push_back("sleep " + std::to_string(frame)); }
void stand_mark(void* self, std::uint64_t frame, LatencyStage stage) {
    static_cast<Stand*>(self)->calls.push_back("mark " + std::to_string(frame) + ":" + std::to_string(static_cast<unsigned>(stage)));
}

void choose(galaxy::render::ReflexMode mode) {
    galaxy::render::RenderConfig config = galaxy::render::get_render_config_chosen();
    config.chosen.reflex = mode;
    galaxy::render::set_render_config(config);
}

}  // namespace

int main() {
    // Nothing bound: Streamline's calls go on as before.
    check(!vl::bound() && !vl::sleep(false) && !vl::marker(1u) && !vl::stage(LatencyStage::PresentEnd), "unbound: nothing taken");
    check(std::strstr(vl::status_text(false), "needs") != nullptr, "unbound: the words say what it needs");

    Stand stand;
    // A table without its sleep binds nothing (planted).
    vl::bind(LatencyVendor::AntiLag2, galaxy::math::LatencyBackend{&stand, &stand_mode, nullptr, &stand_mark});
    check(!vl::bound(), "an incomplete table binds nothing");
    vl::bind(LatencyVendor::AntiLag2, galaxy::math::LatencyBackend{&stand, &stand_mode, &stand_sleep, &stand_mark});
    check(vl::vendor() == LatencyVendor::AntiLag2 && std::strstr(vl::status_text(false), "AMD Anti-Lag 2") != nullptr,
          "bound: AMD Anti-Lag 2, by name");
    check(std::strstr(vl::status_text(true), "NVIDIA Reflex") != nullptr, "Reflex's own words where it runs");

    // A frame with low latency on: the mode, the sleep, the start; the stages; present end closes it.
    choose(galaxy::render::ReflexMode::On);
    check(vl::sleep(false), "the sleep is taken");
    check(vl::marker(0u), "the start is the sleep's own");
    for (unsigned m = 1u; m <= 5u; ++m) check(vl::marker(m), "a later marker is taken");
    const std::vector<std::string> on = {"mode on", "sleep 0", "mark 0:0", "mark 0:1", "mark 0:2", "mark 0:3", "mark 0:4", "mark 0:5"};
    check(stand.calls == on, "On: mode, sleep, then every marker once, in order");
    if (stand.calls != on) {
        for (const std::string& c : stand.calls) std::fprintf(stderr, "  %s\n", c.c_str());
    }
    // A marker outside a frame marks nothing.
    stand.calls.clear();
    (void)vl::marker(2u);
    check(stand.calls.empty(), "no mark outside a frame");
    // Off: the mode, no sleep, the markers all the same.
    choose(galaxy::render::ReflexMode::Off);
    check(vl::sleep(false), "Off: the frame is still begun");
    vl::input_sampled();
    vl::input_sampled();
    (void)vl::marker(5u);
    const std::vector<std::string> off = {"mode off", "mark 1:0", "mark 1:6", "mark 1:5"};
    check(stand.calls == off, "Off: no sleep, the input read marked once");
    if (stand.calls != off) {
        for (const std::string& c : stand.calls) std::fprintf(stderr, "  %s\n", c.c_str());
    }
    // Generating raises Off to On.
    stand.calls.clear();
    check(vl::sleep(true), "generating: begun");
    check(!stand.calls.empty() && stand.calls.front() == "mode on" && stand.calls.size() > 1u && stand.calls[1] == "sleep 2",
          "generating: Off runs as On");
    vl::unbind();
    check(!vl::bound() && !vl::sleep(false), "unbound again");

    if (s_failures != 0) {
        std::fprintf(stderr, "vendor latency tests FAILED (%d)\n", s_failures);
        return 1;
    }
    std::puts("vendor latency tests passed");
    return 0;
}
