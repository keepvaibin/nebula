// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The tracer's compiled shaders (runtime/shaders/rt, compiled by the shader lane's rule at build): DXIL in a Direct3D 12
// build, SPIR-V in a Vulkan build made with a dxc that writes it, MSL in a Metal build. The player's machine compiles
// nothing. A build without the bytes holds none: rt_shader() is empty, rt_shaders_present() false, and no back end starts.

#include <cstddef>

namespace galaxy::render {

// In the order of the shader table (the table's row for a shader is its number here; the header the build includes
// holds one entry per shader, and rt_shaders.cpp refuses a table of another length). The SHaRC passes (spec 2.1 pass 6):
// SharcClear zeroes the hash and data on a stage change, SharcUpdate adds the sparse rays' radiance to the cells, SharcResolve
// folds the sums into averages. Instances writes the scene's instances from the frame's rows on the GPU, PrimaryVis the
// visibility buffer (a camera ray a pixel), Apply the factor the renderer multiplies the scene's colour by, Accumulate the
// reference picture's running mean of the sun pass (--diagnostics rt-reference), Clear the colour of water and glass
// the apply puts in place of the scene's (rt_clear.hlsl).
enum class RtShader : unsigned {
    Probe, View, Skin, Light, LightSpace, LightsTime, LightsSpace, Surface, Sun, Lights, NoiseFill, SunTiles, SunTime,
    SunBlur, Reactive,
    Reference, ReferenceOut, Signal, Indirect, IndirectUp, Reflect, ReflectTime,
    ReflectSpace, ReflectOut, Volume, Scatter, RrGuides, Transmit, TransmitReference, Omm, NearRays, NearTime,
    SharcClear, SharcUpdate, SharcResolve, Instances, PrimaryVis, Apply, Accumulate, Clear, Count
};

// The reference path tracer's passes (rt_bounce.cpp: dispatched only where rt_fb_reference(), the Reference preset or
// the reference picture): a developer's ground truth, not play. The back ends make their pipelines at their first
// dispatch, not at the start, so the player's start never waits on the driver's compile of the largest modules.
[[nodiscard]] constexpr bool rt_shader_made_on_first_use(RtShader shader) noexcept {
    return shader == RtShader::Reference || shader == RtShader::ReferenceOut || shader == RtShader::TransmitReference;
}

struct RtShaderBytes {
    const void* data = nullptr;
    std::size_t size = 0u;
};

// Empty when this build holds no shaders for its back end.
[[nodiscard]] RtShaderBytes rt_shader(RtShader shader) noexcept;
[[nodiscard]] bool rt_shaders_present() noexcept;

}  // namespace galaxy::render
