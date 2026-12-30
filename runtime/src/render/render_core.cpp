// RenderCore: takes the game's records and drives the renderer.
// render_api.cpp exposes it through the galaxy::render API in render_api.h.

#include "galaxy/thread_wait.h"

#if defined(_WIN32)
#include "galaxy/windows_api.h"
#pragma warning(push, 0)
#include "galaxy/portable.h"
#if !defined(NEBULA_GPU_VULKAN)
#include <d3d12.h>
#endif
#pragma warning(pop)
#include <intrin.h>
#else
#include <time.h>
#if defined(__x86_64__)
#include <immintrin.h>
#endif
#endif
#include "galaxy/benchmark.h"
#include "galaxy/pacing_recorder.h"
#include "galaxy/profiled_threads.h"
#include "galaxy/signal_stack.h"
#include "galaxy/loss_report.h"
#include "galaxy/crash_report.h"
#include "galaxy/host_extension.h"
#include "galaxy/platform_time.h"
#include "galaxy/platform_paths.h"
#include "galaxy/precise_wait.h"
#include "galaxy/perf_hint.h"

#include "galaxy/render/display_wait.h"
#include "galaxy/render/present_clock.h"
#include "galaxy/render/screenshot.h"
#include "galaxy/portable.h"
#include "galaxy/render/render_core.h"
#include "render/core/frame_plan.h"
#include "render/core/compose_plan.h"
#include "render/core/picture_eye.h"
#include "render/core/present_gate.h"
#include "render/core/restore_threads.h"
#include "galaxy/render/compose_rows_shape.h"
#include "galaxy/render/present_pointer.h"
#include "galaxy/render/render_queue.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/host_window.h"
#include "galaxy/render/first_start.h"
#include "galaxy/render/resolution_fit.h"
#include "galaxy/render/device_memory.h"
#if defined(NEBULA_GPU_METAL)
#include "galaxy/render/mtl/mtl_context.h"
#elif defined(NEBULA_GPU_VULKAN)
#include "galaxy/render/vk/vk_context.h"  // a lost device's end at the program's (save_pipelines_at_exit)
#endif

#include "galaxy/display_aspect.h"
#include "galaxy/content_viewport.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/render_config.h"
#include "galaxy/mod_plugins.h"
#include "galaxy/windows_power.h"
#include "galaxy/frame_timeline.h"
#include "galaxy/render/idle_clock.h"
#include "galaxy/render/pace_fault.h"
#if !defined(NEBULA_RT_HOST)
#include "rt_game_bridge.h"  // the picture's occlusion told to the game (begin_walk_frame)
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <charconv>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <cmath>
#include <limits>
#include <mutex>
#include <optional>
#include <fstream>
#include <set>
#include <tuple>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

