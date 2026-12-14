// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_fluid_stage.h"

#include "galaxy/render/water/water_gpu_pass.h"

#include <mutex>
#include <utility>

namespace galaxy::render::rt {

namespace {

struct FluidStage {
    std::mutex lock;
    RtPakRead read;
    std::string name;
    std::uint64_t changes = 0u;
};

FluidStage& fluid_stage() {
    static FluidStage s;
    return s;
}

}  // namespace

#if !defined(NEBULA_GPU_D3D11) && !defined(__ANDROID__)
void set_rt_pak_reader(RtPakRead read) {
    FluidStage& s = fluid_stage();
    const std::lock_guard<std::mutex> hold(s.lock);
    s.read = std::move(read);
}

void note_rt_fluid_stage(const char* name) noexcept {
    FluidStage& s = fluid_stage();
    const std::string_view now = name != nullptr ? std::string_view(name) : std::string_view();
    const std::lock_guard<std::mutex> hold(s.lock);
    if (now == s.name) {
        return;
    }
    try {
        s.name.assign(now);
    } catch (...) {
        s.name.clear();  // out of memory: no stage (no water), never a thrown note on the game's thread
    }
    ++s.changes;
}
#endif

std::uint64_t rt_fluid_stage(std::string& name) {
    FluidStage& s = fluid_stage();
    const std::lock_guard<std::mutex> hold(s.lock);
    name = s.name;
    return s.changes;
}

std::vector<std::byte> rt_fluid_pak(std::string_view stage) {
    std::vector<std::byte> out;
    if (stage.empty()) {
        return out;
    }
    RtPakRead read;
    {
        FluidStage& s = fluid_stage();
        const std::lock_guard<std::mutex> hold(s.lock);
        read = s.read;
    }
    // The tracer's builds are the desktop's: the desktop tier's pak (cook/fluid_embed.rs stage_pak_path).
    if (!read || !read(water::stage_pak_path(stage, false), out)) {
        out.clear();
    }
    return out;
}

}  // namespace galaxy::render::rt
