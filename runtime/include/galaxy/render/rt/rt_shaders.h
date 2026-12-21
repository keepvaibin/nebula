// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The tracer's compiled shaders (runtime/shaders/rt, compiled by the shader lane's rule at build): DXIL in a Direct3D 12
// build, SPIR-V in a Vulkan build made with a dxc that writes it, MSL in a Metal build. The player's machine compiles
// nothing. A build without the bytes holds none: rt_shader() is empty, rt_shaders_present() false, and no back end starts.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string_view>
#include <thread>
#include <vector>

#include "galaxy/launch_args.h"

namespace galaxy::render {

// In the order of the shader table (the table's row for a shader is its number here; the header the build includes
// holds one entry per shader, and rt_shaders.cpp refuses a table of another length). The SHaRC passes (spec 2.1 pass 6):
// SharcClear zeroes the hash and data on a stage change, SharcUpdate adds the sparse rays' radiance to the cells, SharcResolve
// folds the sums into averages. Instances writes the scene's instances from the frame's rows on the GPU, PrimaryVis the
// visibility buffer (a camera ray a pixel), Apply the factor the renderer multiplies the scene's colour by, Accumulate the
// reference picture's running mean of the sun pass (--diagnostics rt-reference), Clear the colour of water and glass
// the apply puts in place of the scene's (rt_clear.hlsl), ClearTime that colour over time (rt_clear_time.hlsl).
// LightBoundary turns the scene's picture into light for an outside denoiser and back (rt_light_boundary.hlsl).
// Pose places the frame's skinned meshes from the cook's joints and weights and the joint palette (rt_pose.hlsl,
// render/rt/rt_pose_pass.h). SpecSpace smooths the lamps' highlights over space (rt_spec_space.hlsl). Signals measures or shows one signal alone (rt_signals.hlsl, --diagnostics rt-signal*).
// SurfaceClear and ApplyLens are Surface and Apply built with the parts few frames want, the waves and the black holes' bent rays
// (core/rt_walk.h rt_node_shader says which a frame takes): in the one build they cost every pixel of every other frame.
// SunSoft averages the sun's visibility on the clear layer over its penumbra (rt_sun_soft.hlsl).
enum class RtShader : unsigned {
    Probe, Skin, LightsTime, LightsSpace, Surface, Sun, Lights, NoiseFill, SunTiles, SunTime,
    SunBlur, Reactive,
    Reference, ReferenceOut, Indirect, IndirectUp, Reflect, ReflectTime,
    ReflectSpace, ReflectOut, Volume, Scatter, RrGuides, Transmit, TransmitReference, TransmitUnder, TransmitGlass, Omm, NearRays, NearTime,
    SharcClear, SharcUpdate, SharcResolve, Instances, PrimaryVis, Apply, Accumulate, Clear, VolumeReference, ClearTime, Pose, LightsVariance, LightBoundary, Signals,
    SpecSpace, SurfaceClear, ApplyLens, SunSoft, Count
};

// Each shader's name in runtime/shaders/rt/shaders.tsv (its table rows), in RtShader's order.
inline constexpr const char* kRtShaderNames[] = {
    "probe", "skin", "lights_time", "lights_space", "surface", "sun", "lights", "noise_fill", "sun_tiles", "sun_time",
    "sun_blur", "reactive",
    "reference", "reference_out", "indirect", "indirect_up", "reflect", "reflect_time",
    "reflect_space", "reflect_out", "volume", "scatter", "rr_guides", "transmit", "transmit_ref", "transmit_under", "transmit_glass", "omm", "near",
    "near_time",
    "sharc_clear", "sharc_update", "sharc_resolve", "instances", "primary_vis", "apply", "accumulate", "clear", "volume_ref",
    "clear_time", "pose", "lights_variance", "light_boundary", "signals",
    "spec_space", "surface_clear", "apply_lens", "sun_soft"};
static_assert(sizeof(kRtShaderNames) / sizeof(kRtShaderNames[0]) == static_cast<std::size_t>(RtShader::Count),
              "a name for each RtShader, in its order");

// A pass whose pipeline took over kRtSlowPassMs to make, named: a compile, where a load from a cache takes milliseconds. A
// cold start waits for its slowest pass, and a test's start waits for that (RTQA-046: a cold driver cache, 57.5 s).
inline constexpr double kRtSlowPassMs = 5000.0;
inline void rt_note_slow_pass(unsigned index, std::chrono::steady_clock::time_point began) noexcept {
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    if (ms > kRtSlowPassMs) {
        const char* const name = index < static_cast<unsigned>(RtShader::Count) ? kRtShaderNames[index] : "?";
        std::fprintf(stderr, "[rt] pass %u (%s): its pipeline took %.1f s to make (compiled, not loaded from a cache)\n",
                     index, name, ms / 1000.0);
    }
}

// The most DXIL a pass made at the start may hold (rt_caps_tests). A driver's cold compile grows faster than its size:
// transmit at 1.05 MB (both its under-water and its other paths in one build) took 61 s on Direct3D 12 and 80 s on Vulkan,
// at 0.73 MB 28.5 s and 35.6 s, while the passes under a third of a megabyte compile in under 5 s (RTQA-051).
inline constexpr std::size_t kRtStartPassBytesMost = 512u * 1024u;

// The reference path tracer's passes (core/rt_walk.cpp: dispatched only under --diagnostics rt-paths): a developer's
// ground truth, not play. The back ends make their pipelines at their first
// dispatch, not at the start, so the player's start never waits on the driver's compile of the largest modules.
[[nodiscard]] constexpr bool rt_shader_made_on_first_use(RtShader shader) noexcept {
    // Accumulate: the reference picture's running mean (--diagnostics rt-reference) alone, never play (C10). Signals: a
    // developer's measure of the filters (--diagnostics rt-signals, rt-signal-*) alone.
    return shader == RtShader::Reference || shader == RtShader::ReferenceOut || shader == RtShader::TransmitReference ||
           shader == RtShader::VolumeReference || shader == RtShader::Accumulate || shader == RtShader::Signals;
}

// Whether a pass is made with the start's: every one but the reference's, and those too when a diagnostic draws them
// (rt-reference, rt-paths: `reference_drawn`). Made at their first dispatch they held the frame for their compile, past
// any start's hold: gold-ref3's frame 163 14.4 s and gold-ref-q1's 20.6 s for the reference pass, then 13.5 s for its
// transmit_ref, each read as NEB-N05. With the start's, a hidden start's hold covers them as it does the rest. The signals'
// measure is made with them too where this run asks for it: in play a pass the pipeline cache does not hold is left out
// (rt_backend_d3d12.cpp make_pipeline), so at its first dispatch it was refused in every frame and the run measured nothing.
[[nodiscard]] inline bool rt_shader_made_at_start(RtShader shader, bool reference_drawn) noexcept {
    return reference_drawn || !rt_shader_made_on_first_use(shader) ||
           (shader == RtShader::Signals && ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseSignals | ::galaxy::kRtDiagnoseSignal));
}

