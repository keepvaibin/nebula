// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The benchmark (Nebula --benchmark 1, docs/using-nebula/command-line-arguments.md, or the settings menu's Run benchmark
// in the running game): real stages entered through the game's own stage change (the settings' galaxy select path,
// svc_galaxy_travel), measured from the sources the host already has, then a probe of each optional pass and the
// recommended settings (benchmark_recommend.h), into one JSON document in the data folder's diagnostics. The settings
// menu's run measures the stages alone, as the player plays them (Options::mode, Options::probes). It runs on a
// blank save held in memory and never writes a setting, a save, a counter or an achievement: a crash or a quit at any
// point leaves the player's files as they were. A start with --benchmark 1 applies no mod; a run in the running game
// keeps the mods it started with and its result says so (mods_loaded).

#include "galaxy/benchmark_live.h"
#include "galaxy/benchmark_stats.h"
#include "galaxy/render/gpu_pass_times.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace galaxy::bench {

// True from start() until the run ends (Options::here), or to the end of the process (--benchmark 1). The settings
// writers, the save service, the counters and the input read test it (one relaxed load).
inline std::atomic<bool> g_running{false};
[[nodiscard]] inline bool running() noexcept {
    return g_running.load(std::memory_order_relaxed);
}

// True while the run presents what the device can draw (TestMode::Throughput): the frame schedule then keeps to no budget.
// A run as played (TestMode::AsPlayed) schedules its pictures as play does.
inline std::atomic<bool> g_uncapped{false};
[[nodiscard]] inline bool uncapped() noexcept {
    return running() && g_uncapped.load(std::memory_order_relaxed);
}

// The render thread at each new picture shown (RenderCore::note_picture_shown), with the frame-tails cadence sample's
// time, and the mixing thread at each mix (AudioMixer::mix): set only while a benchmark runs, so the call sites cost one
// load and link nothing.
inline std::atomic<void (*)(std::uint64_t)> g_picture_hook{nullptr};
inline std::atomic<void (*)()> g_audio_hook{nullptr};
inline void note_new_picture(std::uint64_t steady_ns) noexcept {
    if (void (*hook)(std::uint64_t) = g_picture_hook.load(std::memory_order_acquire)) {
        hook(steady_ns);
    }
}
inline void note_audio_thread() noexcept {
    if (void (*hook)() = g_audio_hook.load(std::memory_order_acquire)) {
        hook();
    }
}

// The player stops the run (Escape, a controller's B, Android's back; native_settings.cpp): any thread. The result is
// written as stopped (status "aborted", failure "stopped") with the steps that finished: a run in the running game ends
// at the game's next scene frame and the game goes back to its title (Options::here); --benchmark 1 ends the game at
// its next picture.
inline std::atomic<bool> g_stop_asked{false};
inline void stop() noexcept {
    if (running()) g_stop_asked.store(true, std::memory_order_relaxed);
}
[[nodiscard]] inline bool stopping() noexcept {
    return g_stop_asked.load(std::memory_order_relaxed);
}

// The renderers, as one frame's pass timestamps are read back (render thread): each pass's milliseconds in that frame,
// `names[i]` static text; `game_frame`: the frame drew the scene for a game step, not a picture between steps
// (interpolation) or one without the scene. Set only while a window measures.
using GpuFrameHook = void (*)(const char* const* names, const double* ms, std::size_t count, bool game_frame);
inline std::atomic<GpuFrameHook> g_gpu_frame_hook{nullptr};
inline void note_gpu_frame(const char* const* names, const double* ms, std::size_t count, bool game_frame) noexcept {
    if (const GpuFrameHook hook = g_gpu_frame_hook.load(std::memory_order_acquire)) {
        hook(names, ms, count, game_frame);
    }
}

// The ray tracer, as one frame's pass times are read back (render thread; core/rt_walk.cpp read_pass_times): each pass's
// milliseconds by its node's name, and `walk_ms`, the whole of it in the raster pass that holds it (the structures'
// builds too, given as the pass "builds"). Set only while a window measures, and the tracer times its passes while it is
// (tracer_timed).
using TracerFrameHook = void (*)(const char* const* names, const double* ms, std::size_t count, double walk_ms);
inline std::atomic<TracerFrameHook> g_tracer_frame_hook{nullptr};
[[nodiscard]] inline bool tracer_timed() noexcept {
    return g_tracer_frame_hook.load(std::memory_order_acquire) != nullptr;
}
inline void note_tracer_frame(const char* const* names, const double* ms, std::size_t count, double walk_ms) noexcept {
    if (const TracerFrameHook hook = g_tracer_frame_hook.load(std::memory_order_acquire)) {
        hook(names, ms, count, walk_ms);
    }
}

// The renderers with an async compute queue: one frame's work on each queue, as its timestamps are read back, in
// milliseconds on one clock (Direct3D 12 GetClockCalibration, Vulkan calibrated timestamps). `names[i]` is static text,
// `compute[i]` whether it ran on the compute queue.
using QueueSpansHook = void (*)(const char* const* names, const double* begin_ms, const double* end_ms, const bool* compute,
                                std::size_t count);