namespace galaxy::render {

SamplerFrameBias sampler_frame_bias(const TextureSampler& mode, bool arbitrary, bool authored) noexcept {
    // Levels drawn by hand show the level the game showed: the frame's lines over the authored lines undo the finer
    // levels a taller frame picks, and the scene's bias (an upscaler's) is for detail these levels do not hold.
    if ((min_filter_code(mode) & 3u) == 0u) {
        return SamplerFrameBias::none;
    }
    return arbitrary || authored ? SamplerFrameBias::lines : SamplerFrameBias::scene;
}

SamplerKey make_sampler_key(const TextureSampler& mode, std::uint32_t mip_levels, float lod_shift, bool arbitrary,
                            bool authored) noexcept {
    std::uint32_t min_filter = min_filter_code(mode);
    float min_lod = mode.min_lod, max_lod = mode.max_lod;
    const bool source_mips = (min_filter & 3u) != 0u;
    const bool by_hand = sampler_frame_bias(mode, arbitrary, authored) == SamplerFrameBias::lines;
    float bias = mode.lod_bias;
    std::uint32_t authored_bit = 0u;
    if (by_hand) {
        bias -= lod_shift;
        authored_bit = kSamplerAuthoredLevels;
        if (arbitrary) {
            // A replacement's levels go on past the game's range, filtered between levels.
            max_lod = static_cast<float>(mip_levels != 0u ? mip_levels - 1u : 0u);
            min_filter = (min_filter & 4u) | 3u;
        }
    } else if (lod_shift != 0.0f) {
        if (source_mips) {
            min_lod = min_lod == 0.0f ? 0.0f : min_lod + lod_shift;
            max_lod += lod_shift;
        } else {
            min_filter = min_filter >= 4u ? 6u : 1u;
            min_lod = 0.0f; max_lod = lod_shift;
        }
    }
    const std::uint32_t filter = static_cast<std::uint32_t>(mode.wrap_s)
        | static_cast<std::uint32_t>(mode.wrap_t) << 2u | (mode.mag_linear ? 1u << 4u : 0u) | min_filter << 5u | authored_bit;
    return {filter, min_lod, max_lod, bias};
}

void boot_step(const char* step) noexcept;

namespace {

// Whether the renderer's present waits for the display's image itself (RendererMtl: the Metal display link's drawable);
// a renderer that does not say is taken not to.
template <class R>
[[nodiscard]] constexpr bool present_waits_for_image(const R& renderer) noexcept {
    if constexpr (requires { renderer.present_waits_for_image(); }) {
        return renderer.present_waits_for_image();
    } else {
        return false;
    }
}

std::atomic<unsigned> s_layer_2d_lines{0u};

// lose_gpu_device's request, taken at the renderer's next frame.
std::atomic<bool> g_lose_device{false};
// RenderCore::restart_device runs: a new graphics device is being made (device_rebuilding).
std::atomic<bool> g_device_rebuilding{false};
std::atomic<std::uint32_t> g_devices_remade{0u};

// Render thread: the game frame of the newest list drawn (NebulaFrameList.game_frame).
std::uint32_t g_drawn_game_frame = 0u;

// The file an extension keeps this present of the game's picture in (host_extension.h), or none. `kind` is a
// NEBULA_EXT_PICTURE_*: the picture the game made shown for the first time, shown again, or a frame generated between
// two of the game's, so a capture with interpolation on compares with one with it off by its game frames alone.
std::string picture_path_of(std::uint32_t kind) {
    if (!galaxy::extensions::keeps_pictures()) {
        return {};
    }
    const char* const path = galaxy::extensions::picture_path(g_drawn_game_frame, kind);
    if (path == nullptr) {
        return {};
    }
    // Its time, for latency measurements against the input's.
    static constexpr const char* kKinds[] = {"game", "repeat", "generated", "display"};
    std::cerr << "[snapshot] " << path << " qpc=" << galaxy::qpc_now() << " kind=" << kKinds[std::min(kind, 3u)] << '\n';
    return path;
}

// A generated-frame cap as the statistics print it.
std::string generated_cap_text(unsigned cap) {
    return cap == kUnboundedGeneratedFrames ? std::string("unlimited") : std::to_string(cap);
}

// Adds its lifetime to the game thread's time blocked on the render thread (RenderCore::game_wait_qpc_).
struct GameWaitTimer {
    std::atomic<std::uint64_t>& total;
    const std::int64_t start = galaxy::qpc_now();
    ~GameWaitTimer() {
        total.fetch_add(static_cast<std::uint64_t>(galaxy::qpc_now() - start), std::memory_order_relaxed);
    }
};

}  // anonymous namespace

std::string RenderCore::display_snapshot_path(std::uint32_t output) {
    return picture_path_of(NEBULA_EXT_PICTURE_DISPLAY + output);
}

std::string RenderCore::picture_snapshot_path(std::uint32_t kind) const {
    std::string path = picture_path_of(kind);
    if (!path.empty() && picture_eye_known_) {
        const std::string line = core::picture_eye_line(picture_eye_view_, picture_eye_fov_y_);
        if (!line.empty()) {
            std::cerr << line << '\n';
        }
    }
    return path;
}

void lose_gpu_device() noexcept {
    g_lose_device.store(true, std::memory_order_release);
}

bool device_rebuilding() noexcept {
    return g_device_rebuilding.load(std::memory_order_acquire);
}

std::uint32_t devices_remade() noexcept {
    return g_devices_remade.load(std::memory_order_acquire);
}

void RenderCore::reset_session_state() {
    // While no producer or render thread runs.
    frame_index_ = 0u;
    reset_monotonic_cadence(picture_made_cadence_);
    reset_monotonic_cadence(new_picture_shown_cadence_);
    last_presented_display_stamp_.store(~std::uint64_t{0}, std::memory_order_relaxed);
    last_presented_picture_.store(~std::uint64_t{0}, std::memory_order_relaxed);
    last_presented_slot_.store(0u, std::memory_order_relaxed);
}

// queue_wait_ns: a wait until woken is one slice; a moment ahead is waited for, at most a slice; one past is none.
static_assert(queue_wait_ns(0u, 1'000u, kQueueWaitSliceNs) == kQueueWaitSliceNs);
static_assert(queue_wait_ns(1'000u + 20'000'000u, 1'000u, kQueueWaitSliceNs) == 20'000'000u);
static_assert(queue_wait_ns(1'000u + 900'000'000u, 1'000u, kQueueWaitSliceNs) == kQueueWaitSliceNs);
static_assert(queue_wait_ns(500u, 1'000u, kQueueWaitSliceNs) == 0u);
static_assert(kQueueWaitSliceNs == 250'000'000u);

namespace {
// The picture on a window of this size: its exact size, square pixels.
galaxy::ContentViewport window_content(int width, int height) {
    const auto aspect = galaxy::drawn_display_aspect();
    return galaxy::fit_content_viewport(width, height, aspect ? aspect->content_aspect : galaxy::kDesignContentAspect);
}
}  // namespace

bool RenderCore::initialize(int w, int h) {
    if (initialized_) {
        return true;
    }

    reset_session_state();

    boot_step("begins");
    const galaxy::ContentViewport start_content = window_content(w, h);
    const FrameMap start_frame = start_content.width > 0 && start_content.height > 0
                                     ? FrameMap(static_cast<unsigned>(start_content.width), static_cast<unsigned>(start_content.height))
                                     : FrameMap{};
    renderer_.set_window_owner(window_owner_);
    bool started = false;
#if defined(_WIN32)
    try {
        started = renderer_.initialize(w, h, start_frame);
    } catch (const WindowNotOpened& error) {
        // ST2: the window's thread did not hand back a window in time. The start fails with its text (NEB-S07).
        window_failure_ = error.what();
        std::cerr << "[RenderCore] " << window_failure_ << '\n';
    }
#else
    started = renderer_.initialize(w, h, start_frame);
#endif
    if (!started) {
#if defined(NEBULA_GPU_VULKAN)
        std::cerr << "[RenderCore] the Vulkan renderer did not start\n";
#elif defined(NEBULA_GPU_METAL)
        std::cerr << "[RenderCore] the Metal renderer did not start\n";
#elif defined(NEBULA_GPU_D3D11)
        std::cerr << "[RenderCore] the Direct3D 11 renderer did not start\n";
#else
        std::cerr << "[RenderCore] the Direct3D 12 renderer did not start\n";
#endif
        return false;
    }
    boot_step("device rest");

    if (!display_pictures_.initialize(renderer_.device(), start_frame)) {
        std::cerr << "[RenderCore] DisplayPictures::initialize failed\n";
        renderer_.shutdown();
        return false;
    }

    device_gate_.set_device(renderer_.device());
    if (!texture_store_.initialize(renderer_.device(), device_gate_)) {
        std::cerr << "[RenderCore] TextureStore::initialize failed\n";
        display_pictures_.shutdown();
        renderer_.shutdown();
        return false;
    }
    // Before the first picture, so a run that starts in Enhanced or Ray Traced makes each with its levels at once.
    texture_store_.follow_made_levels(get_render_config().enhanced_lighting || rt::rt_wanted());
    boot_step("frame reads and texture cache");

    registries_.initialize(renderer_.device(), device_gate_);
    registries_.set_textures(texture_store_);
    instance_blocks_.initialize(renderer_.device());
    display_blocks_.initialize(renderer_.device());
    pipelines_.initialize(renderer_.device(), renderer_.pipeline_root(), renderer_.pipeline_backend());
    boot_step("pipelines");
    cap_texture_packs();

    // The first start (no config.ini, and no back end chose for it; or --diagnostics first-start): a conservative height
    // now, for the window as it opened, and the one to keep measured in the first 3D scene against the window as it stays
    // (calibrate_first_start). Not in a benchmark (it sets every height itself; bench::start runs before this, with the
    // arguments).
    if (const RenderConfig chosen = get_render_config_chosen();
        ((render_config_first_start() && galaxy::ordinary_start()) || galaxy::diagnosing(galaxy::kDiagnoseFirstStart)) &&
        resolution_unchosen(chosen) && !galaxy::bench::running()) {
        calibration_ = {};
        calibration_.shared = device_unified_memory();
        calibration_.stage = 1u;
        arm_first_start(start_frame.width, start_frame.height);
    }

    initialized_ = true;
    stop_render_thread_ = false;
    render_chunks_in_flight_ = 0;
    present_chunks_in_flight_ = 0;
    render_thread_ = std::thread(&RenderCore::render_thread_main, this);
    if (::galaxy::diagnosing(::galaxy::kDiagnoseTelemetry)) {
        // --diagnostics telemetry: a publisher of the picture counts. It is optional: without memory or a thread for it
        // the game plays on with a line saying so.
        const auto counts = [this] {
            const DisplayPresentStats stats = display_present_stats();
            return galaxy::telemetry::Counts{
                pictures_made(),
                stats.new_pictures_shown,
                stats.presented,
                stats.pictures_shown_again,
                stats.last_presented_picture,
                stats.last_presented_frame_stamp,
                stats.last_presented_slot,
                picture_made_cadence_.published_last_sample_ns.load(std::memory_order_relaxed),
                new_picture_shown_cadence_.published_last_sample_ns.load(std::memory_order_relaxed)};
        };
        try {
            frame_telemetry_ = std::make_unique<galaxy::telemetry::Publisher>(
                counts, static_cast<std::uint64_t>(w), static_cast<std::uint64_t>(h), renderer_.frame_map().height);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "[telemetry] off: %s\n", error.what());
        }
    }
    return true;
}

void RenderCore::pump_messages() {
    if (initialized_) {
        renderer_.pump_messages();
    }
}

bool RenderCore::quit_requested() const noexcept {
    return initialized_ && renderer_.quit_requested();
}

std::uint64_t RenderCore::pictures_made() const noexcept {
    return stat_pictures_made_.load(std::memory_order_relaxed);
}

DisplayPresentStats RenderCore::display_present_stats() const noexcept {
    const std::uint64_t last_stamp =
        last_presented_display_stamp_.load(std::memory_order_relaxed);
    const std::uint64_t last_serial =
        last_presented_picture_.load(std::memory_order_relaxed);
    DisplayPresentStats stats{};
    stats.new_pictures_shown = stat_new_pictures_shown_.load(std::memory_order_relaxed);
    stats.last_presented_frame_stamp = last_stamp == ~std::uint64_t{0} ? 0u : last_stamp;
    stats.last_presented_picture = last_serial == ~std::uint64_t{0} ? 0u : last_serial;
    stats.last_presented_slot = last_presented_slot_.load(std::memory_order_relaxed);
    stats.presented = stat_presents_.load(std::memory_order_relaxed);
    stats.pictures_shown_again =
        stat_pictures_shown_again_.load(std::memory_order_relaxed);
    return stats;
}

void RenderCore::record_monotonic_cadence_sample(MonotonicCadenceAccumulator& accumulator) noexcept {
    const std::uint64_t now_ns = steady_now_ns();
    accumulator.published_last_sample_ns.store(now_ns, std::memory_order_relaxed);
    if (!accumulator.has_last_sample) {
        accumulator.has_last_sample = true;
        accumulator.last_sample_ns = now_ns;
        return;
    }
    const std::uint64_t interval_ns = now_ns >= accumulator.last_sample_ns ? now_ns - accumulator.last_sample_ns : 0u;
    accumulator.last_sample_ns = now_ns;
    if (::galaxy::diagnosing(::galaxy::kDiagnoseFrameTails)) {
        accumulator.tails.add(interval_ns, 1'000'000u);
    }
}

void RenderCore::reset_monotonic_cadence(MonotonicCadenceAccumulator& accumulator) noexcept {
    accumulator.tails.clear();
    accumulator.has_last_sample = false;
    accumulator.last_sample_ns = 0u;
    accumulator.published_last_sample_ns.store(0u, std::memory_order_relaxed);
}

namespace {

// The diagnostics lines' window: one line every two seconds.
constexpr std::uint64_t kDiagnosticsLineNs = 2'000'000'000u;

// After an snprintf into a buffer of N chars at `used`: the text's new length, kept inside the buffer when the line was
// cut short.
template <std::size_t N>
void put_text(const char (&)[N], std::size_t& used, int written) noexcept {
    if (written > 0) {
        used = std::min(used + static_cast<std::size_t>(written), N - 1u);
    }
}

}  // namespace

#if defined(_WIN32)
namespace {
// --diagnostics heaps: the process's heaps, each one's busy bytes and the block sizes holding the most. The walk locks
// each heap while it reads it, so it runs on a thread of its own (one walk at a time) and the present thread never
// waits for it.
void walk_heaps() {
    static std::atomic<bool> walking{false};
    if (walking.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    const auto walk = [] {
        const auto mb = [](std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
        std::vector<HANDLE> list(GetProcessHeaps(0, nullptr));  // as many as the process has
        const DWORD count = list.empty() ? 0u : std::min<DWORD>(GetProcessHeaps(static_cast<DWORD>(list.size()), list.data()), static_cast<DWORD>(list.size()));
        for (DWORD i = 0; i < count; ++i) {
            std::unordered_map<std::uint64_t, std::uint64_t> by_size;
            std::uint64_t busy = 0u;
            std::uint64_t free_bytes = 0u;
            HeapLock(list[i]);
            PROCESS_HEAP_ENTRY entry{};
            while (HeapWalk(list[i], &entry)) {
                if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) != 0) {
                    busy += entry.cbData;
                    if (entry.cbData != 0u) {  // a block of no bytes holds nothing
                        by_size[entry.cbData] += entry.cbData;
                    }
                } else if ((entry.wFlags & (PROCESS_HEAP_REGION | PROCESS_HEAP_UNCOMMITTED_RANGE)) == 0) {
                    free_bytes += entry.cbData;
                }
            }
            HeapUnlock(list[i]);
            if (busy < 1024u * 1024u) {
                continue;
            }
            std::vector<std::pair<std::uint64_t, std::uint64_t>> sizes(by_size.begin(), by_size.end());
            std::sort(sizes.begin(), sizes.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            std::fprintf(stderr, "[memory] heap %lu: busy %.1f, free %.1f, largest by size:", i, mb(busy), mb(free_bytes));
            for (std::size_t s = 0; s < sizes.size() && s < 14u; ++s) {
                std::fprintf(stderr, " %llux%llu", static_cast<unsigned long long>(sizes[s].first), static_cast<unsigned long long>(sizes[s].second / sizes[s].first));
            }
            std::fprintf(stderr, "\n");
        }
        walking.store(false, std::memory_order_release);
    };
    try {
        std::thread(walk).detach();
    } catch (const std::system_error&) {
        walking.store(false, std::memory_order_release);  // no thread: no walk this time
    }
}
}  // namespace
#endif

// --diagnostics memory: every ten seconds, what the renderer holds, in MB.
void RenderCore::trace_memory() {
    static galaxy::ClockInterval report{10'000};
    if (!::galaxy::diagnosing(::galaxy::kDiagnoseMemory) || !report.due()) {
        return;
    }
    const auto mb = [](std::uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); };
    std::fprintf(stderr, "[memory] meshes and slots %.1f, textures %.1f\n", mb(registries_.memory_bytes()),
                 mb(texture_store_.backend().heap_stats().used_bytes));
#if defined(_WIN32)
    if (::galaxy::diagnosing(::galaxy::kDiagnoseHeaps)) {
        walk_heaps();
    }
#endif
    [](auto& renderer) {
        if constexpr (requires { renderer.trace_rings(); }) {
            renderer.trace_rings();
        }
    }(renderer_);
}

// --diagnostics frame-tails: every two seconds, the intervals between pictures made and between new pictures first
// presented (the copy to the window and Present's return, not the panel's light), as percentile upper edges.
void RenderCore::report_frame_tail_window() noexcept {
    if (!::galaxy::diagnosing(::galaxy::kDiagnoseFrameTails)) {
        return;
    }
    const std::uint64_t now = new_picture_shown_cadence_.last_sample_ns;
    if (frame_tail_report_ns_ == 0u) {
        frame_tail_report_ns_ = now;
        return;
    }
    if (now - frame_tail_report_ns_ < kDiagnosticsLineNs) {
        return;
    }
    const std::uint64_t elapsed = now - frame_tail_report_ns_;
    frame_tail_report_ns_ = now;
    char line[1024];
    std::size_t used = 0u;
    put_text(line, used,
             std::snprintf(line, sizeof(line),
                           "[new-frame-tails] boundary=owned-display picture-copy-and-first-Present-return "
                           "physical-display-time=unmeasured window-ns=%llu",
                           static_cast<unsigned long long>(elapsed)));
    const std::pair<const char*, IntervalBins*> windows[] = {{"production", &picture_made_cadence_.tails},
                                                             {"first-present", &new_picture_shown_cadence_.tails}};
    for (const auto& [name, window] : windows) {
        IntervalBins& tails = *window;
        // The ladder of 1 ms bins shows the distribution's shape: even steps for a smooth process, plateaus for intervals
        // held to display refreshes. It means something only in a window of tens of intervals.
        put_text(
            line, used,
            std::snprintf(line + used, sizeof(line) - used,
                          " %s-intervals=%llu %s-mean-us=%llu %s-p95-upper-us=%llu %s-p99-upper-us=%llu %s-max-us=%llu"
                          " %s-pct-upper-us=%llu/%llu/%llu/%llu/%llu/%llu",
                          name, static_cast<unsigned long long>(tails.count), name,
                          static_cast<unsigned long long>(tails.mean() / 1000u), name,
                          static_cast<unsigned long long>(tails.upper_us(95u)), name,
                          static_cast<unsigned long long>(tails.upper_us(99u)), name,
                          static_cast<unsigned long long>(tails.largest / 1000u), name,
                          static_cast<unsigned long long>(tails.upper_us(5u)),
                          static_cast<unsigned long long>(tails.upper_us(10u)),
                          static_cast<unsigned long long>(tails.upper_us(25u)),
                          static_cast<unsigned long long>(tails.upper_us(50u)),
                          static_cast<unsigned long long>(tails.upper_us(75u)),
                          static_cast<unsigned long long>(tails.upper_us(90u))));
        tails.clear();
    }
    std::fprintf(stderr, "%s\n", line);
}

// --diagnostics pointer-latency: the first picture presented for a pad sample a list answered (render_frame stamps it),
// timed from when the controls took the sample; a line every two seconds with the window's percentiles.
void RenderCore::record_pointer_response(const DisplayTexture& texture) noexcept {
    if (!::galaxy::diagnosing(::galaxy::kDiagnosePointerLatency)) {
        return;
    }
    const PointerResponseStamp& stamp = texture.pointer_response;
    if (stamp.serial == 0u || stamp.selected_ns == 0u || stamp.drawn_ns == 0u ||
        (stamp.generation == last_response_.generation && stamp.serial <= last_response_.serial)) {
        return;
    }
    const std::uint64_t now = steady_now_ns();
    if (now < stamp.selected_ns || stamp.processed_ns < stamp.selected_ns || stamp.drawn_ns < stamp.processed_ns) {
        return;
    }
    last_response_ = stamp;
    pointer_latency_.add(now - stamp.selected_ns, 1'000'000u);
    if (stamp.acquisition_age_known) {
        pointer_acquisition_age_.add(stamp.acquisition_age_ms, 1u);
    }
    if (now - pointer_report_ns_ < kDiagnosticsLineNs) {
        return;
    }
    pointer_report_ns_ = now;
    // The age's bins are whole milliseconds: a bin's own number is its samples' age.
    const std::size_t age_bin = pointer_acquisition_age_.percentile_bin(95u);
    std::uint64_t age_p95 = 0u;
    if (age_bin == IntervalBins::kBins - 1u) {
        age_p95 = pointer_acquisition_age_.largest;
    } else if (age_bin < IntervalBins::kBins) {
        age_p95 = age_bin;
    }
    std::fprintf(
        stderr,
        "[mouse-response-latency] boundary=selected-pad-sample-to-first-marked-display picture-Present-return "
        "physical-display-time=unmeasured samples=%llu mean-us=%llu p50-upper-us=%llu p95-upper-us=%llu "
        "p99-upper-us=%llu max-us=%llu source-serial=%llu generation=%llu display-serial=%llu selected-ns=%llu "
        "processed-ns=%llu drawn-ns=%llu present-return-ns=%llu acquisition-age-clock=GetTickCount64-coarse-ms "
        "acquisition-age-samples=%llu acquisition-age-mean-ms=%llu acquisition-age-max-ms=%llu "
        "source-acquisition-age-known=%d source-acquisition-age-ms=%llu acquisition-age-p95-upper-ms=%llu "
        "present-moved-pictures=%llu\n",
        static_cast<unsigned long long>(pointer_latency_.count),
        static_cast<unsigned long long>(pointer_latency_.mean() / 1000u),
        static_cast<unsigned long long>(pointer_latency_.upper_us(50u)),
        static_cast<unsigned long long>(pointer_latency_.upper_us(95u)),
        static_cast<unsigned long long>(pointer_latency_.upper_us(99u)),
        static_cast<unsigned long long>(pointer_latency_.largest / 1000u),
        static_cast<unsigned long long>(stamp.serial), static_cast<unsigned long long>(stamp.generation),
        static_cast<unsigned long long>(texture.picture_number), static_cast<unsigned long long>(stamp.selected_ns),
        static_cast<unsigned long long>(stamp.processed_ns), static_cast<unsigned long long>(stamp.drawn_ns),
        static_cast<unsigned long long>(now), static_cast<unsigned long long>(pointer_acquisition_age_.count),
        static_cast<unsigned long long>(pointer_acquisition_age_.mean()),
        static_cast<unsigned long long>(pointer_acquisition_age_.largest), stamp.acquisition_age_known ? 1 : 0,
        static_cast<unsigned long long>(stamp.acquisition_age_ms), static_cast<unsigned long long>(age_p95),
        static_cast<unsigned long long>(present_moved_pictures_));
}

void RenderCore::note_picture_shown(
    const DisplayTexture& texture) noexcept {
    galaxy::timeline::record(galaxy::timeline::Event::DisplayPresented, texture.slot,
                         texture.picture_number);
    record_pointer_response(texture);
    last_presented_display_stamp_.store(
        texture.frame_stamp, std::memory_order_relaxed);
    last_presented_picture_.store(
        texture.picture_number, std::memory_order_relaxed);
    ++stat_presents_;
    pipelines_.picture_shown();
    if (texture.last_shown_number == texture.picture_number) {
        ++stat_pictures_shown_again_;
        return;
    }
    texture.last_shown_number = texture.picture_number;
    ++stat_new_pictures_shown_;
    record_monotonic_cadence_sample(new_picture_shown_cadence_);
    galaxy::bench::note_new_picture(new_picture_shown_cadence_.last_sample_ns);
    report_frame_tail_window();
    trace_memory();
}

// Producer (simulation thread): copies the frame and hands it to the render thread. Blocks only
// while the queue is full.
void RenderCore::render_frame(bool present_swap_chain, bool black, bool list_shows) {
    if (!initialized_) {
        return;
    }

    // Nothing to render: no list.
    const bool empty = producer_list_ == nullptr;
    if (empty) {
        if (present_swap_chain) {
            present_cached_display(black, true);
        } else {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            if (render_thread_error_ != nullptr) {
                std::exception_ptr error = render_thread_error_;
                render_thread_error_ = nullptr;
                std::rethrow_exception(error);
            }
        }
        return;
    }
    galaxy::timeline::record(galaxy::timeline::Event::SubmitBegin, 0u);
    FrameChunk chunk;
    chunk.aspect_word = ::galaxy::g_display_aspect_word.load(std::memory_order_acquire);
    // --diagnostics pointer-latency: the step's pointer sample this list shows, timed from when the controls took it; its
    // first picture answers it (record_pointer_response). Unmoved, the stamp stays and is not counted again.
    if (::galaxy::diagnosing(::galaxy::kDiagnosePointerLatency)) {
        PresentPointer step;
        if (read_present_pointer(kStepPointer, step) && step.sequence * kPointerSerialRoom != producer_pointer_response_.serial) {
            const std::uint64_t now_ns = steady_now_ns();
            producer_pointer_response_.serial = step.sequence * kPointerSerialRoom;
            producer_pointer_response_.generation = 1u;
            producer_pointer_response_.selected_ns = step.sampled_ns != 0u && step.sampled_ns <= now_ns ? step.sampled_ns : now_ns;
            producer_pointer_response_.processed_ns = now_ns;
            producer_pointer_response_.drawn_ns = now_ns;
        }
    }
    chunk.pointer_response = producer_pointer_response_;
    chunk.list = std::exchange(producer_list_, nullptr);
    if (chunk.list != nullptr) {
        galaxy::bench::note_frame_list(chunk.list->item_count);
        const auto hold = device_gate_.hold();
        chunk.device_epoch = device_gate_.epoch();
        // Registries first: a table taken here names textures whose work is taken too.
        chunk.registry_ops = registries_.take_ops();
        chunk.texture_ops = texture_store_.take_ops();
        chunk.list_asked_qpc = galaxy::qpc_now();
        chunk.list_step_qpc = step_moment_for(chunk.list_asked_qpc);
        chunk.shows = list_shows;
        chunk.generates = take_frame_generation_report();
    }
    chunk.prerecorded_movie = producer_movie_content_;
    chunk.movie_frame = producer_movie_frame_;
    chunk.present_swap_chain = present_swap_chain;
    chunk.black = black;
    chunk.present_asked_qpc = present_swap_chain ? galaxy::qpc_now() : 0;
    chunk.step_moment_qpc = present_swap_chain ? step_moment_for(chunk.present_asked_qpc) : 0;
    const RenderTimingConfig& timing = get_frame_timing_config();

    const std::size_t queue_depth_limit = timing.render_queue_depth;
    {
        std::unique_lock<std::mutex> lock(queue_mutex_);
        const auto queued_render_chunks = [this] {
            return static_cast<std::size_t>(
                std::count_if(
                    frame_queue_.begin(),
                    frame_queue_.end(),
                    [](const FrameChunk& queued) {
                        return !queued.present_only;
                    }));
        };
        const std::size_t stalled_depth_limit =
            std::max(queue_depth_limit, kStalledRenderQueueDepth);
        const GameWaitTimer game_wait{game_wait_qpc_};
        const galaxy::NamedWait waiting("a place in the render queue");
        bool queue_waited = false;  // a timeline event pair around the wait for room (QueueWaitBegin/End)
        for (;;) {
            if (stop_render_thread_ || render_thread_error_ != nullptr) {
                break;
            }
            const std::uint64_t now = steady_now_ns();
            const QueuePlace place = queue_place(queued_render_chunks(), queue_depth_limit, stalled_depth_limit,
                                                 render_work_started_ns_.load(std::memory_order_acquire), now,
                                                 kRenderStallNs);
            if (place.take) {
                break;
            }
            if (!queue_waited && galaxy::timeline::recording()) {
                queue_waited = true;
                galaxy::timeline::record(galaxy::timeline::Event::QueueWaitBegin, queued_render_chunks(), queue_depth_limit);
            }
            // ST1: never an unbounded wait: a render thread that stopped without a word is seen at the next slice
            // (the loop's first check), and a moment already past (a slow wake) is no huge unsigned wait.
            queue_space_cv_.wait_for(lock, std::chrono::nanoseconds(queue_wait_ns(place.until_ns, now, kQueueWaitSliceNs)));
        }
        if (queue_waited) {
            galaxy::timeline::record(galaxy::timeline::Event::QueueWaitEnd);
        }
        if (render_thread_error_ != nullptr) {
            // Rethrow the render thread's failure here rather than leave a frozen display.
            std::exception_ptr error = render_thread_error_;
            render_thread_error_ = nullptr;
            std::rethrow_exception(error);
        }
        if (stop_render_thread_) {
            return;
        }
        chunk.order = ++submit_order_;
        frame_queue_.push_back(std::move(chunk));
    }
    queue_cv_.notify_one();
    galaxy::timeline::record(galaxy::timeline::Event::SubmitEnd, 0u, 0u);
}

void RenderCore::render_work_begins() noexcept {
    render_work_started_ns_.store(steady_now_ns(), std::memory_order_release);
    galaxy::host::perf_hint_busy(true);
}

void RenderCore::render_work_ends() noexcept {
    render_work_started_ns_.store(0u, std::memory_order_release);
    galaxy::host::perf_hint_busy(false);
}

void RenderCore::finish_pictures_here() {
    try {
        renderer_.finish_pictures();
    } catch (const std::exception& error) {
        std::cerr << "[render] the pictures at exit: " << error.what() << '\n';
    } catch (...) {
        std::cerr << "[render] the pictures at exit: an unknown error\n";
    }
    pictures_finish_asked_.store(false, std::memory_order_relaxed);
    {
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        pictures_finished_ = true;
    }
    pictures_finished_cv_.notify_all();
}

bool RenderCore::finish_pictures(std::chrono::milliseconds limit) {
    if (!initialized_) {
        return true;
    }
    if (render_thread_.get_id() == std::this_thread::get_id()) {
        pictures_finish_asked_.store(true, std::memory_order_relaxed);
        finish_pictures_here();
        return true;
    }
    std::unique_lock<std::mutex> lock(queue_mutex_);
    if (!render_thread_.joinable() || stop_render_thread_ || render_thread_error_ != nullptr) {
        return false;
    }
    pictures_finished_ = false;
    pictures_finish_asked_.store(true, std::memory_order_release);
    queue_cv_.notify_all();
    return pictures_finished_cv_.wait_for(lock, limit, [this] { return pictures_finished_; });
}

bool RenderCore::save_pipelines_at_exit(std::chrono::milliseconds limit) {
    if (!initialized_) {
        return true;
    }
    struct Answer {
        std::mutex lock;
        std::condition_variable done;
        bool ended = false, devices_ended = false;
        std::size_t bytes = 0u;
    };
    try {
        const auto until = std::chrono::steady_clock::now() + limit;
        const auto answer = std::make_shared<Answer>();  // outlives a wait given up
        std::thread([this, answer] {
            const auto hold = device_gate_.hold();  // never beside a card's remake, which lets the cache go
            const std::size_t bytes = pipelines_.save();
            {
                const std::lock_guard<std::mutex> guard(answer->lock);
                answer->bytes = bytes;
                answer->ended = true;
                answer->done.notify_all();
            }
#if defined(NEBULA_GPU_VULKAN)
            // A lost device still at rest, or in its end, ends here: the process goes without the renderer's shutdown. Under
            // the gate, as no remake hands another one over meanwhile.
            vk::Context::get().join_retired();
#endif
            const std::lock_guard<std::mutex> guard(answer->lock);
            answer->devices_ended = true;
            answer->done.notify_all();
        }).detach();
        std::unique_lock<std::mutex> wait(answer->lock);
        if (!answer->done.wait_until(wait, until, [&] { return answer->ended; })) {
            return false;
        }
        if (!answer->done.wait_until(wait, until, [&] { return answer->devices_ended; })) {
            std::fprintf(stderr, "[render] a lost device had not ended when the game did\n");  // a compile cannot be cut short
        }
        if (answer->bytes != 0u) {
            std::fprintf(stderr, "[pipelines] cache %zu bytes written at the end of the run\n", answer->bytes);
        }
        return true;
    } catch (...) {
        return false;  // no thread, no memory: the next start makes them again
    }
}

void RenderCore::wait_for_render_idle() {
    if (!initialized_) {
        return;
    }

    const GameWaitTimer game_wait{game_wait_qpc_};
    const galaxy::NamedWait waiting("the render thread's end of work");
    std::unique_lock<std::mutex> lock(queue_mutex_);
    queue_space_cv_.wait(lock, [this] {
        return stop_render_thread_ ||
               render_thread_error_ != nullptr ||
               (frame_queue_.empty() &&
                render_chunks_in_flight_ == 0u &&
                present_chunks_in_flight_ == 0u);
    });
    if (render_thread_error_ != nullptr) {
        std::exception_ptr error = render_thread_error_;
        render_thread_error_ = nullptr;
        std::rethrow_exception(error);
    }
}


// A perspective draw in the temporal scene: the clip-space offset that moves
// the image by the scene jitter in render pixels at this draw's viewport.
// The first such draw also supplies the camera planes and field of view.
SceneView RenderCore::scene_depth_view(const core::ViewProjection& projection, const ScaledViewport& viewport) const {
    // walk_view: the clip z is the host's (1 at the near plane, 0 at the far one) times (1 - 1e-7).
    constexpr float kFarEps = 1.0f - 1e-7f;
    SceneView view{};
    view.projection = {projection.matrix[0][0], projection.x_offset(), projection.matrix[1][1], projection.y_offset()};
    // The scene's depth is drawn with the temporal upscaler's jitter (clip x + jx w, so the
    // projection's x offset B becomes B - jx; y likewise). Passes rebuild every sample's position from that depth, so
    // the view carries the jitter too, or each sample would land up to half a pixel off its surface.
    if (temporal_scene_) {
        const float width = viewport.width;
        const float height = viewport.height;
        if (width > 0.0f && height > 0.0f) {
            view.projection[1] -= 2.0f * scene_jitter_px_[0] / width;
            view.projection[3] -= -2.0f * scene_jitter_px_[1] / height;
            view.jitter = {scene_jitter_px_[0], scene_jitter_px_[1]};
        }
    }
    view.z_scale = projection.matrix[2][2] * kFarEps;
    view.z_offset = projection.matrix[2][3] * kFarEps;
    view.viewport = {viewport.x, viewport.y, viewport.width, viewport.height};
    view.min_depth = viewport.min_depth;
    view.max_depth = viewport.max_depth;
    return view;
}

ScheduleSettings RenderCore::ScheduleView::settings() const {
    const RenderConfig cfg = get_render_config();
    return {present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, core_.renderer_.display_refresh_hz()),
            cfg.vsync_interval != 0u};
}

bool RenderCore::ScheduleView::vblank_grid(std::int64_t& vblank, std::int64_t& period) const {
    return pictures_on_refreshes(core_.renderer_.swap_queue()) && core_.renderer_.vblank_grid(vblank, period);
}

// The renderer's answer (render/variable_refresh.h); its refresh is then the cap it holds the display under. While the
// presents' proof runs, the slots follow the pacer's clock at the probe rate in the same way.
bool RenderCore::ScheduleView::variable_refresh(double& cap) const {
    const double probe = g_refresh_probe_hz.load(std::memory_order_relaxed);
    if (probe > 1.0) {
        cap = probe;
        return true;
    }
    const bool variable = g_variable_refresh.load(std::memory_order_relaxed);
    cap = variable ? core_.renderer_.display_refresh_hz() : 0.0;
    return variable;
}

// A variable display, or a tearing queue (VSync off), where the display shows a present where it lands: the game cannot
// tell there whether the display is variable (the presents' proof needs VSync), and needs not, unless it proved it fixed
// before. Not while the proof holds the presents, and not on Android, whose variable refresh still lands each picture on
// the panel's vsync grid.
bool RenderCore::ScheduleView::shows_when_presented() const {
#if defined(__ANDROID__)
    return false;
#else
    if (g_refresh_probe_hz.load(std::memory_order_relaxed) > 1.0) {
        return false;
    }
    return g_variable_refresh.load(std::memory_order_relaxed) ||
           (!pictures_on_refreshes(core_.renderer_.swap_queue()) &&
            static_cast<RefreshKind>(g_refresh_kind.load(std::memory_order_relaxed)) != RefreshKind::kFixed);
#endif
}

double RenderCore::ScheduleView::generated_gpu_ms() const {
    return core_.renderer_.interpolation_gpu_cost_ms();
}

bool RenderCore::ScheduleView::temporal_upscaling() const {
    return core_.renderer_.temporal_interpolation();
}

void RenderCore::ScheduleView::suspend_temporal_upscaling(double generated_ms) {
    core_.renderer_.suspend_temporal_interpolation(generated_ms);
}

void RenderCore::ScheduleView::reset_generated_gpu_ms() {
    core_.renderer_.reset_generated_gpu_ema();
}

bool RenderCore::ScheduleView::benchmark() const {
    return galaxy::bench::uncapped();  // a run as played keeps play's schedule
}

bool RenderCore::ScheduleView::tracing() const {
    return ::galaxy::diagnosing(::galaxy::kDiagnosePresentStats);
}

// The renderer's display model (frame_schedule.h DisplayModel), where its platform answers; only where pictures show
// whole from a refresh on (a tearing swap chain shows them where they land).
bool RenderCore::ScheduleView::display_time(std::int64_t present, std::int64_t& shown) const {
    shown = 0;
    return pictures_on_refreshes(core_.renderer_.swap_queue()) && core_.renderer_.display_time(present, shown);
}

bool RenderCore::ScheduleView::last_shown(ShownPicture& picture) {
    return core_.renderer_.take_shown(picture);
}

unsigned RenderCore::ScheduleView::present_queue() const {
    return core_.renderer_.present_queue();
}

bool RenderCore::ScheduleView::queue_time(std::int64_t present, std::int64_t& shown) const {
    shown = 0;
    return pictures_on_refreshes(core_.renderer_.swap_queue()) && core_.renderer_.queue_time(present, shown);
}

// Dynamic resolution as the renderer last drew (dynamic_resolution.h publishes it each scene picture).
bool RenderCore::ScheduleView::resolution(unsigned& sixteenths, unsigned& floor) const {
    sixteenths = g_resolution_sixteenths.load(std::memory_order_relaxed);
    floor = g_resolution_floor.load(std::memory_order_relaxed);
    return floor < 16u;
}

void RenderCore::ScheduleView::set_resolution_budget(double budget_ms) {
    g_resolution_budget_ms.store(budget_ms, std::memory_order_relaxed);
    g_target_missed.store(budget_ms > 0.0 && core_.schedule_.target_missed(), std::memory_order_relaxed);
    g_picture_gpu_ms.store(budget_ms > 0.0 ? generated_gpu_ms() : 0.0, std::memory_order_relaxed);
}

double RenderCore::ScheduleView::thermal_headroom() const {
    return ::galaxy::host::thermal_headroom();
}

double RenderCore::ScheduleView::thermal_ahead() const {
    return ::galaxy::host::thermal_headroom_ahead();
}

double RenderCore::ScheduleView::thermal_light() const {
    return ::galaxy::host::thermal_light_headroom();
}

bool RenderCore::ScheduleView::ready_tight(double& share) const {
    return core_.renderer_.ready_tight(share);
}

bool RenderCore::ScheduleView::late_presents(unsigned& late) {
    return core_.renderer_.take_late_presents(late);
}

bool RenderCore::ScheduleView::late_arbiter() const {
    return ::galaxy::diagnosing(::galaxy::kDiagnoseArbiterLate);
}

int RenderCore::ScheduleView::game_mode() const {
    return g_game_mode.load(std::memory_order_relaxed);
}

bool RenderCore::ScheduleView::battery_ignored() const {
    return ::galaxy::diagnosing(::galaxy::kDiagnoseBatteryIgnored);
}

void RenderCore::ScheduleView::set_resolution_ceiling(unsigned sixteenths) {
    g_resolution_ceiling.store(sixteenths, std::memory_order_relaxed);
}

bool RenderCore::ScheduleView::old_governors() const {
    return ::galaxy::diagnosing(::galaxy::kDiagnoseOldGovernors);
}

void RenderCore::start_interp_sequence(ListEntry& entry, std::int64_t arrived, std::int64_t step) {
    // A list before the waiting one began: that one begins now, replacing the playing one, whose frame is shown first
    // when nothing of it was.
    const std::int64_t now = galaxy::qpc_now();
    if (const SchedulePicture unseen = schedule_.show_unseen(now); unseen.kind != SchedulePicture::Kind::None) {
        show_interp_picture(unseen, now, false);
    }
    begin_waiting_interp_sequence();
    schedule_.start(galaxy::qpc_now(), arrived, step, interp_stopping_);
    if (schedule_.waiting()) {
        interp_next_entry_ = &entry;
    } else {
        interp_entry_ = &entry;
    }
}

void RenderCore::begin_waiting_interp_sequence() {
    if (!schedule_.waiting()) {
        return;
    }
    supersede_interp_sequence();
    interp_entry_ = std::exchange(interp_next_entry_, nullptr);
    schedule_.begin_waiting(galaxy::qpc_now());
}

void RenderCore::end_interp_sequences() {
    begin_waiting_interp_sequence();
    supersede_interp_sequence();
}

// The next frame's sequence replaces this one before its real frame (at rates that are not multiples of 60 that is the
// normal end: the next frame's generated frames continue from t = 0, its predecessor's image).
void RenderCore::supersede_interp_sequence() {
    if (!schedule_.supersede()) {
        return;
    }
    // What it writes, later frames read: its own time is walked, unseen. The temporal history goes on through it: its
    // motion from the picture shown last, and the next sequence's (whose frame before is this one) from it.
    ListEntry& entry = *interp_entry_;
    walk_frame(entry, interp_walk_time(entry, 1.0f, false), false);
    note_interp_walked(entry, 1.0f);
}

bool RenderCore::overlay_idle_presents() const noexcept {
    static const std::int64_t frequency = galaxy::qpc_frequency();
    return (native_settings_overlay_visible() || home_menu_visible()) && !schedule_.busy() &&
           (schedule_.unbounded() || (schedule_.still_period() > 0 && schedule_.still_period() * 61 < frequency));
}

bool RenderCore::may_hold_picture() const {
    // Frame generation makes pictures between any two presents, the benchmark counts them, and a test's fixed steps have no
    // real time.
    return schedule_view_.shows_when_presented() && !galaxy::bench::running() && !frame_generation_running() &&
           (galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) == 0u;
}

bool RenderCore::picture_load_under_way() noexcept {
    // Not told (-1) is the start: the game has run no step yet. The present gate is out of play before the first picture
    // of a scene (the start's preparation screen, where the pipeline workers hold the game up) and while a load waits
    // for its pipelines.
    return g_scene_loading.load(std::memory_order_relaxed) != 0 || g_screen_covered.load(std::memory_order_relaxed) == 1 ||
           g_load_end_pending.load(std::memory_order_relaxed) == 1 || !core::gPresentGate.in_play();
}

std::int64_t RenderCore::held_picture_period() const {
    double rate = schedule_view_.settings().present_rate;
    double cap = 0.0;
    (void)schedule_view_.variable_refresh(cap);
    if (!std::isfinite(rate)) rate = renderer_.display_refresh_hz();
    if (cap > 1.0) rate = std::min(rate, cap);
    return rate > 1.0 ? std::llround(static_cast<double>(galaxy::qpc_frequency()) / rate) : 0;
}

void RenderCore::hold_picture_on_thread() {
    if (black_shown_) {
        black_shown_ = false;
        (void)present_black_picture(false);
    } else {
        present_cached_display_on_thread(false, false, last_presented_slot_.load(std::memory_order_relaxed));
    }
}

// Render thread: the last part of the wait to a present slot (at most about 2 ms, after the coarse wait), ended on the
// slot's moment: a timer woken late would present the picture late for the moment it shows. Where the display holds
// the picture to the time its present asks (FRAME-MODEL 2.16 target 4), the timer's lateness only takes from the
// display lead, which follows the pictures shown: no closing spin. --diagnostics slot-spin keeps the spin there too
// (the old path, for the before measure).
void RenderCore::interp_wait_until(std::int64_t due_qpc, bool held) {
    galaxy::PreciseWait& wait = galaxy::PreciseWait::for_this_thread();
    if (held && !galaxy::diagnosing(galaxy::kDiagnoseSlotSpin)) {
        wait.until_held(due_qpc);
    } else {
        wait.until(due_qpc);
    }
}

namespace {

// The game time a picture shows, on the step clock: t steps on from the moment its frame's step began (t = 1: the
// frame itself), or when that moment is unknown, the moment the picture is asked for.
std::int64_t content_moment_qpc(std::int64_t step_qpc, double t, std::int64_t asked_qpc) {
    static const double period = static_cast<double>(galaxy::qpc_frequency()) / kGameStepRate;
    return step_qpc != 0 ? step_qpc + static_cast<std::int64_t>(std::llround(t * period)) : asked_qpc;
}

// The planted pacing fault (--diagnostics pace-fault, render/pace_fault.h): the render thread sleeps four refreshes of
// the display once every 2 s, from 2 s after its first loop, and logs each firing with its count. Render thread only.
galaxy::PaceFaultPlant g_pace_fault;

void plant_pace_fault(double refresh_hz) {
    const std::int64_t frequency = galaxy::qpc_frequency();
    const std::int64_t from = galaxy::qpc_now();
    const galaxy::PaceFaultFiring firing = g_pace_fault.take(from, frequency, refresh_hz);
    if (firing.number == 0) {
        return;
    }
    std::this_thread::sleep_for(std::chrono::nanoseconds(firing.sleep_ns));
    std::fprintf(stderr, "[pace-fault] firing %u: asked %.1f ms (%d refreshes at %.2f Hz), slept %.1f ms\n", firing.number,
                 static_cast<double>(firing.sleep_ns) / 1e6, galaxy::kPaceFaultRefreshes, firing.refresh_hz,
                 1e3 * static_cast<double>(galaxy::qpc_now() - from) / static_cast<double>(frequency));
}

// The planted GPU ramp (--diagnostics gpu-ramp, G10.6's proofs): each picture costs the render thread more, from nothing
// to kGpuRampMostMs at the whole render size over kGpuRampSeconds, then from nothing again; the cost is the resolution's
// area times that, so a lower resolution answers it as it answers a heavier scene. A spin, not a sleep: a sleep's wake
// is the timer's, not the cost asked. Render thread only.
std::int64_t g_gpu_ramp_from_qpc = 0;

void plant_gpu_ramp() {
    const std::int64_t frequency = galaxy::qpc_frequency();
    const std::int64_t now = galaxy::qpc_now();
    if (g_gpu_ramp_from_qpc == 0) g_gpu_ramp_from_qpc = now;
    const double seconds = static_cast<double>(now - g_gpu_ramp_from_qpc) / static_cast<double>(frequency);
    const double share = std::fmod(seconds, ::galaxy::kGpuRampSeconds) / ::galaxy::kGpuRampSeconds;
    const double side = static_cast<double>(std::min(g_resolution_sixteenths.load(std::memory_order_relaxed), 16u)) / 16.0;
    const double cost_ms = ::galaxy::kGpuRampMostMs * share * side * side;
    const std::int64_t until = now + static_cast<std::int64_t>(cost_ms * static_cast<double>(frequency) / 1000.0);
    while (galaxy::qpc_now() < until) {
    }
}

}  // namespace

// The game's 60 on a display that cannot show it evenly (brief AD point 3), once the display's kind is known (the system's
// answer or the presents' proof, g_refresh_kind): where the display has an even rate of its own (g_even_refresh_hz;
// Android's activity asks for it, DisplayRate.modeFor) it is given a while to take it, and on a first start whose display does not take it the frame rate becomes the
// display's own (first_start.h EvenRate). That is saved as the first start's height is: the player's setting then, shown on
// the menu and theirs to change. A rate the player chose before (config.ini) is never changed.
void RenderCore::choose_even_first_rate() {
    const bool first = render_config_first_start();
    const double even_hz = g_even_refresh_hz.load(std::memory_order_relaxed);
    if (!galaxy::ordinary_start() || galaxy::bench::running() || (!first && !(even_hz > 1.0))) {
        even_rate_done_ = true;
        return;
    }
    const double hz = renderer_.display_refresh_hz();
    const float before = get_render_config_chosen().max_fps;
    const bool was_asking = even_rate_.asking();
    even_rate_done_ = choose_even_rate(
        even_rate_,
        {.first_start = first, .hz = hz, .kind = static_cast<RefreshKind>(g_refresh_kind.load(std::memory_order_relaxed)),
         .even_hz = even_hz, .now_ns = galaxy::qpc_to_ns(galaxy::qpc_now())},
        calibration_.stage != 0u, [](const RenderConfig& chosen) { set_render_config(chosen); },
        [] { (void)save_render_config_to_file(); });
    if (even_rate_.asking() && !was_asking) {
        std::fprintf(stderr, "[display] %.2f Hz, a fixed refresh 60 is uneven on: %.2f asked for\n", hz, even_hz);
    } else if (was_asking && !even_rate_.asking()) {
        std::fprintf(stderr, "[display] %.2f Hz still, %.2f not taken: no longer asked for\n", hz, even_hz);
    }
    if (get_render_config_chosen().max_fps != before) {
        if (calibration_.stage != 0u) {
            calibration_.armed.max_fps = 0.0f;  // the calibration's own copy: not a change of the player's
        }
        std::fprintf(stderr, "[settings] first start: %.2f Hz, a fixed refresh 60 is uneven on: frame rate the display's own "
                     "(in-between pictures)\n", hz);
    }
}

void RenderCore::advance_interp_sequence(bool flush) {
    const std::int64_t now = galaxy::qpc_now();
    SchedulePicture picture = schedule_.next(now, flush);
    if (picture.kind == SchedulePicture::Kind::Begin) {
        // The slot has reached the waiting sequence's reference.
        begin_waiting_interp_sequence();
        picture = schedule_.next(now, flush);
    }
    if (picture.kind == SchedulePicture::Kind::None || picture.kind == SchedulePicture::Kind::Begin) {
        note_schedule_stall(now);
        return;
    }
    show_interp_picture(picture, now, flush);
}

// Draws and presents the picture the schedule gave at `now`.
void RenderCore::show_interp_picture(const SchedulePicture& picture, std::int64_t now, bool flush) {
    interp_picture_qpc_ = now;
    const std::int64_t slot = picture.slot;
    const double t = picture.t;
    const std::int64_t step_qpc = schedule_.sequence().step_qpc;
    const auto content_moment = [&](double shown) {
        if (interp_entry_ != nullptr && interp_entry_->data.list != nullptr) {
            galaxy::timeline::record_at(galaxy::timeline::Event::ContentTime, static_cast<std::uint64_t>(slot),
                                        interp_entry_->data.list->game_frame,
                                        static_cast<std::uint64_t>(std::llround(std::min(shown, 1.0) * 1e6)));
        }
    };
    if (picture.kind == SchedulePicture::Kind::Generated) {
        content_moment(t);
        const auto start = std::chrono::steady_clock::now();
        const OwnWork work;
        // The picture shows the slot's moment (a vblank where they are timed): presentation times show it there.
        set_picture_moment(slot);
        galaxy::pacing::describe(slot, content_moment_qpc(step_qpc, t, slot), step_qpc, true);
        const bool presented = render_generated_frame(static_cast<float>(t));
        set_picture_moment(0);
        skip_slot_for_depth();
        const std::uint64_t spent = work.spent(galaxy::qpc_now());
        interp_cpu_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (presented) {
            ++interp_presented_;
            note_present_vblank(slot);
        } else {
            ++interp_failed_;
        }
        schedule_.generated_drawn(spent, presented);
        report_interp_stats();
        return;
    }
    if (!flush) content_moment(1.0);
    interp_presenting_real_ = true;
    set_picture_moment(flush ? 0 : slot);
    {
        const std::int64_t asked = flush ? now : slot;
        galaxy::pacing::describe(asked, content_moment_qpc(step_qpc, 1.0, asked), step_qpc, false);
    }
    render_generated_frame(1.0f);
    set_picture_moment(0);
    note_present_vblank(slot);
    interp_presenting_real_ = false;
    ++interp_sequences_;
    report_interp_stats();
}

// A list came and the schedule gave no picture for half a second or more (G10.5m item 3: under a planted GPU load the
// game went on and no picture was presented for up to 16 s): one line a second while it lasts, with what holds it.
void RenderCore::note_schedule_stall(std::int64_t now) {
    const std::int64_t frequency = galaxy::qpc_frequency();
    if (interp_picture_qpc_ == 0 || now - interp_picture_qpc_ < frequency / 2 || now - interp_stall_said_qpc_ < frequency) {
        return;
    }
    interp_stall_said_qpc_ = now;
    const ScheduleSequence& sequence = schedule_.sequence();
    const auto ms = [frequency](std::int64_t ticks) { return static_cast<double>(ticks) * 1000.0 / static_cast<double>(frequency); };
    std::fprintf(stderr, "[schedule] no picture for %.0f ms: slot due in %.1f ms (shown at +%.1f), lead %.1f ms, slot %.2f ms, "
                 "playing %d (generated %u, shown %u, reference %+.1f ms, t %.3f), waiting %d, k cap %u\n",
                 ms(now - interp_picture_qpc_), ms(schedule_.slot_due() - now), ms(schedule_.slot_shown() - now),
                 ms(schedule_.display_lead()), ms(schedule_.slot_period()), sequence.active ? 1 : 0, sequence.generated,
                 sequence.next, ms(sequence.frame_qpc - now), schedule_.slot_t(), schedule_.waiting() ? 1 : 0,
                 schedule_.gpu_cap());
}

// The presentation times lower their depth by one picture fewer (PresentSlots::take_skip): the next slot is skipped,
// so the picture after this one shows a vsync after it and a vsync sooner after its moment.
void RenderCore::skip_slot_for_depth() {
    if (renderer_.take_present_skip()) {
        schedule_.skip_slot();
    }
}

// A present while interpolating: the vblank interval it was issued in, against the one before (0: two in one
// interval, one of them never shown on its own; 2 or more at one present a vblank: a refresh shown twice), and the
// time from its slot to the vblank ending that interval. The picture shows its slot's moment, so with even motion
// that time stays the same; its spread is the motion's unevenness on the display.
void RenderCore::note_present_vblank(std::int64_t slot) {
    const bool trace = ::galaxy::diagnosing(::galaxy::kDiagnosePresentStats);
    std::int64_t vblank = 0;
    std::int64_t period = 0;
    if (!trace || !renderer_.vblank_grid(vblank, period)) {
        return;
    }
    const std::int64_t now = galaxy::qpc_now();
    const std::int64_t start = vblank + static_cast<std::int64_t>(
        std::floor(static_cast<double>(now - vblank) / static_cast<double>(period))) * period;
    if (interp_last_present_vblank_ != 0) {
        const std::int64_t steps = std::llround(static_cast<double>(start - interp_last_present_vblank_) /
                                                static_cast<double>(period));
        ++interp_vblank_steps_[static_cast<std::size_t>(std::clamp<std::int64_t>(steps, 0, 3))];
    }
    interp_last_present_vblank_ = start;
    static const double frequency = static_cast<double>(galaxy::qpc_frequency());
    const double slot_to_vblank_ms = static_cast<double>(start + period - slot) * 1000.0 / frequency;
    if (interp_slot_to_vblank_samples_++ == 0u) {
        interp_slot_to_vblank_min_ms_ = slot_to_vblank_ms;
        interp_slot_to_vblank_max_ms_ = slot_to_vblank_ms;
    }
    interp_slot_to_vblank_min_ms_ = std::min(interp_slot_to_vblank_min_ms_, slot_to_vblank_ms);
    interp_slot_to_vblank_max_ms_ = std::max(interp_slot_to_vblank_max_ms_, slot_to_vblank_ms);
}

// A game frame presented while interpolating, without generated frames: why.
void RenderCore::note_interp_real_present() {
    schedule_.note_step(galaxy::qpc_now(), game_wait_qpc_.load(std::memory_order_relaxed));
    ++interp_real_only_[native_settings_overlay_visible() ? 0u : 1u];
    report_interp_stats();
}

void RenderCore::report_interp_stats() {
    const bool trace = ::galaxy::diagnosing(::galaxy::kDiagnosePresentStats);
    if (!trace) {
        return;
    }
    static const std::int64_t frequency = galaxy::qpc_frequency();
    const std::int64_t now = galaxy::qpc_now();
    if (interp_stats_qpc_ == 0) interp_stats_qpc_ = now;
    if (now - interp_stats_qpc_ < 2 * frequency) {
        return;
    }
    const double rows_us = stat_rows_walks_ != 0u ? static_cast<double>(std::exchange(stat_rows_qpc_, 0u)) * 1e6 /
                                                        static_cast<double>(frequency) /
                                                        static_cast<double>(std::exchange(stat_rows_walks_, 0u))
                                                  : 0.0;
    double gpu_ms = 0.0;
    std::uint64_t gpu_samples = 0u;
    renderer_.take_generated_gpu_ms(gpu_ms, gpu_samples);
    const double seconds = static_cast<double>(now - interp_stats_qpc_) / static_cast<double>(frequency);
    const double presented = static_cast<double>(interp_presented_);
    std::uint64_t real_only = 0u;
    for (const std::uint64_t count : interp_real_only_) real_only += count;
    std::ostringstream message;
    const ScheduleCounts counts = schedule_.take_counts();
    message << "[interp-stats] generated-per-frame=" << schedule_.configured()
            << " sequences=" << interp_sequences_
            << " presented-hz=" << presented / seconds
            << " dropped=" << interp_dropped_
            << " late-slots=" << counts.late_slots
            << " waited-slots=" << counts.waited_slots
            << " vblank-steps=" << interp_vblank_steps_[0] << '/' << interp_vblank_steps_[1] << '/'
            << interp_vblank_steps_[2] << '/' << interp_vblank_steps_[3]
            << " slot-to-vblank-ms=" << interp_slot_to_vblank_min_ms_ << '/' << interp_slot_to_vblank_max_ms_
            << " superseded=" << counts.superseded
            << " started=" << counts.started
            << " lists-skipped=" << interp_lists_skipped_
            << " presents-during-sequence=" << interp_present_skipped_
            << " failed=" << interp_failed_
            << " history-resets=" << counts.history_resets << " shot-resets=" << picture_continuity_.resets()
            << " history-carried=" << counts.history_carried
            << " clock-steps=" << counts.clock_steps
            << " real-only=" << real_only
            << " (overlay=" << interp_real_only_[0] << " other=" << interp_real_only_[1] << ")"
            << " motion(camera-cuts/game-cuts/teleports/flips)=" << pairing_.camera_cuts << '/' << pairing_.game_cuts << '/'
            << pairing_.teleports << '/' << pairing_.flips
            << " wall-ms-per-generated=" << (interp_presented_ != 0u ? interp_cpu_ms_ / presented : 0.0)
            << " gpu-ms-per-generated=" << (gpu_samples != 0u ? gpu_ms / static_cast<double>(gpu_samples) : 0.0)
            << " gpu-generated-cap=" << generated_cap_text(schedule_.gpu_cap())
            << " cadence-generated-cap=" << generated_cap_text(schedule_.cadence_cap())
            << " cadence-drops=" << counts.cadence_drops
            << " game-fps=" << schedule_.game_fps()
            << " step-delay-ms(now/max)=" << static_cast<double>(schedule_.delay_qpc()) * 1000.0 / static_cast<double>(frequency)
            << '/' << counts.delay_ms_max
            << " capped-sequences=" << counts.gpu_capped
            << " generated-gpu-ema-ms=" << renderer_.generated_gpu_ema_ms()
            << " scene-gpu-ema-ms=" << renderer_.interpolation_gpu_cost_ms()
            << " rows-us-per-walk=" << rows_us
            << " pose-jobs(jobs/missed-walks)=" << std::exchange(stat_compose_jobs_, 0u) << '/'
            << std::exchange(stat_compose_missed_walks_, 0u)
            << " items-culled=" << std::exchange(stat_items_culled_, 0u)
            << " draws-no-pipeline=" << std::exchange(stat_draws_no_pipeline_, 0u)
            << " passes(recorded/replayed)=" << std::exchange(stat_recorded_passes_, 0u) << '/'
            << std::exchange(stat_replayed_passes_, 0u)
            << " replay-check(checked/differed)=" << replay_checked_ << '/' << replay_differed_
            << " pipelines(made/pending/missed/failed)=" << pipelines_.created() << '/' << pipelines_.pending() << '/'
            << pipelines_.misses() << '/' << pipelines_.failures()
            << " ring-peak-kb(v/i/c/m)="
            << renderer_.vertex_ring().take_peak_bytes_per_frame() / 1024u << '/'
            << renderer_.index_ring().take_peak_bytes_per_frame() / 1024u << '/'
            << renderer_.constant_ring().take_peak_bytes_per_frame() / 1024u << '/'
            << renderer_.matrix_ring().take_peak_bytes_per_frame() / 1024u
            << " measured-presents-hz=" << renderer_.measured_present_hz() << '\n';
    if (coverage_lists_ != 0u) {
        message << "[interp-coverage] lists=" << coverage_lists_ << " category:items/new/missed/ring-at-b/discrete";
        for (std::size_t c = 0; c < coverage_.size(); ++c) {
            const CoverageCount& count = coverage_[c];
            if (count.new_items + count.ring_at_b + count.discrete == 0u) {
                continue;
            }
            message << ' ' << (c >= NEBULA_CATEGORY_DRAW ? "draw" : "") << (c >= NEBULA_CATEGORY_DRAW ? c - NEBULA_CATEGORY_DRAW : c)
                    << ':' << count.items << '/' << count.new_items << '/' << count.missed << '/' << count.ring_at_b << '/'
                    << count.discrete;
        }
        message << '\n';
    }
    std::cerr << message.str();
    interp_presented_ = 0u;
    interp_dropped_ = 0u;
    interp_vblank_steps_ = {};
    interp_slot_to_vblank_samples_ = 0u;
    interp_lists_skipped_ = 0u;
    interp_present_skipped_ = 0u;
    interp_failed_ = 0u;
    interp_sequences_ = 0u;
    interp_real_only_ = {};
    interp_cpu_ms_ = 0.0;
    pairing_.camera_cuts = pairing_.game_cuts = pairing_.teleports = pairing_.flips = 0u;
    interp_stats_qpc_ = now;
}

bool RenderCore::render_generated_frame(float t) {
    if (::galaxy::diagnosing(::galaxy::kDiagnoseGpuRamp)) {
        plant_gpu_ramp();
    }
    ListEntry& entry = *interp_entry_;
    // Fitted with its own list's shape (PW6): the next list taken meanwhile set its own, and during a window drag in auto
    // aspect the sequence's last in-between pictures took that one.
    if (entry.aspect_word != 0u) ::galaxy::g_drawn_aspect_word.store(entry.aspect_word, std::memory_order_release);
    walk_frame(entry, interp_walk_time(entry, t, true), true);
    note_interp_walked(entry, t);
    return true;
}

core::WalkTime RenderCore::interp_walk_time(const ListEntry& entry, float t, bool count) {
    // A cut parts the pair's lists: their steps are of different shots (the game's cut, a turn or a jump of the camera it
    // did not call one, a resume), or, where either has no snapshot, the game's own cuts differ (G2.7: a cut in a list
    // never shown parts it too).
    const bool cut = entry.before != nullptr &&
                     (PictureContinuity::shots_differ(entry.snapshot.get(), entry.before->snapshot.get()) ||
                      entry.before->data.list->camera_epoch != entry.data.list->camera_epoch);
    const float span = entry.before != nullptr ? static_cast<float>(entry.before->steps) / static_cast<float>(entry.steps) : 1.0f;
    const ScheduleWalk walk = schedule_.walk_time(&entry, entry.before, cut, t, count, span);
    // F5: the history starts over at the first picture of a newer shot only, however many pictures its step has.
    const ShotTransition shot = picture_continuity_.picture(entry.snapshot.get(), walk.t);
    core::WalkTime time;
    time.t = walk.t;
    time.t_prev = walk.t_prev;
    time.generated = t < 1.0f;
    time.reset = walk.reset || shot.reset;
    return time;
}

void RenderCore::note_interp_walked(const ListEntry& entry, float t) noexcept {
    schedule_.walked(&entry, t);
}

namespace {

// A game step's time in the QPC's ticks.
std::int64_t game_step_ticks() noexcept {
    static const std::int64_t ticks = std::llround(static_cast<double>(galaxy::qpc_frequency()) / kGameStepRate);
    return ticks;
}

}  // namespace

bool RenderCore::skip_for_present_rate() {
    const RenderConfig cfg = get_render_config();
    const double rate = present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, renderer_.display_refresh_hz());
    if (rate >= kGameStepRate - 1.0) {
        next_rate_present_qpc_ = 0;
        return false;
    }
    static const std::int64_t frequency = galaxy::qpc_frequency();
    const std::int64_t now = galaxy::qpc_now();
    const auto period = static_cast<std::int64_t>(static_cast<double>(frequency) / rate);
    // A stall restarts the cadence instead of releasing a burst of presents.
    if (next_rate_present_qpc_ == 0 || now - next_rate_present_qpc_ > period) {
        next_rate_present_qpc_ = now;
    }
    if (now + period / 4 < next_rate_present_qpc_) return true;
    next_rate_present_qpc_ += period;
    return false;
}

bool RenderCore::present_rate_leaves_out() {
    const RenderConfig cfg = get_render_config();
    const double rate = present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, renderer_.display_refresh_hz());
    if (rate >= kGameStepRate - 1.0 || next_rate_present_qpc_ == 0) {
        return false;
    }
    static const std::int64_t frequency = galaxy::qpc_frequency();
    const std::int64_t now = galaxy::qpc_now();
    const auto period = static_cast<std::int64_t>(static_cast<double>(frequency) / rate);
    if (now - next_rate_present_qpc_ > period) {
        return false;  // a stall: the cadence starts again at the next present, which shows
    }
    // The present comes after the walk: an eighth of a period's margin, so a list drawn is never one left unshown (30 a
    // second: the step between leaves 8 ms, the margin takes 4).
    return now + period / 4 + period / 8 < next_rate_present_qpc_;
}

bool RenderCore::newer_present_queued(const FrameChunk& chunk) {
    const bool in_between = interp_on_ || interp_stopping_ || frame_generation_running();
    bool newer = false;
    {
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        const std::uint64_t epoch = device_gate_.epoch();
        newer = present_left_for_newer(true, chunk.black, in_between, frame_queue_, [epoch](const FrameChunk& queued) {
            const bool present = queued.present_only || (queued.list != nullptr && queued.present_swap_chain);
            return QueuedPresent{present, queued.black, queued.list != nullptr && queued.device_epoch != epoch};
        });
    }
    // Only after a present that held the render thread, within its allowance (render_queue.h NewestPictureHold).
    newer = newer && newest_hold_.may_leave(galaxy::qpc_now(), game_step_ticks());
    if (newer && ++presents_left_for_newer_ % 600u == 1u) {
        std::cerr << "[present] pictures left unpresented for a newer one queued behind them: "
                  << presents_left_for_newer_ << '\n';
    }
    return newer;
}

bool RenderCore::planted_drop(const ListEntry& entry) noexcept {
    const std::uint64_t at = entry.data.serial % ::galaxy::kRtDropEvery;
    return ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseDroppedPictures) &&
           (at == 0u || (at >= ::galaxy::kRtDropEvery / 2u && at < ::galaxy::kRtDropEvery / 2u + 3u));
}

void RenderCore::note_planted_drop(const ListEntry& entry) {
    if (planted_drop(entry)) {
        std::cerr << "[rt] planted drop: list " << entry.data.serial << " has no picture\n";
    }
}

void RenderCore::note_list_undrawn() {
    if (++undrawn_lists_ % 1800u == 1u) {
        std::cerr << "[frame-rate] lists left undrawn, at the present rate or for a newer one behind a late one: " << undrawn_lists_ << '\n';
    }
}

bool RenderCore::list_may_go_undrawn(const FrameChunk& chunk, const NebulaFrameList& list) {
    if (interp_on_ || chunk.black || calibration_.stage != 0u || native_settings_overlay_visible() || frame_generation_running() ||
        !core::may_go_undrawn(list)) {
        return false;
    }
    if (!interp_stopping_ && present_rate_leaves_out()) {
        return !galaxy::extensions::keeps_pictures();  // an extension that keeps pictures names them by their steps
    }
    return late_for_newer(chunk) || backlog_leaves(chunk);
}

// LockedBacklog: Windows alone, where the frame phase holds the steps (the other hosts' display clocks place theirs with the
// presentation times). An extension that keeps pictures names them by their steps, so it loses none.
bool RenderCore::backlog_leaves([[maybe_unused]] const FrameChunk& chunk) {
#if defined(_WIN32)
    step_at_place_ = chunk.list_step_qpc != 0 && g_step_paced.load(std::memory_order_relaxed) &&
                     !g_step_slewing.load(std::memory_order_relaxed) && !g_step_clock_held.load(std::memory_order_relaxed) &&
                     get_render_config().vsync_interval != 0u && !interp_on_;
    if (!step_at_place_) {
        locked_backlog_.unlocked();
        return false;
    }
    return !galaxy::extensions::keeps_pictures() && locked_backlog_.may_leave();
#else
    return false;
#endif
}

// A step's work: from its moment to `done_qpc`, less the time this thread slept for the display in it (display_wait.h: the
// low latency's sleep, the next image, the present), its own picture's and the end of the one before's. With VSync those
// waits take up to a refresh and more: counted as the step's, the frame phase took a short step for one that missed its
// refresh.
void RenderCore::record_step_work(std::int64_t step_qpc, std::int64_t done_qpc) noexcept {
    if (step_qpc == 0) return;
    // At least a tick: 0 says that the step is not done.
    g_step_work.record(step_qpc, std::max(step_qpc + 1, done_qpc - t_display_waits.within(step_qpc, done_qpc)));
}

// LateLists: a newer list that shows waits behind this one, whose step is past due. A run of fixed steps has no due
// moments, so none of its lists is late: every picture is drawn.
// A list left undrawn takes no GPU frame of its own: its services' operations wait in deferred_ops_ and are applied, in
// their order, at the start of the next frame that walks (begin_walk_frame), the same place against every walk as when
// they had a frame of their own. That frame took a frame slot, and the slot it reused was the picture just submitted's
// whenever two lists in a row went undrawn: the render thread waited out that whole picture with nothing queued behind
// it, the card idled while the next was recorded, and the two pictures after went out together (Batch F, 4K native:
// Observatory, Beach Bowl and Buoy Base pictures of 43 ms then 3 ms, p99 twice the mean, wherever a picture took longer
// than a step). The frame slots now turn with the pictures alone.
void RenderCore::defer_list_ops(ListEntry& entry) {
    if (!entry.ops_waiting) {
        return;
    }
    entry.ops_waiting = false;
    deferred_ops_.push_back({std::move(entry.registry_ops), std::move(entry.texture_ops), entry.data.serial,
                             entry.data.list->game_frame, false});
    entry.registry_ops = {};
}

bool RenderCore::late_for_newer(const FrameChunk& chunk) {
    bool newer = false;
    {
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        const std::uint64_t epoch = device_gate_.epoch();
        newer = std::any_of(frame_queue_.begin(), frame_queue_.end(), [epoch](const FrameChunk& queued) {
            return queued.list != nullptr && queued.shows && !queued.black && queued.device_epoch == epoch;
        });
    }
    return late_lists_.may_leave(newer, chunk.list_step_qpc, galaxy::qpc_now(), game_step_ticks());
}

void RenderCore::present_cached_display(
    bool black,
    bool present_swap_chain) {
    if (!initialized_ || !present_swap_chain) {
        return;
    }

    {
        std::unique_lock<std::mutex> lock(queue_mutex_);
        if (render_thread_error_ != nullptr) {
            std::exception_ptr error = render_thread_error_;
            render_thread_error_ = nullptr;
            std::rethrow_exception(error);
        }
        if (stop_render_thread_) {
            return;
        }
        const std::int64_t asked = galaxy::qpc_now();
        if (!frame_queue_.empty()) {
            FrameChunk& back = frame_queue_.back();
            if (back.present_only) {
                back.black = black;
                back.present_asked_qpc = asked;
                back.step_moment_qpc = step_moment_for(asked);
                queue_cv_.notify_one();
                return;
            }
            if (!back.present_only && !back.present_swap_chain) {
                back.present_swap_chain = true;
                back.black = black;
                back.present_asked_qpc = asked;
                back.step_moment_qpc = step_moment_for(asked);
                queue_cv_.notify_one();
                return;
            }
        }
        FrameChunk chunk;
        chunk.present_only = true;
        chunk.present_swap_chain = true;
        chunk.black = black;
        chunk.present_asked_qpc = asked;
        chunk.step_moment_qpc = step_moment_for(asked);
        chunk.order = ++submit_order_;
        frame_queue_.push_back(std::move(chunk));
    }
    queue_cv_.notify_one();
}

// Consumer loop (render thread): frames execute in submission order; queued
// frames are drained before a stop so the last presents land.
void RenderCore::render_thread_main() {
    galaxy::host::name_current_thread(L"Nebula Render");
    galaxy::t_thread_wait_slot = &galaxy::g_render_thread_wait;
    galaxy::profiled_threads::add_current("render");
    galaxy::signal_stack::enter();  // a fatal signal's report has room on this thread too (P-017)
    galaxy::host::perf_hint_add_current_thread("render");
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
    core::RestoreThreads::prepare();
    {
        // Opt the process out of EcoQoS throttling, so hybrid CPUs do not park the
        // simulation, render or audio threads on efficiency cores.
        static std::once_flag power_throttling_once;
        std::call_once(power_throttling_once, [] {
            galaxy::host::opt_out_of_power_throttling_process();
#if defined(_WIN32)
            // 1 ms timer granularity: otherwise sleeps, condition-variable timeouts and
            // waitable timers round to the 15.6 ms scheduler tick, delaying fence
            // polling and every generated frame wait.
            galaxy::host::hold_high_resolution_timer(true);
#endif
        });
    }
    for (;;) {
        render_loop();
        if (!device_lost_ || !restart_device()) {
            if (movie_drawn_since_report_) report_movie_stats();  // a movie still playing at the end
            return;
        }
    }
}

bool RenderCore::bear_device_loss(std::exception_ptr error) {
    try {
        std::rethrow_exception(error);
    } catch (const std::exception& lost) {
        // By its text, or by the device itself (a failure the device's removal caused, whatever it says: P-062).
        if (!galaxy::crash::is_gpu_lost(lost.what()) && !gpu::device_removed(renderer_.device())) {
            return false;
        }
        // One line for every loss, on every renderer and however it was seen (a removed device, a fence that never came):
        // what a log search and the harness look for.
        // A loss a test asked for is named so, whichever call saw it first (DUO1/F-003: the matrix ring's grow, before).
        std::cerr << "[render] the graphics card was reset (DEVICE REMOVED, loss " << ++device_losses_seen_ << " of this run): ";
        if (asked_loss_frame_ != 0u) {
            std::cerr << "the loss asked at frame " << asked_loss_frame_ << ", first seen by: ";
        }
        std::cerr << lost.what() << '\n';
    } catch (...) {
        return false;
    }
    // Twice in a row is borne. A third within five minutes of the one before is a fault to report.
    constexpr std::int64_t kInARowSeconds = 300;
    const std::int64_t now = galaxy::qpc_now();
    if (now - last_device_loss_qpc_ > kInARowSeconds * galaxy::qpc_frequency()) {
        device_losses_ = 0u;
    }
    last_device_loss_qpc_ = now;
    if (++device_losses_ > 2u) {
        device_gate_.give_up();
        return false;
    }
    return true;
}

void RenderCore::drop_device_state() {
    {
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        for (const FrameChunk& queued : frame_queue_) {
            if (queued.list != nullptr) {
                nebula_frame_list_release(queued.list);
            }
        }
        frame_queue_.clear();
        for (const DisplayChunk& queued : display_queue_) {
            nebula_frame_list_release(queued.list);
        }
        display_queue_.clear();
        render_work_started_ns_.store(0u, std::memory_order_release);
        queue_space_cv_.notify_all();
    }
    if (in_hand_list_ != nullptr) {
        nebula_frame_list_release(in_hand_list_);
        in_hand_list_ = nullptr;
    }
    for (const std::unique_ptr<ListEntry>& entry : lists_) {
        nebula_frame_list_release(entry->data.list);
        release_compose_inputs(entry->data);
    }
    lists_.clear();
    free_lists_.clear();
    drop_displays();
    deferred_ops_.clear();
    freed_textures_.clear();
    retired_tables_.clear();

    schedule_.forget();
    picture_continuity_.forget();
    interp_entry_ = nullptr;
    interp_next_entry_ = nullptr;
    interp_list_shown_ = false;
    interp_presenting_real_ = false;

    walk_ = {};
    walk_rows_ring_ = walk_vertex_ring_ = walk_ring_previous_ = 0u;
    walk_views_.clear();
    walk_constants_known_.clear();
    walk_material_at_.clear();
    walk_lerped_.clear();
    generated_written_.clear();
    scene_phase_ = target_open_ = temporal_scene_ = motion_scene_ = false;
    black_shown_ = picture_made_in_chunk_ = false;
    reset_monotonic_cadence(picture_made_cadence_);
    reset_monotonic_cadence(new_picture_shown_cadence_);
    last_presented_display_stamp_.store(~std::uint64_t{0}, std::memory_order_relaxed);
    last_presented_picture_.store(~std::uint64_t{0}, std::memory_order_relaxed);
    last_presented_slot_.store(0u, std::memory_order_relaxed);

    pipelines_queued_.store(0u, std::memory_order_relaxed);
    pipelines_settings_ = ~0u;
    texture_pack_settings_applied_ = false;
    movie_mods_generation_ = movie_mod_folders_generation() + 1u;
}

// The lists of tables dropped or retired: free again once the GPU has passed the work recorded so far.
void RenderCore::give_up_released_lists() {
    registries_.take_released_lists(released_lists_);
    for (const core::TextureLists::Place& place : released_lists_) {
        texture_lists_.release(place, renderer_.submitted_fence_value() + 1u);
    }
    released_lists_.clear();
}

bool RenderCore::restart_renderer(const FrameMap& frame, bool same_card, std::int64_t& ended_qpc) {
    Renderer::Kept kept = renderer_.take_apart_lost_device();
    std::destroy_at(&renderer_);
    ended_qpc = galaxy::qpc_now();
#if !defined(NEBULA_GPU_VULKAN) && !defined(NEBULA_GPU_METAL) && !defined(NEBULA_GPU_D3D11)
    Renderer::list_live_objects(kept);
#endif
    std::construct_at(&renderer_);
    renderer_.set_window_owner(window_owner_);
    renderer_.keep(kept, same_card);
    try {
        return renderer_.initialize(static_cast<int>(host_window::backbuffer_width),
                                    static_cast<int>(host_window::backbuffer_height), frame);
    } catch (const std::exception& error) {
        std::cerr << "[render] no new device: " << error.what() << "\n";
        return false;
    }
}

bool RenderCore::restart_device() {
    device_lost_ = false;
    const std::int64_t started = galaxy::qpc_now();
    g_device_rebuilding.store(true, std::memory_order_release);
    struct Steps {
        std::int64_t waited = 0, tracer = 0, pipelines = 0, textures = 0, rest = 0, device = 0, ended = 0, starts = 0;
    } steps;
    struct RebuildMark {
        ~RebuildMark() { g_device_rebuilding.store(false, std::memory_order_release); }
    } rebuild_mark;
    std::size_t lifted = 0u;
    try {
        core::RestoreThreads restore_threads;  // every thread a step below may wait for (DUO1/F-003)
        std::unique_lock<std::shared_mutex> rebuilding = device_gate_.begin_rebuild();
        if (const std::uint32_t delay = galaxy::extensions::device_rebuild_delay_ms(); delay != 0u) {
            std::this_thread::sleep_for(std::chrono::milliseconds(delay));  // a test's slow driver
        }
        const FrameMap frame = renderer_.frame_map();
        std::int64_t mark = started;
        const auto lap = [&](std::int64_t& ms) {
            const std::int64_t now = galaxy::qpc_now();
            ms = (now - mark) * 1000 / galaxy::qpc_frequency();
            mark = now;
        };
        lap(steps.waited);
        rt_stop(true);  // the device's memory goes: nothing recorded runs any more, so no wait (it starts again at the next chunk)
        rt_gave_up_ = false;
        lap(steps.tracer);
        pipelines_.shutdown();
        lap(steps.pipelines);
        movie_playback_.shutdown();
        texture_store_.shutdown();
        lap(steps.textures);
        registries_.lose_device();
        instance_blocks_.lose_device();
        display_blocks_.lose_device();
        texture_lists_.clear();
        target_slots_.clear_places();
        display_pictures_.shutdown();
        drop_device_state();
        lap(steps.rest);

        // The driver takes a moment to come back.
        constexpr unsigned kTries = 5u;
        bool back = false;
        const std::int64_t device_began = mark;
        for (unsigned attempt = 0u; attempt < kTries && !back; ++attempt) {
            if (attempt != 0u) {
                std::this_thread::sleep_for(std::chrono::seconds(2));
            }
            std::int64_t ended = 0;
            back = restart_renderer(frame, attempt + 1u != kTries, ended);
            if (attempt == 0u) {
                steps.ended = (ended - device_began) * 1000 / galaxy::qpc_frequency();
            }
        }
        lap(steps.device);
        if (!back || !display_pictures_.initialize(renderer_.device(), frame)) {
            throw std::runtime_error("[render] no device came back: DEVICE_LOST");
        }
        device_gate_.set_device(renderer_.device());
        texture_store_.restart(renderer_.device());
        registries_.restart(renderer_.device());
        instance_blocks_.initialize(renderer_.device());
        display_blocks_.initialize(renderer_.device());
        pipelines_.initialize(renderer_.device(), renderer_.pipeline_root(), renderer_.pipeline_backend());
        // The raster's visibility forms went with the device: off until the next scene queues them again, and a tracer's
        // start waits for them (rt_ready_told). Left on, the tracer started on its own passes while they were still
        // being made, and its first pictures lacked the draws that miss theirs (DUO1/F-030).
        pipelines_.set_vis_forms(false);
        cap_texture_packs();
        lap(steps.starts);
        device_gate_.end_rebuild(rebuilding);
        lifted = restore_threads.end();
        // A list the game records from here on is drawn on this device.
        g_devices_remade.fetch_add(1u, std::memory_order_acq_rel);
    } catch (...) {
        device_gate_.give_up();
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        render_thread_error_ = std::current_exception();
        stop_render_thread_ = true;
        queue_space_cv_.notify_all();
        return false;
    }
    // Each step's time, so a slow restore names the step that took it (N-1072), the pipeline stop's in its parts (F-003).
    const core::Pipelines::StopTimes stop = pipelines_.last_stop();
    std::cerr << "[render] a new device in " << (galaxy::qpc_now() - started) * 1000 / galaxy::qpc_frequency()
              << " ms (the gate " << steps.waited << ", the tracer stopped " << steps.tracer << ", pipeline workers stopped " << steps.pipelines << ", movies and textures "
              << steps.textures << ", the rest " << steps.rest << ", the device " << steps.device << ", started again "
              << steps.starts << "; the pipeline stop: joins " << stop.joins_ms << " (the queue's lock " << stop.lock_ms << ", the workers " << stop.crew_ms << ") with " << stop.in_jobs
              << " in a build, " << stop.left << " left in the driver, the last of the others done at " << stop.jobs_ms << ", cache " << stop.cache_ms << "; of the device, the lost one's end " << steps.ended << "; threads lifted " << lifted << ")\n";
    if (asked_loss_frame_ != 0u) {
        std::cerr << "[gpu] recovered from the device loss asked at frame " << asked_loss_frame_ << " (rendering goes on)\n";
        asked_loss_frame_ = 0u;
    }
    return true;
}

void RenderCore::render_loop() {
    // A failure ends the queued utilities' waits; the caller holds queue_mutex_.
    const auto fail_queued_utilities = [&](std::exception_ptr error) {
        if (bear_device_loss(error)) {
            device_lost_ = true;
            return;
        }
        render_thread_error_ = error;
        stop_render_thread_ = true;
        queue_space_cv_.notify_all();
    };
    try {
    for (;;) {
        try {
            if (device_gate_.lost_seen()) {
                throw std::runtime_error("[render] device lost, seen by a service");
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            fail_queued_utilities(std::current_exception());
            break;
        }
        if (pictures_finish_asked_.load(std::memory_order_acquire)) {
            finish_pictures_here();
        }
        if (::galaxy::diagnosing(::galaxy::kDiagnosePaceFault)) {
            plant_pace_fault(renderer_.display_refresh_hz());
        }
        if (!even_rate_done_) [[unlikely]] {
            choose_even_first_rate();
        }
        // Out of sight (minimised: the host stopped the game; covered: the game goes on and its frames are drawn but not presented,
        // RendererD3D12::present_to_swap_chain): no picture of its own is presented, no generated frame is made, and nothing
        // polls. A covered window is looked at every 100 ms to see whether the OS shows it again; the device and its
        // resources stay as they are, so a return costs no rebuild.
        // A window in sight but not in front is shown as one in front, in-between pictures and all (PW4, render_api.h).
        const bool hidden = out_of_sight();
        // A test's hidden run that photographs the pictures between two steps makes them.
        const bool between_kept = (galaxy::extensions::flags() & NEBULA_EXT_IN_BETWEEN) != 0u;
        if (hidden) {
            try {
                if (!between_kept) {
                    end_interp_sequences();
                }
                const std::int64_t now = galaxy::qpc_now();
                if (renderer_.occluded() && now >= occlusion_probe_due_qpc_) {
                    occlusion_probe_due_qpc_ = now + galaxy::qpc_frequency() / 10;
                    renderer_.probe_occlusion();
                }
            } catch (...) {
                std::lock_guard<std::mutex> lock(queue_mutex_);
                fail_queued_utilities(std::current_exception());
                break;
            }
        }
        FrameChunk chunk;
        bool have_chunk = false;
        bool overlay_idle = false;
        bool hold_due = false;
        {
            std::unique_lock<std::mutex> lock(queue_mutex_);
            // Draining for a stop, out of sight or behind another window: queued frames present without generated frames.
            interp_stopping_ = stop_render_thread_ || (hidden && !between_kept);
            // A native overlay over a game showing no interpolated frames (the HOME Menu's paused game draws no 3D
            // scene): the latest frame again at each display slot, so the overlay keeps the rate play had instead of the
            // game's 60 Hz frame rate.
            overlay_idle = !hidden && !stop_render_thread_ && overlay_idle_presents();
            if (!overlay_idle) {
                overlay_slots_.leave();
            } else {
                overlay_slots_.enter(galaxy::qpc_now(), schedule_.still_period(), renderer_.last_present_qpc());
            }
            const bool loading = picture_load_under_way();
            std::int64_t hold_at = 0;
            if (!hidden && !stop_render_thread_ && !overlay_idle && !schedule_.busy() && may_hold_picture()) {
                const std::int64_t present = renderer_.last_present_qpc();
                const bool was_holding = steady_hold_.holding();
                steady_hold_.set_least(held_picture_period());
                steady_hold_.shown(present);
                if (was_holding && !steady_hold_.holding()) {
                    if (const unsigned held = std::exchange(held_pictures_, 0u); held != 0u && ++hold_lines_ <= 64u) {
                        std::fprintf(stderr, "[present] the last picture was held for %u presents while no new one came\n", held);
                    }
                }
                hold_at = steady_hold_.due(loading);
            } else {
                steady_hold_.leave();
                held_pictures_ = 0u;
            }
            if ((displays_wait() || displays_releasing_ || display::outputs().any()) && !stop_render_thread_) {
                // svc.display: a picture in the time until the main screen's next one (display_budget.h).
                const std::int64_t now = galaxy::qpc_now();
                static const double ticks_ms = static_cast<double>(galaxy::qpc_frequency()) / 1000.0;
                double left_ms = -1.0;
                double slot_ms = 1000.0 / kGameStepRate;
                if (interp_on_ && schedule_.unbounded() && frame_queue_.empty()) {
                    slot_ms = DisplayBudget::kUnlimited;
                } else if (const std::int64_t slot = interp_on_ ? schedule_.slot_period() : 0; slot > 0) {
                    slot_ms = static_cast<double>(slot) / ticks_ms;
                }
                const auto until = [&](std::int64_t qpc) {
                    const double ms = std::max(0.0, static_cast<double>(qpc - now) / ticks_ms);
                    left_ms = left_ms < 0.0 ? ms : std::min(left_ms, ms);
                };
                if (!frame_queue_.empty()) {
                    left_ms = 0.0;
                } else {
                    if (schedule_.busy()) {
                        left_ms = std::max(0.0, static_cast<double>(schedule_.remaining_us(now)) / 1000.0);
                    }
                    if (overlay_idle) {
                        until(overlay_slots_.due());
                    }
                    if (hold_at != 0) {
                        until(hold_at);
                    }
                    // The game's next list, a step after its last.
                    if (const std::int64_t next = main_list_qpc_ + game_step_ticks(); next > now) {
                        until(next);
                    }
                }
                const std::uint64_t before = frame_queue_.empty() ? ~std::uint64_t{0} : frame_queue_.front().order;
                while (!display_queue_.empty() && display_queue_.front().order < before) {
                    display_arriving_.push_back(std::move(display_queue_.front()));
                    display_queue_.pop_front();
                }
                lock.unlock();
                bool drew = false;
                try {
                    drew = displays_turn(left_ms, slot_ms);
                } catch (...) {
                    std::lock_guard<std::mutex> relock(queue_mutex_);
                    fail_queued_utilities(std::current_exception());
                    break;
                }
                if (drew) {
                    continue;
                }
                lock.lock();
            }
            if (schedule_.busy() && frame_queue_.empty() && !stop_render_thread_) {
                // Coarse and interruptible to about 1.5 ms before the slot
                // (the condition variable wakes on the 1 ms scheduler tick),
                // then a high-resolution timer for the rest.
                const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::PacingSleep);
                const std::int64_t remaining_us = schedule_.remaining_us(galaxy::qpc_now());
                if (remaining_us > 2000) {
                    queue_cv_.wait_for(lock, std::chrono::microseconds(remaining_us - 1500), [this] {
                        return stop_render_thread_ || !frame_queue_.empty() || displays_wait() || pictures_finish_asked_.load(std::memory_order_relaxed);
                    });
                } else if (remaining_us > 0) {
                    const std::int64_t due = schedule_.slot_due();
                    lock.unlock();
                    interp_wait_until(due, renderer_.present_held_to_moment());
                    lock.lock();
                }
            } else if (overlay_idle && frame_queue_.empty()) {
                const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::PacingSleep);
                static const std::int64_t frequency = galaxy::qpc_frequency();
                const std::int64_t remaining_us = (overlay_slots_.due() - galaxy::qpc_now()) * 1'000'000 / frequency;
                if (remaining_us > 2000) {
                    queue_cv_.wait_for(lock, std::chrono::microseconds(remaining_us - 1500), [this] {
                        return stop_render_thread_ || !frame_queue_.empty() || displays_wait() || pictures_finish_asked_.load(std::memory_order_relaxed);
                    });
                } else if (remaining_us > 0) {
                    const std::int64_t due = overlay_slots_.due();
                    lock.unlock();
                    // The picture again asks no time (it has no slot's moment): its wait ends on the moment.
                    interp_wait_until(due, false);
                    lock.lock();
                }
            } else if (hold_at != 0 && frame_queue_.empty() && !stop_render_thread_) {
                const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::GameWait);
                static const std::int64_t frequency = galaxy::qpc_frequency();
                const std::int64_t from = galaxy::qpc_now();
                const std::int64_t remaining_us = (hold_at - from) * 1'000'000 / frequency;
                if (remaining_us > 2000) {
                    queue_cv_.wait_for(lock, std::chrono::microseconds(remaining_us - 1500), [this] {
                        return stop_render_thread_ || !frame_queue_.empty() || displays_wait() || pictures_finish_asked_.load(std::memory_order_relaxed);
                    });
                } else if (remaining_us > 0) {
                    lock.unlock();
                    interp_wait_until(hold_at, false);
                    lock.lock();
                }
                game_waited_ticks_ += static_cast<std::uint64_t>(std::max<std::int64_t>(0, galaxy::qpc_now() - from));
                // Still nothing from the game, and its time has come.
                hold_due = frame_queue_.empty() && !stop_render_thread_ && galaxy::qpc_now() >= hold_at;
            } else {
                const galaxy::bench::RenderSpan span(galaxy::bench::RenderPart::GameWait);
                const std::int64_t from = galaxy::qpc_now();
                // A service waiting for a new card can't reach this thread any other way (DeviceGate).
                queue_cv_.wait_for(lock, std::chrono::milliseconds(displays_releasing_ ? 4 : hidden ? 100 : 250), [this] {
                    return stop_render_thread_ || !frame_queue_.empty() || displays_wait() || pictures_finish_asked_.load(std::memory_order_relaxed);
                });
                game_waited_ticks_ += static_cast<std::uint64_t>(std::max<std::int64_t>(0, galaxy::qpc_now() - from));
            }
            // A due slot goes before queued chunks, so presents keep their
            // cadence while a game frame's chunks stream in; except a slot
            // that would show the frame itself (t >= 1) while the next
            // frame's list is queued: that list's sequence may take the slot.
            const auto due_slot_first = [this] {
                if (schedule_.remaining_us(galaxy::qpc_now()) > 0) return false;
                // Skipping the real endpoint is valid only after this sequence has shown an intermediate
                // picture. Otherwise a saturated GPU can render every endpoint unseen and starve presentation.
                if (!schedule_.sequence().active || schedule_.sequence().next == 0u) return true;
                if (schedule_.slot_t() < 1.0 - 1e-3) return true;
                for (const FrameChunk& queued : frame_queue_) {
                    if (!queued.present_only && queued.list != nullptr) return false;
                }
                return true;
            };
            if (schedule_.busy() && !stop_render_thread_ &&
                (frame_queue_.empty() || due_slot_first())) {
                // An interpolation step walks a list too (its draw.native calls among it): work the producer may
                // run ahead of when it holds the thread.
                render_work_begins();
                lock.unlock();
                try {
                    advance_interp_sequence(false);
                } catch (...) {
                    render_work_ends();
                    std::lock_guard<std::mutex> relock(queue_mutex_);
                    fail_queued_utilities(std::current_exception());
                    break;
                }
                render_work_ends();
                continue;
            }
            if (frame_queue_.empty()) {
                if (stop_render_thread_) {
                    break;  // stop requested, queue drained
                }
            } else if (frame_queue_.front().list != nullptr && frame_queue_.front().device_epoch != device_gate_.epoch()) {
                // Made for the card that was lost.
                nebula_frame_list_release(frame_queue_.front().list);
                frame_queue_.pop_front();
                queue_space_cv_.notify_all();
                continue;
            } else {
                chunk = std::move(frame_queue_.front());
                frame_queue_.pop_front();
                in_hand_list_ = chunk.list;
                if (!chunk.present_only && !chunk.present_swap_chain &&
                    !frame_queue_.empty() &&
                    frame_queue_.front().present_only) {
                    FrameChunk present = std::move(frame_queue_.front());
                    frame_queue_.pop_front();
                    chunk.present_swap_chain = present.present_swap_chain;
                    chunk.black = present.black;
                    chunk.present_asked_qpc = present.present_asked_qpc;
                    chunk.step_moment_qpc = present.step_moment_qpc;
                }
                render_work_begins();
                if (chunk.present_only) {
                    ++present_chunks_in_flight_;
                } else {
                    galaxy::timeline::record(galaxy::timeline::Event::RenderBegin, 0u, 0u);
                    ++render_chunks_in_flight_;
                }
                have_chunk = true;
            }
        }

        // A present of the latest picture again is work too (a chunk's began as it was taken).
        if (!have_chunk && (overlay_idle || hold_due)) {
            render_work_begins();
        }
        try {
            if (have_chunk) {
                queue_space_cv_.notify_all();
                if (steady_hold_.holding()) {
                    renderer_.forget_present_pace();
                }
                if (chunk.list != nullptr) {
                    // Its pictures are fitted with the shape it was built for (a present of the newest keeps that one's).
                    ::galaxy::g_drawn_aspect_word.store(chunk.aspect_word, std::memory_order_release);
                }
                if (chunk.present_only) {
                    // An interpolation sequence presents the latest frame itself: the present a step asks for
                    // supersedes it only when it is black, and else only feeds the cadence count.
                    if (chunk.black) {
                        end_interp_sequences();
                        interp_list_shown_ = false;
                        present_cached_display_on_thread(true);
                    } else if (interp_list_shown_) {
                        schedule_.note_step(chunk.present_asked_qpc, game_wait_qpc_.load(std::memory_order_relaxed));
                    } else if (!schedule_.busy()) {
                        cached_present_asked_qpc_ = chunk.present_asked_qpc;
                        cached_present_step_qpc_ = chunk.step_moment_qpc;
                        present_cached_display_on_thread(false);
                    } else {
                        ++interp_present_skipped_;
                    }
                } else {
                    render_frame_on_thread(chunk);
                }
            } else if (overlay_idle) {
                // A due slot presents again the picture last presented (never a newer one between the game's own
                // presents) unless a present of the game's own landed in it. An unlimited rate has no slot clock: again
                // as soon as the last present is done (a period of 0: a slot is always due).
                const std::int64_t now = galaxy::qpc_now();
                const std::int64_t period = schedule_.unbounded() ? 0 : schedule_.still_period();
                if (now >= overlay_slots_.due() &&
                    (overlay_slots_.take(now, period, renderer_.last_present_qpc()) || period == 0)) {
                    present_cached_display_on_thread(false, false, last_presented_slot_.load(std::memory_order_relaxed));
                    if (StillSlots::every_slot(get_render_config().vsync_interval != 0u)) {
                        overlay_slots_.presented(renderer_.last_present_qpc());
                    }
                }
            } else if (hold_due) {
                const bool loading = picture_load_under_way();
                const std::int64_t now = galaxy::qpc_now();
                hold_picture_on_thread();
                steady_hold_.repeated(loading, now, renderer_.last_present_qpc());
                ++held_pictures_;
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            if (have_chunk) {
                if (chunk.present_only) {
                    if (present_chunks_in_flight_ != 0u) {
                        --present_chunks_in_flight_;
                    }
                } else if (render_chunks_in_flight_ != 0u) {
                    --render_chunks_in_flight_;
                }
            }
            fail_queued_utilities(std::current_exception());
            break;
        }

        render_work_ends();
        if (have_chunk) {
            core::RestoreThreads::frame_done();
        }
        if (have_chunk && chunk.present_only) {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            if (present_chunks_in_flight_ != 0u) {
                --present_chunks_in_flight_;
            }
            queue_space_cv_.notify_all();
        } else if (have_chunk) {
            std::lock_guard<std::mutex> lock(queue_mutex_);
            if (render_chunks_in_flight_ != 0u) {
                --render_chunks_in_flight_;
            }
            queue_space_cv_.notify_all();
        }
    }
    } catch (...) {
        // Queue setup and pool returns can fail too; terminal publication must
        // cover the entire worker, not only command recording/fence polling.
        const std::lock_guard<std::mutex> lock(queue_mutex_);
        fail_queued_utilities(std::current_exception());
    }
}

