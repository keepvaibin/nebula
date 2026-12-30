#pragma once
// What the render thread tells the host's frame pacing.
#include <array>
#include <atomic>
#include <cstdint>

namespace galaxy::render {

// When each game step's list was done on the render thread (I-013): its sequence started (in-between pictures on) or
// its picture walked and handed to the display (off), keyed by the step's moment on the step clock (set_step_moment).
// The host's frame phase reads a step's own work from it (native/host/host_main.cpp next_frame_start): the time from
// the step's moment to that entry, whatever the display shows meanwhile. The last real picture's time, which it read
// before, is the arrival delay or nothing when the real picture is shown steps later or never. The render thread
// writes, the game thread reads; each entry is checked again after it is read, so a read crossing a write sees none.
class StepWork {
public:
    static constexpr std::size_t kEntries = 8;

    // Render thread: the step whose moment is `step_qpc` was done at `done_qpc` (qpc_now() ticks).
    void record(std::int64_t step_qpc, std::int64_t done_qpc) noexcept {
        if (step_qpc <= 0) return;
        Entry& entry = entries_[next_++ % kEntries];
        entry.step.store(0, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        entry.done.store(done_qpc, std::memory_order_relaxed);
        entry.step.store(step_qpc, std::memory_order_release);
    }

    // Any thread: the ticks from the step's moment to when it was done, 0 when it is not done yet or not kept.
    [[nodiscard]] std::int64_t work(std::int64_t step_qpc) const noexcept {
        if (step_qpc <= 0) return 0;
        for (const Entry& entry : entries_) {
            if (entry.step.load(std::memory_order_acquire) != step_qpc) continue;
            const std::int64_t done = entry.done.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (entry.step.load(std::memory_order_relaxed) != step_qpc) return 0;
            return done > step_qpc ? done - step_qpc : 0;
        }
        return 0;
    }

private:
    struct Entry {
        std::atomic<std::int64_t> step{0};
        std::atomic<std::int64_t> done{0};
    };
    std::array<Entry, kEntries> entries_{};
    std::uint64_t next_ = 0;  // render thread only
};
inline StepWork g_step_work;
// The step clock's reading of it, once a step. A step is done when its present has returned, and with VSync that is after the
// refresh which takes the picture before: later than the next step's start where the steps start just before one. Asked for
// once, such a step's work was never known, and a frame phase whose first budget was too long stayed off the refreshes for
// good. So a step not done yet is asked for again at the next kLate - 1 steps.
class StepWorkReader {
public:
    static constexpr std::size_t kLate = 4u;
    // `step_qpc`: the newest step's moment to ask for. Returns the longest work of the steps newly known, 0 for none.
    [[nodiscard]] std::int64_t next(const StepWork& log, std::int64_t step_qpc) noexcept {
        waiting_[at_++ % kLate] = step_qpc;
        std::int64_t longest = 0;
        for (std::int64_t& step : waiting_) {
            const std::int64_t work = log.work(step);
            if (work == 0) continue;
            step = 0;
            longest = work > longest ? work : longest;
        }
        return longest;
    }

private:
    std::array<std::int64_t, kLate> waiting_{};
    std::size_t at_ = 0u;
};
// The game's steps are locked to the refreshes of a display with a fixed one and their work fits (host_main.cpp, each step): the step
// clock holds each frame's start, so no vendor's low latency sleeps beside it (galaxy/math/latency_policy.h latency_sleeps), and a
// picture left waiting in the display's queue would stay there for good (render_queue.h LockedBacklog).
inline std::atomic<bool> g_step_paced{false};
// Its steps are still on their way to their place before a refresh (FramePhase::slewing).
inline std::atomic<bool> g_step_slewing{false};
// In-between pictures on (RenderCore, per list): the game's step keeps exactly 60 (galaxy/step_lock.h).
inline std::atomic<bool> g_in_between_on{false};
// A closed wipe covers the screen (the game's NEBULA_CONTEXT_SCREEN_COVERED, each step): 1 covered, 0 in play, -1 not
// told (a test, a game that never tells). The display lead steps down only while covered or not told: in play a step
// down moves every picture's moment at once, where the eye follows motion (brief AD).
inline std::atomic<int> g_screen_covered{-1};
// The game's scene controller loads a scene (the game's NEBULA_CONTEXT_SCENE_LOADING, each step): 1 from the old scene's
// end to the new one's start, the boot's title to galaxy load among them (no wipe covers it), 0 while a scene plays, -1
// not told.
inline std::atomic<int> g_scene_loading{-1};
// G10.13: a load's end is not yet shown: 1 from a step of a scene load (g_scene_loading) until the second picture of a
// 3-D scene after it has been presented (RenderCore note_load_end_shown), or 2 s of steps after it (the host's frame wait,
// should no such picture come). A load ends with no wipe closed and the scene controller in play: neither flag above
// says it, though the screen still holds the load's picture until the new scene's first frame is drawn.
inline std::atomic<int> g_load_end_pending{0};
// The step clock drops a lateness of more than a step instead of running the steps back to back (FrameDue::
// catch_up_limit): a closed wipe covers the screen, a scene loads, or a load's end is not yet shown. Set by the host's
// frame wait each step, read by the display clocks (platform/sdl, platform/apple display_clock).
inline std::atomic<bool> g_step_clock_held{false};
// The game has shown its first 3-D scene (the host's svc_submit_frame). Until then the start prepares pipelines and reads
// files: its late pictures say nothing of the display or of the work in play.
inline std::atomic<bool> g_start_over{false};
// The display lead's and the presentation times' depth's moment to move (brief AD: only where no motion is on screen to
// follow): 1 while a closed wipe covers the screen or a scene loads, 0 in play, -1 neither told (a test, a game that never
// tells). The `[display-lead]` line carries it (covered=0/1).
[[nodiscard]] inline int lead_covered() noexcept {
    const int covered = g_screen_covered.load(std::memory_order_relaxed);
    const int loading = g_scene_loading.load(std::memory_order_relaxed);
    if (covered == 1 || loading == 1) return 1;
    return covered < 0 && loading < 0 ? -1 : 0;
}
// The latest refresh-rate change (the Choreographer's callback, platform/sdl/display_clock.cpp) or stage load (the game's
// stage name changed, native/host/host_main.cpp svc_game_stage), in qpc_now() ticks; 0 none. The depth leaves the late
// pictures of the 2 s after it out of its rule (PresentDepth::quiet): a mode change and a stage load do not deepen it.
inline std::atomic<std::int64_t> g_pacing_quiet_qpc{0};
// The display varies its refresh with the presents (render/variable_refresh.h: the system's answer, else the presents'
// proof): any frame rate shows evenly, and the game's step is never locked to the display (galaxy/step_lock.h).
inline std::atomic<bool> g_variable_refresh{false};
// The display mode's own rate as the renderer last read it (RefreshAnswer::update), hertz; 0 not known. With the timed
// vblanks through display_rate (render/display_rate.h) it is the display's rate.
inline std::atomic<double> g_display_mode_hz{0.0};
// What the display is, as far as it is known (a RefreshKind: the system's answer, else the presents' proof; 0 not known):
// the first start's even frame rate reads it (render_config.h even_first_frame_rate).
inline std::atomic<std::uint8_t> g_refresh_kind{0};
// The slowest rate of the display's own, at its resolution, that shows a whole number of refreshes a game step (0: it has
// none, or the system does not say), and whether the game asks for it: where 60 is seen to be uneven (first_start.h
// EvenRate). Android's activity says the first and reads the second (GameActivity.applyDisplayRate).
inline std::atomic<float> g_even_refresh_hz{0.0f};
inline std::atomic<bool> g_even_refresh_asked{false};
// Android's game mode (GameManager.getGameMode: 0 unsupported, 1 standard, 2 performance, 3 battery, 4 custom; -1 not
// known or not Android), from the activity at start and on each change (G10.9); the picture arbiter maps it to a ceiling.
inline std::atomic<int> g_game_mode{-1};
// The largest share of the render size dynamic resolution may draw at, in sixteenths (16: the whole), the picture
// arbiter's (FrameSchedule::resolution_ceiling); under 16 the share is held there even with dynamic resolution off.
inline std::atomic<unsigned> g_resolution_ceiling{16u};
// The picture interval (qpc ticks): FrameSchedule::slot_period() as the display model leaves it, written by the render
// thread's schedule each time it sets it: the vblank grid's slot length (every n-th vblank), or one over the pacer's
// rate where its own clock runs (a swap chain that tears, a variable refresh at the cap); 0 with no slot clock (no
// in-between pictures, an unlimited rate). Any thread reads it (G8.2, through one host call).
inline std::atomic<std::int64_t> g_slot_period_qpc{0};
// Dynamic resolution's budget for a picture's GPU time (ms), the picture arbiter's (FrameSchedule, G2.5): the slot in
// use times its pressure; 0 where it gives none (in-between pictures off, the old path), and the present rate's period
// is the budget (dynamic_resolution.h). Written by the render thread's schedule, read by the renderer's scene.
inline std::atomic<double> g_resolution_budget_ms{0.0};
// Dynamic resolution as the renderer last drew, for the arbiter: the scene's share and its floor in sixteenths of a
// side (both 16 while it is off).
inline std::atomic<unsigned> g_resolution_sixteenths{16u};
inline std::atomic<unsigned> g_resolution_floor{16u};
// The size the renderer's scene targets are made at, before dynamic resolution's share of it: width in the high half,
// height in the low; 0 before the first scene. Written as each scene picture's share is chosen, read by the benchmark.
inline std::atomic<std::uint64_t> g_scene_extent{0u};
// The detail level the renderer last chose, eased between levels (detail_governor.h, G10.15: 0 draws Nebula's far
// scenery and refined surfaces whole), read where the scene's items are walked.
inline std::atomic<float> g_detail_eased{0.0f};
// The pictures missed their slots for a sustained time with the resolution at its floor (FrameSchedule::target_missed):
// the settings' TARGET FRAME RATE row says what to change.
inline std::atomic<bool> g_target_missed{false};
// A picture's GPU time (ms) as the renderer estimates a generated one, for the performance hint's report (perf_hint.cpp,
// Android's newest call takes the GPU time beside the CPU's); 0 not known.
inline std::atomic<double> g_picture_gpu_ms{0.0};
// The window's way to the display changed (full screen entered or left, focus lost or gained, another display, the
// display's mode): the renderer asks again whether the display is variable (I-007, point 5). Set by the hosts.
inline std::atomic<bool> g_display_recheck{false};
// The presents' proof holds presents at this rate (hertz; 0: no proof running, render/variable_refresh.h RefreshQuestion):
// the slots follow the pacer's clock at it, as under variable refresh at the cap.
inline std::atomic<double> g_refresh_probe_hz{0.0};
}
