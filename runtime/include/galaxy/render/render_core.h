#pragma once

// RenderCore: runs the frame behind the galaxy::render API (render_api.h, through render_api.cpp). The game's thread hands over
// one frame list at a time; the render thread walks it once per presented frame (core/draw_walker.cpp): at its own time, and
// between lists at the times the display wants. A full queue blocks the producer. A render-thread failure is rethrown from the
// render_frame() call rather than leaving a frozen display.

#include "galaxy/render/gpu_api.h"
#include "galaxy/platform_time.h"
#include "galaxy/render/list_still.h"
#include "galaxy/render/game_bloom_shape.h"
#include "galaxy/render/ambient_occlusion_objects.h"
#include "galaxy/render/display_budget.h"
#include "galaxy/render/display_outputs.h"
#include "galaxy/render/frame_pass.h"
#include "galaxy/render/movie_playback.h"
#if defined(NEBULA_GPU_VULKAN)
#include "galaxy/render/vk/renderer_vk.h"
#elif defined(NEBULA_GPU_METAL)
#include "galaxy/render/mtl/renderer_mtl.h"
#elif defined(NEBULA_GPU_D3D11)
#include "galaxy/render/d3d11/renderer_d3d11.h"
#else
#include "galaxy/render/renderer_d3d12.h"
#endif
#include "galaxy/render/interval_bins.h"
#include "galaxy/render/render_queue.h"
#include "galaxy/render/renderer_common.h"
#include "galaxy/render/rt/rt_shaders.h"
#include "galaxy/render/scene_view.h"
#include "galaxy/render/texture_store.h"
#include "galaxy/render/frame_interpolation.h"
#include "galaxy/render/frame_snapshot.h"
#include "galaxy/render/first_start.h"
#include "galaxy/render/frame_schedule.h"
#include "galaxy/render_api.h"
#include "galaxy/frame_telemetry.h"
#include "render/core/draw_record.h"
#include "render/core/frame_core.h"
#include "render/core/instance_blocks.h"
#include "render/core/material_block.h"
#include "render/core/pass_replay.h"
#include "render/core/pipelines.h"
#include "render/core/temporal_continuity.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <exception>
#include <memory>
#include <optional>
#include <mutex>
#include <span>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

struct NebulaRtSignals;  // the game's ray-tracing record (native/petari/include/Game/Util/RtSignals.h)

namespace galaxy::render {

namespace core {
class RtWalk;
struct RtFrameInput;
}

// Replacement LOD adjustments are floating-point mip levels. `arbitrary`: a replacement whose levels pair with the game's
// by index; `authored`: the game's own levels drawn by hand (TextureHandle::authored_levels). Both choose the level the
// game showed at its authored lines (sampler_frame_bias) without the settings' bias (kSamplerAuthoredLevels).
// The key holds the texture's own state only: what follows the frame is the programs' (sampler_frame_bias).
[[nodiscard]] SamplerKey make_sampler_key(const TextureSampler& mode, std::uint32_t mip_levels, float lod_shift = 0.0f,
    bool arbitrary = false, bool authored = false) noexcept;

// The part of a sampler's level bias that follows the frame, which the programs add to the sampler's own
// (program.hlsli BIAS, from core::ViewRows::map_bias): none (no levels); the scene's, an upscaler's, for the game's
// levels; or, for levels drawn by hand, the frame's lines over the authored lines, so they show the level the game
// showed. Out of the key, dynamic resolution's steps, the window's height and the upscaler make no new samplers.
enum class SamplerFrameBias : std::uint32_t { none = 0u, scene = 1u, lines = 2u };
[[nodiscard]] SamplerFrameBias sampler_frame_bias(const TextureSampler& mode, bool arbitrary, bool authored) noexcept;

void note_layer_2d_lines(unsigned lines) noexcept;


// ST1: the longest the producer waits for queue space at once (queue_wait_ns): it then looks again, so a stop or the
// render thread's failure is seen even when nothing woke it.
inline constexpr std::uint64_t kQueueWaitSliceNs = 250'000'000u;
// How long the producer waits for queue space before it looks again: until `until_ns` (render_queue.h queue_place;
// 0: until woken), never longer than `slice_ns`, and not at all once that moment has passed.
[[nodiscard]] constexpr std::uint64_t queue_wait_ns(std::uint64_t until_ns, std::uint64_t now_ns, std::uint64_t slice_ns) noexcept {
    if (until_ns == 0u) return slice_ns;
    if (until_ns <= now_ns) return 0u;
    return until_ns - now_ns < slice_ns ? until_ns - now_ns : slice_ns;
}

// The scene camera's pose of a list (F3): the camera and view of its first pass naming a scene camera with a perspective
// view whose matrix is a rigid pose (frame_snapshot.h camera_pose_from_view). False for a list with no 3D scene.
[[nodiscard]] inline bool list_scene_pose(const NebulaFrameList& list, CameraPose& pose) noexcept {
    for (std::uint32_t p = 0; p < list.pass_count; ++p) {
        const NebulaFramePass& pass = list.passes[p];
        if (pass.scene_camera >= list.camera_count || pass.scene_view >= list.view_count) continue;
        const NebulaFrameView& view = list.views[pass.scene_view];
        if (view.orthographic != 0u) continue;
        Affine34 rows{};
        std::memcpy(rows.data(), list.cameras[pass.scene_camera].view, sizeof(float) * 12u);
        if (camera_pose_from_view(rows, view.fov_y, view.near_z, view.far_z, pose)) return true;
    }
    return false;
}

// F3 and F5 (frame_snapshot.h) on the render thread. Each list that arrives makes its step's snapshot: the step is the
// game frame the host stamps on the list, the game's cuts its camera epoch, the camera its scene camera's pose
// (list_scene_pose), paused a list that holds the picture shown. A list with no 3D scene makes none and continues no
// shot; the next one that has a scene is then a resume. Up to three steps that never arrived (the machine had no time for
// them) are no resume: the shot and its histories go on (SnapshotBuilder::begin). Each walk is
// one picture (PictureRequest: its list's step, its t, its shot), and the temporal history starts over on the first
// picture of a newer shot only (ShotContinuityTracker): a cut's step shows four pictures at 240 Hz and resets once, and
// a turn or a jump of the camera the game did not call a cut (classify_camera_step) resets too.
class PictureContinuity {
public:
    // A list arrived: its step's snapshot; null for a list with no 3D scene or a step not past the last snapshot's.
    std::shared_ptr<const WorldSnapshot> arrive(const NebulaFrameList& list) {
        CameraPose pose;
        if (!list_scene_pose(list, pose)) {
            builder_.break_shot();
            return nullptr;
        }
        // The list carries no scene number: a scene's change reaches the snapshot as the game's cut (its camera epoch).
        const bool paused = (list.flags & NEBULA_FRAME_HOLD) != 0u;
        if (builder_.begin(list.game_frame, list.camera_epoch, pose, 0u, paused) != SnapshotBuilder::Begin::Started) {
            return nullptr;
        }
        return builder_.publish();
    }
    // One walk of the list whose snapshot is `step`, at `t` (shown or not: a superseded sequence's last walk is unseen,
    // but the history goes on through it). What it means to the temporal history; nothing for a list with no snapshot.
    ShotTransition picture(const WorldSnapshot* step, float t) noexcept {
        if (step == nullptr) return {};
        last_ = make_picture(*step, t, pictures_++);
        return history_.observe(last_);
    }
    // Whether two lists' steps are of different shots: false where either has no snapshot.
    [[nodiscard]] static bool shots_differ(const WorldSnapshot* a, const WorldSnapshot* b) noexcept {
        return a != nullptr && b != nullptr && a->shot_id() != b->shot_id();
    }
    // The history is gone (a lost device, the lists dropped): the next snapshot begins a shot and its picture resets.
    void forget() noexcept {
        builder_.forget();
        history_.forget();
    }
    // The last picture walked (step 0 before the first).
    [[nodiscard]] const PictureRequest& last() const noexcept { return last_; }
    [[nodiscard]] std::uint64_t resets() const noexcept { return history_.resets(); }

private:
    SnapshotBuilder builder_;
    ShotContinuityTracker history_{TemporalConsumer::Upscaler};
    PictureRequest last_{0u, 1.0f, 0u, CutReason::None, 0u};
    std::uint32_t pictures_ = 0u;
};

// What every renderer has for svc.display's pictures (core/display_walk.cpp). Render thread, between the main screen's frames:
// after an end_frame and before the next begin_frame. Nothing here waits for the graphics card or a display, and nothing
// touches the main window, its swap chain, its history or its settings.
//   begin_display(target, picture)  a second submission in the frame slot the last frame used: its command list opened
//       again on the slot's memory and rings (no slot turns, no ring starts over), the texture uploads' too, and the
//       display's own targets in the place of the scene's: until end_display frame_map(), scene_rectangle(),
//       frame_extent(), scene_samples_log2(), wide and HDR questions and every effect's targets (occlusion, bloom, the
//       anti-aliasing, a mod's post programs) are the display's, temporal_mode(), begin_motion_scene(), vis_scene() and
//       screenshot_frame() false. The scene's size is the picture's shape fitted into the surface, times its scale, at most
//       what the device makes. False, and nothing changed: no frame yet, this display drawn in this slot already, its swap
//       chain not made or none of its images free now.
//   show_display()                  NEBULA_PASS_SHOW: the frame as it stands into the display's next image, SDR, in the
//       middle of the clear colour.
//   end_display()                   closed, submitted and signalled as a frame's work is (the slot's fence is this one now),
//       the main targets back; then presented without waiting when show_display ran. True: presented.
//   drop_display(output)            its swap chain and targets given up behind the frames in flight. True once nothing of
//       its surface is held (asked again until then); true at once for one never drawn on.
//   display_gpu_ms(output)          the card's time for its last picture whose time is known; 0: none yet.
class RenderCore final {
public:
    RenderCore() = default;