bool RenderCore::present_black_picture(bool in_frame) {
    const DisplayTexture* layout = display_pictures_.latest();
    if (layout == nullptr || (black_shown_ && !native_settings_overlay_visible())) {
        return false;
    }
    const std::string snapshot_path = picture_snapshot_path(NEBULA_EXT_PICTURE_GAME);
    if (!snapshot_path.empty()) {
        renderer_.set_debug_capture_paths(snapshot_path);
    }
    if (!in_frame) {
        renderer_.begin_frame();
    }
    set_frame_generation_allowed(false);
    renderer_.present(layout, !snapshot_path.empty(), true);
    still_after_black_ = true;
    if (!snapshot_path.empty()) {
        renderer_.set_debug_capture_paths({});
    }
    if (!in_frame) {
        renderer_.end_frame();
    }
    black_shown_ = true;
    // The frame shown next is new to the display, even when it repeats the last display picture.
    last_presented_picture_.store(~std::uint64_t{0}, std::memory_order_relaxed);
    return true;
}

void RenderCore::present_cached_display_on_thread(
    bool black,
    bool count_game_display_present,
    std::optional<std::uint32_t> slot) {
    const std::int64_t asked = std::exchange(cached_present_asked_qpc_, 0);
    const std::int64_t step = std::exchange(cached_present_step_qpc_, 0);
    if (black) {
        if (count_game_display_present) {
            present_black_picture(false);
        }
        return;
    }
    black_shown_ = false;
    const DisplayTexture* selected = slot ? display_pictures_.picture(*slot) : display_pictures_.latest();
    if (selected == nullptr) {
        return;
    }
    const bool duplicate_stamp =
        selected->picture_number ==
        last_presented_picture_.load(std::memory_order_relaxed);
    const bool skip_duplicate_present =
        count_game_display_present &&
        duplicate_stamp &&
        !native_settings_overlay_visible();
    if (count_game_display_present && !skip_duplicate_present &&
        !native_settings_overlay_visible() && skip_for_present_rate()) {
        return;
    }
    if (skip_duplicate_present) {
        return;
    }
    if (duplicate_stamp) {
        // The settings over a game that is held: nothing lies between a picture and itself. The next list says again.
        set_frame_generation_allowed(false);
    }
    const std::string snapshot_path = !count_game_display_present ? std::string{} : picture_snapshot_path(duplicate_stamp ? NEBULA_EXT_PICTURE_REPEAT : NEBULA_EXT_PICTURE_GAME);
    if (!snapshot_path.empty()) {
        renderer_.set_debug_capture_paths(snapshot_path);
    }
    const bool game_frame_only =
        interp_on_ && count_game_display_present && !interp_presenting_real_ && !duplicate_stamp;
    if (game_frame_only) {
        note_interp_real_present();
    }
    renderer_.set_present_game_frame(game_frame_only);
    renderer_.begin_frame();
    if (count_game_display_present) {
        const std::int64_t when = asked != 0 ? asked : galaxy::qpc_now();
        galaxy::pacing::describe(when, content_moment_qpc(step, 1.0, when), step, false);
        galaxy::pacing::shows_still_run(presented_still_run(*selected));
    }
    // Present-only frames acquire no display picture textures, so DisplayPictures retirement advances with
    // render frames only; otherwise render-then-present would age pictures twice per frame.
    (void)renderer_.present(selected, !snapshot_path.empty());
    if (!snapshot_path.empty()) {
        renderer_.set_debug_capture_paths({});
    }
    renderer_.end_frame();
    galaxy::pacing::drop_description();
    if (count_game_display_present) {
        note_picture_shown(*selected);
        last_presented_slot_.store(selected->slot, std::memory_order_relaxed);
    }
    renderer_.debug_log_backbuffer_readback();
}

