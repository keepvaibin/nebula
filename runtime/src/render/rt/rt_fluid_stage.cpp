// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "galaxy/render/rt/rt_fluid_stage.h"

#include "galaxy/render/water/water_gpu_pass.h"

#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace galaxy::render::rt {

namespace {

struct FluidStage {
    std::mutex lock;
    RtPakRead read;
    std::string name;
    std::uint64_t changes = 0u;
    // The preload: the worker reads the pak of change `changes` and leaves its water as `ready` for `ready_change`.
    std::thread worker;
    std::condition_variable wake;     // the worker's: a change to read, or the end
    std::condition_variable settled;  // rt_fluid_preload_settle's: the worker has caught up
    bool stopping = false;
    std::uint64_t ready_change = 0u;  // the change whose water `ready` is (0: none read yet)
    RtFluidStage ready;
    std::uint64_t preloads = 0u;

    ~FluidStage() {
        {
            const std::lock_guard<std::mutex> hold(lock);
            stopping = true;
        }
        wake.notify_all();
        if (worker.joinable()) {
            worker.join();  // a read under way finishes; none is begun after
        }
    }

    // The worker: each change not yet read is read with the lock let go (the game's thread notes on, the render thread
    // asks on); a read that a later change overtook is dropped, never handed out.
    void run() {
        std::unique_lock<std::mutex> held(lock);
        for (;;) {
            wake.wait(held, [&] { return stopping || ready_change != changes; });
            if (stopping) {
                return;
            }
            const std::uint64_t change = changes;
            const std::string stage = name;
            held.unlock();
            RtFluidStage made;
            if (const std::vector<std::byte> bytes = rt_fluid_pak(stage); !bytes.empty()) {
                auto water = std::make_shared<water::WaterGpuStage>();
                made.error = water->load(bytes);
                if (made.error == water::PakError::None) {
                    made.water = std::move(water);
                }
            }
            held.lock();
            ++preloads;
            if (change == changes) {
                ready_change = change;
                ready = std::move(made);
                settled.notify_all();
            }
        }
    }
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
    if (!s.worker.joinable()) {
        try {
            s.worker = std::thread([&s] { s.run(); });
        } catch (...) {
            return;  // no thread: rt_fluid_ready stays false and the stage keeps no water, never a throw here
        }
    }
    s.wake.notify_all();
}
#endif

std::uint64_t rt_fluid_stage(std::string& name) {
    FluidStage& s = fluid_stage();
    const std::lock_guard<std::mutex> hold(s.lock);
    name = s.name;
    return s.changes;
}

bool rt_pak_read(std::string_view path, std::vector<std::byte>& out) {
    RtPakRead read;
    {
        FluidStage& s = fluid_stage();
        const std::lock_guard<std::mutex> hold(s.lock);
        read = s.read;
    }
    return read && read(path, out);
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

bool rt_fluid_ready(std::uint64_t change, RtFluidStage& out) {
    FluidStage& s = fluid_stage();
    const std::lock_guard<std::mutex> hold(s.lock);
    if (change == 0u && s.changes == 0u) {
        out = {};
        return true;  // never a stage told: no water, nothing to read
    }
    if (s.ready_change != change || change != s.changes) {
        return false;
    }
    // Shared, and kept while its stage stands: a tracer made again in mid-stage (the device lost and made anew, the
    // renderer changed) asks for the same change. Handed over once, its water was gone until the next stage: every fall
    // the flat fallback's, its streaks and its white water lost.
    out = s.ready;
    return true;
}

void rt_fluid_preload_settle() {
    FluidStage& s = fluid_stage();
    std::unique_lock<std::mutex> held(s.lock);
    if (!s.worker.joinable()) {
        return;
    }
    s.settled.wait(held, [&] { return s.ready_change == s.changes; });
}

std::uint64_t rt_fluid_preloads() {
    FluidStage& s = fluid_stage();
    const std::lock_guard<std::mutex> hold(s.lock);
    return s.preloads;
}

}  // namespace galaxy::render::rt