inline std::atomic<QueueSpansHook> g_queue_spans_hook{nullptr};
inline void note_queue_spans(const char* const* names, const double* begin_ms, const double* end_ms, const bool* compute,
                             std::size_t count) noexcept {
    if (const QueueSpansHook hook = g_queue_spans_hook.load(std::memory_order_acquire)) {
        hook(names, begin_ms, end_ms, compute, count);
    }
}

// The transient images' shared heap (rt/rt_transient_heap.h TransientHeapPlan): what it takes, and what the same images take
// committed one by one. Told when the heap is made or freed (0, 0), whether a benchmark runs or not: a run reads what
// stands.
inline std::atomic<std::uint64_t> g_transient_heap{0u};
inline std::atomic<std::uint64_t> g_transient_unaliased{0u};
inline void note_transient_heap(std::uint64_t heap_bytes, std::uint64_t unaliased_bytes) noexcept {
    g_transient_heap.store(heap_bytes, std::memory_order_relaxed);
    g_transient_unaliased.store(unaliased_bytes, std::memory_order_relaxed);
}

// Every pipeline the process makes, from its start on (the tracer's are made before a benchmark can begin): its name,
// its set, when its maker began and ended, and whether a cache may have had it: ours or the driver's own, whose hits no
// API tells. Only a start that shuts both out (--diagnostics rt-cold-pipelines) notes a compile as one for certain. Any
// thread.
enum class PipelineSet : unsigned { Tracer, Raster, Post };
struct PipelineBuild {
    std::string name;
    PipelineSet set = PipelineSet::Tracer;
    std::int64_t begin_ns = 0, end_ns = 0;  // std::chrono::steady_clock
    bool cached = false;
};
inline constexpr std::size_t kMostPipelineBuilds = 16384u;  // later ones are counted, not kept
struct PipelineLog {
    std::mutex mutex;
    std::vector<PipelineBuild> builds;
    std::uint64_t left_out = 0u;
};
inline PipelineLog g_pipeline_log;
inline void note_pipeline(std::string_view name, PipelineSet set, std::chrono::steady_clock::time_point began,
                          bool cached) noexcept {
    const auto ns = [](std::chrono::steady_clock::time_point at) {
        return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(at.time_since_epoch()).count());
    };
    const std::int64_t end = ns(std::chrono::steady_clock::now());
    try {
        const std::lock_guard<std::mutex> lock(g_pipeline_log.mutex);
        if (g_pipeline_log.builds.size() >= kMostPipelineBuilds) {
            ++g_pipeline_log.left_out;
            return;
        }
        g_pipeline_log.builds.push_back({std::string(name), set, ns(began), end, cached});
    } catch (...) {  // no memory for a note: the pipeline itself is made
    }
}

// The game's disc reads (svc_asset_read), counted while a benchmark runs: a slow frame that read is a loading hitch.
inline std::atomic<std::uint64_t> g_read_bytes{0u};
inline void note_read(std::uint64_t bytes) noexcept {
    if (running()) g_read_bytes.fetch_add(bytes, std::memory_order_relaxed);
}

// The work the game hands the renderer while a benchmark runs: each frame list's draw items (RenderCore::render_frame)
// and the texture images made or rewritten (TextureStore), with their bytes.
inline std::atomic<std::uint64_t> g_draw_items{0u};
inline std::atomic<std::uint64_t> g_texture_uploads{0u};
inline std::atomic<std::uint64_t> g_texture_bytes{0u};
inline void note_frame_list(std::uint32_t items) noexcept {
    if (running()) g_draw_items.fetch_add(items, std::memory_order_relaxed);
}
inline void note_texture(std::uint64_t bytes) noexcept {
    if (running()) {
        g_texture_uploads.fetch_add(1u, std::memory_order_relaxed);
        g_texture_bytes.fetch_add(bytes, std::memory_order_relaxed);
    }
}

// The render thread's time by part while a benchmark runs, in wall time so that a wait counts as much as work: what a
// slow frame's render thread was doing (benchmark.cpp: each stage's render_parts, and each slow frame's). Each renderer
// marks its own calls (the frame wait, the swap chain's image, the submission, the present, freeing what finished
// frames held) and the texture store its texture work. A span opened inside another on the same thread is left out:
// the outer one holds that time.
enum class RenderPart : unsigned {
    FrameWait,      // waiting for the GPU to finish a frame whose resources are written next
    Acquire,        // the swap chain's next image, or the display's signal that a frame may be queued
    Submit,         // handing the frame's commands to the GPU
    Present,        // the present call
    ResourceFree,   // freeing what finished frames held (images, buffers, descriptor pools)
    TextureCreate,  // making a texture (its image and memory)
    TextureUpload,  // writing a texture's texels, or recording their copy
    TextureFree,    // freeing textures no frame reads any more
    UploadWait,     // waiting for the copy queue's uploads before their staging memory is written again
    RingResize,     // making the per-frame upload rings again at another size
    PacingSleep,    // the pacer's own wait for a picture's moment (PresentPacer, the slot schedule): none of the device's time
    GameWait,       // nothing to draw: waiting for the game's next frame
    Count
};
inline constexpr std::size_t kRenderParts = static_cast<std::size_t>(RenderPart::Count);
inline constexpr const char* kRenderPartNames[kRenderParts] = {
    "frame wait", "acquire", "submit", "present", "resource free", "texture create", "texture upload", "texture free",
    "upload wait", "ring resize", "pacing sleep", "game wait"};