core::ListData RenderCore::emptied_list_data(core::ListData&& given) {
    core::ListData kept = std::move(given);
    core::ListData data{};
    // The tables keep their memory from list to list.
    data.block_before = std::move(kept.block_before);
    data.block_rows = std::move(kept.block_rows);
    data.item_before = std::move(kept.item_before);
    data.joint_motion = std::move(kept.joint_motion);
    data.motions = std::move(kept.motions);
    // The rest keep their memory too, emptied: each is what a new list's empty table is but for its capacity.
    const auto emptied = [](auto& to, auto& from) {
        to = std::move(from);
        to.clear();
    };
    emptied(data.camera_before, kept.camera_before);
    emptied(data.camera_motion, kept.camera_motion);
    emptied(data.motion_first, kept.motion_first);
    emptied(data.constants_before, kept.constants_before);
    emptied(data.view_before, kept.view_before);
    emptied(data.light_set_before, kept.light_set_before);
    emptied(data.eye_motions, kept.eye_motions);
    emptied(data.plan_runs, kept.plan_runs);
    data.plan_dropped = 0u;
    emptied(data.scene_depth, kept.scene_depth);
    emptied(data.block_camera, kept.block_camera);
    emptied(data.light_camera, kept.light_camera);
    emptied(data.block_world_wanted, kept.block_world_wanted);
    emptied(data.view_projections, kept.view_projections);
    emptied(data.gpu_block, kept.gpu_block);
    emptied(data.compose_inputs, kept.compose_inputs);
    return data;
}