// Every pass's pipeline made by a start's thread (RtMaking) so far, this process: a hold's evidence that its wait moves
// (rt_stage.h rt_pipelines_made, for a watchdog; RtHoldWatch).
inline std::atomic<std::uint32_t> g_rt_pipelines_made{0u};
// The tracer's images whose size follows the scene's (all but the blue noise and the froxels: rt_walk.cpp ensure_images),
// in the bytes the device placed them in, and the scene's pixels they were made for: resolution_fit.h
// tracer_resident_bytes scales them to an asked size, so a larger internal resolution counts the tracer's memory too
// (RB-32). Both 0 while the tracer holds no images.
inline std::atomic<std::uint64_t> g_rt_scaled_bytes{0u};
inline std::atomic<std::uint64_t> g_rt_scaled_pixels{0u};
// Every pass a start's thread (RtMaking) has been asked for and not yet finished (made or refused), this process: what a
// scene's load still waits for (RenderCore::pipeline_progress, NEBULA_OPTION_SCENE_PIPELINES), so play begins with no
// pass in flight. On Direct3D 12 a pass's creation holds the frame's Present (core/present_gate.h): transmit's 16 s
// compile on a cold driver cache held rt-arrival's at frame 9 in play's first seconds, read as NEB-N05 (TO-PEER 33).
inline std::atomic<std::uint32_t> g_rt_pipelines_making{0u};
// Passes a start in play left for the next time out of play (Direct3D 12: not in the pipeline cache, and nothing is compiled
// in play: rt_backend_d3d12.cpp): a scene's load waits for them as for those being made, and makes them.
inline std::atomic<std::uint32_t> g_rt_pipelines_later{0u};

