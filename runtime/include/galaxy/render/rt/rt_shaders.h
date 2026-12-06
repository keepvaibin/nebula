// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The tracer's compiled shaders (runtime/shaders/rt, compiled by the shader lane's rule at build): DXIL in a Direct3D 12
// build, SPIR-V in a Vulkan build made with a dxc that writes it, MSL in a Metal build. The player's machine compiles
// nothing. A build without the bytes holds none: rt_shader() is empty, rt_shaders_present() false, and no back end starts.

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <vector>

namespace galaxy::render {

// In the order of the shader table (the table's row for a shader is its number here; the header the build includes
// holds one entry per shader, and rt_shaders.cpp refuses a table of another length). The SHaRC passes (spec 2.1 pass 6):
// SharcClear zeroes the hash and data on a stage change, SharcUpdate adds the sparse rays' radiance to the cells, SharcResolve
// folds the sums into averages. Instances writes the scene's instances from the frame's rows on the GPU, PrimaryVis the
// visibility buffer (a camera ray a pixel), Apply the factor the renderer multiplies the scene's colour by, Accumulate the
// reference picture's running mean of the sun pass (--diagnostics rt-reference), Clear the colour of water and glass
// the apply puts in place of the scene's (rt_clear.hlsl).
enum class RtShader : unsigned {
    Probe, Skin, LightsTime, LightsSpace, Surface, Sun, Lights, NoiseFill, SunTiles, SunTime,
    SunBlur, Reactive,
    Reference, ReferenceOut, Indirect, IndirectUp, Reflect, ReflectTime,
    ReflectSpace, ReflectOut, Volume, Scatter, RrGuides, Transmit, TransmitReference, Omm, NearRays, NearTime,
    SharcClear, SharcUpdate, SharcResolve, Instances, PrimaryVis, Apply, Accumulate, Clear, Count
};

// The reference path tracer's passes (core/rt_walk.cpp: dispatched only under --diagnostics rt-paths): a developer's
// ground truth, not play. The back ends make their pipelines at their first
// dispatch, not at the start, so the player's start never waits on the driver's compile of the largest modules.
[[nodiscard]] constexpr bool rt_shader_made_on_first_use(RtShader shader) noexcept {
    return shader == RtShader::Reference || shader == RtShader::ReferenceOut || shader == RtShader::TransmitReference;
}

// Each of `passes` made by `make(pass)` (true: made), the passes shared out over worker threads, up to the machine's
// processors less two, the calling thread one of them; true when every one was made. A driver compiles a pipeline on
// the thread that asks for it: made one after another on a cold driver cache (a new build, a new driver) the tracer's
// 32 pipelines held the game thread 45 to 90 s (Vulkan 45.6 s and 87.5 s, Direct3D 12 59.2 s; 1.2 s from the cache).
// Both APIs make pipelines from many threads at once; each `make` writes its own pass's slot alone.
template <typename Make>
[[nodiscard]] bool rt_make_each(const std::vector<unsigned>& passes, Make&& make) {
    std::atomic<std::size_t> next{0u};
    std::atomic<bool> all{true};
    const auto work = [&] {
        for (std::size_t at = next.fetch_add(1u); at < passes.size(); at = next.fetch_add(1u)) {
            if (!make(passes[at])) {
                all.store(false);
            }
        }
    };
    const unsigned processors = std::thread::hardware_concurrency();
    const std::size_t workers = std::min<std::size_t>(passes.size(), processors > 2u ? processors - 2u : 1u);
    std::vector<std::thread> helpers;
    helpers.reserve(workers);
    for (std::size_t helper = 1u; helper < workers; ++helper) {
        helpers.emplace_back(work);
    }
    work();
    for (std::thread& helper : helpers) {
        helper.join();
    }
    return all.load();
}

struct RtShaderBytes {
    const void* data = nullptr;
    std::size_t size = 0u;
};

// Empty when this build holds no shaders for its back end.
[[nodiscard]] RtShaderBytes rt_shader(RtShader shader) noexcept;
[[nodiscard]] bool rt_shaders_present() noexcept;

}  // namespace galaxy::render