    bool initialize(int width, int height);
    // Why initialize failed: the window's failure (ST2: it did not open in time), else the renderer's own.
    [[nodiscard]] std::string startup_failure() const {
        return window_failure_.empty() ? renderer_.startup_failure() : window_failure_;
    }
    // The picture the render thread walks now, or walked last (F5): its step, t, shot and the reason the shot began.
    // Render thread only, like the walk.
    [[nodiscard]] const PictureRequest& picture_request() const noexcept { return picture_continuity_.last(); }
    void render_frame(bool present_swap_chain = true, bool black = false, bool list_shows = false);
    void present_cached_display(
        bool black,
        bool present_swap_chain = true);
    void wait_for_render_idle();
    // At a host's exit, which ends the process without the renderer's shutdown: every picture handed to an extension
    // (present_snapshot_path) taken from the GPU and written, on the render thread. False when it did not answer
    // within `limit` (stopped, or its device gone).
    bool finish_pictures(std::chrono::milliseconds limit);
    // At a host's exit too, after the pictures: the pipelines made since the start's set to the driver cache's file. On a
    // thread of its own, waited for at most `limit`: false when a driver held it longer (the file is then the one before).
    bool save_pipelines_at_exit(std::chrono::milliseconds limit);
    void set_frame_end_presents(bool enabled) noexcept {
        frame_end_presents_.store(enabled, std::memory_order_relaxed);
    }
    [[nodiscard]] unsigned bloom_route() const noexcept {
        return bloom_route_.load(std::memory_order_relaxed);
    }
    // Services, on the game's thread.
    [[nodiscard]] core::Registries& registries() noexcept { return registries_; }
    void count_every_draw(bool on) noexcept { count_every_draw_.store(on, std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t draws_counted() const noexcept { return draws_counted_.load(std::memory_order_relaxed); }
    [[nodiscard]] PipelineProgress pipeline_progress() const noexcept {
        const std::uint32_t queued = pipelines_queued_.load(std::memory_order_relaxed);
        // Registered counts from the moment the game names a pipeline: the cook's list, registered at the start, is
        // still to make before the render thread has been handed it (the title's wait asks in those first frames).
        const std::uint32_t count = registries_.registered_pipeline_count();
        const std::uint32_t left = pipelines_.pending() + (count > queued ? count - queued : 0u);
        return {static_cast<std::uint32_t>(pipelines_.created()), left, pipelines_.later(),
                rt::rt_active() ? 0u : std::min(pipelines_.vis_left(), left), g_rt_pipelines_made.load(std::memory_order_acquire),
                g_rt_pipelines_making.load(std::memory_order_acquire), pipelines_.warm(), pipelines_.compiles()};
    }
    void set_pipelines_hurried(bool hurried) noexcept { pipelines_.set_hurried(hurried); }
    void request_pipeline_save() noexcept { pipelines_.request_save(); }
    void set_start_prepared() noexcept { start_prepared_.store(true, std::memory_order_release); }
    // Taken by the render thread's next queueing of the registered pipelines (render_api.h).
    void drain_pipelines() noexcept { pipelines_drain_.store(true, std::memory_order_release); }
    [[nodiscard]] TextureStore& textures() noexcept { return texture_store_; }
    // svc.display: `list` as output `output`'s picture, after the step's own (the game's thread; core/display_walk.cpp).
    // Takes the list, shown or not.
    void submit_display(std::uint32_t output, const NebulaOutputPicture& picture, NebulaFrameList* list);
    // An output has to be let go of (display::Manager::to_release): the render thread looks now. Any thread.
    void wake_displays() noexcept;
    // The list the next render_frame hands over.
    void attach_frame_list(NebulaFrameList* list) noexcept { producer_list_ = list; }
    // Simulation thread: the step clock's moment for the step now starting (render_api.h set_step_moment).
    void set_step_moment(std::int64_t qpc) noexcept { producer_step_moment_qpc_.store(qpc, std::memory_order_relaxed); }

    // Simulation thread: the movie frame later submissions carry (movie_playback.h).
    void attach_movie_frame(const char* name, std::int32_t frame, float frame_rate, const void* data, std::uint64_t size,
                            std::uint32_t width, std::uint32_t height) noexcept {
        MovieFrameMark& mark = producer_movie_frame_;
        if (frame == MovieFrameMark::kNone) {
            mark = {};
            return;
        }
        if (name != nullptr) {
            mark.name = {};
            for (std::size_t i = 0; name[i] != 0 && i + 1u < mark.name.size(); ++i) mark.name[i] = name[i];
        }
        mark.frame = frame;
        mark.frame_rate = frame_rate;
        // The step's moment on the presentation clock (MV3): each picture then shows the movie frame of its own present
        // moment, not the step's (MovieFrameClock).
        const std::int64_t step_qpc = producer_step_moment_qpc_.load(std::memory_order_relaxed);
        mark.step_seconds = step_qpc > 0 ? static_cast<double>(step_qpc) / static_cast<double>(galaxy::qpc_frequency()) : -1.0;
        if (data != nullptr) {
            mark.data = static_cast<const std::uint8_t*>(data);
            mark.size = size;
        }
        mark.width = width;
        mark.height = height;
    }
    void pump_messages();
    [[nodiscard]] bool quit_requested() const noexcept;
    // Out of sight (render_api.h set_window_hidden): no presents of its own, longer waits. Any thread.
    void set_window_hidden(bool hidden) noexcept { window_hidden_.store(hidden, std::memory_order_relaxed); }
    [[nodiscard]] bool window_occluded() const noexcept { return initialized_ && renderer_.occluded(); }
    // Minimised (the host's word) or covered (the OS's): nothing of its own is presented and no generated frame is made.
    [[nodiscard]] bool out_of_sight() const noexcept { return window_hidden_.load(std::memory_order_relaxed) || window_occluded(); }
    // GPU time by pass (render_api.h); any thread.
    void set_gpu_timing(bool on) noexcept { renderer_.set_gpu_timing(on); }
    [[nodiscard]] bool gpu_timing_on() const noexcept { return renderer_.gpu_timing_on(); }
    [[nodiscard]] std::size_t gpu_pass_times(GpuPassTime* out, std::size_t capacity) const noexcept {
        return renderer_.gpu_pass_times(out, capacity);
    }
    [[nodiscard]] std::uint64_t pictures_made() const noexcept;
    [[nodiscard]] bool video_memory(std::uint64_t& usage, std::uint64_t& budget) const noexcept {
        return renderer_.video_memory(usage, budget);
    }
    [[nodiscard]] DisplayPresentStats display_present_stats() const noexcept;
    // What the renderer runs now (render_api.h); the render thread.
    [[nodiscard]] unsigned running_scene_samples() const noexcept { return 1u << renderer_.scene_samples_log2(); }
    [[nodiscard]] const char* running_denoiser() noexcept {
        if (!rt::rt_active()) return "none";
#if !defined(NEBULA_GPU_D3D11)
        // One outside tier to an API (rt_denoiser.h DenoiserTier): MetalFX's denoised scaler on Metal, else DLSS's.
        if (const rt::Denoiser* const outside = renderer_.rt_denoiser(); outside != nullptr && outside->raw_signals() != 0u) {
#if defined(NEBULA_GPU_METAL)
            return "metalfx denoised";
#else
            return "ray reconstruction";
#endif
        }
#endif
        return "built-in";
    }
    [[nodiscard]] unsigned running_temporal_upscaler() const noexcept {
#if defined(NEBULA_GPU_METAL)
        return renderer_.temporal_running();
#elif defined(NEBULA_GPU_D3D11)
        return 0u;  // it has none
#else
        return upscaler_status().running();  // what the last scene went through, not what could run
#endif
    }

private:

    // One queued frame: its records and what the game said about it.
    struct FrameChunk {
        std::uint64_t device_epoch = 0u;  // the card its work was made for
        core::RegistryOps registry_ops;
        std::shared_ptr<TextureStore::Ops> texture_ops;
        PointerResponseStamp pointer_response{};
        bool prerecorded_movie{};
        MovieFrameMark movie_frame{};
        bool black = false;  // the output shows black (no picture)
        bool present_swap_chain = true;
        bool present_only = false;
        // When the game asked for this frame's present (QPC, its thread): the frame's arrival for the interpolation's
        // clock, which a take on the render thread would see late by whatever that thread was drawing.
        std::int64_t present_asked_qpc = 0;
        // The moment of the step that made it on the step clock (set_step_moment); 0 none.
        std::int64_t step_moment_qpc = 0;
        NebulaFrameList* list = nullptr;
        // The output's shape the game built the list for (g_display_aspect_word as it was handed over): the renderer fits
        // the list's pictures with it (drawn_display_aspect).
        std::uint64_t aspect_word = 0u;
        // The list's own arrival: when the game handed it over (QPC, its thread) and the moment of the step that made
        // it; with in-between pictures its sequence starts from these (I-004), not from the present asked later.
        std::int64_t list_asked_qpc = 0;
        std::int64_t list_step_qpc = 0;
        std::uint64_t order = 0u;  // among the displays' (submit_order_)
        // The game shows the list's picture (render_frame `list_shows`): its sequence starts as it arrives.
        bool shows = false;
        bool generates = false;  // the list shows play: frames may be generated by its picture (take_frame_generation_report)
    };

    void reset_session_state();

    void render_thread_main();
    void render_loop();
    // A lost card, with `error` from the render loop: true when the game goes on with a new one.
    [[nodiscard]] bool bear_device_loss(std::exception_ptr error);
    [[nodiscard]] bool restart_device();
    [[nodiscard]] bool restart_renderer(const FrameMap& frame, bool same_card, std::int64_t& ended_qpc);  // ended_qpc: the lost one gone
    void drop_device_state();
    void render_frame_on_thread(FrameChunk& chunk);
    // Presents black, a named picture (`slot`) or the newest.
    void present_cached_display_on_thread(
        bool black,
        bool count_game_display_present = true,
        std::optional<std::uint32_t> slot = std::nullopt);
    // The output shows black (FrameChunk::black): one black present per black
    // run, repeated while the settings overlay is open. `in_frame`: inside a render chunk's
    // begin_frame/end_frame.
    bool present_black_picture(bool in_frame);  // drawn (in_frame: the frame's end presents it)
    bool black_shown_ = false;
    PointerResponseStamp producer_pointer_response_{}, render_pointer_response_{}, last_response_{};
    // --diagnostics pointer-latency: the stamp of the pointer drawn at a picture's moment (draw_walker.cpp) and of the
    // step's sample a list shows (render_core.cpp), each with the position it answered.
    PointerResponseStamp present_stamp_{};
    float present_pointer_last_[2] = {0.0f, 0.0f};
    std::uint64_t present_moved_pictures_ = 0u;
    // Render thread: inside GameScene::draw3D (between the scene markers).
    bool scene_phase_ = false;
    std::atomic<unsigned> bloom_route_{0u};
    // Temporal upscaling for the current scene: perspective projections carry
    // this sub-pixel jitter (render pixels).
    bool temporal_scene_ = false;
    // The temporal scene writes motion vectors (the motion target is live).
    bool motion_scene_ = false;
    // F5: the shot each scene picture is of, and which temporal histories start over at it (walk_scene_begin).
    core::TemporalContinuity continuity_;
    core::TemporalContinuity::Resets walk_resets_{};
    // Ambient occlusion (RenderConfig::ambient_occlusion), sampled at each frame start.
    bool ambient_occlusion_ = false;
    // The view of a perspective scene draw for ambient occlusion: its projection with the upscaler's jitter, depth
    // range and viewport.
    [[nodiscard]] SceneView scene_depth_view(const core::ViewProjection& projection, const ScaledViewport& viewport) const;
    // Ray tracing (core/rt_walk.h, core/rt_glue.cpp), in the Direct3D 12 and Vulkan builds (NEBULA_RT_HOST, set by
    // rt/rt_sources.cmake); every other build has these as no-ops. `rt_` exists only while ray tracing runs: with the
    // config.ini flag off, on a device that cannot trace, or after the device gave it up nothing of it is made and no pass is
    // scheduled (spec row 14).
    core::RtWalk* rt_ = nullptr;
    bool rt_ready_ = false;       // the tracer's start's pipelines all made: it runs (told once a start)
    std::chrono::steady_clock::time_point rt_chunk_from_{};  // this render chunk began, and the interval before it (the warming's share)
    double rt_chunk_interval_ms_ = 0.0;
    bool rt_hold_start_ = false;  // a hidden start waits for them once its walk has queued the raster's (rt_hold_for_start)
    std::atomic<bool> start_prepared_{false};  // the first start's screen is over: the tracer's pipelines are made ahead no longer (rt_follow_setting)
    bool rt_gave_up_ = false;     // the tracer could not start or go on: off until the flag is turned off and on again
    bool rt_request_refusal_told_ = false;  // a request no menu offers, named once (rt_requested_parts)
    std::uint32_t rt_waiting_told_ = 0u;  // the RtWait bits last named in the log while a start waits (rt_ready_told)
    bool rt_curved_ = false;      // the meshes' structures are of their curved form (curved_refine_ when they were wanted)
    bool rt_refusal_told_ = false;
    bool rt_no_denoiser_told_ = false;  // said once: ray tracing is asked for and no denoiser is there
    // The tracer's sky picture (rt_sky_capture): the sky as the screen draws it, into six faces about the eye (a cube's,
    // side by side in one picture: three across, two down), every program and map of the sky's as drawn. What a ray that
    // leaves the scene shows and the lighting sky's colour are read from it along the ray (rt_shade.hlsli rt_sky_picture).
    static constexpr std::uint64_t kRtSkyPicture = 1ull << 62u | 1ull << 32u;  // its target's key (no game target's)
    // A face's size in pixels: 1024 holds some 650 pixels a radian (the screen some 1100 at 1280 wide); at 512 (326) a
    // space sky's stars, a pixel or two on the screen, fell under a texel and Space Junk's glass mirrored them black.
    static constexpr std::uint32_t kRtSkyFace = 1024u;
    // Each face's forward and up in the eye's space (its right is forward x up), in the picture's order: +x, -x, +y, -y,
    // +z, -z; face n at column n % 3, row n / 3. rt_sky.hlsli rt_sky_picture_by reads them the same way.
    static constexpr float kRtSkyFaces[6][2][3] = {
        {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},  {{-1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},  {{0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
        {{0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}},  {{0.0f, 0.0f, -1.0f}, {0.0f, 1.0f, 0.0f}}};
    bool rt_sky_drawn_ = false;  // the picture was drawn at this walk's scene begin
    bool sky_tilt_told_ = false;  // the sky's up, as drawn and as tabled, said once (rt_sky_tilt)
    int rt_sky_face_ = -1;       // walk_view: the face being drawn, -1 none
    bool rt_sky_walk_ = false;   // walk_draw_items draws the sky's items alone
    std::uint32_t rt_sky_pass_ = 0u;  // while rt_sky_walk_: the list's pass whose copy is drawn
    bool rt_overlay_walk_ = false;    // walk_draw_items draws the held overlays alone (rt_draw_held_overlays)
    bool rt_early_walk_ = false;      // walk_draw_items draws the whole solids of after the tracer's point alone (rt_draw_early)
    bool rt_early_drawn_ = false;     // they were drawn before it in this walk: their own passes leave them out
    bool rt_zero_walk_ = false;       // walk_draw_items draws the player's visible draws alone, the stencil set to 0
    bool rt_zero_lacking_ = false;    // one of those draws' pipelines is not made yet: the held fill waits
    // The game's fill parked a bit in the stencil (core::kStateFillPark) that its held colour has not cleared yet: no
    // fading form is drawn (that bit is one of the steps'); the fade switches whole.
    bool rt_stencil_parked_ = false;
    // The scene being drawn, or the last one, is one the tracer lights: its visibility buffer is written. The shapes mods
    // give the tracer are drawn in it (core/traced_shapes.h) and their own commands are told (walk_native).
    bool traced_picture_ = false;
    // The clear layer's first interface (rt_water_vis): walk_draw_items draws the frame's clear draws alone, in their
    // programs' visibility form over the first interface's own depth (aux 7), whatever else holds them back. Their frame
    // list items, sorted.
    bool rt_water_vis_walk_ = false;
    std::vector<std::uint32_t> rt_water_vis_items_;
    [[nodiscard]] bool rt_water_vis_item(std::uint32_t draw) const noexcept {
        return std::binary_search(rt_water_vis_items_.begin(), rt_water_vis_items_.end(), draw);
    }
    // The pipelines' visibility forms (aux 5 and 6) are prepared with the scene's while ray tracing is wanted on a device
    // that traces (before the frame's pipelines are queued).
    void follow_vis_forms();
#if defined(NEBULA_RT_HOST)
    void rt_sky_capture(const NebulaFramePass& begin);  // the scene's begin, before its first draw
    void rt_follow_setting();     // the start of a render chunk: the flag as it is now (a start, a stop)
    void rt_start();
    void rt_ready_told();       // tells the start once its pipelines are all made
    // What the picture takes from the frame list (rt_game_set_picture_takes's bits), the tracer drawing or not.
    [[nodiscard]] std::uint32_t picture_takes(bool tracing) const;
    void rt_hold_for_start();   // begin_walk_frame, the raster's pipelines queued: a hidden start waits for the tracer's
    // A frame of the warming (core/rt_warming.h); `camera`: the eye from the world.
    void rt_warm_frame(const Renderer::RtCommands& commands, unsigned width, unsigned height, const std::array<float, 12>& camera);
    void rt_stop(bool device_lost = false) noexcept;  // before the device's memory goes, or when the flag turns it off
    [[nodiscard]] std::uint32_t rt_requested_parts();
    void rt_meshes(const core::RegistryOps& ops);  // a list's new meshes and those the list before freed, before they are applied
    void rt_scene_end(const NebulaFramePass& pass);  // the scene's opaque end: its depth is final
    void rt_mark_first_draw();  // a picture's walk begins (walk_list): the benchmark's start of the graphics queue's work
    // The clear layer's first interface, after rt_scene_items named the frame's clear draws: those draws again, the word
    // alone (renderer rt_water_vis_begin), so the tracer finds the nearest water or glass on each pixel by the raster.
    void rt_water_vis();
    void walk_water_vis();  // draw_walker.cpp: the walk of rt_water_vis_items_
    void rt_want(std::uint32_t id, const core::GpuMesh& mesh);
    void rt_scene_items(const NebulaFramePass& pass, core::RtFrameInput& in);
    bool rt_program_live(const NebulaFrameList& list, const NebulaFrameItem& item, std::uint32_t light_masks,
                         std::vector<std::uint32_t>& out) const;
    bool rt_coordinates(const NebulaFrameList& list, const NebulaFrameItem& item, std::uint32_t colour, std::uint32_t base, std::uint32_t map,
                        std::uint32_t wrap, const core::RtLook& look, bool lit_by_place, std::vector<std::uint32_t>& out);
    bool rt_fog(const NebulaFrameList& list, const NebulaFrameItem& item, std::vector<std::uint32_t>& out);
    void rt_effect_lamps(const NebulaFrameList& list, const NebulaFramePass& pass, std::uint32_t begin);
    void rt_mirror_sprites(const NebulaFrameList& list, const NebulaFramePass& pass, std::uint32_t begin);
    // Spray and drops (rt_effects.tsv) are lit as white water by the traced sun and sky: a particle draw's constants
    // `index` of this walk, `rows` swapped for `lit`'s where they are such a draw's.
    void rt_white_reset() noexcept;
    void rt_white_lamps(const float* at, float* rows) const;
    void rt_white_rows(std::uint32_t index, const float*& rows, std::size_t count, std::vector<float>& lit) const;
    // The game's draws over the traced picture on a part it holds switched off: how much is off (0: none), and their colours as steel.
    [[nodiscard]] float rt_draw_off(std::uint32_t index) const noexcept;
    void rt_off_rows(std::uint32_t index, const float*& rows, std::vector<float>& own) const;
    void rt_sun(const NebulaFrameList& list, const Affine34& view_now, core::RtFrameInput& in);
    void rt_set_fills(const NebulaFrameList& list, const Affine34& view_now, core::RtFrameInput& in);
    void rt_room(const NebulaFrameList& list, core::RtFrameInput& in);
    // Once a walk, before its light rows: whether the tracer lights the scene by the game's lamps this walk (then the
    // raster's point lights are put out, so each lamp lights once). Reads the lamps the glue makes emitters of.
    bool rt_takes_lamps();
    void rt_lamps_window(bool read, std::uint32_t record_frame, bool taken);  // rt-lamps (rt_glue.cpp)
    void rt_lamps_told(const NebulaRtSignals& signals);
    // The game's drop shadows of this walk's record (rt_takes_lamps reads them): those the tracer draws, and the landing
    // cue's line under the player.
    void rt_drops(const NebulaRtSignals& signals);
    // The blended draws the review hides while tracing (RtLook::hidden), found at the walk's start so the raster leaves
    // them out before the tracer's point as well as after it (their depth never stands where the scene holds nothing).
    void rt_review_hidden();
    // The game's lamp beams (a LightCylinder's volume, VolumeModelDrawer) as the tracer's lights this walk.
    void rt_light_volumes();
    // A slot whose drop shadow the tracer draws this walk: its stencil volume's draws are left out (draw_walker.cpp).
    [[nodiscard]] bool rt_hides(std::uint32_t slot) const noexcept;
    // A slot whose lamp beam the tracer lights by this walk (rt_light_volumes): its colour draw too is left out.
    [[nodiscard]] bool rt_hides_light(std::uint32_t slot) const noexcept;
    // A draw (its item's place in the frame's list) of water or glass whose colour the tracer gave this walk
    // (rt_clear.hlsl): left out after the tracer's point (draw_walker.cpp).
    [[nodiscard]] bool rt_hides_clear(std::uint32_t draw) const noexcept;
    // A code-drawn stand-in the traced picture replaces, in any layer (RtWalk::frame_hidden_site).
    [[nodiscard]] bool rt_hides_site(std::uint32_t draw) const noexcept;
    // A blended code-drawn surface the tracer shades (RtWalk::frame_solid_site), and its draw's form: no blend, the
    // visibility word written. Null: not made yet.
    [[nodiscard]] bool rt_solid_site(std::uint32_t draw) const noexcept;
    // One of those the game draws after the tracer's point (RtWalk::frame_early_items): drawn just before it instead.
    [[nodiscard]] bool rt_early_item(std::uint32_t draw) const noexcept;
    [[nodiscard]] const std::vector<std::uint32_t>* rt_early_items() const noexcept;
    void rt_draw_early();
    [[nodiscard]] gpu::Pipeline* rt_solid_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant,
                                                   std::uint8_t aux);
    std::unordered_map<std::uint32_t, std::uint32_t> rt_solid_ids_;
    // The clear layer's colour drawn over the scene, once a walk: at the first hidden clear draw's turn (draw_walker.cpp),
    // else at the scene's end. A pass that holds that turn is walked with its draws made at once (rt_clear_over_in).
    void rt_clear_over();
    // The upscaler's reactive mask raised where the traced light changed (RtWalk::reactive), at the scene's end where a
    // temporal upscaler reads it (draw_walker.cpp walk_scene_end).
    void rt_reactive();
    // The scene's target as light for the outside denoiser (RtWalk::light_to_denoiser), right before the upscaler.
    void rt_light_to_denoiser();
    // At a left-out draw's turn: the clear layer's colour over the scene where the draw is one of the clear layer's (a
    // draw the review hides is not).
    void rt_clear_over_at(std::uint32_t draw);
    // A blended overlay the review leaves to the game (RtLook::raster) while the clear layer's colour is not yet drawn:
    // at its turn that colour is drawn first (rt_clear_over_at), then the draw over it.
    [[nodiscard]] bool rt_lays_clear(std::uint32_t draw) const noexcept;
    // The census of those overlays (RtWalk frame_overlays): at a scene draw's turn.
    void rt_count_overlay(std::uint32_t draw) noexcept;
    void rt_count_overlay_pass(const NebulaFramePass& pass, unsigned how) noexcept;
    // An overlay the review leaves to the game drawn before the tracer's point (rt_review_hidden): the walk holds it back
    // and draws it once the clear layer's colour is drawn (rt_draw_held_overlays: at rt_clear_over, else the scene's end).
    [[nodiscard]] bool rt_holds_overlay(std::uint32_t draw) const noexcept;
    // The player's visible draws (rt_review_hidden), drawn again before the held fill with no colour and no depth
    // written and the stencil set to 0 where they pass the depth: where the game draws him over its fill.
    [[nodiscard]] bool rt_zeroes_stencil(std::uint32_t draw) const noexcept;
    [[nodiscard]] bool rt_zeroes_in(const NebulaFramePass& pass) const noexcept;
    [[nodiscard]] bool rt_fills_in(const NebulaFramePass& pass) const noexcept;  // the pass has a held fill or rim draw
    [[nodiscard]] gpu::Pipeline* rt_zero_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant,
                                                  std::uint8_t aux);
    std::unordered_map<std::uint32_t, std::uint32_t> rt_zero_ids_;
    // The render thread's time in the tracer's frame build (RB-18): naming the scene's items (rt_scene_items), the rest
    // of the frame's setup up to the tracer, and the tracer's recording (RtWalk::frame), told every kFrames frames as a
    // mean per frame, so a log measures where the traced frame's CPU goes.
    struct RtCpuTimes {
        static constexpr std::uint32_t kFrames = 600u;
        double items_ms = 0.0, setup_ms = 0.0, frame_ms = 0.0;
        std::uint32_t frames = 0u;
        void add(std::chrono::steady_clock::time_point items_from, std::chrono::steady_clock::time_point items_to,
                 std::chrono::steady_clock::time_point frame_from, std::chrono::steady_clock::time_point frame_to);
    };
    RtCpuTimes rt_cpu_times_;
    void rt_draw_held_overlays();
    // The game's fill (its SilhouetteAndFillShadow phase), held: at its place the form that parks the stencil's bit, held
    // its colour where that bit stands (core::kStateFillPark, kStateFillHeld); the game's own at its place, and none
    // held, where those forms are not made yet. Null: not drawn.
    [[nodiscard]] bool rt_fills(std::uint32_t draw) const noexcept;
    [[nodiscard]] gpu::Pipeline* rt_fill_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant,
                                                  std::uint8_t aux);
    std::unordered_map<std::uint32_t, std::uint32_t> rt_fill_ids_;
    // A held fur shell's form (core::rt_fur_over_state). Null where the draw is no fur shell; `made` false until the
    // form is there (the shell is left out, the lit skin shows alone).
    struct RtFurForm {
        bool shell = false;
        gpu::Pipeline* pipeline = nullptr;
    };
    [[nodiscard]] RtFurForm rt_fur_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant, std::uint8_t aux);
    std::unordered_map<std::uint32_t, std::uint32_t> rt_fur_ids_;
    // The held overlays once a walk (none, or drawn already: null); marks them drawn.
    [[nodiscard]] const std::vector<std::uint32_t>* rt_take_held_overlays() noexcept;
    [[nodiscard]] bool rt_clear_over_in(const NebulaFramePass& pass) const noexcept;
    // The tracer's say over this walk's draws, as one word for the replay key (core::ReplayKey::rt): its hide, hold, zero
    // and fill lists and whether its clear layer is still to be drawn. 0 where it does not trace.
    [[nodiscard]] std::uint64_t rt_replay_state() const noexcept;
#else
    [[nodiscard]] std::uint64_t rt_replay_state() const noexcept { return 0u; }
    bool rt_takes_lamps() noexcept { return false; }
    [[nodiscard]] bool rt_hides(std::uint32_t) const noexcept { return false; }
    [[nodiscard]] bool rt_hides_light(std::uint32_t) const noexcept { return false; }
    [[nodiscard]] bool rt_hides_clear(std::uint32_t) const noexcept { return false; }
    void rt_white_reset() noexcept {}
    void rt_white_rows(std::uint32_t, const float*&, std::size_t, std::vector<float>&) const {}
    [[nodiscard]] float rt_draw_off(std::uint32_t) const noexcept { return 0.0f; }
    void rt_off_rows(std::uint32_t, const float*&, std::vector<float>&) const {}
    [[nodiscard]] bool rt_hides_site(std::uint32_t) const noexcept { return false; }
    [[nodiscard]] bool rt_solid_site(std::uint32_t) const noexcept { return false; }
    [[nodiscard]] bool rt_early_item(std::uint32_t) const noexcept { return false; }
    void rt_draw_early() noexcept {}
    [[nodiscard]] gpu::Pipeline* rt_solid_pipeline(std::uint32_t, const core::PipelineEntry&, unsigned, std::uint8_t) noexcept {
        return nullptr;
    }
    void rt_clear_over() noexcept {}
    void rt_reactive() noexcept {}
    void rt_light_to_denoiser() noexcept {}
    void rt_clear_over_at(std::uint32_t) noexcept {}
    [[nodiscard]] bool rt_lays_clear(std::uint32_t) const noexcept { return false; }
    void rt_count_overlay(std::uint32_t) noexcept {}
    void rt_count_overlay_pass(const NebulaFramePass&, unsigned) noexcept {}
    [[nodiscard]] bool rt_holds_overlay(std::uint32_t) const noexcept { return false; }
    [[nodiscard]] bool rt_zeroes_stencil(std::uint32_t) const noexcept { return false; }
    [[nodiscard]] bool rt_zeroes_in(const NebulaFramePass&) const noexcept { return false; }
    [[nodiscard]] bool rt_fills_in(const NebulaFramePass&) const noexcept { return false; }
    [[nodiscard]] gpu::Pipeline* rt_zero_pipeline(std::uint32_t, const core::PipelineEntry&, unsigned, std::uint8_t) noexcept {
        return nullptr;
    }
    [[nodiscard]] bool rt_fills(std::uint32_t) const noexcept { return false; }
    [[nodiscard]] gpu::Pipeline* rt_fill_pipeline(std::uint32_t, const core::PipelineEntry&, unsigned, std::uint8_t) noexcept {
        return nullptr;
    }
    void rt_draw_held_overlays() noexcept {}
    struct RtFurForm {
        bool shell = false;
        gpu::Pipeline* pipeline = nullptr;
    };
    [[nodiscard]] RtFurForm rt_fur_pipeline(std::uint32_t, const core::PipelineEntry&, unsigned, std::uint8_t) noexcept {
        return {};
    }
    [[nodiscard]] bool rt_clear_over_in(const NebulaFramePass&) const noexcept { return false; }
    void rt_follow_setting() noexcept {}
    void rt_mark_first_draw() noexcept {}
    void rt_hold_for_start() noexcept {}
    void rt_stop(bool /*device_lost*/) noexcept {}
    void rt_meshes(const core::RegistryOps&) noexcept {}
    void rt_sky_capture(const NebulaFramePass&) noexcept {}
    void rt_scene_end(const NebulaFramePass&) noexcept {}
#endif
    // A list and what came with it, from its arrival until nothing can read it.
    struct ListEntry {
        core::ListData data;
        ListEntry* before = nullptr;
        PointerResponseStamp pointer_response{};
        bool prerecorded_movie = false;
        MovieFrameMark movie_frame{};
        std::uint64_t still_run = 0u;  // its picture's run (list_still.h); 0 a moving one
        // The output's shape the game built it for (FrameChunk::aspect_word): every picture of it, the in-between ones
        // presented after the next list was taken included, is fitted with this one (PW6).
        std::uint64_t aspect_word = 0u;
        // What the services queued before this list, applied at its first walk.
        core::RegistryOps registry_ops;
        std::shared_ptr<TextureStore::Ops> texture_ops;
        bool ops_waiting = false;
        // 2D: not drawn, its picture one the present rate leaves unshown (list_may_go_undrawn); the next list goes back
        // to the game with it and pairs with the list before it.
        bool undrawn = false;
        // The game steps from the list before to this one: 1, or more where steps between were not drawn or never came.
        std::uint32_t steps = 1u;
        // Its step's snapshot (PictureContinuity::arrive); null for a list with no 3D scene.
        std::shared_ptr<const WorldSnapshot> snapshot;
    };
    struct WalkState {
        core::ListData* now = nullptr;
        core::ListData* before = nullptr;
        core::WalkTime time{};
        std::uint64_t serial = 0u;
        std::uint32_t rows_base = 0u;
        gpu::Address rows_address = 0u, instances = 0u, ring_vertices = 0u, ring_indices = 0u;
        bool between = false, same_list_ring = false;
        bool display = false;       // svc.display's: t = 1, no list before, no history
        std::uint64_t apart = 0u;   // the bit that names this walk's own copies of the targets it writes; 0: the targets themselves
        core::EyeWater eye_water;   // the drawn camera, at t, to the water by it
        bool eye_in_water = false;  // it is in it (core::eye_in_water; traced, by the surface as it is drawn)
        bool bloom_left_out = false;  // the normal bloom walked now takes nothing the picture shows (core::bloom_left_out)
        bool same_list_shapes = false, shapes_from_before = false;  // where the kept shapes were on the picture before
        bool compose_gpu = false;  // the compose pass makes the blocks' rows this walk (ListData::gpu_block: the blocks it makes)
        float mip_lines = 0.0f;  // log2 of the frame's lines over the authored lines, taken once per walk (every draw's table reads it)
    };
    struct WalkView {
        std::uint64_t stamp = 0u;
        gpu::Address address = 0u;
        gpu::Rect scissor{};
        gpu::ViewportRect viewport{};
        float frame_height = 0.0f;
        // Pixels a distance of 1 at depth 1 spans on the picture shown (far_fade); 0 for an orthographic view.
        float pixel_scale = 0.0f;
        bool empty = false;
    };
    // A generated frame's target has a copy of its own, named by this bit.
    static constexpr std::uint64_t kGeneratedPicture = 1ull << 40u;
    // An output's (svc.display) its own: this, shifted by the output.
    static constexpr std::uint64_t kDisplayPicture = 1ull << 41u;

    ListEntry& list_arrived(FrameChunk& chunk);
    void release_lists_before(const ListEntry& entry) noexcept;
    void begin_walk_frame(ListEntry& entry);
    std::vector<std::uint32_t> freed_textures_;
    std::vector<gpu::Table> retired_tables_;
    // Every draw's texture list, for the life of its table (FRAME-MODEL 2.10); the chunks are the renderer's.
    core::TextureLists texture_lists_;
    std::vector<core::TextureLists::Place> released_lists_;
    void give_up_released_lists();
    void walk_frame(ListEntry& entry, const core::WalkTime& time, bool present);
    // A picture of `list` was presented: the second of a 3-D scene after a load ends g_load_end_pending (G10.13).
    void note_load_end_shown(const NebulaFrameList& list) noexcept;
    unsigned load_end_shown_ = 0u;
    void scan_list(core::ListData& now);
    // False: the matrix ring had no room for the walk's rows or instance table (its frame asked too few, or the ring could
    // not grow): nothing of the list is drawn this frame, the picture shown stays, and the ring grows before the next.
    [[nodiscard]] bool prepare_walk(core::ListData& now, core::ListData* before, const core::WalkTime& time);
    // `placed`: which pointer sources placed views this picture (bit 0 the pointer, bit 1 the finger); their blocks
    // (walk_block_placed_) are packed without motions.
    void plan_compose(core::ListData& now, const core::ListData* before, bool moving, std::uint8_t placed);
    [[nodiscard]] bool keep_compose_inputs(core::ListData& now);
    void release_compose_inputs(core::ListData& now) noexcept;
    void walk_list(core::ListData& now, core::ListData* before, const core::WalkTime& time);
    void walk_pass(core::ListData& now, std::uint32_t index, std::uint32_t& target_channels);
    // NEBULA_PASS_COPY_FRAME: the frame so far, or before the list draws it the picture shown last, as `target`'s.
    void walk_copy_frame(std::uint32_t target, std::uint32_t channels, bool before_frame, bool wide = false);
    // A list-only copy the list before left unmade, read by `pass` before this list's own: made here (frame_plan.h).
    void fill_unmade_copies(const NebulaFrameList& list, const NebulaFramePass& pass);
    void set_scene_sky(const NebulaFramePass& scene_begin);
    void walk_draw_pass(const NebulaFramePass& pass);
    // The pass's draws, resolved in order and handed to `encoder` (draw_walker.cpp: drawn at once, or recorded for chunks).
    template <class Draws>
    void walk_draw_items(const NebulaFramePass& pass, Draws& encoder);
    // G10.15: far scenery's (NEBULA_ITEM_FAR) share of the eased detail level as a fade (detail_fade: kFadeSteps all of it,
    // 0 none), by its bound's span on the picture shown.
    // The pixels a far item's bound spans on the picture shown, from its nearest point; infinite where it cannot be sized.
    [[nodiscard]] float far_span(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                                 const core::GpuMesh* mesh, const WalkView& view) const noexcept;
    [[nodiscard]] unsigned far_fade(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                                    const core::GpuMesh* mesh, const WalkView& view) const noexcept;
    // A game pipeline's fading form (core/fade_stencil.h: kStateFadeBelow, or kStateFadeParked beside the traced fill's
    // parked mark), registered on first asking; null until made.
    [[nodiscard]] gpu::Pipeline* fade_pipeline(std::uint32_t id, const core::PipelineEntry& entry, unsigned variant, std::uint8_t aux,
                                               bool parked);
    // Registers the fading forms a draw of pipeline `id` can need (`parked`: the parked mark's too), and the pattern's, the
    // first time one is drawn at any share: the background workers make them before its first fade.
    void ask_fade_forms(std::uint32_t id, const core::PipelineEntry& entry, bool parked);
    // The stipple's steps written into the stencil's high bits over the whole target (erase: set to 0 again), in the pass
    // form `aux` of the draw that asks (no pass change). `parked`: half the steps, beside the traced fill's parked mark.
    template <class Draws>
    bool fade_pattern(Draws& encoder, bool erase, bool parked, std::uint8_t aux);
    [[nodiscard]] unsigned recording_workers(const NebulaFramePass& pass) const;
    void submit_recorded(const gpu::DrawRecorder& record, unsigned workers);
    gpu::DrawRecorder draw_record_;
    std::vector<std::uint8_t> record_chunk_aux_;
    std::unique_ptr<core::RecordPool> record_pool_;
    // G2.8 (I-003, core/pass_replay.h): the list's draw passes as its first in-between picture recorded them, by pass, and
    // what this walk does with them.
    enum class ReplayWalk : std::uint8_t { None, Record, Replay };
    ReplayWalk replay_walk_ = ReplayWalk::None;
    std::vector<core::PassReplay> replays_;
    std::uint64_t replay_list_ = 0u, replay_before_ = 0u;  // the serials of the pair recorded (replay_list_ 0: none)
    std::vector<std::uint8_t> replay_pass_sorted_;  // per pass: a sort run orders it at the picture's camera (walked)
    std::vector<core::ReplayTable> replay_tables_;  // this picture's texture tables, by the record's table slot
    std::unordered_map<std::uint32_t, std::uint32_t> replay_table_slots_;  // while recording: table id -> slot
    // The pair's ends for item_culled_pair (prepare_pair_cull): each camera at t = 0 and t = 1, the larger of its stretches,
    // its turn (radians) and eye move over the pair; whether a view's side planes hold over the pair.
    struct PairCamera {
        Affine34 ends[2]{};
        float stretch = 0.0f, turn = 0.0f, moved = 0.0f;
    };
    std::vector<PairCamera> pair_cameras_;
    std::vector<std::uint8_t> pair_view_fixed_;
    std::uint64_t stat_replayed_passes_ = 0u, stat_recorded_passes_ = 0u;
    // --diagnostics replay-check: the pass walked again at a replayed picture, and the passes checked and found different.
    core::PassReplay replay_check_;
    std::uint64_t replay_checked_ = 0u, replay_differed_ = 0u;
    void check_replay(const core::PassReplay& replay, const NebulaFramePass& pass, unsigned workers);
    [[nodiscard]] core::ReplayKey replay_key();
    void prepare_pair_cull();
    void replay_pass(core::PassReplay& replay, const NebulaFramePass& pass, unsigned workers);
    const WalkView& walk_view(std::uint32_t index, const NebulaFramePass& pass);
    const core::StaticSlot& walk_material(std::uint32_t index);
    // Makes a frame constants entry's rows as this walk uploads them: the list's own, or at t (kept in walk_lerped_).
    void walk_material_settle(std::uint32_t index);
    // The record of the list before that the entry moves from at this walk's t, or null.
    [[nodiscard]] const NebulaFrameConstants* walk_material_before(std::uint32_t index) const;
    // The same at any picture of the pair, in-between or not (G2.8).
    [[nodiscard]] const NebulaFrameConstants* material_pair(std::uint32_t index) const;
    // A step-3 new-path record's rows from `list` (number `serial`): its block with the values over it (FRAME-MODEL 2.11).
    void walk_material_build(const NebulaFrameList& list, std::uint32_t serial, const NebulaFrameConstants& constants,
                             float (*out)[4]) const;
    // Step 3's engine (FRAME-MODEL 2.11): the material instances' values by list, and their blocks written once.
    core::MaterialInstances material_instances_;
    core::InstanceBlocks instance_blocks_;
    std::vector<std::uint32_t> forgotten_instances_;
    std::uint64_t material_ring_blocks_ = 0u;  // new-path blocks made for a walk (--diagnostics gpu-passes)
    // --diagnostics gpu-passes: the material bytes the lists carried (constants records, sources, their values, ambient
    // pairs) and the lists, since the last [draw-counts]; the blocks written as of it.
    std::uint64_t material_list_bytes_ = 0u, material_lists_ = 0u;
    std::uint64_t ring_vertex_list_bytes_ = 0u, ring_index_list_bytes_ = 0u;  // the lists' ring bytes, as many lists
    std::uint64_t reported_ring_blocks_ = 0u, reported_instance_writes_ = 0u;
    // A settled entry's rows. Reads only: a pointer from it stays valid until the next walk_material_settle.
    [[nodiscard]] const float* walk_material_rows(std::uint32_t index) const;
    // One material at this walk's t: one entry, one registered slot, or rows the same to the byte.
    [[nodiscard]] bool walk_same_material(std::uint32_t a, std::uint32_t b);
    // One material at every t of the pair (G2.8: a recorded pass joins draws only so).
    [[nodiscard]] bool walk_same_material_always(std::uint32_t a, std::uint32_t b);
    // Per entry: walk_material gave its registered block as it is (the same at every picture of the list).
    std::vector<std::uint8_t> walk_constants_static_;
    // The ring draws from `first` drawn under its state, each through its own instance row; their indices in `index_count`.
    // `always`: joined only under one material at every t (walk_same_material_always).
    [[nodiscard]] std::uint32_t merge_ring_run(std::uint32_t first, std::uint32_t end, std::uint32_t& index_count, bool always);
    // The table's texture list for this walk: the buffer, its first pair (DrawRoot::table) and the first pair of the target
    // slots beside it (DrawRoot::maps). Direct3D 12, Vulkan with descriptor indexing and Metal with arrays
    // (renderer_.bindless()).
    void walk_tables(std::uint32_t id, gpu::Address& lists, std::uint32_t& first, std::uint32_t& targets);
    // The texture a draw samples for the game's `texture`: in the Ray Traced look its copy without the dither, where one is
    // loaded and no texture pack shows its own (core/clean_pictures.h).
    [[nodiscard]] std::uint32_t drawn_picture(std::uint32_t texture);
    [[nodiscard]] std::uint64_t pictures_revision() noexcept;
    std::vector<TextureHandle> walk_handles_;
    std::vector<std::uint32_t> walk_pairs_;
    // Each target's number and the slots of its pictures as they stand (core::TargetSlots), written once a state.
    core::TargetSlots target_slots_;
    struct TargetState {
        std::uint64_t walk = ~0ull, views = 0u, notes = 0u;
        std::uint32_t generation = 0u;
        [[nodiscard]] bool operator==(const TargetState&) const noexcept = default;
    };
    TargetState target_state_seen_{};
    std::uint64_t target_state_ = 0u;
#if defined(NEBULA_GPU_VULKAN) || defined(NEBULA_GPU_METAL) || defined(NEBULA_GPU_D3D11)
    // Vulkan without descriptor indexing: the table's descriptor sets, as many maps as a bound table holds.
    void walk_bound_tables(std::uint32_t id, gpu::Table& textures, gpu::Table& samplers, std::uint32_t& map_bias);
    std::vector<SamplerKey> walk_keys_;
#endif
    [[nodiscard]] bool ao_places(std::uint32_t block);
    [[nodiscard]] const std::array<float, 4>* cull_bound(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                                                         const core::GpuMesh* mesh) const noexcept;
    [[nodiscard]] bool item_culled(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                                   const core::GpuMesh* mesh) noexcept;
    [[nodiscard]] bool item_culled_pair(const NebulaFrameItem& item, const NebulaFramePass& pass, std::uint32_t state,
                                        const core::GpuMesh* mesh) const noexcept;
    [[nodiscard]] gpu::Address ring_item_before(std::uint32_t index, gpu::Address own) const noexcept;
    // The kept shapes that changed (NEBULA_ITEM_BEFORE_MESH) drawn at t, as the ring's vertices are (shape_walk.h).
    void walk_kept_shapes(const core::ListData& now, const core::ListData* before, const core::WalkTime& time, bool any_placed);
    // The vertices item `index` draws its kept shape from at this picture, and where they were on the picture before.
    [[nodiscard]] gpu::Address shape_positions(std::uint32_t index) const;
    [[nodiscard]] gpu::Address shape_before(std::uint32_t index) const;
    // A live mesh as this walk draws it: its vertices moved at t where it is a kept shape drawn between steps.
    template <class Visit>
    bool with_walk_mesh(std::uint32_t id, Visit&& visit) {
        const std::byte* drawn = nullptr;
        for (const KeptShape& shape : walk_shapes_) {
            if (shape.mesh == id && shape.address != 0u) {
                drawn = walk_shape_bytes_.data() + shape.at;
                break;
            }
        }
        return registries_.with_live_mesh(id, [&](const std::byte* vertices, std::uint32_t bytes, std::uint32_t stride,
                                                  const std::uint32_t* indices, std::uint32_t count) {
            visit(drawn != nullptr ? drawn : vertices, bytes, stride, indices, count);
        });
    }
    void walk_scene_begin(const NebulaFramePass& pass);
    void walk_opaque_end(const NebulaFramePass& pass);
    // The file an extension keeps this present's picture in (present_snapshot_path), the scene camera's line logged with it.
    [[nodiscard]] std::string picture_snapshot_path(std::uint32_t kind) const;
    void walk_scene_end();
    void walk_target_begin(const NebulaFramePass& pass);
    void walk_target_end(std::uint32_t channels);
    void walk_show();
    // draw.post (docs/modding/reference/services/draw.md): a mod's post program full screen into a new picture, the frame from there.
    void walk_post(const NebulaFrameList& list, const NebulaFramePass& pass);
    static bloom::Values bloom_values(const NebulaFrameList& list, const NebulaFramePass& pass);
    // draw.native (docs/modding/reference/services/draw.md): a mod's own GPU commands at a draw point, on this thread.
    void walk_native(const NebulaFrameList& list, const NebulaFramePass& pass);
    [[nodiscard]] bool generated_written(std::uint32_t texture) const noexcept;
    void note_generated_written(std::uint32_t texture);

    DeviceGate device_gate_;
    bool device_lost_ = false;
    std::uint32_t device_losses_ = 0u;
    // Game frames (list serials), not pictures: the pictures a game frame is shown in vary with the rate.
    std::uint64_t table_sweep_at_ = 0u;  // the game frame the next texture table sweep is due
    std::uint64_t table_log_at_ = 0u;    // and --diagnostics memory's table line
    std::uint64_t vram_log_at_ = 0u;  // the game frame the next look at whether a video memory line is due
    std::uint64_t vram_report_at_ = 0u;  // the game frame the line is due whatever changed
    std::uint64_t vram_logged_budget_mb_ = 0u;
    std::uint64_t vram_logged_left_out_mb_ = 0u;
    std::atomic<bool> window_hidden_{false};
    std::int64_t occlusion_probe_due_qpc_ = 0;  // render thread: the next look at whether a covered window shows again
    // The frame boundary's read of the adapter's video memory: past its budget the texture store gives textures back.
    void enforce_video_memory();
    std::uint64_t asked_loss_frame_ = 0u;  // lose_gpu_device: the frame of the loss being recovered from (0: none)
    std::int64_t last_device_loss_qpc_ = 0;
    NebulaFrameList* in_hand_list_ = nullptr;  // popped from the queue, not yet a ListEntry

    core::Registries registries_;
    core::Pairing pairing_;
    PictureContinuity picture_continuity_;
    // --diagnostics present-stats ([interp-coverage]): each list drawn between steps (not a cut), its items by category
    // (NEBULA_ITEM_CATEGORY_*): those shown at the newest step only, because no item or block of the list before is
    // theirs (new; missed: the list before held an item of the same slot, so it was there but did not pair), because
    // their ring vertices have no pair of the same shape (ring-at-b), or because the game marks their vertices as having
    // no identity (discrete). Run totals; each category's first misses are logged with what differed ([interp-miss]).
    struct CoverageCount {
        std::uint64_t items = 0u, new_items = 0u, missed = 0u, ring_at_b = 0u, discrete = 0u;
    };
    std::array<CoverageCount, 256> coverage_{};
    std::uint64_t coverage_lists_ = 0u;
    std::array<std::uint8_t, 256> coverage_misses_logged_{};  // per category
    std::vector<std::uint32_t> coverage_slots_;  // the list before's item slots, sorted
    void count_coverage(const core::ListData& now, const core::ListData& before) noexcept;
    core::Pipelines pipelines_;
    NebulaFrameList* producer_list_ = nullptr;
    std::deque<std::unique_ptr<ListEntry>> lists_;
    std::vector<std::unique_ptr<ListEntry>> free_lists_;
    std::uint32_t list_serial_ = 0u;
    std::atomic<std::uint32_t> pipelines_queued_{0u};
    std::atomic<bool> pipelines_drain_{false};  // drain_pipelines: made before the next picture
    std::uint32_t pipelines_settings_ = ~0u;
    // A setting changed in play queued every pipeline again: the next scenes wait for the forms their draws need, as a
    // load's does, instead of leaving those draws out.
    PipelineSettle pipelines_settle_;
    std::uint64_t pipelines_settle_list_ = 0u;  // the list whose scene the last picture drew; 0 none
    // An in-play requeue (the scene's settings changed) until its queue is empty: when it began, for its one line.
    std::chrono::steady_clock::time_point pipelines_requeued_at_{};
    bool pipelines_requeued_ = false;
    std::uint32_t pipelines_noted_ = 0u;  // the registered pipelines handed to note_registered once (render thread)
    bool pixel_lit_ = false;

    WalkState walk_{};
    std::uint64_t walk_serial_ = 0u;
    // Counts the frame captures and takes that published a target's picture in another image (a new view): a table naming
    // a target, written earlier in the walk, names it again after one (a bound table).
    std::uint64_t pictures_moved_ = 0u;
    std::vector<Affine34> walk_cameras_;
    std::vector<core::ItemRange> walk_ranges_;  // a draw pass's items in the order drawn (core::ordered_ranges)
    core::OrderScratch walk_order_;
    std::vector<float> walk_camera_stretch_;  // per camera at t, core::view_stretch: an item bound's radius in its view
    std::vector<std::uint32_t> walk_block_rows_, walk_block_world_, walk_previous_;
    std::vector<std::uint32_t> walk_light_rows_;  // per light set: its header row in this walk's rows
    std::vector<float> walk_rows_, walk_lerped_;
    std::vector<float> walk_ao_rows_;  // ao_places': a block's places for the reflection's occlusion
    std::vector<core::ViewProjection> walk_view_projections_, walk_view_previous_;
    // G2.6: the views a move places at this picture, and the blocks their items draw with (1 each).
    std::vector<std::uint8_t> walk_view_placed_, walk_block_placed_;
    std::vector<std::array<float, 16>> walk_view_planes_;  // item_culled's four side planes a view: normal, length
    std::vector<WalkView> walk_views_;
    std::vector<core::StaticSlot> walk_constants_;
    std::vector<std::uint8_t> walk_constants_known_;
    std::vector<std::uint32_t> walk_material_at_;  // per entry: its rows' place in walk_lerped_, the list's, or not yet
    std::vector<std::byte> walk_ring_stage_;        // the ring's vertices with positions moved at t, before they are copied out
    // The kept shapes this walk and the last walk drew: the mesh, where its moved copy lies in walk_shape_bytes_ and the
    // address it was drawn from (0: the mesh's own positions, the newest).
    struct KeptShape {
        std::uint32_t mesh = 0u, bytes = 0u;
        std::size_t at = 0u;
        bool copied = false, moved = false;
        gpu::Address address = 0u;
    };
    std::vector<KeptShape> walk_shapes_, walk_shapes_last_;
    std::vector<std::byte> walk_shape_bytes_, walk_shape_from_;
    std::vector<std::uint32_t> walk_shape_from_indices_;
    std::uint64_t walk_view_stamp_ = 0u;
    gpu::Address walk_rows_ring_ = 0u, walk_vertex_ring_ = 0u, walk_ring_previous_ = 0u;
    std::byte* walk_rows_upload_ = nullptr;  // the same rows in the frame's upload memory
    std::unordered_map<std::uint32_t, std::uint64_t> generated_written_;
    std::uint64_t generated_notes_ = 0u;  // note_generated_written's calls: a target read after one reads the copy
    float sky_up_[3]{0.0f, 1.0f, 0.0f};
    std::uint32_t view_flags_ = 0u;  // ViewRows::view_flags
    bool target_open_ = false;
    // The list-only copies the last list walked left unmade, {target, channels} (fill_unmade_copies): a real walk's and an
    // in-between one's, which name their own pictures.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> unmade_copies_[2u + display::kOutputs];
    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::uint32_t>>& walk_unmade_copies() noexcept {
        return unmade_copies_[walk_.display ? 2u + display_output_ : walk_.between ? 1u : 0u];
    }
    bool walk_frame_drawn_ = false;  // the walk has drawn a pass of the list in place: the frame is this list's
    std::uint64_t stat_items_culled_ = 0u, stat_draws_no_pipeline_ = 0u;
    // The compose pass's jobs dispatched, and the walks whose compose blocks the CPU made (the renderer could not run it).
    std::uint64_t stat_compose_jobs_ = 0u, stat_compose_missed_walks_ = 0u;
    unsigned compose_room_missed_ = 0u;  // walks the matrix ring had no room for the compose pass in (logged five times)
    unsigned matrix_rows_missed_ = 0u;   // walks the matrix ring had no room for the rows of (logged five times)
    std::vector<const core::ModelTables*> compose_models_;  // plan_compose's: each block's tables, or null
    // begin_walk_frame's, kept from frame to frame: the models registered by the frame's list and by the undrawn lists before
    // it (core::IncomingModels), and each block's model.
    core::IncomingModels frame_incoming_models_;
    std::vector<const core::RegistryOps*> frame_deferred_registries_;
    std::vector<const core::GpuModel*> frame_block_models_;
    std::uint64_t stat_rows_qpc_ = 0u, stat_rows_walks_ = 0u;  // the walks' time to the end of their rows, and how many
    // --diagnostics gpu-passes: what the walks drew against what the lists asked, summed over kDrawCountWalks walks
    // ([draw-counts], G10.11). Triangles are indices / 3 (vertices / 3 without indices), lines and points as the same.
    struct DrawCounts {
        std::uint64_t walks = 0u, draw_passes = 0u, target_passes = 0u, items = 0u, culled = 0u, draws = 0u, instances = 0u;
        std::uint64_t recorded_passes = 0u;  // draw passes recorded in chunks (recording_workers)
        std::uint64_t tris_asked = 0u, tris_drawn = 0u, refined_draws = 0u, refined_extra = 0u;
        std::uint64_t pipeline_changes = 0u, material_changes = 0u, texture_changes = 0u;
        std::uint64_t asked_scene = 0u, drawn_scene = 0u, asked_target = 0u, drawn_target = 0u;
        std::uint64_t light_sets = 0u, lights = 0u, world_lights = 0u;  // the list's, each walk (FRAME-MODEL 2.14)
        // G10.15: far items, those the detail level left out, the draws through a fading form, the fading draws whose form
        // was not made yet (drawn whole from half their share, else left out), the dither's writes and erases, and the
        // eased detail level summed.
        std::uint64_t far_items = 0u, far_out = 0u, faded_draws = 0u, fade_unmade = 0u, fade_patterns = 0u;
        std::uint64_t cross_fades = 0u;  // none: every level refines a curved mesh whole (a column the log keeps)
        double detail_sum = 0.0;
        std::uint64_t copies_unmade = 0u;  // list-only copies the plans left unmade (G10.16)
        // G10.15's pops between two real pictures (note_fade_seen): an item whole in one and left out in the next or back,
        // a curved mesh's plain and refined triangles switched with no cross-fade between; at a level change apart.
        std::uint64_t far_pops = 0u, far_pops_level = 0u, curve_pops = 0u, curve_pops_level = 0u;
        // Jumps that are not the levels' pops, counted apart: at a camera cut of the game's, an item whose far flag the
        // game changed between the two (its running distance crossed), one drawn whole or left out because its fading
        // form was not made yet; a curved mesh's switch while it fades as far scenery (inside that fade).
        std::uint64_t pops_cut = 0u, pops_far_flag = 0u, pops_unmade = 0u, pops_in_fade = 0u;
        // A jump with NEBULA_ITEM_FAR_NEAR_STEPS game steps or more between the two pictures (a hitch: the screen held).
        std::uint64_t pops_hitch = 0u;
        std::uint64_t copies_filled = 0u;  // of those, made in the next list where it read them before its own
    };
    DrawCounts draw_counts_{};
    bool count_draws_ = false;  // sampled at each walk's start
    const void* count_last_pipeline_ = nullptr;
    std::uint32_t count_last_material_ = NEBULA_NONE32, count_last_textures_ = NEBULA_NONE32;
    void report_draw_counts();
    // The start check (host --start-check, P-346): every walk counts its draws, whatever the diagnostics ask; the draws
    // drawn so far, for the check to read once the render thread is idle.
    std::atomic<bool> count_every_draw_{false};
    std::atomic<std::uint64_t> draws_counted_{0u};
    std::uint64_t draws_reported_ = 0u;  // render thread: the draws of the counts reported (report_draw_counts) so far
    void count_draw(const NebulaFrameItem& item, const core::GpuMesh* mesh, const NebulaFramePass& pass, const void* pipeline,
                    std::uint32_t instances, std::uint32_t ring_indices, bool refined) noexcept;

    // Render thread: the chunk being rendered ended a game frame (a new picture).
    bool picture_made_in_chunk_ = false;
    std::atomic<bool> frame_end_presents_{true};  // set_frame_end_presents
    bool interp_on_ = false;       // this list is interpolated towards
    // The schedule's view of the settings, the display and the GPU (render_core.cpp).
    class ScheduleView final : public ScheduleDisplay {
    public:
        explicit ScheduleView(RenderCore& core) noexcept : core_(core) {}
        [[nodiscard]] ScheduleSettings settings() const override;
        [[nodiscard]] bool vblank_grid(std::int64_t& vblank, std::int64_t& period) const override;
        [[nodiscard]] bool variable_refresh(double& cap) const override;
        [[nodiscard]] bool shows_when_presented() const override;
        [[nodiscard]] double generated_gpu_ms() const override;
        [[nodiscard]] bool temporal_upscaling() const override;
        void suspend_temporal_upscaling(double generated_ms) override;
        void reset_generated_gpu_ms() override;
        [[nodiscard]] bool benchmark() const override;
        [[nodiscard]] bool tracing() const override;
        [[nodiscard]] bool display_time(std::int64_t present, std::int64_t& shown) const override;
        [[nodiscard]] bool last_shown(ShownPicture& picture) override;
        [[nodiscard]] unsigned present_queue() const override;
        [[nodiscard]] bool queue_time(std::int64_t present, std::int64_t& shown) const override;
        [[nodiscard]] bool resolution(unsigned& sixteenths, unsigned& floor) const override;
        void set_resolution_budget(double budget_ms) override;
        [[nodiscard]] double thermal_headroom() const override;
        [[nodiscard]] double thermal_ahead() const override;
        [[nodiscard]] double thermal_light() const override;
        [[nodiscard]] bool ready_tight(double& share) const override;
        [[nodiscard]] bool late_presents(unsigned& late) override;
        [[nodiscard]] bool late_arbiter() const override;
        [[nodiscard]] int game_mode() const override;
        [[nodiscard]] bool battery_ignored() const override;
        void set_resolution_ceiling(unsigned sixteenths) override;
        [[nodiscard]] bool old_governors() const override;

    private:
        RenderCore& core_;
    };
    ScheduleView schedule_view_{*this};
    // When each picture between two game frames is shown (frame_schedule.h).
    FrameSchedule schedule_{schedule_view_, galaxy::qpc_frequency()};
    // The game frame the playing sequence ends on, and the one whose sequence waits for its reference
    // (FrameSchedule::waiting).
    ListEntry* interp_entry_ = nullptr;
    ListEntry* interp_next_entry_ = nullptr;
    // The newest list's sequence shows it (a list the game marked shown, FrameChunk::shows): the present the next step
    // asks for only feeds the cadence count.
    bool interp_list_shown_ = false;
    bool interp_stopping_ = false;        // render thread draining for a stop
    // A native overlay (the HOME Menu, the settings) up while no interpolated frames run, at a present rate above
    // 60 Hz (the interpolation's slots, or none at an unlimited rate): the latest frame presents again at each slot
    // without a present in it (frame_schedule.h StillSlots).
    [[nodiscard]] bool overlay_idle_presents() const noexcept;
    StillSlots overlay_slots_;
    // The last picture again while no new one comes, on a display that shows a present where it lands (frame_schedule.h
    // SteadyHold, GitHub #154): whether it may be held now, and whether a load or the start is under way.
    [[nodiscard]] bool may_hold_picture() const;
    [[nodiscard]] static bool picture_load_under_way() noexcept;
    // The time between two pictures the settings ask for (the hold's shortest).
    [[nodiscard]] std::int64_t held_picture_period() const;
    // The last picture, black or not, presented again.
    void hold_picture_on_thread();
    SteadyHold steady_hold_{galaxy::qpc_frequency()};
    unsigned held_pictures_ = 0u;  // presented again since the last picture of the game's own
    unsigned hold_lines_ = 0u;
    // Presents by the vblanks since the one before (0, 1, 2, 3 or more), against the display's vblank grid, and the
    // range of the time from a present's slot (the moment it shows) to the vblank that shows it.
    std::array<std::uint64_t, 4> interp_vblank_steps_{};
    std::int64_t interp_last_present_vblank_ = 0;
    double interp_slot_to_vblank_min_ms_ = 0.0;
    double interp_slot_to_vblank_max_ms_ = 0.0;
    std::uint64_t interp_slot_to_vblank_samples_ = 0;
    void note_present_vblank(std::int64_t slot);
    void skip_slot_for_depth();
    void note_schedule_stall(std::int64_t now);
    void supersede_interp_sequence();
    // `entry`'s sequence starts at its arrival (FrameChunk::list_asked_qpc, list_step_qpc): at once, or waiting for its
    // reference while the playing one goes on.
    void start_interp_sequence(ListEntry& entry, std::int64_t arrived, std::int64_t step);
    // The waiting sequence begins, replacing the playing one (its frame walked unseen).
    void begin_waiting_interp_sequence();
    // The playing and the waiting sequences end, their frames walked unseen.
    void end_interp_sequences();
    // The game thread's time blocked on the render thread (queue space, drains, completions, scene target peeks), in QPC
    // ticks: the generated frames' share of it tells their misses from the game's own.
    std::atomic<std::uint64_t> game_wait_qpc_{0};
    // The first start's resolution calibration (render_core.cpp calibrate_first_start): the GPU's time at two internal
    // heights in the first 3D scene, fitted and turned into the height kept in config.ini.
    struct FirstStartCalibration {
        unsigned stage = 0u;          // 0 off, 1 waiting for a scene with the start's pipelines made, 2 and 3 timing heights[0], [1]
        unsigned heights[2]{};
        unsigned start = 0u;          // the table's height, kept when nothing can be measured or the CPU is the limit
        unsigned frames = 0u;         // frames of the current height
        unsigned width = 0u, lines = 0u;  // the picture's size on the window, the heights' output
        SettledSize size;                 // the window's, frame by frame: nothing is timed or kept before it settles
        bool shared = false;              // device_unified_memory
        bool measures = false;            // the output is taller than the lowest height
        bool timing_was_on = false;
        std::vector<double> pixels, ms;
        double cpu_over = 0.0;        // samples with the walk near the frame time or the game late on its own
        std::int64_t list_qpc = 0;
        std::uint64_t list_wait = 0u;
        // The chosen settings as the calibration last saw them. It owns internal_height alone: a change there, to the render
        // scale or to the upscaler ends it with nothing set; a change to any other field is taken in and the heights timed again.
        RenderConfig armed{};
        bool changed = false;         // a field changed since arming: no PERFORMANCE preset at the end, only the height
        bool first_height = true;     // heights[0] is the height set (a restart sets it again before the timing)
        unsigned restarts = 0u;       // timings started again for a changed setting
    };
    FirstStartCalibration calibration_;
    // The first start's frame rate (render_config.h even_first_frame_rate, G10.8): taken once the display's kind is known;
    // true after it is taken or where it is not to be (not a first start, a benchmark, a test's start). Render thread.
    bool even_rate_done_ = false;
    EvenRate even_rate_;
    void choose_even_first_rate();
    void arm_first_start(unsigned width, unsigned lines);
    bool restart_first_start_timing(unsigned height_now);
    void calibrate_first_start(bool scene, double walk_ms);
    // G10.13 (list_still.h): the runs of the same picture, for the pacing record. Render thread.
    [[nodiscard]] std::uint64_t list_still_run(const FrameChunk& chunk);
    [[nodiscard]] std::uint64_t presented_still_run(const DisplayTexture& picture) noexcept;
    ListStill list_still_;
    std::uint64_t render_still_run_ = 0u;  // the walked list's, for the picture it draws
    std::uint64_t still_pipelines_ = 0u;   // the pipelines made when the last picture was presented
    bool still_after_black_ = false;
    void end_first_start_calibration(unsigned height, const char* why, bool performance = false);
    std::uint64_t interp_presented_ = 0;        // since the last stats report
    std::uint64_t interp_dropped_ = 0;
    std::uint64_t interp_failed_ = 0;     // generated frames that could not be recorded
    double interp_cpu_ms_ = 0.0;          // wall time per generated frame, waits included
    std::uint64_t game_waited_ticks_ = 0;  // the render thread's, for the game's next list, since the start (FrameSchedule::frame_alone)
    std::uint64_t interp_sequences_ = 0;
    std::uint64_t interp_lists_skipped_ = 0;     // completed logs replaced before playing
    std::uint64_t interp_present_skipped_ = 0;  // presents while a sequence played
    // Game frames presented without generated frames: an overlay, anything else.
    std::array<std::uint64_t, 2> interp_real_only_{};
    bool interp_presenting_real_ = false;
    void note_interp_real_present();
    void report_interp_stats();
    std::int64_t interp_stats_qpc_ = 0;
    std::int64_t interp_picture_qpc_ = 0;    // the last picture the schedule gave (0: none yet)
    std::int64_t interp_stall_said_qpc_ = 0; // the last [schedule] stall line
    // Render thread: steps the interpolation sequence of the latest frame
    // (one generated frame or the real frame when due; `flush` presents the real
    // frame now and drops the remaining generated frames).
    void advance_interp_sequence(bool flush);
    void show_interp_picture(const SchedulePicture& picture, std::int64_t now, bool flush);
    bool render_generated_frame(float t);
    // A walk of `entry` at t: its motion from the picture the temporal history holds (the one walked last), else a new
    // history. `count`: a presented picture, counted in the interpolation stats.
    core::WalkTime interp_walk_time(const ListEntry& entry, float t, bool count);
    // `entry` walked at t (presented or not): the picture the temporal history now holds.
    void note_interp_walked(const ListEntry& entry, float t) noexcept;
    // Render thread: until a present slot's moment (qpc_now() ticks), precisely (precise_wait.h until); `held`: the
    // display holds the picture to the time its present asks, so the wait spins nothing (until_held).
    static void interp_wait_until(std::int64_t due_qpc, bool held);
    float scene_jitter_px_[2]{};
    // The walked list's scene camera, kept at its scene's end for the passes after it (draw.post's depth, draw.native's
    // matrices): the view (3x4 rows, the game's), its projection terms and viewport; `post_scene_known_` false before a
    // scene in this list.
    bool post_scene_known_ = false;
    SceneView post_scene_view_{};
    std::array<float, 12> post_scene_camera_{};
    // The newest walked scene's perspective camera (its view rows and fov_y, radians), logged with each picture an
    // extension keeps (picture_snapshot_path, core/picture_eye.h): a test can pin its camera at a picture's own pose.
    bool picture_eye_known_ = false;
    std::array<float, 12> picture_eye_view_{};
    float picture_eye_fov_y_ = 0.0f;
    bool post_scene_ortho_ = false;
    float post_scene_target_[2]{};  // the scene target's pixels the viewport was placed in
    // draw.native's `picture`: which picture of the list this walk draws (0 the first, interpolated ones after).
    const NebulaFrameList* walk_picture_list_ = nullptr;
    std::uint32_t walk_picture_frame_ = 0u;
    std::uint32_t walk_picture_ = 0u;
    // A present-only chunk's times (FrameChunk::present_asked_qpc, step_moment_qpc) for the pacing recorder's
    // description of the picture it shows again (present_cached_display_on_thread).
    std::int64_t cached_present_asked_qpc_ = 0;
    std::int64_t cached_present_step_qpc_ = 0;
    bool producer_movie_content_{},render_movie_content_{};
    MovieFrameMark producer_movie_frame_{}, render_movie_frame_{};
    // Render thread: the moment the picture being drawn is presented for (its slot), 0 when not known (set_picture_moment).
    std::int64_t picture_moment_qpc_ = 0;
    void set_picture_moment(std::int64_t qpc) noexcept {
        picture_moment_qpc_ = qpc;
        renderer_.set_present_moment(qpc);
    }
    // The step clock's moment for the step now running (set_step_moment); 0 none.
    std::atomic<std::int64_t> producer_step_moment_qpc_{0};
    // That moment for a present asked at `asked`, 0 when there is none or it has not come.
    [[nodiscard]] std::int64_t step_moment_for(std::int64_t asked) const noexcept {
        const std::int64_t moment = producer_step_moment_qpc_.load(std::memory_order_relaxed);
        return moment > 0 && moment <= asked ? moment : 0;
    }
    // The game's movies: the cooked movie's decoder (a worker), HD replacements (render thread), the folders last applied.
    MoviePlayback movie_playback_;
    std::uint64_t movie_mods_generation_ = ~0ull;
    galaxy::ClockInterval movie_stats_report_{4'000};  // [movie] every four seconds while one plays
    bool movie_drawn_since_report_ = false;            // and once more when it stops or the render thread ends
    std::uint32_t movie_walks_ = 0;                    // walks that drew the movie: a report after its first 60
    void report_movie_stats();
    // --diagnostics pointer-latency (record_pointer_response): from the pad sample a list answered to its first picture
    // presented, in nanoseconds, and that sample's age when the controls took it, in milliseconds; a line every two
    // seconds.
    IntervalBins pointer_latency_;
    IntervalBins pointer_acquisition_age_;
    std::uint64_t pointer_report_ns_ = 0u;
    void record_pointer_response(const DisplayTexture& texture) noexcept;
    void note_picture_shown(const DisplayTexture& texture) noexcept;
    // The steady clock's time of each picture made or first shown (render thread). The telemetry publisher reads the last
    // one from its own thread; --diagnostics frame-tails bins the intervals between them for its line every two seconds.
    struct MonotonicCadenceAccumulator {
        IntervalBins tails;  // nanoseconds, in millisecond bins
        bool has_last_sample = false;
        std::uint64_t last_sample_ns = 0u;
        std::atomic<std::uint64_t> published_last_sample_ns{0u};
    };
    std::uint64_t frame_tail_report_ns_ = 0u;
    void report_frame_tail_window() noexcept;
    void trace_memory();
    static void record_monotonic_cadence_sample(MonotonicCadenceAccumulator& accumulator) noexcept;
    static void reset_monotonic_cadence(MonotonicCadenceAccumulator& accumulator) noexcept;
    TextureStore texture_store_;
    DisplayPictures display_pictures_;
    WindowOwner window_owner_;
    std::string window_failure_;  // initialize: the window did not open (WindowNotOpened's text); empty otherwise
    Renderer renderer_;

    // Frame queue: the simulation thread is the producer, the render thread the consumer. The producer may
    // run a small bounded number of frames ahead, then blocks on queue_space_cv_.
    std::thread render_thread_;
    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;        // consumer: work or stop
    std::condition_variable queue_space_cv_;  // producer: slot free
    std::deque<FrameChunk> frame_queue_;
    // When the render thread's current piece of work began (steady clock; 0 between pieces): a frame's list, an
    // interpolation step, a present. While one has run for kRenderStallNs (a burst of first-use textures or pipelines,
    // a mod's draw.native function holding the thread), the producer may queue up to kStalledRenderQueueDepth chunks
    // (render_queue.h queue_place). The game then reaches its own GPU wait, where its audio thread keeps running.
    std::atomic<std::uint64_t> render_work_started_ns_{0};
    void render_work_begins() noexcept;
    void render_work_ends() noexcept;
    static constexpr std::uint64_t kRenderStallNs = 20'000'000u;
    static constexpr std::size_t kStalledRenderQueueDepth = 8u;
    std::size_t render_chunks_in_flight_ = 0;
    std::size_t present_chunks_in_flight_ = 0;

    ao::ObjectCollector ao_objects_;
    bool collect_ao_objects_ = false;
    bool stop_render_thread_ = false;
    // finish_pictures: asked (the render thread's next turn writes them), answered under queue_mutex_.
    std::atomic<bool> pictures_finish_asked_{false};
    void finish_pictures_here();  // the render thread's turn: the renderer's finish_pictures, then the answer
    bool pictures_finished_ = false;
    std::condition_variable pictures_finished_cv_;
    std::exception_ptr render_thread_error_;
    MonotonicCadenceAccumulator picture_made_cadence_{};
    MonotonicCadenceAccumulator new_picture_shown_cadence_{};
    std::atomic<std::uint64_t> last_presented_display_stamp_{
        ~std::uint64_t{0}};
    std::atomic<std::uint64_t> last_presented_picture_{
        ~std::uint64_t{0}};
    std::atomic<std::uint32_t> last_presented_slot_{0};
    // Present rates below the game's 60 Hz show the newest frame on their own cadence. A 30 Hz present
    // shows every other frame at full game speed.
    [[nodiscard]] bool skip_for_present_rate();
    // A present queued behind `chunk`'s that shows its picture or a newer (render_queue.h present_left_for_newer);
    // counted.
    [[nodiscard]] bool newer_present_queued(const FrameChunk& chunk);
    std::uint64_t presents_left_for_newer_ = 0u;  // since the start
    NewestPictureHold newest_hold_{};  // the rule's allowance from the last present (render_queue.h)
    std::int64_t next_rate_present_qpc_ = 0;
    // 2D: skip_for_present_rate's answer for a present an eighth of its period after now, without moving the cadence: the
    // walk asks it before the present does.
    [[nodiscard]] bool present_rate_leaves_out();
    // 2D: whether a list that shows need not be drawn: its picture would go unshown at the present rate, and nothing the
    // GPU must see (a frame copy for later lists, a test's picture, the first start's timing) depends on it.
    [[nodiscard]] bool list_may_go_undrawn(const FrameChunk& chunk, const NebulaFrameList& list);
    [[nodiscard]] bool late_for_newer(const FrameChunk& chunk);
    [[nodiscard]] bool backlog_leaves(const FrameChunk& chunk);
    static void record_step_work(std::int64_t step_qpc, std::int64_t done_qpc) noexcept;  // less its waits for the display
    // A list left undrawn: its services' operations to deferred_ops_, for the next frame that walks (render_core.cpp).
    // At most kMostDeferredLists lists wait: past them (a run of undrawn lists with no walk) a list is left undrawn the old
    // way, in a frame of its own that applies all of them (deferred_room), so what waits stays bounded.
    static constexpr std::size_t kMostDeferredLists = 8u;
    [[nodiscard]] bool deferred_room(const ListEntry& entry) const noexcept {
        return !entry.ops_waiting || deferred_ops_.size() - display_deferred_ < kMostDeferredLists;
    }
    void defer_list_ops(ListEntry& entry);
    struct DeferredOps {
        core::RegistryOps registry;
        std::shared_ptr<TextureStore::Ops> textures;
        std::uint32_t serial = 0u;
        std::uint32_t game_frame = 0u;
        bool display = false;  // a display's list's: always applied by the next main list's frame
    };
    std::vector<DeferredOps> deferred_ops_;
    std::size_t display_deferred_ = 0u;  // of them, the displays'
    // The deferred operations of the lists before `serial`, in their order.
    void apply_deferred_ops(std::uint32_t serial);

    // svc.display (core/display_walk.cpp): each output's pictures as frame lists of their own, drawn between the main
    // screen's frames in the time those leave (display_budget.h).
    struct DisplayChunk {
        NebulaFrameList* list = nullptr;
        core::RegistryOps registry_ops;
        std::shared_ptr<TextureStore::Ops> texture_ops;
        std::uint64_t device_epoch = 0u;
        std::uint64_t order = 0u;  // among the main chunks (submit_order_)
        std::uint32_t output = 0u;
        NebulaOutputPicture picture{};
    };
    struct DisplayPicture {
        core::ListData data;
        NebulaOutputPicture picture{};
        unsigned tries = 0u;    // walks that had no room for it
        bool checked = false;   // its ids were looked at (Registries::bad_id)
        // A later list's operations free something: it goes for good when the operations after those are applied, and this
        // list, which may name it, before that.
        bool outlived = false;
    };
    // The bytes of the upload rings a list's walk takes.
    struct RingBytes {
        std::size_t matrix = 0u, vertex = 0u, index = 0u, constant = 0u;
    };
    // `models`: each block's model, or null. Without the compose pass's inputs.
    [[nodiscard]] static RingBytes ring_bytes_of(const NebulaFrameList& list, const std::vector<const core::GpuModel*>& models);
    // The model of each of the list's blocks once `own` and the deferred operations before `serial` are applied.
    void block_models_of(const NebulaFrameList& list, const core::RegistryOps& own, std::uint32_t serial);
    struct DisplayState {
        // Oldest first: the newest that is ready is drawn next. A newer one may wait for its operations, which the next main
        // frame applies, so the one before it stays until that is ready.
        std::deque<std::unique_ptr<DisplayPicture>> lists;
        RingBytes ring;  // what its last list took: kept free in every main frame while the display is open
        DisplayPictures pictures;
        bool made = false;  // `pictures` is initialized
        std::int64_t shown_qpc = 0;
        double walk_ms = 0.0;
    };
    std::deque<DisplayChunk> display_queue_;     // queue_mutex_
    std::uint64_t submit_order_ = 0u;            // queue_mutex_
    std::atomic<bool> displays_asked_{false};    // wake_displays
    // The render thread's.
    std::array<DisplayState, display::kOutputs> displays_{};
    std::vector<DisplayChunk> display_arriving_;
    std::vector<core::ListData> display_free_;
    core::InstanceBlocks display_blocks_;  // the main walk's replayed passes name instance_blocks_' as they were
    DisplayBudget display_budget_;
    std::int64_t main_list_qpc_ = 0;  // the main screen's last list came
    std::uint32_t display_last_ = 0u;    // the output drawn last: the others go first
    bool displays_releasing_ = false;    // an output is being let go of: looked at again soon
    std::uint64_t display_misses_ = 0u;  // Pipelines::misses that were displays'
    std::uint32_t display_pipelines_ = 0u;            // the pipelines asked for in the displays' forms so far
    std::uint32_t display_pipelines_settings_ = ~0u;
    std::uint64_t display_walk_serial_ = 1ull << 62u;
    bool display_walk_ = false, display_shown_ = false;
    std::uint32_t display_output_ = 0u;
    std::vector<KeptShape> display_shapes_[2];  // walk_shapes_ and walk_shapes_last_ of the displays' walks
    [[nodiscard]] bool displays_wait() const noexcept {  // under queue_mutex_: there is something of theirs to look at
        return !display_queue_.empty() || displays_asked_.load(std::memory_order_relaxed);
    }
    // One turn: what came, what has to go, at most one picture. `left_ms`: until the main screen's next slot (below 0:
    // none known). True when a picture was drawn.
    [[nodiscard]] bool displays_turn(double left_ms, double slot_ms);
    void display_arrived(DisplayChunk& chunk);
    void display_done(std::unique_ptr<DisplayPicture> list) noexcept;
    [[nodiscard]] bool display_ready(const DisplayPicture& list) const noexcept;
    [[nodiscard]] static std::string display_snapshot_path(std::uint32_t output);  // a test's picture of it, or none
    [[nodiscard]] bool draw_display(std::uint32_t output, const display::Target& target);
    void prepare_display_pipelines();
    void forget_display(std::uint32_t output) noexcept;
    void drop_displays() noexcept;  // the lost device's: its lists and everything made for them
    // A list's operations are about to be applied (apply_list_ops): what that means to the displays' waiting lists.
    void displays_before_ops(std::uint32_t serial, bool frees) noexcept;
    [[nodiscard]] static core::ListData emptied_list_data(core::ListData&& kept);
    void apply_list_ops(core::RegistryOps& registry, std::shared_ptr<TextureStore::Ops>& textures, std::uint32_t serial,
                        std::uint32_t list_game_frame, ListEntry* walked);
    void note_list_undrawn();
    [[nodiscard]] static bool planted_drop(const ListEntry& entry) noexcept;  // rt-dropped-pictures (launch_args.h)
    static void note_planted_drop(const ListEntry& entry);  // a line for each, so a run shows that its drops took place
    std::uint64_t undrawn_lists_ = 0u;  // since the start
    std::uint32_t device_losses_seen_ = 0u;  // since the start (bear_device_loss)
    LateLists late_lists_;              // the render thread's
    LockedBacklog locked_backlog_;      // the render thread's
    bool step_at_place_ = false;  // the list in hand is of a step at its place before a refresh (backlog_leaves)

    // A temporal scene's texture level shift in 32nds, from its render scale to the output's (0 outside one).
    float scene_mip_bias_ = 0.0f;
    // RenderConfig::curved_surfaces, sampled at each frame start.
    bool curved_refine_ = false;
    // G10.15: the eased detail level (g_detail_eased, dynamic_resolution.h), sampled at each frame start; the fading forms
    // of the game's pipelines (id << 1, their ids) and the dither pattern's pipelines (its four bits, the erase).
    float detail_eased_ = 0.0f;
    bool console_distance_ = false;  // console_draw_distance of this picture's settings
    // What each item of the walk before and of this one drew (--diagnostics gpu-passes, real pictures only): its far share
    // and its refined share, 0 to kFadeSteps (0xFF: not curved), keyed by its slot, part, pass, mesh and material and its
    // turn among the walk's items of that key (count_fade_pops).
    struct FadeSeen {
        std::uint32_t generation = 0u;
        std::uint8_t far_share = 0u, refine_share = 0u;
        bool far_flag = false, unmade = false;
        std::uint8_t probe = 0u;  // the n-th item of its key in the walk
        std::uint32_t mesh = 0u, slot = 0u;
    };
    unsigned pops_named_ = 0u;
    std::unordered_map<std::uint64_t, FadeSeen> fades_seen_[2];
    int fades_level_[2] = {0, 0};
    std::uint32_t fades_epoch_[2] = {0u, 0u};
    std::uint32_t fades_frame_[2] = {0u, 0u};  // the lists' game frames
    void note_fade_seen(const NebulaFrameItem& item, std::uint32_t pass_index, unsigned far_share, unsigned refine_share,
                        bool unmade);
    void count_fade_pops();
    std::unordered_map<std::uint32_t, std::uint32_t> fade_ids_;
    std::vector<std::uint8_t> fade_asked_;  // by game pipeline id: bit 0 the form asked for, bit 1 the parked mark's too
    // The pattern's four writes, its erase and the erase that leaves the parked mark (fade_stencil.h).
    static constexpr unsigned kPatternForms = 6u;
    std::array<std::uint32_t, kPatternForms> pattern_ids_{NEBULA_NONE32, NEBULA_NONE32, NEBULA_NONE32,
                                                          NEBULA_NONE32, NEBULA_NONE32, NEBULA_NONE32};
    [[nodiscard]] std::uint32_t pattern_id(unsigned form);
    bool pattern_made(std::uint8_t aux, std::array<gpu::Pipeline*, kPatternForms>& made);
    // RenderConfig::enhanced_lighting, sampled at each frame start; the last draw's eligibility and
    // material word (enhanced_lighting.h), kept until its keys or eligibility change.
    bool enhanced_lighting_ = false;
    bool effects_lit_ = false;  // lights_effects, as the frame started
    // scene_wide (render_config.h) for this frame, sampled at each frame start: the scene's target and pipelines.
    bool wide_scene_ = false;
    // Texture-pack settings last applied (render config and the mods' folders, polled at frame begin).
    TexturePackSettings texture_pack_settings_{};
    bool texture_pack_settings_applied_ = false;
    // The most a texture pack's replacements may hold on this device (0: no limit known): half the memory budget its back end
    // reports, taken at start and after a device change (cap_texture_packs). A texture_pack_budget_mb the player chose applies
    // below it; with none chosen, texture_pack_room_ is what they may hold.
    std::uint64_t texture_pack_cap_bytes_ = 0u;
    TexturePackRoom texture_pack_room_;
    std::uint64_t texture_pack_room_at_ = 0u;  // the game frame of its next look
    void cap_texture_packs();
    std::uint64_t texture_pack_mods_generation_ = ~0ull;
    // Dev Mode's textures reload (mod_plugins.h): the number last taken from texture_reload_asked, and the last served.
    std::uint64_t texture_reload_taken_ = 0u;
    std::uint64_t texture_reload_served_ = 0u;
    std::vector<std::filesystem::path> texture_pack_mod_folders_;
    std::vector<std::uint32_t> texture_pack_mod_categories_off_;
    std::uint64_t frame_index_ = 0;
    bool initialized_ = false;
    std::atomic<std::uint64_t> stat_pictures_made_{0};
    std::unique_ptr<galaxy::telemetry::Publisher> frame_telemetry_;  // --diagnostics telemetry
    std::atomic<std::uint64_t> stat_new_pictures_shown_{0};
    std::atomic<std::uint64_t> stat_presents_{0};
    std::atomic<std::uint64_t> stat_pictures_shown_again_{0};

};

}  // namespace galaxy::render
