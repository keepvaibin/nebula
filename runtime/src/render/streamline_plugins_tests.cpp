// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Which Streamline plugins a start loads (streamline_plugins.h): DLSS Frame Generation (sl.dlss_g.dll, nvngx_dlssg.dll)
// and its swap chain proxy only when the game starts with it chosen; Reflex, PCL, DLSS and Ray Reconstruction kept.
#include "streamline_plugins.h"

#include <cstdio>

namespace {

using namespace galaxy::render::streamline_plugins;

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

constexpr Installed kAll{true, true, true, true, true};
constexpr Api kApis[] = {Api::D3D12, Api::Vulkan};
constexpr unsigned kOff[] = {0u, 2u};  // off, and FSR 3's own generation (no Streamline plugin)

void frame_generation_off_loads_no_dlss_g() {
    for (const Api api : kApis) {
        for (const unsigned off : kOff) {
            const Load load = plugins_to_load(api, off, kAll);
            check(!load.dlss_g, "frame generation off (or FSR 3's): sl.dlss_g.dll and nvngx_dlssg.dll are not loaded");
            check(interposes_swap_chain(load), "frame generation off: the proxies still stand in (presentCommon each frame)");
            check(load.dlss && load.dlss_rr, "frame generation off: DLSS and Ray Reconstruction still load");
        }
    }
    const Load d3d12 = plugins_to_load(Api::D3D12, 0u, kAll);
    check(d3d12.reflex && d3d12.pcl, "Direct3D 12, frame generation off: Reflex low latency and PCL markers still load");
    const Load vulkan = plugins_to_load(Api::Vulkan, 0u, kAll);
    check(vulkan.reflex && vulkan.pcl, "Vulkan, frame generation off: Reflex low latency and PCL markers still load (A2.1)");
    check(interposes_swap_chain(vulkan), "Vulkan, Reflex alone: Streamline's present still runs each frame");
    check(!wants_dlss_g(0u) && wants_dlss_g(kFrameGenerationDlss) && !wants_dlss_g(2u), "only setting 1 is DLSS Frame Generation");
}

void frame_generation_on_loads_it_with_its_requirements() {
    for (const Api api : kApis) {
        const Load load = plugins_to_load(api, kFrameGenerationDlss, kAll);
        check(load.dlss_g && load.reflex && load.pcl && load.dlss && load.dlss_rr, "frame generation on: every plugin loads");
        check(interposes_swap_chain(load), "frame generation on: its proxy stands in for the swap chain");
        Installed no_reflex = kAll;
        no_reflex.reflex = false;
        check(!plugins_to_load(api, kFrameGenerationDlss, no_reflex).dlss_g, "no Reflex installed: no Frame Generation");
        Installed no_pcl = kAll;
        no_pcl.pcl = false;
        check(!plugins_to_load(api, kFrameGenerationDlss, no_pcl).dlss_g, "no PCL installed: no Frame Generation");
        Installed no_dlssg = kAll;
        no_dlssg.dlss_g = false;
        const Load without = plugins_to_load(api, kFrameGenerationDlss, no_dlssg);
        // Its proxy still stands in for DLSS's own: Streamline needs every present through it (A-003).
        check(!without.dlss_g && without.dlss && interposes_swap_chain(without),
              "Frame Generation not installed: not loaded, the proxy still stands in for DLSS");
    }
    Installed bare{};
    const Load load = plugins_to_load(Api::D3D12, 0u, bare);
    check(load.dlss && !load.dlss_rr && !load.reflex && !load.pcl && !load.dlss_g, "nothing installed but DLSS: DLSS alone");
}

}  // namespace

int main() {
    frame_generation_off_loads_no_dlss_g();
    frame_generation_on_loads_it_with_its_requirements();
    if (failures != 0) {
        std::printf("streamline plugins: %d failed\n", failures);
        return 1;
    }
    std::printf("streamline plugins: all passed\n");
    return 0;
}