inline std::atomic<std::uint64_t> g_render_part_ns[kRenderParts]{};
inline thread_local bool t_render_span_open = false;

class RenderSpan {
public:
    explicit RenderSpan(RenderPart part) noexcept {
        if (running() && !t_render_span_open) {
            t_render_span_open = true;
            part_ = part;
            start_ns_ = now_ns();
            open_ = true;
        }
    }
    ~RenderSpan() {
        if (open_) {
            g_render_part_ns[static_cast<std::size_t>(part_)].fetch_add(now_ns() - start_ns_, std::memory_order_relaxed);
            t_render_span_open = false;
        }
    }
    RenderSpan(const RenderSpan&) = delete;
    RenderSpan& operator=(const RenderSpan&) = delete;

private:
    static std::uint64_t now_ns() noexcept {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    RenderPart part_ = RenderPart::FrameWait;
    std::uint64_t start_ns_ = 0u;
    bool open_ = false;
};

// ---- the measures of a run, apart from the run so that they are tested on their own (benchmark_tests.cpp) ----

// Slots of `slot_ms` a list of times passed over: a time of one and a half slots or more missed the slots between (one
// of 2.1 slots missed one, of 3.0 two). Waking a little late and then early misses none.
[[nodiscard]] std::uint64_t missed_slots(const std::vector<double>& times_ms, double slot_ms) noexcept;

// Where an average frame's time went, in wall time on the render thread, so that no wait can hide in "frame time":
// a present that blocks (a frame-generation plug-in's hook), an image the display still holds (Vulkan's MAILBOX), the
// pacer's own sleep and the wait for the GPU each have their own figure.
struct FrameBreakdown {
    double frame_ms = 0.0;
    double cpu_submit_ms = 0.0;         // handing the commands to the GPU
    double gpu_active_ms = -1.0;        // the GPU's own time for the frame, beside the thread's; < 0: not timed
    double gpu_wait_ms = 0.0;           // the thread waiting for a frame the GPU has not finished
    double present_wait_ms = 0.0;       // inside the present call
    double swapchain_acquire_ms = 0.0;  // the next image, or the display's word that a frame may be queued
    double pacing_sleep_ms = 0.0;       // waiting for the picture's own moment
    double game_wait_ms = 0.0;          // waiting for the game's next frame
    double other_calls_ms = 0.0;        // the other marked calls: textures, uploads, freeing, the rings
    double render_work_ms = 0.0;        // the thread's CPU time, as much of it as fits outside the marked calls
    // What none of these explains: the frame less the marked calls and the thread's CPU time. The thread slept somewhere no span
    // marks, or the system took it. At least this much is hidden: a call's own CPU time counts in both.
    double unexplained_ms = 0.0;
    bool explained = false;             // unexplained_ms within kUnexplainedShare of the frame or kUnexplainedMs
};
inline constexpr double kUnexplainedShare = 0.05;
inline constexpr double kUnexplainedMs = 0.05;
// `parts_ms`: the average milliseconds a frame of each RenderPart; `render_cpu_ms` < 0: not known (then nothing is
// called explained).
[[nodiscard]] FrameBreakdown frame_breakdown(double frame_ms, const double (&parts_ms)[kRenderParts], double render_cpu_ms,
                                             double gpu_ms) noexcept;
// Whether a breakdown holds together; empty: it does. A part that is negative or longer than its frame, or the parts and
// the unexplained time not adding up to the frame, is a fault of the measurement.
[[nodiscard]] std::string check_breakdown(const FrameBreakdown& b);

// The charter's limits on a start with every cache empty (audit 05 section 7.4).
inline constexpr double kMostPipelineMs = 250.0;
inline constexpr double kMostColdCompileMs = 2000.0;
struct ColdCompile {
    std::size_t pipelines = 0u;         // made, of any set
    std::size_t cached = 0u;            // of those, made in time with a cache that may have had them
    double longest_ms = 0.0;            // the longest single one compiled, of any set
    std::string longest;
    // The tracer's set: from when its first began to when its last ended, less the time none was being made (they are made
    // side by side: this is what a start waits for), and the sum over its threads.
    std::size_t tracer_pipelines = 0u;
    double total_ms = 0.0;
    double threads_ms = 0.0;
    std::vector<std::pair<std::string, double>> over;  // each one over kMostPipelineMs, longest first
    std::uint64_t left_out = 0u;                       // made past kMostPipelineBuilds: not judged, so no pass
    // No pipeline of the tracer compiled (all from a cache, or none made): the start was not cold and says nothing.
    bool measured = false;
    bool pipeline_ok = false;  // longest_ms <= kMostPipelineMs
    bool total_ok = false;     // total_ms <= kMostColdCompileMs
    [[nodiscard]] bool pass() const noexcept { return measured && left_out == 0u && pipeline_ok && total_ok; }
};
[[nodiscard]] ColdCompile cold_compile(const std::vector<PipelineBuild>& builds, std::uint64_t left_out = 0u);

// Video memory over a window: the process's dedicated peak, and the transient heap against its images committed alone.
struct MemoryPeaks {
    std::uint64_t dedicated = 0u;
    std::uint64_t transient_heap = 0u;
    std::uint64_t transient_unaliased = 0u;
    // False: nobody told a heap (note_transient_heap); its three figures are then null, not 0.
    [[nodiscard]] bool heap_told() const noexcept { return (transient_heap | transient_unaliased) != 0u; }
    [[nodiscard]] std::uint64_t saved() const noexcept {
        return transient_unaliased > transient_heap ? transient_unaliased - transient_heap : 0u;
    }
};
// A heap larger than its images apart saves nothing: the plan is wrong. Empty: sound.
[[nodiscard]] std::string check_memory(const MemoryPeaks& m);

// A scene's measures and the start's, as their part of the result file: one JSON object each (benchmark.cpp writes the
// rest around them; diag_report.cpp holds the schema). `overlap` null: no async compute queue told its spans.
// Whether a list's statistics are its own, worked out again another way (each slow frame found by taking the longest left,
// not from a sorted list): empty, or which figure is wrong. A 1% low taken from the wrong end, over the wrong share, or as
// an average of frame rates reads as a plausible number; this is what tells.
[[nodiscard]] std::string check_frame_stats(const FrameStats& stats, std::vector<double> frame_ms);

struct SceneMeasures {
    std::uint64_t missed_pictures = 0u;  // 60 Hz slots without a new picture
    std::uint64_t missed_steps = 0u;     // game steps that fell behind their 60 a second
    FrameBreakdown breakdown;
    MemoryPeaks memory;
    const render::FrameTable* table = nullptr;  // null: the passes were not timed
    const render::AsyncOverlap* overlap = nullptr;
    std::vector<std::string> faults;     // why the measures are not whole (check_*): empty, or the scene's are not to be used
};
[[nodiscard]] std::string scene_measures_json(const SceneMeasures& m);
[[nodiscard]] std::string cold_compile_json(const ColdCompile& c);
// The same for a person: lines for the log, each with its figure's name and unit.
[[nodiscard]] std::string scene_measures_text(std::string_view stage, const SceneMeasures& m);
[[nodiscard]] std::string cold_compile_text(const ColdCompile& c);

// ---- how they are worked out ----

namespace detail {
// Three decimals and a '.', whatever the process locale; null for what is not a number.
inline std::string json_number(double value) {
    if (!std::isfinite(value)) return "null";
    char digits[40];
    std::snprintf(digits, sizeof(digits), "%.3f", value);
    for (char* c = digits; *c != '\0'; ++c) {
        if (*c == ',') *c = '.';
    }
    return digits;
}
// A string in quotes, printable ASCII alone and at most 160 characters: what is not becomes '?'.
inline std::string json_text(std::string_view value) {
    std::string out = "\"";
    for (const char c : value.substr(0u, 160u)) {
        if (c == '"' || c == '\\') out += '\\';
        out += c >= ' ' && c <= '~' ? c : '?';
    }
    return out + '"';
}
inline void json_field(std::string& out, std::string_view key, const std::string& value) {
    if (out.back() != '{') out += ',';
    out += '"';
    out += key;
    out += "\":";
    out += value;
}
inline std::string json_texts(const std::vector<std::string>& values, std::size_t most) {
    std::string out = "[";
    for (std::size_t i = 0; i < values.size() && i < most; ++i) {
        if (i != 0u) out += ',';
        out += json_text(values[i]);
    }
    return out + ']';
}
inline std::string line(const char* format, auto... values) {
    char text[512];
    std::snprintf(text, sizeof(text), format, values...);
    return text;
}
inline double mb(std::uint64_t bytes) noexcept {
    return static_cast<double>(bytes) / (1024.0 * 1024.0);
}
}  // namespace detail

inline std::uint64_t missed_slots(const std::vector<double>& times_ms, double slot_ms) noexcept {
    std::uint64_t missed = 0u;
    if (!(slot_ms > 0.0)) return missed;
    for (const double ms : times_ms) {
        const double slots = ms / slot_ms;
        if (std::isfinite(slots) && slots >= 1.5) missed += static_cast<std::uint64_t>(std::floor(slots + 0.5)) - 1u;
    }
    return missed;
}

inline FrameBreakdown frame_breakdown(double frame_ms, const double (&parts_ms)[kRenderParts], double render_cpu_ms,
                                      double gpu_ms) noexcept {
    const auto part = [&parts_ms](RenderPart which) { return parts_ms[static_cast<unsigned>(which)]; };
    FrameBreakdown b;
    b.frame_ms = frame_ms;
    b.cpu_submit_ms = part(RenderPart::Submit);
    b.gpu_active_ms = gpu_ms;
    b.gpu_wait_ms = part(RenderPart::FrameWait);
    b.present_wait_ms = part(RenderPart::Present);
    b.swapchain_acquire_ms = part(RenderPart::Acquire);
    b.pacing_sleep_ms = part(RenderPart::PacingSleep);
    b.game_wait_ms = part(RenderPart::GameWait);
    double calls = 0.0;
    for (const double ms : parts_ms) calls += ms;
    b.other_calls_ms = std::max(0.0, calls - (b.cpu_submit_ms + b.gpu_wait_ms + b.present_wait_ms + b.swapchain_acquire_ms +
                                              b.pacing_sleep_ms + b.game_wait_ms));
    const double outside = std::max(0.0, frame_ms - calls);
    b.render_work_ms = render_cpu_ms > 0.0 ? std::min(outside, render_cpu_ms) : 0.0;
    b.unexplained_ms = outside - b.render_work_ms;
    b.explained = frame_ms > 0.0 && render_cpu_ms >= 0.0 && b.unexplained_ms <= std::max(kUnexplainedMs, frame_ms * kUnexplainedShare);
    return b;
}

inline std::string check_breakdown(const FrameBreakdown& b) {
    const struct {
        const char* name;
        double ms;
    } parts[] = {{"cpu_submit_ms", b.cpu_submit_ms},       {"gpu_wait_ms", b.gpu_wait_ms},
                 {"present_wait_ms", b.present_wait_ms},   {"swapchain_acquire_ms", b.swapchain_acquire_ms},
                 {"pacing_sleep_ms", b.pacing_sleep_ms},   {"game_wait_ms", b.game_wait_ms},
                 {"other_calls_ms", b.other_calls_ms},     {"render_work_ms", b.render_work_ms},
                 {"unexplained_ms", b.unexplained_ms}};
    if (!(b.frame_ms > 0.0) || !std::isfinite(b.frame_ms)) return "frame_ms is no time";
    const double slack = std::max(kUnexplainedMs, b.frame_ms * 0.01);
    double sum = 0.0;
    for (const auto& part : parts) {
        if (!std::isfinite(part.ms) || part.ms < -1e-6) return std::string(part.name) + " is no time";
        if (part.ms > b.frame_ms + slack) return std::string(part.name) + " is longer than its frame";
        sum += part.ms;
    }
    if (std::fabs(sum - b.frame_ms) > slack) {
        return detail::line("the parts add up to %.3f ms of a frame of %.3f ms", sum, b.frame_ms);
    }
    return {};
}

inline ColdCompile cold_compile(const std::vector<PipelineBuild>& builds, std::uint64_t left_out) {
    ColdCompile c;
    c.left_out = left_out;
    std::vector<std::pair<std::int64_t, std::int64_t>> tracer;
    bool backwards = false, cold = false;
    for (const PipelineBuild& build : builds) {
        ++c.pipelines;
        backwards = backwards || build.end_ns < build.begin_ns;
        const double ms = static_cast<double>(build.end_ns - build.begin_ns) / 1e6;
        // One that a cache may have had and that still took longer than the limit was compiled: it counts.
        if (build.cached && ms <= kMostPipelineMs) {
            ++c.cached;
            continue;
        }
        if (ms > c.longest_ms) {
            c.longest_ms = ms;
            c.longest = build.name;
        }
        if (ms > kMostPipelineMs) c.over.emplace_back(build.name, ms);
        if (build.set == PipelineSet::Tracer) {
            ++c.tracer_pipelines;
            cold = cold || !build.cached;
            c.threads_ms += ms;
            tracer.emplace_back(build.begin_ns, build.end_ns);
        }
    }
    std::sort(tracer.begin(), tracer.end());
    std::int64_t covered = 0, until = tracer.empty() ? 0 : tracer.front().first;
    for (const auto& [begin, end] : tracer) {
        if (end <= until) continue;
        covered += end - std::max(begin, until);
        until = end;
    }
    c.total_ms = static_cast<double>(covered) / 1e6;
    std::sort(c.over.begin(), c.over.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    c.measured = cold && !backwards;
    c.pipeline_ok = c.longest_ms <= kMostPipelineMs;
    c.total_ok = c.total_ms <= kMostColdCompileMs;
    return c;
}

inline std::string check_memory(const MemoryPeaks& m) {
    if (m.transient_heap != 0u && m.transient_unaliased == 0u) return "the transient heap told no size for its images apart";
    if (m.transient_heap > m.transient_unaliased) {
        return detail::line("the transient heap takes %.1f MB, its images apart %.1f MB", detail::mb(m.transient_heap),
                            detail::mb(m.transient_unaliased));
    }
    if (m.dedicated != 0u && m.transient_heap > m.dedicated) return "the transient heap is larger than the process's whole peak";
    return {};
}

inline std::string check_frame_stats(const FrameStats& stats, std::vector<double> frame_ms) {
    std::erase_if(frame_ms, [](double ms) { return !(ms > 0.0) || !std::isfinite(ms); });
    const std::size_t n = frame_ms.size();
    if (stats.frames != n) return detail::line("frames says %zu of %zu", stats.frames, n);
    if (n == 0u) return {};
    const auto wrong = [](const char* name, double said, double is) {
        return std::fabs(said - is) <= 1e-6 * std::max(1.0, std::fabs(is))
                   ? std::string()
                   : detail::line("%s says %.4f and is %.4f", name, said, is);
    };
    double sum = 0.0;
    for (const double ms : frame_ms) sum += ms;
    // The k longest, whole frames within the share and at least one (benchmark_stats.h), found by selection: the frame
    // rate over them.
    const auto low = [&](double share) {
        const std::size_t k = std::clamp<std::size_t>(static_cast<std::size_t>(std::floor(static_cast<double>(n) * share + 1e-9)), 1u, n);
        std::nth_element(frame_ms.begin(), frame_ms.begin() + static_cast<std::ptrdiff_t>(k - 1u), frame_ms.end(), std::greater<>());
        double slow = 0.0;
        for (std::size_t i = 0; i < k; ++i) slow += frame_ms[i];
        return 1000.0 * static_cast<double>(k) / slow;
    };
    // The smallest time at least a share `p` of the frames stay within, counted.
    const auto within = [&](double p) {
        const std::size_t rank = std::clamp<std::size_t>(static_cast<std::size_t>(std::ceil(static_cast<double>(n) * p - 1e-9)), 1u, n);
        std::nth_element(frame_ms.begin(), frame_ms.begin() + static_cast<std::ptrdiff_t>(rank - 1u), frame_ms.end());
        return frame_ms[rank - 1u];
    };
    for (const std::string& fault :
         {wrong("average_ms", stats.average_ms, sum / static_cast<double>(n)),
          wrong("average_fps", stats.average_fps, 1000.0 * static_cast<double>(n) / sum), wrong("p50_ms", stats.p50_ms, within(0.5)),
          wrong("p95_ms", stats.p95_ms, within(0.95)), wrong("p99_ms", stats.p99_ms, within(0.99)),
          wrong("p999_ms", stats.p999_ms, within(0.999)), wrong("worst_ms", stats.worst_ms, within(1.0)),
          wrong("low_10_fps", stats.low_10_fps, low(0.10)), wrong("low_1_fps", stats.low_1_fps, low(0.01)),
          wrong("low_01_fps", stats.low_01_fps, low(0.001))}) {
        if (!fault.empty()) return fault;
    }
    return {};
}

inline std::string scene_measures_json(const SceneMeasures& m) {
    using detail::json_field;
    using detail::json_number;
    const auto known = [](double ms) { return ms < 0.0 ? std::string("null") : json_number(ms); };
    std::string out = "{";
    json_field(out, "missed_pictures", std::to_string(m.missed_pictures));
    json_field(out, "missed_steps", std::to_string(m.missed_steps));
    const FrameBreakdown& b = m.breakdown;
    std::string parts = "{";
    json_field(parts, "frame_ms", json_number(b.frame_ms));
    json_field(parts, "cpu_submit_ms", json_number(b.cpu_submit_ms));
    json_field(parts, "gpu_active_ms", known(b.gpu_active_ms));
    json_field(parts, "gpu_wait_ms", json_number(b.gpu_wait_ms));
    json_field(parts, "present_wait_ms", json_number(b.present_wait_ms));
    json_field(parts, "swapchain_acquire_ms", json_number(b.swapchain_acquire_ms));
    json_field(parts, "pacing_sleep_ms", json_number(b.pacing_sleep_ms));
    json_field(parts, "game_wait_ms", json_number(b.game_wait_ms));
    json_field(parts, "other_calls_ms", json_number(b.other_calls_ms));
    json_field(parts, "render_work_ms", json_number(b.render_work_ms));
    json_field(parts, "unexplained_ms", json_number(b.unexplained_ms));
    json_field(parts, "explained", b.explained ? "true" : "false");
    json_field(out, "frame_breakdown", parts + '}');
    if (m.table != nullptr) {
        std::string table = "{";
        for (std::size_t i = 0; i < render::kFrameBucketCount; ++i) {
            json_field(table, render::kFrameBucketKeys[i], m.table->ran[i] ? json_number(m.table->ms[i]) : "null");
        }
        json_field(table, "untimed", json_number(m.table->untimed_ms));
        json_field(table, "frame", json_number(m.table->frame_ms));
        json_field(table, "async", json_number(m.table->async_ms));
        json_field(out, "gpu_buckets_ms", table + '}');
    } else {
        json_field(out, "gpu_buckets_ms", "null");
    }
    if (m.overlap != nullptr) {
        std::string overlap = "{";
        json_field(overlap, "graphics_ms", json_number(m.overlap->graphics_ms));
        json_field(overlap, "async_ms", json_number(m.overlap->async_ms));
        json_field(overlap, "hidden_ms", json_number(m.overlap->hidden_ms));
        json_field(overlap, "exposed_ms", json_number(m.overlap->exposed_ms));
        json_field(overlap, "frame_ms", json_number(m.overlap->frame_ms));
        json_field(overlap, "efficiency", json_number(m.overlap->efficiency));
        json_field(out, "async_overlap", overlap + '}');
    } else {
        json_field(out, "async_overlap", "null");
    }
    std::string memory = "{";
    const auto megabytes = [](bool told, std::uint64_t bytes) { return told ? json_number(detail::mb(bytes)) : std::string("null"); };
    json_field(memory, "dedicated_peak_mb", megabytes(m.memory.dedicated != 0u, m.memory.dedicated));
    json_field(memory, "transient_heap_mb", megabytes(m.memory.heap_told(), m.memory.transient_heap));
    json_field(memory, "transient_unaliased_mb", megabytes(m.memory.heap_told(), m.memory.transient_unaliased));
    json_field(memory, "transient_saved_mb", megabytes(m.memory.heap_told(), m.memory.saved()));
    json_field(out, "memory", memory + '}');
    json_field(out, "whole", m.faults.empty() ? "true" : "false");
    json_field(out, "faults", detail::json_texts(m.faults, 16u));
    return out + '}';
}

inline std::string cold_compile_json(const ColdCompile& c) {
    using detail::json_field;
    using detail::json_number;
    std::string out = "{";
    json_field(out, "measured", c.measured ? "true" : "false");
    json_field(out, "pipelines", std::to_string(c.pipelines));
    json_field(out, "cached", std::to_string(c.cached));
    json_field(out, "left_out", std::to_string(c.left_out));
    json_field(out, "tracer_pipelines", std::to_string(c.tracer_pipelines));
    json_field(out, "max_pipeline_ms", json_number(c.longest_ms));
    json_field(out, "max_pipeline", detail::json_text(c.longest));
    json_field(out, "total_cold_compile_ms", json_number(c.total_ms));
    json_field(out, "threads_ms", json_number(c.threads_ms));
    json_field(out, "most_pipeline_ms", json_number(kMostPipelineMs));
    json_field(out, "most_total_ms", json_number(kMostColdCompileMs));
    json_field(out, "pipeline_ok", c.pipeline_ok ? "true" : "false");
    json_field(out, "total_ok", c.total_ok ? "true" : "false");
    json_field(out, "pass", c.pass() ? "true" : "false");
    std::string over = "[";
    for (std::size_t i = 0; i < c.over.size() && i < 32u; ++i) {
        if (i != 0u) over += ',';
        std::string one = "{";
        json_field(one, "name", detail::json_text(c.over[i].first));
        json_field(one, "ms", json_number(c.over[i].second));
        over += one + '}';
    }
    json_field(out, "over", over + ']');
    return out + '}';
}

inline std::string scene_measures_text(std::string_view stage, const SceneMeasures& m) {
    using detail::line;
    const std::string head = "[benchmark]   " + std::string(stage.substr(0u, 64u)) + ": ";
    const FrameBreakdown& b = m.breakdown;
    std::string out = head + line("frame %.3f ms = submit %.3f + GPU wait %.3f + present %.3f + acquire %.3f + pacing sleep %.3f + "
                                  "game wait %.3f + other calls %.3f + thread's work %.3f + unexplained %.3f%s\n",
                                  b.frame_ms, b.cpu_submit_ms, b.gpu_wait_ms, b.present_wait_ms, b.swapchain_acquire_ms,
                                  b.pacing_sleep_ms, b.game_wait_ms, b.other_calls_ms, b.render_work_ms, b.unexplained_ms,
                                  b.explained ? "" : " (NOT EXPLAINED)");
    out += head + line("missed 60 Hz slots: %llu pictures, %llu steps; memory peak ",
                       static_cast<unsigned long long>(m.missed_pictures), static_cast<unsigned long long>(m.missed_steps));
    out += m.memory.dedicated != 0u ? line("%.0f MB", detail::mb(m.memory.dedicated)) : std::string("not measured");
    out += m.memory.heap_told()
               ? line(", transient heap %.1f MB (saves %.1f MB)\n", detail::mb(m.memory.transient_heap), detail::mb(m.memory.saved()))
               : std::string(", transient heap not measured\n");
    if (m.table != nullptr) {
        out += head + line("GPU %.3f ms", m.table->frame_ms);
        for (std::size_t i = 0; i < render::kFrameBucketCount; ++i) {
            if (m.table->ran[i]) out += line(", %s %.3f", render::kFrameBucketNames[i], m.table->ms[i]);
        }
        out += line(", between passes %.3f\n", m.table->untimed_ms);
    }
    if (m.overlap != nullptr) {
        out += head + line("compute queue %.3f ms, %.3f hidden beside the graphics queue (%.0f%%), %.3f alone\n", m.overlap->async_ms,
                           m.overlap->hidden_ms, m.overlap->efficiency * 100.0, m.overlap->exposed_ms);
    }
    for (const std::string& fault : m.faults) out += head + "NOT WHOLE: " + fault + '\n';
    return out;
}

inline std::string cold_compile_text(const ColdCompile& c) {
    using detail::line;
    if (!c.measured) {
        return line("[benchmark] cold compile: not measured (%zu pipelines, %zu made with a cache on; --diagnostics rt-cold-pipelines shuts them out)\n",
                    c.pipelines, c.cached);
    }
    std::string out = line("[benchmark] cold compile: %s: %zu tracer pipelines in %.0f ms (at most %.0f; %.0f ms over the threads), "
                           "longest %s %.0f ms (at most %.0f)\n",
                           c.pass() ? "PASS" : "FAIL", c.tracer_pipelines, c.total_ms, kMostColdCompileMs, c.threads_ms,
                           c.longest.substr(0u, 96u).c_str(), c.longest_ms, kMostPipelineMs);
    for (const auto& [name, ms] : c.over) {
        out += line("[benchmark]   over %.0f ms: %s %.0f ms\n", kMostPipelineMs, name.substr(0u, 96u).c_str(), ms);
    }
    if (c.left_out != 0u) out += line("[benchmark]   %llu pipelines were not kept\n", static_cast<unsigned long long>(c.left_out));
    return out;
}

struct Options {
    std::filesystem::path pak_folder;  // game.pak's
    // benchmark.tsv beside game.pak, where there is one, replaces the built-in stage list: the command line's runs and a
    // diagnostic one. The menu's never take it: they measure the built-in stages whatever lies beside the pak.
    bool stage_file = false;
    std::filesystem::path out_file;    // --benchmark-out; empty: a new file in results_folder() (benchmark_results.h)
    // A run in the running game (the settings menu's Run benchmark, the home screen's Benchmark): the game goes back to
    // its title through its own reset, its saves read again from the run's blank ones, and does so again at the end
    // with the player's saves; then `ended` gets the result file (empty when none was written). Else the run ends the
    // game (--benchmark 1).
    bool here = false;
    // How it presents (benchmark_stats.h). --benchmark 1 measures the throughput, the menu's run play as it is played.
    TestMode mode = TestMode::Throughput;
    // The probe steps too, which the recommended settings are worked out from. Without them the run measures its stages
    // alone and recommends nothing.
    bool probes = true;
    bool mods_loaded = false;  // mods are loaded in the game the run measures
    void (*ended)(const std::filesystem::path& result) = nullptr;
};

// The run as the game's run panel shows it (live_state).
enum class Part : unsigned { Yours, Probe, Again };
struct LiveState {
    std::uint32_t step = 0u, steps = 0u;  // the step running, from 1, of the run's steps
    Part part = Part::Yours;              // what the step measures: your settings, one optional pass, or the
                                          // first stage again (the device warmed up)
    bool showing = false;                 // the step's stage is on screen: under the cover until play, warming up or measured
                                          // (not loading)
    std::uint32_t cover = 0u;             // black over the game, under the panel, 0 to 255: settings change under it
    std::uint32_t fps_tenths = 0u;        // pictures shown a second over the last half second, in tenths; 0 not known
    std::uint32_t progress = 0u;          // the whole run, 0 to 10000, never going back
    bool stopping = false;                // the player stopped it: the game is about to start again
    std::string stage;                    // the step's stage (the game's name: CosmosGardenGalaxy)
    LiveSample times;                     // the last moments' frame times, and where the time goes
};
// Game thread: the run now; false when no benchmark runs or it has ended.
[[nodiscard]] bool live_state(LiveState& out);

// The main thread before the game module attaches (--benchmark 1), or any thread while the game runs (Options::here).
// False while a run is going.
bool start(const Options& options);
// The renderer this build runs: d3d12, d3d11, vulkan or metal, as a result's "backend" names it.
[[nodiscard]] const char* running_backend() noexcept;
// The game, each frame no reset of its own runs (NEBULA_HOME_MENU_RESET): once for each reset a run in the running game
// asks for, its start's (Fade: the game fades out as for any reset) and its end's (Black: the run left the picture black and
// the sound silent, so the reset starts from black and nothing of the last stage shows again).
enum class Reset : unsigned { None, Fade, Black };  // as the game is told them (nebula_game_api.h NEBULA_HOME_RESET_*)
[[nodiscard]] Reset take_reset() noexcept;
// The game's reset is done and its saves read (NEBULA_HOME_MENU_RESET_DONE): the start's begins the run at the title,
// the end's hands the result to Options::ended.
void reset_done() noexcept;

// Game thread, once a scene frame (svc_galaxy_travel): the travel to ask of the scene now (NEBULA_GALAXY_TRAVEL_*), with
// `stage` and `star` filled for one. `current_stage` is the stage the game last reported (svc_game_stage).
[[nodiscard]] int scene_frame(std::string_view current_stage, char* stage, std::uint32_t capacity, std::int32_t* star);
// Game thread, once as a game scene is made, before any of its actors: the number of the travel a run in the running game
// asked for when this is the scene it asked for, made for the first time, with the picture black and the run going on; else
// 0, as for every scene of a command line's run. Such a scene starts in play. It takes no lock (benchmark_arrival.h).
[[nodiscard]] std::uint32_t take_direct_arrival(std::string_view stage, std::int32_t scenario) noexcept;
// Game thread, at each scene's start (svc_presence from GameScene::start; not the file select's): a travel to the
// stage the game is on has arrived when its new scene starts.
void scene_started() noexcept;
// NEBULA_CONTEXT_SCENE_PLAY: the scene shows play (its opening and Mario's arrival are over); a window measures play.
void note_play(bool play) noexcept;

// The game's save files while the benchmark runs (svc_save_request): in memory only. `op` is NEBULA_SAVE_READ, _WRITE or
// _DELETE; the result a NEBULA_SAVE_* value (galaxy::saves::Result).
[[nodiscard]] std::int32_t save_request(int op, std::string_view name, void* buffer, std::uint32_t size,
                                        std::uint32_t* length) noexcept;

// The host's exit: a run that did not finish writes its result as "aborted".
void at_exit() noexcept;


}  // namespace galaxy::bench