RenderCore::ListEntry& RenderCore::list_arrived(FrameChunk& chunk) {
    in_hand_list_ = nullptr;
    set_frame_generation_allowed(chunk.generates);
    std::unique_ptr<ListEntry> entry;
    if (!free_lists_.empty()) {
        entry = std::move(free_lists_.back());
        free_lists_.pop_back();
        entry->data = emptied_list_data(std::move(entry->data));
    } else {
        entry = std::make_unique<ListEntry>();
    }
    display_budget_.main_step(1000.0 / kGameStepRate,
                              interp_on_ && !schedule_.unbounded() ? renderer_.generated_gpu_ema_ms() * (schedule_.configured() + 1u)
                                                                   : renderer_.interpolation_gpu_cost_ms());
    main_list_qpc_ = galaxy::qpc_now();
    entry->data.list = chunk.list;
    entry->data.serial = ++list_serial_;
    entry->undrawn = false;
    // 2D: a list left undrawn goes back to the game now; the new one pairs with the list drawn before it, whose picture was
    // the last shown (its motion is measured from there).
    if (!lists_.empty() && lists_.back()->undrawn) {
        std::atomic_thread_fence(std::memory_order_release);
        nebula_frame_list_release(lists_.back()->data.list);
        release_compose_inputs(lists_.back()->data);
        free_lists_.push_back(std::move(lists_.back()));
        lists_.pop_back();
    }
    entry->before = lists_.empty() ? nullptr : lists_.back().get();
    entry->steps = entry->before != nullptr && chunk.list->game_frame > entry->before->data.list->game_frame
                       ? std::min(chunk.list->game_frame - entry->before->data.list->game_frame, kMostStepsApart)
                       : 1u;
    entry->snapshot = picture_continuity_.arrive(*chunk.list);  // F3: its step's snapshot, the shot read on its scene camera
    entry->pointer_response = chunk.pointer_response;
    entry->prerecorded_movie = chunk.prerecorded_movie;
    entry->movie_frame = chunk.movie_frame;
    entry->aspect_word = chunk.aspect_word;
    entry->registry_ops = std::move(chunk.registry_ops);
    entry->texture_ops = std::move(chunk.texture_ops);
    entry->ops_waiting = true;
    lists_.push_back(std::move(entry));
    // Step 3's material instances take this list's sources now, whether or not it is walked (FRAME-MODEL 2.11).
    forgotten_instances_.clear();
    material_instances_.arrive(*chunk.list, lists_.back()->data.serial, forgotten_instances_);
    {
        const NebulaFrameList& l = *chunk.list;
        std::uint64_t bytes = std::uint64_t{l.constants_count} * sizeof(NebulaFrameConstants) +
                              std::uint64_t{l.source_count} * sizeof(NebulaFrameSource) + std::uint64_t{l.source_value_count} * 16u +
                              std::uint64_t{l.ambient_count} * 32u;
        for (std::uint32_t i = 0u; i < l.constants_count; ++i) {
            const NebulaFrameConstants& c = l.constants[i];
            bytes += std::uint64_t{c.coord_row_count} * 4u + std::uint64_t{c.source_count} * sizeof(NebulaFrameSource);
            if (c.slot == NEBULA_NONE32) {
                bytes += (std::uint64_t{c.vertex_rows} + c.pixel_rows) * 16u;
            }
        }
        material_list_bytes_ += bytes;
        ++material_lists_;
        // The frame's ring as the game wrote it (step 4, FRAME-MODEL 2.12: the site draws' vertices and indices).
        ring_vertex_list_bytes_ += l.ring_vertex_bytes;
        ring_index_list_bytes_ += std::uint64_t{l.ring_index_count} * 4u;
    }
    for (const std::uint32_t instance : forgotten_instances_) {
        instance_blocks_.forget(instance);
        display_blocks_.forget(instance);
    }
    std::uint32_t oldest = lists_.front()->data.serial;
    for (const DisplayState& state : displays_) {
        oldest = state.lists.empty() ? oldest : std::min(oldest, state.lists.front()->data.serial);
    }
    material_instances_.keep_from(oldest);
    return *lists_.back();
}

