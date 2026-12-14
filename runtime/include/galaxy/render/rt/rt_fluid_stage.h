// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What the host tells the tracer's water (rt_water_scene.h) of the stage: how to read a pak entry (the host owns the
// store: native/host/host_main.cpp sets the reader with the other tables, before the renderer starts) and the stage the
// game plays (svc_game_stage, beside note_rt_stage). The render thread asks for the stage's fluid pak
// (water_gpu_pass.h stage_pak_path: NebulaData/Fluid/<stage>/Fluid.nfld, cook/fluid_embed.rs) when the stage changes. Builds
// with no tracer (Direct3D 11, Android) keep neither.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::render::rt {

// Reads the pak entry at `path` into `out` (its whole length); false when the pak holds none (or the read failed).
using RtPakRead = std::function<bool(std::string_view path, std::vector<std::byte>& out)>;

#if defined(NEBULA_GPU_D3D11) || defined(__ANDROID__)
inline void set_rt_pak_reader(RtPakRead) {}
inline void note_rt_fluid_stage(const char*) noexcept {}
#else
// Before the renderer starts (an empty reader: no stage has water).
void set_rt_pak_reader(RtPakRead read);
// The stage the game plays now, by its name (null or empty: none). Any thread.
void note_rt_fluid_stage(const char* name) noexcept;
#endif

// The render thread's view: the number of stage changes so far (a new one: load the stage's water) and the stage's name.
[[nodiscard]] std::uint64_t rt_fluid_stage(std::string& name);
// The stage's fluid pak, its bytes (empty: the stage has no water, no stage, or no reader).
[[nodiscard]] std::vector<std::byte> rt_fluid_pak(std::string_view stage);

}  // namespace galaxy::render::rt
