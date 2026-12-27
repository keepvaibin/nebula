// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// What the host tells the tracer's water (rt_water_scene.h) of the stage: how to read a pak entry (the host owns the
// store: native/host/host_main.cpp sets the reader with the other tables, before the renderer starts) and the stage the
// game plays (svc_game_stage, beside note_rt_stage). The stage's fluid pak (water_gpu_pass.h stage_pak_path:
// NebulaData/Fluid/<stage>/Fluid.nfld, cook/fluid_embed.rs) is read on a worker thread when the stage changes, and the
// render thread takes it once read. Builds with no tracer (Direct3D 11, Android) keep neither.

#include "galaxy/render/gpu_api.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "galaxy/render/water/water_gpu_pass.h"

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

// Reads an entry of the game's pak through that reader, on the caller's thread; false: none, or no reader. The
// surfaces' finished pictures are read so (core/rt_pictures.h).
[[nodiscard]] bool rt_pak_read(std::string_view path, std::vector<std::byte>& out);

// The render thread's view: the number of stage changes so far (a new one: load the stage's water) and the stage's name.
[[nodiscard]] std::uint64_t rt_fluid_stage(std::string& name);
// The stage's fluid pak, its bytes (empty: the stage has no water, no stage, or no reader). Reads now, on the caller's
// thread: the preload worker's own read (below), and tests.
[[nodiscard]] std::vector<std::byte> rt_fluid_pak(std::string_view stage);

// A stage's water, ready for the GPU: its pak read, checked and its waves made (WaterGpuStage::load), all on the worker.
struct RtFluidStage {
    std::shared_ptr<const water::WaterGpuStage> water;  // null: the stage has none, or its pak was refused
    water::PakError error = water::PakError::None;      // why it was
};
// The preload (W4): each stage change told (note_rt_fluid_stage) wakes one worker thread of the tracer's, which reads the
// new stage's pak through the host's reader and makes it ready while the render thread draws on; the render thread never reads
// a pak nor makes a spectrum. rt_fluid_ready never waits: true, with the stage's water in `out` (a tracer made again in
// mid-stage asks again and shares it), once the worker has the stage of change number `change` (rt_fluid_stage's count); false
// while it is still under way, or when a later change has superseded it (the render thread then asks for the later one).
[[nodiscard]] bool rt_fluid_ready(std::uint64_t change, RtFluidStage& out);
// Waits until the worker has read the latest change (tests: a frame then finds the pak ready).
void rt_fluid_preload_settle();
// Paks the worker has read so far (tests).
[[nodiscard]] std::uint64_t rt_fluid_preloads();

}  // namespace galaxy::render::rt