// A list is read while it is the newest walked or the one before the newest walked.
void RenderCore::release_lists_before(const ListEntry& entry) noexcept {
    while (lists_.size() > 1u && lists_.front().get() != entry.before && lists_.front().get() != &entry) {
        // The game writes the list's memory again once it sees the flag: every read of it comes first, on every CPU.
        std::atomic_thread_fence(std::memory_order_release);
        nebula_frame_list_release(lists_.front()->data.list);
        release_compose_inputs(lists_.front()->data);
        lists_[1]->before = nullptr;
        free_lists_.push_back(std::move(lists_.front()));
        lists_.pop_front();
    }
}

// Video memory: no size of it is assumed anywhere. The adapter's own figures (DXGI's local segment budget, told by the OS when it
// moves; Vulkan's device-local heap budget) are read at each frame boundary; past the budget the store leaves the top levels out
// of the textures no frame in flight names, and puts them back when they are named again and there is room (TextureStore
// enforce_budget). A host extension's vram_budget_mb replaces the budget with that many megabytes of the same reading.
// One line when the budget or what is left out changes (looked at once a second), and one an hour (at 60 frames a second) whatever
// changed.
// At most half the device's memory budget: the replacements stand beside the game's own textures (kept for when one is evicted),
// the scene targets, meshes, rings and staging, and on a shared-memory device beside the game's and the host's RAM too (board
// rc.md, item 4).
void RenderCore::cap_texture_packs() {
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (!renderer_.video_memory(usage, budget)) {
        budget = 0u;
    }
    if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
        budget = asked;
    }
    texture_pack_cap_bytes_ = budget / 2u;
    texture_pack_room_.restart();
    texture_pack_room_at_ = 0u;
    // The settings are compared again at the next frame.
    texture_pack_settings_applied_ = false;
    if (budget != 0u) {
        std::fprintf(stderr, "[texture-pack] replacements up to %llu MB on this device (half its %llu MB budget)\n",
                     static_cast<unsigned long long>(texture_pack_cap_bytes_ >> 20u), static_cast<unsigned long long>(budget >> 20u));
    }
}

void RenderCore::enforce_video_memory() {
    std::uint64_t usage = 0u;
    std::uint64_t budget = 0u;
    if (!renderer_.video_memory(usage, budget)) {
        return;
    }
    if (const std::uint64_t asked = galaxy::extensions::vram_budget_bytes(); asked != 0u) {
        budget = asked;
    }
    texture_store_.enforce_budget(usage, budget);
    if (budget != 0u && list_serial_ >= texture_pack_room_at_) {
        texture_pack_room_at_ = list_serial_ + 60u;
        const std::uint64_t held = texture_store_.texture_pack_bytes();
        if (texture_pack_room_.look(budget, usage, held, device_unified_memory()) && get_render_config().texture_packs) {
            std::fprintf(stderr, "[texture-pack] room for %llu MB of replacements (budget %llu MB, the rest of the game %llu MB)\n",
                         static_cast<unsigned long long>(texture_pack_room_.now() >> 20u), static_cast<unsigned long long>(budget >> 20u),
                         static_cast<unsigned long long>((usage > held ? usage - held : 0u) >> 20u));
        }
    }
    // Looked at once a second and reported once an hour (game frames), or when the budget or what it left out changes.
    const std::uint64_t game_frame = list_serial_;
    if (game_frame >= vram_log_at_) {
        vram_log_at_ = game_frame + 60u;
        const TextureStore::BudgetStats stats = texture_store_.budget_stats();
        const std::uint64_t budget_mb = budget >> 20u;
        const std::uint64_t left_out_mb = stats.reduced_bytes >> 20u;
        if (budget_mb != vram_logged_budget_mb_ || left_out_mb != vram_logged_left_out_mb_ || game_frame >= vram_report_at_) {
            vram_logged_budget_mb_ = budget_mb;
            vram_logged_left_out_mb_ = left_out_mb;
            vram_report_at_ = game_frame + 216000u;
            std::fprintf(stderr, "[vram] budget %llu MB used %llu MB evicted %llu MB (%u textures reduced of %u)\n",
                         static_cast<unsigned long long>(budget_mb), static_cast<unsigned long long>(usage >> 20u),
                         static_cast<unsigned long long>(left_out_mb), stats.reduced, stats.resident);
        }
    }
}

// The movie counts so far (decoded, shown, late): after a movie's first 60 frames, every four seconds while it plays, and
// once more when it stops or the render thread ends, so a short run (a test's fixed steps) logs them too (N-1017).
void RenderCore::report_movie_stats() {
    movie_drawn_since_report_ = false;
    const MoviePlayback::Stats stats = movie_playback_.stats();
    if (stats.decoded != 0u) {
        std::fprintf(stderr, "[movie] decoded=%llu shown=%llu late=%llu seeks=%llu convert-ms=%.2f/frame\n",
                     static_cast<unsigned long long>(stats.decoded), static_cast<unsigned long long>(stats.shown),
                     static_cast<unsigned long long>(stats.late), static_cast<unsigned long long>(stats.seeks),
                     stats.convert_ms / static_cast<double>(stats.decoded));
    }
    if (stats.cooked_decoded != 0u) {
        std::fprintf(stderr,
                     "[movie] cooked decoded=%llu shown=%llu late=%llu seeks=%llu failed=%llu decode-ms=%.3f/frame\n",
                     static_cast<unsigned long long>(stats.cooked_decoded),
                     static_cast<unsigned long long>(stats.cooked_shown),
                     static_cast<unsigned long long>(stats.cooked_late),
                     static_cast<unsigned long long>(stats.cooked_seeks),
                     static_cast<unsigned long long>(stats.cooked_failed),
                     stats.cooked_decode_ms / static_cast<double>(stats.cooked_decoded));
    }
    if (stats.cadence_resyncs != 0u) {
        std::fprintf(stderr, "[movie] cadence-resyncs=%llu\n", static_cast<unsigned long long>(stats.cadence_resyncs));
    }
}

// One list's services' operations, in the frame open now: the tracer's meshes and the registries, then its textures,
// the tables they leave and the idle sweep. `walked`: the list that walks in this frame, whose ids are checked after
// (null for a list left undrawn, whose operations came here in its place: defer_list_ops).
void RenderCore::apply_list_ops(core::RegistryOps& registry, std::shared_ptr<TextureStore::Ops>& textures, std::uint32_t serial,
                                std::uint32_t list_game_frame, ListEntry* walked) {
    galaxy::timeline::record(galaxy::timeline::Event::ListOpsBegin, serial, 0u);
    g_drawn_game_frame = list_game_frame;
    advance_idle_clock(serial);
    displays_before_ops(serial, !registry.freed_models.empty() || !registry.freed_meshes.empty() ||
                                    TextureStore::frees_images(textures.get()));
    rt_meshes(registry);  // the tracer's structures for the meshes this list brings or frees
    registries_.apply(registry, renderer_.submitted_fence_value());
    if (const std::string bad = walked != nullptr ? registries_.bad_id(*walked->data.list) : std::string{}; !bad.empty()) [[unlikely]] {
        walked->data.refused = true;
        static std::atomic<unsigned> told{0u};
        if (told.fetch_add(1u, std::memory_order_relaxed) < 4u) {
            std::fprintf(stderr, "[render] list %u refused: it names %s\n", serial, bad.c_str());
        }
        ::galaxy::loss::note(::galaxy::loss::Kind::ListRefused);
    }
    freed_textures_.clear();
    if (textures != nullptr) {
        texture_store_.apply_ops(*textures, freed_textures_);
        textures.reset();
    } else {
        texture_store_.release_held(freed_textures_);
    }
    retired_tables_.clear();
    registries_.forget_textures(freed_textures_, retired_tables_);
    give_up_released_lists();
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
    // Draws with texture lists keep no tables: their lists are written each walk.
    if (!renderer_.bindless()) {
        for (const gpu::Table table : retired_tables_) {
            renderer_.retire_texture_table(table);
        }
    }
#endif
    for (const std::uint32_t id : freed_textures_) {
        if (TextureStore::is_target(id)) {
            renderer_.free_target(id, texture_store_);
            target_slots_.forget(id);  // forget_textures dropped the tables naming it
        }
    }
    // Tables no walk has named for a long while give up what was built for them (core::Registries::retire_idle_tables).
    // The idle time and the sweep interval are game frames (this list's serial), whatever the rate shows them at.
    const std::uint64_t game_frame = serial;
    if (game_frame >= table_sweep_at_) {
        table_sweep_at_ = game_frame + core::Registries::kTableSweepFrames;
        retired_tables_.clear();
        registries_.retire_idle_tables(game_frame, retired_tables_, core::Registries::kTableIdleFrames);
        give_up_released_lists();
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
        if (!renderer_.bindless()) {
            for (const gpu::Table table : retired_tables_) {
                renderer_.retire_texture_table(table);
            }
        }
#endif
    }
    // --diagnostics memory: every 600 game frames, the texture tables and where the video memory is.
    if (game_frame >= table_log_at_ && ::galaxy::diagnosing(::galaxy::kDiagnoseMemory)) {
        table_log_at_ = game_frame + 600u;
        const core::Registries::TableCounts tables = registries_.table_counts();
        std::fprintf(stderr, "[render] texture tables: %u live, %u retired (%llu released since the start)\n", tables.live,
                     tables.retired, static_cast<unsigned long long>(tables.retirements));
        const TextureStore::BudgetStats held = texture_store_.budget_stats();
        std::fprintf(stderr, "[render] textures: %u resident, %llu KB; made levels on the card for %u of %u\n", held.resident,
                     static_cast<unsigned long long>(held.resident_bytes >> 10u), held.made_held, held.made);
#if !defined(NEBULA_GPU_VULKAN) && !defined(NEBULA_GPU_METAL) && !defined(NEBULA_GPU_D3D11)
        // The same 600 frames: where the process's video memory is (the renderer adds its own targets, rings and heaps).
        Renderer::VideoMemoryOutside outside;
        const PlacedTextureAllocator::Stats texture_heap = texture_store_.backend().heap_stats();
        outside.texture_heap_bytes = texture_heap.heap_bytes;
        outside.texture_used_bytes = texture_heap.used_bytes;
        outside.texture_heaps = texture_heap.heaps;
        outside.texture_committed = texture_heap.committed_fallbacks;
        outside.staging_bytes = TextureStore::staging_bytes();
        const core::Registries::MemoryStats meshes = registries_.memory_stats();
        outside.mesh_pages = meshes.pages;
        outside.mesh_empty_pages = meshes.empty_pages;
        outside.mesh_page_bytes = meshes.page_bytes;
        outside.mesh_local_bytes = meshes.local_bytes;
        outside.mesh_live_bytes = meshes.live_bytes;
        outside.slot_bytes = meshes.slot_bytes;
        outside.slots = meshes.slots;
        display_pictures_.for_each_texture([&](gpu::TextureObject* texture) {
            outside.picture_bytes += renderer_.allocation_bytes(texture);
            ++outside.picture_count;
        });
        outside.pipelines = pipelines_.created();
        renderer_.log_video_memory(outside);
#else
        // The same 600 frames: the device-local heap as the driver and the allocator read it (the renderer adds its images and rings).
        Renderer::VideoMemoryOutside outside;
        outside.staging_bytes = TextureStore::staging_bytes();
        const core::Registries::MemoryStats meshes = registries_.memory_stats();
        outside.mesh_pages = meshes.pages;
        outside.mesh_empty_pages = meshes.empty_pages;
        outside.mesh_page_bytes = meshes.page_bytes;
        outside.mesh_local_bytes = meshes.local_bytes;
        outside.mesh_live_bytes = meshes.live_bytes;
        outside.slot_bytes = meshes.slot_bytes;
        outside.slots = meshes.slots;
        display_pictures_.for_each_texture([&](gpu::TextureObject* texture) {
            outside.picture_bytes += Renderer::allocation_bytes(texture);
            ++outside.picture_count;
        });
        outside.pipelines = pipelines_.created();
        renderer_.log_video_memory(outside);
#endif
    }
    galaxy::timeline::record(galaxy::timeline::Event::ListOpsEnd, serial, 0u);
}

void RenderCore::block_models_of(const NebulaFrameList& list, const core::RegistryOps& own, std::uint32_t serial) {
    frame_deferred_registries_.clear();
    for (const DeferredOps& d : deferred_ops_) {
        if (d.serial < serial) {
            frame_deferred_registries_.push_back(&d.registry);
        }
    }
    core::IncomingModels& incoming = frame_incoming_models_;
    incoming.gather(own, frame_deferred_registries_.data(), frame_deferred_registries_.size());
    std::vector<const core::GpuModel*>& models = frame_block_models_;
    models.assign(list.block_count, nullptr);
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        if (const std::uint32_t id = list.blocks[b].model; id != 0u) {
            const core::GpuModel* const model = incoming.incoming(id);
            models[b] = model != nullptr ? model : registries_.model_if_held(id);
        }
    }
}

RenderCore::RingBytes RenderCore::ring_bytes_of(const NebulaFrameList& list, const std::vector<const core::GpuModel*>& models) {
    RingBytes bytes;
    bytes.matrix = std::size_t{list.item_count} * 16u + 32u;
    for (std::uint32_t b = 0; b < list.block_count; ++b) {
        const std::size_t matrices = models[b] != nullptr ? models[b]->draw_matrices.size() : list.blocks[b].joint_count;
        bytes.matrix += matrices * core::kRowsPerMatrix * 16u * 2u;
    }
    bytes.matrix += std::size_t{core::light_set_rows(0u)} * 16u;
    for (std::uint32_t s = 0; s < list.light_set_count; ++s) {
        bytes.matrix += std::size_t{core::light_set_rows(list.light_sets[s].count)} * 16u;
    }
    bytes.matrix += std::size_t{list.instance_row_count} * 16u;
    // Past its rows and instance table a walk puts in the ring: the instance table's alignment, the compose pass's cameras and
    // their inverses, the page its next write starts on, and the pass's inputs where the ring's kept region has no room for
    // them (the walk copies them into its frame, keep_compose_inputs; the caller's to add). The ring has no chunks (the pass
    // writes into it): a frame these do not fit makes it again before the frame, not on a worker (UploadRing::must_grow_now).
    bytes.matrix += 256u + std::size_t{list.camera_count} * 6u * 16u + compose::kPageBytes + 16u;
    bytes.vertex = list.ring_vertex_bytes;
    bytes.index = std::size_t{list.ring_index_count} * sizeof(std::uint32_t);
    bytes.constant = std::size_t{list.view_count} * (sizeof(core::ViewRows) + 255u);
    for (std::uint32_t c = 0; c < list.constants_count; ++c) {
        const auto& constants = list.constants[c];
        bytes.constant += (std::size_t{constants.vertex_rows} + constants.pixel_rows) * 16u + 512u;
    }
    return bytes;
}