// A start's hold for its passes (RenderCore::rt_hold_for_start) ends when no pass has been made for kRtStartStillMost:
// a compile that froze, never a slow one (the slowest seen, a cold reference pass, 20.6 s). The game then goes on and
// the tracer starts once its passes are made.
inline constexpr std::chrono::milliseconds kRtStartStillMost{60000};
struct RtHoldWatch {
    std::uint32_t seen = 0u;
    std::chrono::steady_clock::time_point since{};
    // True once `made` has stayed as it was for longer than `still_most`; any change starts the count again.
    [[nodiscard]] bool still_too_long(std::uint32_t made, std::chrono::steady_clock::time_point now,
                                      std::chrono::milliseconds still_most = kRtStartStillMost) noexcept {
        if (made != seen) {
            seen = made;
            since = now;
            return false;
        }
        return now - since > still_most;
    }
};

// The clear layer's passes (WATER, GLASS AND CRYSTALS: the light through water and falls, through glass, crystals and
// bubbles, its under-water part, the layer's colour and its filter over time). Transmit is three builds of one file
// (rt_transmit.hlsl RT_TRANSMIT_PIXELS), as one it compiled 19.7 s cold on Direct3D 12 at 382 kB of DXIL. A start runs
// the tracer once the others are made, the clear layer the raster's until its passes are too (RtMaking::core_made,
// RTQA-051).
[[nodiscard]] constexpr bool rt_shader_clear_layer(RtShader shader) noexcept {
    return shader == RtShader::Transmit || shader == RtShader::TransmitUnder || shader == RtShader::TransmitGlass || shader == RtShader::Clear ||
           shader == RtShader::ClearTime;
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

// A start's pipelines made on a thread of their own (rt_make_each there) while the frames go on: a player's start,
// where a cold driver cache held the game 19 to 21 s at the tracer's first frame; the raster draws until they are all
// made. `result`: 1 every one made (or none asked), -1 one refused, 0 still making. `core_made`: every pass asked but
// the clear layer's (rt_shader_clear_layer) made, those begun first, so the tracer runs while they are still being made.
// `wait`: until the thread is done, before anything it writes goes or where a start waits for it (a test's).
// `let_go`: ray tracing turned off while passes are being made. A compile cannot be cut short, so those begun go on and the
// rest are left out, neither made nor refused; nobody waits (waiting held the render thread 28 s for transmit, TO-PEER 55).
// What the passes are written into lives until `busy` is false. `take_up`, then `resume` each frame: on again, and the ones
// left out are begun once the thread is done.
class RtMaking {
public:
    RtMaking() = default;
    RtMaking(const RtMaking&) = delete;
    RtMaking& operator=(const RtMaking&) = delete;
    ~RtMaking() { wait(); }
    template <typename Make>
    void begin(std::vector<unsigned> passes, Make make) {
        join();
        make_ = std::move(make);
        refused_ = false;
        run(std::move(passes));
    }
    void let_go() noexcept { let_go_.store(true, std::memory_order_release); }
    void take_up() noexcept { let_go_.store(false, std::memory_order_release); }
    [[nodiscard]] bool busy() const noexcept { return busy_.load(std::memory_order_acquire); }
    // Begins the passes left out while let go; false: none, still let go, or the thread is not done.
    bool resume() {
        if (busy() || let_go_.load(std::memory_order_acquire) || left_out_.load(std::memory_order_acquire) == 0u) {
            return false;
        }
        join();
        std::vector<unsigned> passes;
        for (unsigned p = 0; p < kPasses; ++p) {
            if (out_[p].load(std::memory_order_relaxed)) {
                passes.push_back(p);
            }
        }
        run(std::move(passes));
        return true;
    }
    [[nodiscard]] int result() const noexcept { return result_.load(std::memory_order_acquire); }
    [[nodiscard]] bool core_made() const noexcept {
        if (result() != 0) {
            return result() > 0;
        }
        for (unsigned p = 0; p < kPasses; ++p) {
            if (asked_[p].load(std::memory_order_relaxed) && !rt_shader_clear_layer(static_cast<RtShader>(p)) &&
                !made_[p].load(std::memory_order_acquire)) {
                return false;
            }
        }
        return true;
    }
    void wait() noexcept {
        do {
            join();
        } while (resume());
    }

private:
    static constexpr unsigned kPasses = static_cast<unsigned>(RtShader::Count);
    void join() noexcept {
        if (thread_.joinable()) {
            thread_.join();
        }
    }
    void run(std::vector<unsigned> passes) {
        result_.store(0, std::memory_order_relaxed);
        busy_.store(true, std::memory_order_relaxed);
        left_out_.store(0u, std::memory_order_relaxed);
        for (unsigned p = 0; p < kPasses; ++p) {
            asked_[p].store(false, std::memory_order_relaxed);
            out_[p].store(false, std::memory_order_relaxed);
            made_[p].store(false, std::memory_order_relaxed);
        }
        for (const unsigned p : passes) {
            if (p < kPasses) {
                asked_[p].store(true, std::memory_order_relaxed);
            }
        }
        // The clear layer's first: the slowest begin at once, beside the rest.
        std::stable_partition(passes.begin(), passes.end(),
                              [](unsigned p) { return p < kPasses && rt_shader_clear_layer(static_cast<RtShader>(p)); });
        const auto asked = static_cast<std::uint32_t>(passes.size());
        g_rt_pipelines_making.fetch_add(asked, std::memory_order_release);
        thread_ = std::thread([this, passes = std::move(passes), asked] {
            std::atomic<std::uint32_t> finished{0u};
            const bool all = rt_make_each(passes, [this, &finished](unsigned p) {
                const bool out = p < kPasses && let_go_.load(std::memory_order_acquire);
                const bool made = out || make_(p);
                if (out) {
                    out_[p].store(true, std::memory_order_relaxed);
                    left_out_.fetch_add(1u, std::memory_order_acq_rel);
                } else if (made && p < kPasses) {
                    made_[p].store(true, std::memory_order_release);
                    g_rt_pipelines_made.fetch_add(1u, std::memory_order_release);
                }
                finished.fetch_add(1u, std::memory_order_relaxed);
                g_rt_pipelines_making.fetch_sub(1u, std::memory_order_release);
                return made;
            });
            // Each pass is asked of make once (rt_make_each); any it never reached is no longer waited for either.
            g_rt_pipelines_making.fetch_sub(asked - std::min(asked, finished.load()), std::memory_order_release);
            refused_ = refused_ || !all;
            if (refused_ || left_out_.load(std::memory_order_acquire) == 0u) {
                result_.store(refused_ ? -1 : 1, std::memory_order_release);
            }
            busy_.store(false, std::memory_order_release);
        });
    }
    std::function<bool(unsigned)> make_;
    bool refused_ = false;  // by any of its runs; the thread's alone while one runs
    std::atomic<bool> let_go_{false}, busy_{false};
    std::atomic<unsigned> left_out_{0u};
    std::thread thread_;
    std::atomic<int> result_{1};
    std::array<std::atomic<bool>, kPasses> asked_{};
    std::array<std::atomic<bool>, kPasses> made_{};
    std::array<std::atomic<bool>, kPasses> out_{};  // left out by the last run
};

struct RtShaderBytes {
    const void* data = nullptr;
    std::size_t size = 0u;
};

// Empty when this build holds no shaders for its back end.
[[nodiscard]] RtShaderBytes rt_shader(RtShader shader) noexcept;
[[nodiscard]] bool rt_shaders_present() noexcept;
// A shader of shaders.tsv's `extra` rows (a program of its own layout: rt_backend.h make_program) by its row's name;
// empty when this build holds no such shader.
[[nodiscard]] RtShaderBytes rt_extra_shader(std::string_view name) noexcept;

}  // namespace galaxy::render