void RenderCore::begin_walk_frame(ListEntry& entry) {
    const RenderConfig render = get_render_config();
    enhanced_lighting_ = render.enhanced_lighting;
    effects_lit_ = lights_effects(render);
    pixel_lit_ = lights_at_pixel(render);
    curved_refine_ = render.curved_surfaces;
    console_distance_ = console_draw_distance(render);
    // G10.15: the renderer's last choice (dynamic_resolution.h: 0 in a run of fixed steps unless a test's switch walks it).
    detail_eased_ = g_detail_eased.load(std::memory_order_relaxed);
    wide_scene_ = scene_wide(render);
    // Not under the tracer: its sky and bounce light is the occlusion, and the screen's over it darkened every corner
    // twice and cost its time for nothing (C14). Until the tracer has started (its staged start) the screen's stays.
    ambient_occlusion_ = render.ambient_occlusion && !rt::rt_active() && renderer_.ambient_occlusion_ready();
#if !defined(NEBULA_RT_HOST)
    // No tracer on this renderer (rt_glue.cpp's picture_takes tells it where there is): the game leaves out the player's
    // wall shade while the screen's occlusion runs, and draws it while it does not (P0-4).
    galaxy::rt_game_set_picture_takes(ambient_occlusion_ ? galaxy::kPictureTakesOcclusion : 0u);
#endif
    // The complete native list is available before begin_frame can resize a
    // ring. Include all eye/world rows, even rows a particular program omits.
    const NebulaFrameList& list = *entry.data.list;
    // The models as they will be when this list walks: its own registrations and those of the lists left undrawn before it,
    // whose operations the walk applies first (core::IncomingModels), over the registry's.
    block_models_of(list, entry.registry_ops, entry.data.serial);
    RingBytes bytes = ring_bytes_of(list, frame_block_models_);
    // Inputs kept already count too: the walk packs them again when their motions are first ready or the placed views change
    // (plan_compose), and keeps that packing anew.
    {
        const UploadRing& rows_ring = renderer_.matrix_ring();
        const std::size_t inputs = core::compose_inputs_bound(list, frame_block_models_);
        if (inputs != 0u && !rows_ring.kept_fits(inputs, 16u)) {
            bytes.matrix += inputs;
        }
    }
    // The displays' pictures are drawn in this frame's slot, after it (core/display_walk.cpp).
    for (const DisplayState& state : displays_) {
        bytes.matrix += state.ring.matrix;
        bytes.vertex += state.ring.vertex;
        bytes.index += state.ring.index;
        bytes.constant += state.ring.constant;
    }
    renderer_.matrix_ring().require_frame_bytes(bytes.matrix);
    renderer_.vertex_ring().require_frame_bytes(bytes.vertex);
    renderer_.index_ring().require_frame_bytes(bytes.index);
    renderer_.constant_ring().require_frame_bytes(bytes.constant);
    // A ring gives memory back only on a frame without the 3D scene (a load's, a fade's): making it again there shows nothing.
    const bool shrink_moment = (list.flags & NEBULA_FRAME_HAS_SCENE) == 0u;
    for (UploadRing* ring : {&renderer_.matrix_ring(), &renderer_.vertex_ring(), &renderer_.index_ring(), &renderer_.constant_ring()}) {
        ring->set_shrink_moment(shrink_moment);
    }
    renderer_.begin_frame();
    picture_made_in_chunk_ = false;
    // Whether the renderer's bloom is built (NEBULA_OPTION_BLOOM): without it, no bloom.
    bloom_route_.store(renderer_.game_bloom_ready() ? 1u : 0u, std::memory_order_relaxed);
    // begin_frame() applies a pending internal-resolution change, so copies take the scale the scene target
    // has now, not the setting, which can change in between.
    if (renderer_.frame_map() != display_pictures_.frame_map()) {
        display_pictures_.set_frame_map(renderer_.frame_map());
    }
    display_pictures_.begin_frame(renderer_.frame_slot(), kFramesInFlight);
    texture_store_.begin_frame(renderer_.frame_slot(), kFramesInFlight);
    // The levels the cook made are on the card while the look reads them (the walk's native_look).
    texture_store_.follow_made_levels(enhanced_lighting_ || rt::rt_wanted());
    enforce_video_memory();
    // New textures upload through this frame's command list.
    renderer_.attach_texture_uploads(texture_store_);
    {
        bool mods_moved = false;
        if (const std::uint64_t generation = texture_pack_mod_folders_generation();
            generation != texture_pack_mods_generation_) {
            texture_pack_mods_generation_ = generation;
            texture_pack_mod_folders_ = texture_pack_mod_folders();
            texture_pack_mod_categories_off_ = texture_pack_mod_categories_off();
            mods_moved = true;
        }
        if (const std::uint64_t asked = galaxy::mods::texture_reload_asked(); asked != texture_reload_taken_) {
            texture_reload_taken_ = asked;
            mods_moved = true;
        }
        std::uint64_t budget_bytes = static_cast<std::uint64_t>(render.texture_pack_budget_mb) << 20u;
        if (render.texture_pack_budget_mb == RenderConfig::kTexturePackBudgetAutomatic && texture_pack_room_.now() != 0u) {
            budget_bytes = texture_pack_room_.now();
        }
        if (texture_pack_cap_bytes_ != 0u && budget_bytes > texture_pack_cap_bytes_) {
            budget_bytes = texture_pack_cap_bytes_;
        }
        // The settings are built and compared only when something they are made of may have changed.
        const bool moved = !texture_pack_settings_applied_ || mods_moved ||
                           texture_pack_settings_.enabled != render.texture_packs ||
                           texture_pack_settings_.preload != render.texture_pack_preload ||
                           texture_pack_settings_.dump != render.texture_dump ||
                           texture_pack_settings_.budget_bytes != budget_bytes;
        static const std::filesystem::path dumps = texture_dump_directory();
        TexturePackSettings settings{};
        settings.enabled = render.texture_packs;
        settings.preload = render.texture_pack_preload;
        settings.dump = render.texture_dump;
        settings.budget_bytes = budget_bytes;
        settings.reload = texture_reload_taken_;
        if (moved) {
            // Each mod's pack, the lowest in the mods list first (the last wins a texture).
            settings.packs = texture_pack_mod_folders_;
            settings.pack_categories_off = texture_pack_mod_categories_off_;
            settings.dumps = dumps;
        }
        if (moved && (!texture_pack_settings_applied_ || !(settings == texture_pack_settings_))) {
            texture_store_.configure_texture_packs(settings);
            texture_pack_settings_ = std::move(settings);
            texture_pack_settings_applied_ = true;
        }
        // A textures reload is served once the index built for it is live; with no pack folders there is none to build.
        if (texture_reload_taken_ != texture_reload_served_ && texture_pack_settings_applied_) {
            const bool on = texture_pack_settings_.enabled;
            if (!on || texture_pack_settings_.packs.empty() || texture_store_.texture_pack_live_reload() == texture_reload_taken_) {
                texture_reload_served_ = texture_reload_taken_;
                galaxy::mods::texture_reload_served(texture_reload_served_, on);
            }
        }
    }
    // HD movie replacements: the movies folder beside the settings, then the mods' movies/ folders.
    if (const std::uint64_t generation = movie_mod_folders_generation(); generation != movie_mods_generation_) {
        movie_mods_generation_ = generation;
        std::vector<std::filesystem::path> folders;
        if (std::filesystem::path movies = movie_directory(); !movies.empty()) {
            folders.push_back(std::move(movies));
        }
        for (std::filesystem::path& folder : movie_mod_folders()) folders.push_back(std::move(folder));
        movie_playback_.configure(std::move(folders), [this](std::uint64_t size) {
            return texture_store_.backend().create_upload_chunk(size);
        });
    }
    // What the services queued before this list: its ids exist when it walks, and the lists before it have walked. The
    // lists left undrawn behind a newer one gave theirs to deferred_ops_ (defer_list_ops): first, in their order.
    // A display's wait there too, for the next list: they may free what this one still names.
    if (entry.ops_waiting) {
        apply_deferred_ops(entry.data.serial);
        entry.ops_waiting = false;
        apply_list_ops(entry.registry_ops, entry.texture_ops, entry.data.serial, entry.data.list->game_frame, &entry);
    }
    registries_.reclaim(renderer_.completed_fence_value());
    instance_blocks_.walk_began(renderer_.submitted_fence_value());
    instance_blocks_.reclaim(renderer_.completed_fence_value());
    // Finished replacements upload here and take the place of their originals.
    texture_store_.apply_texture_packs();
    // The movie frame this walk draws, as the movie quad's planes.
    if (render_movie_frame_.frame != MovieFrameMark::kNone || texture_store_.movie_override_active()) {
        movie_drawn_since_report_ = true;
        const bool due = movie_stats_report_.due();
        // The frame of this picture's own present moment on a display of this refresh (MV3-MV5, MovieFrameClock); with
        // neither known, the frame the step named.
        const double present_seconds = picture_moment_qpc_ > 0 ? static_cast<double>(picture_moment_qpc_) /
                                                                      static_cast<double>(galaxy::qpc_frequency())
                                                                : -1.0;
        texture_store_.set_movie_override(render_movie_frame_, movie_playback_.frame(render_movie_frame_, present_seconds,
                                                                                    renderer_.display_refresh_hz()));
        // Once after its first 60 frames as well: a process ends without stopping this thread, and a test's fixed
        // steps play a movie in less wall time than the first four seconds.
        if (++movie_walks_ == 60u || due) {
            report_movie_stats();
        }
    } else if (movie_drawn_since_report_) {
        movie_walks_ = 0u;
        report_movie_stats();  // the movie stopped: its counts once more
    }
    // Pipelines not yet asked for, for the settings in use.
    {
        const bool wide = wide_scene_ || renderer_.light_scene();
        const bool float_scene = renderer_.float_scene();
        // Native interpolation replays geometry and does not write temporal reconstruction targets.
        const bool motion = renderer_.temporal_mode();
        const bool one_pass = motion && renderer_.motion_pass_only();
        const bool shared = motion && renderer_.temporal_targets_shared();
        const bool layer = motion && renderer_.has_layer_targets();
        const unsigned samples = renderer_.scene_samples_log2();
        if (pipelines_settle_list_ != 0u) {
            pipelines_settle_.drew(std::exchange(pipelines_settle_list_, 0u), pipelines_.misses() - display_misses_);
        }
        follow_vis_forms();
        const std::uint32_t settings =
            samples | (wide ? 4u : 0u) | (motion ? 8u : 0u) | (pixel_lit_ ? 16u : 0u) | (one_pass ? 32u : 0u) |
            (float_scene ? 64u : 0u) | (shared ? 128u : 0u);
        if (settings != pipelines_settings_) {
            if (pipelines_queued_.load(std::memory_order_relaxed) != 0u) {
                // Every registered pipeline queued again for the new settings (samples, wide, motion, lit, one pass, HDR).
                std::fprintf(stderr, "[pipelines] the scene's settings changed (%x -> %x): every pipeline is queued again\n",
                             pipelines_settings_, settings);
                pipelines_settle_.begin();
                (void)core::gPresentGate.take_most_in_play();
                pipelines_requeued_at_ = std::chrono::steady_clock::now();
                pipelines_requeued_ = true;
            }
            pipelines_settings_ = settings;
            pipelines_queued_.store(0u, std::memory_order_relaxed);
        }
        const std::uint32_t count = registries_.pipeline_count();
        if (pipelines_queued_.load(std::memory_order_relaxed) != count) {
            const std::vector<unsigned> variants = prepared_scene_variants(samples, wide, float_scene);
            std::vector<core::Pipelines::Prepared> entries;
            entries.reserve(count - pipelines_queued_.load(std::memory_order_relaxed));
            for (std::uint32_t id = pipelines_queued_.load(std::memory_order_relaxed); id < count; ++id) {
                const core::PipelineEntry& pipeline = registries_.pipeline(id);
                if (id >= pipelines_noted_) {
                    pipelines_.note_registered(pipeline);  // after the first picture: not in the cook's list
                }
                if (pipeline.lit_form && !pixel_lit_) {
                    continue;
                }
                entries.push_back({id, std::make_shared<const core::PipelineEntry>(pipeline)});
            }
            pipelines_.prepare(entries, variants, motion, layer, one_pass, shared, pipelines_queued_.load(std::memory_order_relaxed) == 0u);
            pipelines_queued_.store(count, std::memory_order_relaxed);
            pipelines_noted_ = std::max(pipelines_noted_, count);
        }
        // The requeue's end: how long it took and what a Present in play met at worst (present_gate.h kInPlayBackground).
        if (pipelines_requeued_ && pipelines_.pending() == 0u) {
            pipelines_requeued_ = false;
            const auto [most, background] = core::gPresentGate.take_most_in_play();
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - pipelines_requeued_at_).count();
            std::fprintf(stderr, "[pipelines] queued again and made in %lld ms; in play at most %u creations in flight at once, %u of them nothing waited for (%u Presents held so far)\n",
                         static_cast<long long>(ms), most, background, core::gPresentGate.play_waits());
        }
        pipelines_.follow_saves(g_rt_pipelines_made.load(std::memory_order_acquire));
        // Fixed steps, and the scenes after a setting changed in play (PipelineSettle): a missing pipeline is waited for, not
        // left out.
        // Nor the visibility forms still being loaded behind a tracer turned on in play (Pipelines::vis_needed).
        // A scene's load gate drains the queue and the left forms here.
        pipelines_.set_wait_for_missing((galaxy::extensions::flags() & NEBULA_EXT_FIXED_STEPS) != 0u || pipelines_settle_.waits() ||
                                        (rt_ready_ && pipelines_.vis_left() != 0u));
        if (pipelines_drain_.exchange(false, std::memory_order_acq_rel)) {
            pipelines_.drain();
        }
    }
    rt_hold_for_start();  // a hidden start's tracer, made beside the raster's pipelines just queued (core/rt_glue.cpp)
    renderer_.bind_scene();
}

// G10.13: the second picture of a 3-D scene presented after a load ends g_load_end_pending (the step clock's hold); a
// picture presented while a scene loads starts the count again.
void RenderCore::note_load_end_shown(const NebulaFrameList& list) noexcept {
    if (g_scene_loading.load(std::memory_order_relaxed) == 1) {
        load_end_shown_ = 0u;
        return;
    }
    if ((list.flags & NEBULA_FRAME_HAS_SCENE) == 0u || g_load_end_pending.load(std::memory_order_relaxed) != 1) {
        return;
    }
    if (++load_end_shown_ >= 2u) {
        load_end_shown_ = 0u;
        g_load_end_pending.store(0, std::memory_order_relaxed);
        std::fputs("[load] the scene's first pictures shown: the step clock catches up again\n", stderr);
    }
}

// One frame on the display's clock: `entry` at its time, into a picture. Real frames (t = 1) end what the list writes.
void RenderCore::walk_frame(ListEntry& entry, const core::WalkTime& time, bool present) {
    render_pointer_response_ = entry.pointer_response;
    render_movie_content_ = entry.prerecorded_movie;
    render_movie_frame_ = entry.movie_frame;
    render_still_run_ = entry.still_run;
    begin_walk_frame(entry);
    galaxy::timeline::record(galaxy::timeline::Event::WalkBegin, entry.data.serial, time.generated ? 1u : 0u);
    galaxy::pacing::walk_began();
    walk_list(entry.data, entry.before != nullptr ? &entry.before->data : nullptr, time);
    galaxy::pacing::walk_ended();
    galaxy::timeline::record(galaxy::timeline::Event::WalkEnd, entry.data.serial, 0u);
    const bool real = time.t >= 1.0f;
    const DisplayTexture* selected = present ? display_pictures_.latest() : nullptr;
    const std::string snapshot_path = selected != nullptr ? picture_snapshot_path(real ? NEBULA_EXT_PICTURE_GAME : NEBULA_EXT_PICTURE_GENERATED) : std::string{};
    if (selected != nullptr) {
        if (!snapshot_path.empty()) {
            renderer_.set_debug_capture_paths(snapshot_path);
        }
        galaxy::pacing::shows_still_run(presented_still_run(*selected));
        screenshot::set_in_between(!real);
        renderer_.present(selected, !snapshot_path.empty());
        screenshot::set_in_between(false);
        if (!snapshot_path.empty()) {
            renderer_.set_debug_capture_paths({});
        }
    }
    (void)renderer_.end_frame(
        selected != nullptr,
        [](void*, std::uint64_t fence_value) {
            galaxy::timeline::record(galaxy::timeline::Event::RenderSubmitted, 0u, fence_value);
        },
        nullptr, time.generated);
    galaxy::pacing::drop_description();
    if (selected != nullptr && real) {
        note_load_end_shown(*entry.data.list);
        note_picture_shown(*selected);
        last_presented_slot_.store(selected->slot, std::memory_order_relaxed);
    } else if (selected != nullptr) {
        // A picture drawn between the game's frames is a frame shown too: the benchmark measures every one.
        galaxy::bench::note_new_picture(static_cast<std::uint64_t>(std::max<std::int64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(), 0)));
    }
    // Nonblocking: a later frame writes a finished present snapshot.
    renderer_.debug_log_backbuffer_readback();
    ++frame_index_;
    if (real) {
        release_lists_before(entry);
    }
}

// G10.13 (list_still.h): the run of the same picture an arriving list belongs to. An image written again or a movie frame
// changes what the same list shows; the pacing record's Picture::still_run.
std::uint64_t RenderCore::list_still_run(const FrameChunk& chunk) {
    const bool changed = chunk.prerecorded_movie || TextureStore::updates_images(chunk.texture_ops.get());
    return list_still_.arrive(chunk.list, lead_covered() == 1, changed);
}

// The run of a picture about to be presented: 0 when a pipeline was made since the picture presented before (a draw left out
// then may show now) or a black picture went to the screen since (the screen changed between the two).
std::uint64_t RenderCore::presented_still_run(const DisplayTexture& picture) noexcept {
    const std::uint64_t made = pipelines_.created();
    const bool unchanged = made == still_pipelines_ && !still_after_black_;
    still_pipelines_ = made;
    still_after_black_ = false;
    return unchanged ? picture.still_run : 0u;
}

void RenderCore::render_frame_on_thread(FrameChunk& chunk) {
    // An extension's lose_gpu_device: Direct3D 12 removes its device; the others have no call for that, so Vulkan's next
    // submission reports VK_ERROR_DEVICE_LOST, Direct3D 11's next present DXGI_ERROR_DEVICE_REMOVED and Metal's next
    // command buffer a lost device. All go on through the loss recovery below.
    if (g_lose_device.exchange(false, std::memory_order_acq_rel)) [[unlikely]] {
        asked_loss_frame_ = frame_index_;
        std::cerr << "[gpu] device lost (asked) at frame " << frame_index_ << '\n';
        renderer_.lose_device();
    }
    rt_follow_setting();  // ray tracing starts or stops with the config.ini flag (core/rt_glue.cpp); nothing when it is off
    {
        // Interpolated frames: a present rate above 60. Decided per list.
        const RenderConfig cfg = get_render_config();
        const double rate = present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, renderer_.display_refresh_hz());
        interp_on_ = renderer_.interpolation_mode();
        const unsigned frames = interp_on_ ? interpolated_frames_per_game_frame(rate) : 0u;
        g_in_between_on.store(frames != 0u, std::memory_order_relaxed);
        if (frames != schedule_.configured()) {
            schedule_.configure(frames, galaxy::qpc_now());
        }
        if (!interp_on_) {
            schedule_.forget_walked();
        }
    }
    const std::uint64_t still_run = list_still_run(chunk);  // before list_arrived takes the chunk's operations
    ListEntry& entry = list_arrived(chunk);
    entry.still_run = still_run;
    const NebulaFrameList& list = *chunk.list;
    bool shows = (list.flags & NEBULA_FRAME_HOLD) == 0u;
    if (shows) {
        shows = false;
        for (std::uint32_t p = list.pass_count; p != 0u && !shows; --p) {
            shows = list.passes[p - 1u].kind == NEBULA_PASS_SHOW;
        }
    }
    if (interp_on_ && shows && !interp_stopping_ && chunk.shows && !(chunk.present_swap_chain && chunk.black)) {
        // On a card slower than the steps the late list is left here too, while the sequence before it plays on: its own
        // sequence would walk it whether or not a picture of it was shown. Its services' operations come after the playing
        // list's, so that one has walked.
        if (!schedule_.waiting() && interp_entry_ != nullptr && !interp_entry_->ops_waiting && calibration_.stage == 0u &&
            !native_settings_overlay_visible() && !frame_generation_running() && core::may_go_undrawn(list) && deferred_room(entry) && (late_for_newer(chunk) || planted_drop(entry))) {
            entry.undrawn = true;
            note_planted_drop(entry);
            defer_list_ops(entry);
            note_list_undrawn();
            return;
        }
        // It walks on the display's clock, after the frames between it and the list before: its sequence starts as it
        // arrives (I-004), on its own step's moment. A present already asked for it only feeds the cadence count.
        start_interp_sequence(entry, chunk.list_asked_qpc, chunk.list_step_qpc);
        interp_list_shown_ = true;
        if (chunk.present_swap_chain) {
            schedule_.note_step(chunk.present_asked_qpc, game_wait_qpc_.load(std::memory_order_relaxed));
        }
        // With in-between pictures the step's work ends at its list's hand-over, where its sequence starts (I-004): the
        // render thread's take can come a refresh later, after its wait for the display, and that wait is not the
        // step's. Without them the step's own picture is presented from the take, so its refresh is missed by the take.
        record_step_work(chunk.list_step_qpc, schedule_.configured() != 0u && chunk.list_asked_qpc != 0 ? chunk.list_asked_qpc
                                                                                                       : galaxy::qpc_now());
        constexpr std::uint32_t kFixedBetween = NEBULA_EXT_FIXED_STEPS | NEBULA_EXT_IN_BETWEEN;
        if ((galaxy::extensions::flags() & kFixedBetween) == kFixedBetween) {
            // A test's fixed steps have no real time to be between: each shows the picture half way to it, then its own.
            render_generated_frame(0.5f);
            interp_presenting_real_ = true;
            render_generated_frame(1.0f);
            interp_presenting_real_ = false;
            (void)schedule_.supersede();
            return;
        }
        advance_interp_sequence(false);
        return;
    }
    // A list the game does not show yet (black, the start skipping frames), shown by the present the next step asks
    // for, or none with in-between pictures: walked as it comes, after the sequences end.
    interp_list_shown_ = false;
    interp_picture_qpc_ = 0;  // no sequence: no stall of the schedule's to tell
    end_interp_sequences();

    // Presents with this frame only when asked or when a frame's end presents (not while the output is black, the settings
    // overlay draws over every present, or a temporal upscaler or frame generation keeps its own time).
    render_pointer_response_ = entry.pointer_response;
    render_movie_content_ = entry.prerecorded_movie;
    render_movie_frame_ = entry.movie_frame;
    render_still_run_ = entry.still_run;
    const OwnWork work;
    // 2D: a list whose picture the present rate leaves unshown (under 60 a second: at 30 every other step's) is not drawn,
    // so the GPU's time follows the pictures shown, not the steps; nor a late one with a newer behind it (LateLists), so
    // the steps keep their rate on a card that does not. Its services' operations are applied all the same
    // (begin_walk_frame); with no picture made nothing presents (frame_end_present), and an asked present repeats the shown
    // picture, which it skips. The next list pairs with the one drawn before it (list_arrived).
    entry.undrawn = shows && (list_may_go_undrawn(chunk, list) || (planted_drop(entry) && !chunk.black && core::may_go_undrawn(list)));
    if (entry.undrawn) {
        note_planted_drop(entry);
    }
    if (entry.undrawn && !chunk.present_swap_chain && !chunk.black && deferred_room(entry)) {
        defer_list_ops(entry);
        // Nothing to present either (a frame's end presents only a picture made in it): the step's work ends here.
        note_list_undrawn();
        record_step_work(chunk.list_step_qpc, galaxy::qpc_now());
        release_lists_before(entry);
        return;
    }
    begin_walk_frame(entry);
    const std::int64_t walk_began = calibration_.stage != 0u ? galaxy::qpc_now() : 0;
    if (!entry.undrawn) {
        galaxy::timeline::record(galaxy::timeline::Event::WalkBegin, entry.data.serial, 0u);
        galaxy::pacing::walk_began();
        // Its one picture, at its own step: the history starts over where it begins a newer shot (F5).
        core::WalkTime time;
        time.reset = picture_continuity_.picture(entry.snapshot.get(), 1.0f).reset;
        walk_list(entry.data, entry.before != nullptr ? &entry.before->data : nullptr, time);
        galaxy::pacing::walk_ended();
        galaxy::timeline::record(galaxy::timeline::Event::WalkEnd, entry.data.serial, 0u);
    } else {
        note_list_undrawn();
    }
    if (calibration_.stage != 0u) [[unlikely]] {
        calibrate_first_start((list.flags & NEBULA_FRAME_HAS_SCENE) != 0u,
                              static_cast<double>(galaxy::qpc_now() - walk_began) * 1000.0 / static_cast<double>(galaxy::qpc_frequency()));
    }

    const bool frame_end_present = !chunk.present_swap_chain && picture_made_in_chunk_ && frame_end_presents_.load(std::memory_order_relaxed) &&
                              !interp_on_ && !black_shown_ && !native_settings_overlay_visible() && !renderer_.temporal_mode() &&
                              !frame_generation_running();
    const bool presents = chunk.present_swap_chain || frame_end_present;
    const DisplayTexture* selected_display = chunk.black ? nullptr : display_pictures_.latest();
    const bool duplicate_display_present =
        selected_display != nullptr && selected_display->picture_number == last_presented_picture_.load(std::memory_order_relaxed);
    const bool skip_duplicate_present = presents && duplicate_display_present && !native_settings_overlay_visible();
    // Desktop Linux: a present queued behind this one shows this picture or a newer (render_queue.h, the newest
    // picture's rule). Before the present rate's judgement, which counts the presents it lets through.
    const bool skip_newer_present = kPresentNewestOnly && presents && selected_display != nullptr &&
                                    !skip_duplicate_present && newer_present_queued(chunk);
    const bool skip_rate_present = presents && selected_display != nullptr && !skip_duplicate_present &&
                                   !skip_newer_present && !native_settings_overlay_visible() && skip_for_present_rate();
    const bool present_swap_chain =
        presents && selected_display != nullptr && !skip_duplicate_present && !skip_newer_present && !skip_rate_present;
    const bool present_black = chunk.present_swap_chain && chunk.black;
    if (!present_black && presents) {
        black_shown_ = false;
    }
    if (interp_on_ && present_swap_chain && !duplicate_display_present) {
        note_interp_real_present();
    }
    std::int64_t handed_qpc = 0;  // the picture handed to the renderer's present (the step's work ends here on Metal)
    bool black_drawn = false;     // into this frame's swap chain image: the frame's end hands it over
    if (present_swap_chain) {
        const std::string snapshot_path = picture_snapshot_path(duplicate_display_present ? NEBULA_EXT_PICTURE_REPEAT : NEBULA_EXT_PICTURE_GAME);
        if (!snapshot_path.empty()) {
            renderer_.set_debug_capture_paths(snapshot_path);
        }
        {
            // A frame's end that presents (no present asked: in-between pictures off) shows its list's step: the moment
            // it was meant for is that step's, as the pacing record defines it (galaxy/pacing.h). The present's own
            // moment moves with each step's work, so two steps a step apart counted as asked 3 refreshes apart when one
            // took 2 ms longer, and a picture shown 4 after as a refresh missed (R-009); and the step's delay went
            // unmeasured.
            const std::int64_t step = chunk.step_moment_qpc != 0 ? chunk.step_moment_qpc : chunk.list_step_qpc;
            const std::int64_t asked = chunk.present_asked_qpc != 0 ? chunk.present_asked_qpc
                                       : step != 0                  ? step
                                                                    : galaxy::qpc_now();
            galaxy::pacing::describe(asked, content_moment_qpc(step, 1.0, asked), step, false);
            galaxy::pacing::shows_still_run(presented_still_run(*selected_display));
        }
        handed_qpc = galaxy::qpc_now();
        renderer_.present(selected_display, !snapshot_path.empty());
        newest_hold_.presented(handed_qpc, galaxy::qpc_now(), game_step_ticks());
        if (!snapshot_path.empty()) {
            renderer_.set_debug_capture_paths({});
        }
    } else if (present_black) {
        black_drawn = present_black_picture(true);
    }
    // A black picture is presented like any other: not handed over, the display kept the last picture, and on Vulkan the
    // image taken for it was never given back, so after two or three the next one waited its whole second.
    (void)renderer_.end_frame(
        present_swap_chain || black_drawn,
        [](void*, std::uint64_t fence_value) {
            galaxy::timeline::record(galaxy::timeline::Event::RenderSubmitted, 0u, fence_value);
        },
        nullptr);
    galaxy::pacing::drop_description();
    if (presents && present_swap_chain && selected_display != nullptr) {
        note_load_end_shown(list);
        note_picture_shown(*selected_display);
        last_presented_slot_.store(selected_display->slot, std::memory_order_relaxed);
    }
    if (present_swap_chain && !interp_on_ && !interp_stopping_) {
        // No sequence plays this frame (no in-between pictures): the arbiter judges it alone.
        const RenderConfig cfg = get_render_config();
        const std::int64_t now = galaxy::qpc_now();
        schedule_.frame_alone(now, work.spent(now), game_waited_ticks_,
                              present_frame_rate(presented_max_fps(cfg), cfg.vsync_interval, renderer_.display_refresh_hz()));
    }
    // The step's list walked and handed to the display: its work ends here for the host's frame phase. A renderer whose
    // present waits for the display's image (Metal: the display link gives a drawable a refresh) ends it where the picture
    // was handed over: that wait is the display's, and counted as the step's it made every step longer than its period,
    // so the frame phase took none of them and its budget stayed at its first guess. The other renderers' waits are taken
    // out by their moments (record_step_work).
    const std::int64_t done_qpc = galaxy::qpc_now();
    record_step_work(chunk.list_step_qpc, present_waits_for_image(renderer_) && handed_qpc != 0 ? handed_qpc : done_qpc);
    if (handed_qpc != 0 && step_at_place_) {
        // Up to its hand-over: the wait after its own present is every step's, for the refresh that takes it.
        locked_backlog_.presented(t_display_waits.within(chunk.list_step_qpc, handed_qpc), game_step_ticks());
    }
    // Nonblocking: a later frame writes a finished present snapshot.
    renderer_.debug_log_backbuffer_readback();
    ++frame_index_;
    release_lists_before(entry);
}


// The first start's settings for a picture of this size, until measured: the conservative height, and the two to time.
void RenderCore::arm_first_start(unsigned width, unsigned lines) {
    FirstStartCalibration& c = calibration_;
    const FirstHeights heights = first_heights(c.shared, lines);
    c.width = width;
    c.lines = lines;
    c.start = heights.start;
    c.heights[0] = heights.start;
    c.heights[1] = heights.other;
    c.measures = heights.measures;
    RenderConfig start = get_render_config_chosen();
    start.internal_height = c.start;
    set_render_config(start);
    c.armed = get_render_config_chosen();
    c.first_height = true;
    std::fprintf(stderr, "[settings] first start: %s memory, %ux%u: internal height %u until measured\n",
                 c.shared ? "shared" : "dedicated", width, lines, c.start);
}

// The heights timed again from the first: the pictures so far were another size's or another setting's. False where none
// were being timed.
bool RenderCore::restart_first_start_timing(unsigned height_now) {
    FirstStartCalibration& c = calibration_;
    if (c.stage < 2u) {
        return false;
    }
    if (!c.timing_was_on) {
        renderer_.set_gpu_timing(false);
    }
    c.stage = 1u;
    c.first_height = height_now == c.heights[0];
    c.frames = 0u;
    c.pixels.clear();
    c.ms.clear();
    c.cpu_over = 0.0;
    c.list_qpc = 0;
    return true;
}

// The first start's calibration, once a real list: in its first 3D scene, once the window's size has settled (first_start.h
// SettledSize; a change of it starts over) and the start's pipelines are made, each of two
// internal heights is shown kCalibrationSettle frames (the resize and the pass timers' 0.1 average settle) and timed
// kCalibrationSamples frames (the pass timers' sum); the fit's largest height that fits a heavy stage is kept. What is kept:
//   no GPU timestamps, the CPU the limit, no fit      the start's height
//   a height of the INTERNAL RESOLUTION row fits      the largest that does (match display when the panel's own fits)
//   even 480 lines is over the budget                 the PERFORMANCE preset (apply_performance_preset); 480 lines alone
//                                                     when any setting changed since the start
// Only the height is written, onto the settings as they are then.
void RenderCore::calibrate_first_start(bool scene, double walk_ms) {
    constexpr unsigned kCalibrationSettle = 45u;  // 0.9^45: under 1 % of the height before left in the timers' average
    // Timings started again for changed settings before the start's height is left and nothing is measured: each costs at
    // most two heights' 75 frames.
    constexpr unsigned kCalibrationRestarts = 3u;
    constexpr unsigned kCalibrationSamples = 30u;
    FirstStartCalibration& c = calibration_;
    if (galaxy::bench::running()) [[unlikely]] {
        end_first_start_calibration(0u, nullptr);  // a benchmark's heights are its own: nothing set, nothing saved
        return;
    }
    const RenderConfig chosen = get_render_config_chosen();
    if (!(chosen == c.armed)) {
        if (!same_resolution(chosen, c.armed)) {
            // The player chose the resolution (the menu, Nebula Settings): theirs stands, and nothing is set or saved.
            end_first_start_calibration(0u, nullptr);
            return;
        }
        // Another setting the player chose is taken in. The
        // pictures timed so far were another config's: timed again from the first height.
        c.armed = chosen;
        c.changed = true;
        if (restart_first_start_timing(chosen.internal_height)) {
            ++c.restarts;
            if (c.restarts <= kCalibrationRestarts) {
                std::fprintf(stderr, "[settings] first start: a setting changed while measuring: measured again (%u of %u)\n",
                             c.restarts, kCalibrationRestarts);
            }
        }
    }
    const int window_width = host_window::backbuffer_width, window_height = host_window::backbuffer_height;
    const galaxy::ContentViewport content = window_content(window_width, window_height);
    const auto content_width = static_cast<unsigned>(std::max(content.width, 0));
    const auto content_lines = static_cast<unsigned>(std::max(content.height, 0));
    const bool settled = c.size.note(static_cast<unsigned>(std::max(window_width, 0)), static_cast<unsigned>(std::max(window_height, 0)));
    if (!settled || content_width != c.width || content_lines != c.lines) {
        (void)restart_first_start_timing(chosen.internal_height);
        if (!settled) {
            return;
        }
        arm_first_start(content_width, content_lines);
    }
    if (!c.measures) {
        // An output no taller than the lowest height: match display, with nothing to choose.
        end_first_start_calibration(0u, nullptr);
        return;
    }
    // The settings menu over the scene: its pictures are not the scene's alone, and a height set while it is open would not
    // be the one its draft holds (an apply would write the draft's back as the player's). Held, then settled again.
    if (native_settings_overlay_visible()) {
        c.frames = 0u;
        return;
    }
    if (!scene) {
        return;
    }
    if (c.stage == 1u) {
        if (pipelines_.pending() != 0u) {
            return;
        }
        if (!c.first_height) {
            RenderConfig first = chosen;
            first.internal_height = c.heights[0];
            set_render_config(first);
            c.armed = get_render_config_chosen();
            c.first_height = true;
            return;
        }
        if (c.restarts > kCalibrationRestarts) {
            std::fprintf(stderr,
                         "[settings] first start: settings changed %u times while measuring: internal height %u stays, "
                         "nothing saved\n",
                         c.restarts, c.start);
            end_first_start_calibration(0u, nullptr);
            return;
        }
        c.timing_was_on = renderer_.gpu_timing_on();
        renderer_.set_gpu_timing(true);
        c.stage = 2u;
        c.frames = 0u;
        return;
    }
    // A pipeline made during the timing costs GPU time that is not the height's: the height starts over.
    if (pipelines_.pending() != 0u) {
        c.frames = 0u;
        return;
    }
    const std::int64_t now = galaxy::qpc_now();
    const std::uint64_t wait = game_wait_qpc_.load(std::memory_order_relaxed);
    const double game_ms = c.list_qpc != 0
                               ? static_cast<double>((now - c.list_qpc) - static_cast<std::int64_t>(wait - c.list_wait)) * 1000.0 /
                                     static_cast<double>(galaxy::qpc_frequency())
                               : 0.0;
    c.list_qpc = now;
    c.list_wait = wait;
    if (++c.frames <= kCalibrationSettle) {
        return;
    }
    GpuPassTime passes[32];
    const std::size_t count = renderer_.gpu_pass_times(passes, std::size(passes));
    double gpu_ms = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        gpu_ms += passes[i].ms;
    }
    if (gpu_ms <= 0.0) {
        end_first_start_calibration(c.start, "no GPU timestamps");
        return;
    }
    // One new picture a game step (the presents between show it again) with interpolation off, as a first start's defaults
    // leave it: the step is the GPU's period (resolution_fit.h's budget, the benchmark's too).
    constexpr double frame_ms = 1000.0 / galaxy::kGameStepsPerSecond;
    // The scene target as the renderer made it: a size it refused (the video memory check) shows as no spread, so no fit.
    c.pixels.push_back(static_cast<double>(renderer_.frame_map().width) * static_cast<double>(renderer_.frame_map().height));
    c.ms.push_back(gpu_ms);
    // The CPU's part: the walk near the step, or the game thread late on its own (its list period, less its waits on the
    // render thread, past 1.5 steps: FrameSchedule's cadence rule; the host's pacing sleep is in the period).
    c.cpu_over += walk_ms > kFitFrameShare * frame_ms || game_ms > 1.5 * frame_ms ? 1.0 : 0.0;
    if (c.frames < kCalibrationSettle + kCalibrationSamples) {
        return;
    }
    if (c.stage == 2u) {
        RenderConfig next = chosen;
        next.internal_height = c.heights[1];
        set_render_config(next);
        c.armed = get_render_config_chosen();
        c.stage = 3u;
        c.frames = 0u;
        c.list_qpc = 0;
        return;
    }
    // Most frames with the walk near the frame time or the game late on its own: the CPU sets the rate, not the pixels.
    if (c.cpu_over * 2.0 > static_cast<double>(c.ms.size())) {
        end_first_start_calibration(c.start, "the CPU is the limit");
        return;
    }
    const GpuTimeFit fit = fit_gpu_time(c.pixels.data(), c.ms.data(), c.ms.size());
    const double budget_ms = kFitFrameShare * frame_ms;
    const unsigned height = largest_fitting_height(fit, c.width, c.lines, kFitHeavyStage, budget_ms);
    std::fprintf(stderr, "[settings] first start measured: gpu ms = %.3f + %.3f a million pixels (%zu frames), a frame %.2f ms\n",
                 fit.a_ms, fit.b_ms_per_pixel * 1e6, c.ms.size(), frame_ms);
    if (fit.valid && c.lines > kFitLowestHeight &&
        predicted_gpu_ms(fit, scene_pixels(kFitLowestHeight, c.width, c.lines)) * kFitHeavyStage > budget_ms) {
        end_first_start_calibration(kFitLowestHeight, "even 480 lines is over the budget: the PERFORMANCE preset", true);
        return;
    }
    end_first_start_calibration(fit.valid ? height : c.start, fit.valid ? "measured" : "no fit");
}

// `why` null: nothing is set or saved (the player chose the resolution, a benchmark runs, settings changed too often).
// Otherwise `height` alone is written onto the settings as they are now, every other field the player's; `performance`:
// the PERFORMANCE preset with it, only when no setting changed since the calibration armed.
void RenderCore::end_first_start_calibration(unsigned height, const char* why, bool performance) {
    FirstStartCalibration& c = calibration_;
    if (c.stage >= 2u && !c.timing_was_on) {
        renderer_.set_gpu_timing(false);
    }
    c.stage = 0u;
    c.pixels = {};
    c.ms = {};
    if (why == nullptr) {
        return;
    }
    RenderConfig chosen = get_render_config_chosen();
    if (!same_resolution(chosen, c.armed)) {
        std::fprintf(stderr, "[settings] first start: the player chose the resolution, nothing kept\n");
        return;
    }
    const bool preset = performance && !c.changed && chosen == c.armed;
    if (preset) {
        apply_performance_preset(chosen);
    }
    chosen.internal_height = height;
    set_render_config(chosen);
    (void)save_render_config_to_file();
    std::fprintf(stderr, "[settings] first start: internal height %u kept (%s%s)\n", height, why,
                 performance && !preset ? "; a setting changed since the start: the height alone" : "");
}

void boot_step(const char* step) noexcept {
    static std::chrono::steady_clock::time_point last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    std::fprintf(stderr, "[boot] renderer %s %.0f ms\n", step,
                 std::chrono::duration<double, std::milli>(now - last).count());
    last = now;
}

// A part of a boot step, on whichever thread it ran: parts may lie beside each other, so they need not add up to the step.
void boot_part(const char* part, std::chrono::steady_clock::time_point from) noexcept {
    static const std::chrono::steady_clock::time_point first = from;
    const auto now = std::chrono::steady_clock::now();
    std::fprintf(stderr, "[boot] part %s %.1f ms at %.1f\n", part, std::chrono::duration<double, std::milli>(now - from).count(),
                 std::chrono::duration<double, std::milli>(from - first).count());
}

void note_layer_2d_lines(unsigned lines) noexcept {
    s_layer_2d_lines.store(lines, std::memory_order_relaxed);
}

unsigned layer_2d_lines() noexcept {
    return s_layer_2d_lines.load(std::memory_order_relaxed);
}


// With the frame's list, so that a picture's number is its frame's whatever the render thread is doing.
}  // namespace galaxy::render
