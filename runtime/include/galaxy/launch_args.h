// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// What the command line names (docs/using-nebula/command-line-arguments.md), in every build. The host's main fills it once, before any other
// thread starts; everything after reads it.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy {

// --diagnostics <what>[,<what>] (docs/using-nebula/diagnostics.md): what a run records, into the log and the diagnostics folder
// (platform_paths.h). Nothing is recorded without it. Sixty-four bits: the pacing variants of G10.6 to G10.9 passed 32.
enum Diagnostic : std::uint64_t {
    kDiagnoseTimeline = 1u << 0u,        // timeline: the frame pipeline's events, written at exit (frame_timeline.h)
    kDiagnoseFrameTails = 1u << 1u,      // frame-tails: the frame intervals' histogram every 2 s
    kDiagnosePointerLatency = 1u << 2u,  // pointer-latency: the pointer's selection to the picture showing it
    kDiagnosePresentStats = 1u << 3u,    // present-stats: presented and new frames, GPU and CPU times, each second
    kDiagnoseFrameTimes = 1u << 4u,      // frame-times: each frame's time and where a scripted press begins
    kDiagnoseGpuPasses = 1u << 5u,       // gpu-passes: GPU time by pass and the shader invocation counts
    kDiagnoseMemory = 1u << 6u,          // memory: what the renderer holds, every 600 frames
    kDiagnoseHeaps = 1u << 7u,           // heaps: memory's lines and the process's heaps by block size
    kDiagnoseThreadCpu = 1u << 8u,       // thread-cpu: each thread's CPU time each second
    kDiagnoseProfile = 1u << 9u,         // profile: the game and render threads sampled each millisecond (<thread>-profile-<process>.txt)
    kDiagnoseSceneLoads = 1u << 10u,     // scene-loads: each scene change's phases and placed objects
    kDiagnoseFileReads = 1u << 11u,      // file-reads: each read and map of the game's files, with its frame
    kDiagnosePipelines = 1u << 12u,      // pipelines: the pipelines the run created (pipelines-<process>.txt)
    kDiagnoseDeviceFaults = 1u << 13u,   // device-faults: a lost device's breadcrumbs and the driver's fault data
    kDiagnoseTelemetry = 1u << 14u,      // telemetry: frame counts in shared memory each second (tools/telemetry)
    kDiagnoseProgramsDrawn = 1u << 15u,  // programs-drawn: each program pair a draw asks for, once (a stage compiles only those)
    kDiagnoseRingStress = 1u << 16u,     // ring-stress: the upload rings made again every kRingStressFrames frames (a test
                                         // of their retirement: the old rings must outlive every frame that reads them)
    kDiagnoseResolutionSteps = 1u << 17u,  // resolution-steps: dynamic resolution on, walking every step its floor allows,
                                           // each held kResolutionStepsPictures scene pictures (a test of every pass at
                                           // every step, on a GPU that never needs one)
    kDiagnoseHdrHighlights = 1u << 18u,  // hdr-highlights: with HDR output, captures show the light past the paper white
                                         // (HdrPattern::Highlights) in place of the SDR picture
    kDiagnoseFramePlans = 1u << 19u,     // frame-plans: every 60th frame list's shape and the walk's plans of it
                                         // (frame-plans-<pid>.txt; walk_plan_tests' fixtures, ledger P-044)
    kDiagnoseConstantsWatch = 1u << 20u,  // constants-watch: Direct3D 11 checks a compute read of its constant ring once
                                          // a frame and prints "[constants] watch" on a wrong read (ledger P-332)
    kDiagnoseSlotSpin = 1u << 21u,  // slot-spin: the render thread's wait to a picture's slot spins its last margin
                                    // also where the display holds the picture to the time its present asks (the old
                                    // path beside FRAME-MODEL 2.16 landing 4, for its before measure; render_core.cpp)
    kDiagnoseOldGovernors = 1u << 22u,  // old-governors: the GPU governor picks the in-between pictures and dynamic
                                        // resolution budgets the present rate, as before the picture arbiter (the old
                                        // path beside FRAME-MODEL 2.16 landing 5, for its before measure)
    kDiagnosePaceFault = 1u << 23u,  // pace-fault: the render thread sleeps four refreshes once every 2 s (a planted
                                     // stutter, render/pace_fault.h: the pace checks' own proof that they refuse it,
                                     // tools/gate/pace.py; not a setting)
    kDiagnosePaceDepth = 1u << 24u,  // pace-depth: every picture asks to be shown one refresh later than the depth gives (a
                                     // planted deeper queue: the frame timeline's refreshes row must show it,
                                     // tools/gate/frametimeline.py; not a setting)
    kDiagnoseMaterialRows = 1u << 25u,  // material-rows: each model's cooked constant rows (CBLK, CROW) checked at load
                                        // against the game's own fill (ModelData.cpp; R3.1's proof; not a setting)
    kDiagnoseArbiterLate = 1u << 26u,  // arbiter-late: the picture arbiter acts on late pictures and a headroom of 0.9
                                       // alone, as G2.5 wrote it (the fall-back beside G10.6's inputs before a miss)
    // G10.7's variants of the swap chain's queue on Android (VK_GOOGLE_display_timing; G10.5m's A/B; not settings):
    kDiagnoseImagesMin = std::uint64_t{1} << 27u,  // images-min: a FIFO swap chain asks the surface's minimum of images,
                                                   // not the minimum and one
    kDiagnoseQueueTwo = std::uint64_t{1} << 28u,   // queue-two: a present waits while two presents before it are still
                                                   // waiting for the display, by their asked slots against Choreographer's
                                                   // grid (PresentSlots::queued)
    kDiagnoseQueuePast = std::uint64_t{1} << 29u,  // queue-past: the same bound by the platform's past timings, which come 5
                                                   // or more pictures late (a planted fault the rows must refuse)
    // G10.8's variants of the frame-rate vote for the game's own frames on Android (G10.5m's A/B; not settings):
    kDiagnoseVoteDefault = std::uint64_t{1} << 30u,  // vote-default: the vote's compatibility is DEFAULT, not FIXED_SOURCE
    kDiagnoseVoteAlways = std::uint64_t{1} << 31u,   // vote-always: the vote switches ALWAYS, not ONLY_IF_SEAMLESS
    kDiagnoseVoteLate = std::uint64_t{1} << 32u,     // vote-late: the vote waits 3 s, past the first windows (the old
                                                     // time: a planted fault the first-window rows must refuse)
    // G10.9 on Android (not a setting; its sustained-performance switch is deleted, G10.5m: the tablet does not support
    // it, and the ADPF thermal headroom the arbiter reads does that job on Android 12 and later):
    kDiagnoseBatteryIgnored = std::uint64_t{1} << 33u,  // battery-ignored: the game mode is read but battery's ceiling is
                                                        // not taken (a planted fault the ceiling test and the run refuse)
    // G10.5m's trace on Vulkan with display timing (Android): each timed present (its id, asked time, call time) and each
    // past timing read back, one line each, to present-records-<pid>.txt (renderer_vk.cpp present_records); G10.11 adds each
    // frame's GPU start, wait for the acquired image and end, and its waits on acquire and on the frame slot
    kDiagnosePresentRecords = std::uint64_t{1} << 34u,
    // G10.5m's A/B of the past timings' read (not a setting): read after every present, not every 4th (Android's loader
    // keeps 10 records and loses some unread; renderer_vk.cpp present)
    kDiagnoseTimingEvery = std::uint64_t{1} << 35u,
    kDiagnoseGpuRamp = std::uint64_t{1} << 36u,  // gpu-ramp: each picture costs the render thread more, from nothing to
                                                  // kGpuRampMostMs over kGpuRampSeconds and again, at the resolution's area
                                                  // (a planted rising draw cost that dynamic resolution answers: G10.6's
                                                  // proofs; not a setting)
    // G10.11's split of the scene's GPU time (not a setting): the game's draws in a perspective view are scissored to one
    // pixel, so what is left of the scene pass is their vertex, binning and draw work (draw_walker.cpp walk_view)
    kDiagnoseScenePixelsOff = std::uint64_t{1} << 37u,
    // G10.14's bits are 38 to 40; G10.12's switches take 42 to 45 (they land in one batch), and 41 is free.
    // G10.14 (not a setting): a test's run takes the first start's probe and settings although its settings file is there
    // (render_core.cpp; the tablet's proofs at the first start's settings)
    kDiagnoseFirstStart = std::uint64_t{1} << 38u,
    // G10.14 (not a setting): the ready times' tight figure against the whole depth, as G10.6 wrote it, not the
    // GPU's time against the room the depth leaves it (present_slots.cpp), for its A/B
    kDiagnoseTightWhole = std::uint64_t{1} << 39u,
    // G10.14's lever d (not a setting): the frame pass ends after the frame is drawn back into the scene's new image and
    // opens again loading it, so gpu-passes times the draw-back apart from the composite, effects and 2D layer (one
    // store and one load more than a frame without it)
    kDiagnoseFramePassSplit = std::uint64_t{1} << 40u,
    // G10.12's A/B of what the game asks of SurfaceFlinger at 120 Hz (Android; not settings; 38-41 are G10.14's):
    kDiagnoseWindowAbove = std::uint64_t{1} << 42u,  // sf-window-above: the old two layers, SDL's SurfaceView under the
                                                     // activity's window and the touch controls drawn by the window (the
                                                     // A/B's before; the game draws into the window's own surface otherwise)
    kDiagnosePresentPlain = std::uint64_t{1} << 43u,  // present-plain: each present asks no time (desiredPresentTime 0), plain
                                                      // FIFO: the display shows it at the first refresh after it is ready
    kDiagnoseVoteFixed = std::uint64_t{1} << 44u,    // vote-fixed: an interpolated rate's vote is FIXED_SOURCE (with the
                                                     // activity's preferredDisplayModeId), not DEFAULT
    // overlay-probe: the touch controls' test (G10.12, Android test builds: the test driver's OverlayProbe): the present
    // pass shows one flat colour where the picture goes, so a screen capture shows the controls over the same pixels in
    // either design, while the probe sizes the window and touches every control
    kDiagnoseOverlayProbe = std::uint64_t{1} << 45u,
    kDiagnoseKeptSteps = std::uint64_t{1} << 46u,  // kept-steps: the game makes again each answer it keeps from the step
                                                   // before (light areas, P-152; shadow drops, P-140) and logs where they
                                                   // differ (R6.5's proof; not a setting)
    // store-check (Vulkan; R7.3's proof, not a setting): the depth and stencil a scene pass leaves unstored are cleared to
    // values no frame has as it ends, so a later pass that read them would draw wrong
    kDiagnoseStoreCheck = std::uint64_t{1} << 47u,
    // record-all (R7.5's proof, not a setting): every draw pass of 96 items or more is recorded in parallel, not only
    // those of 1500 or more, so a short run takes the recorded path
    kDiagnoseRecordAll = std::uint64_t{1} << 48u,
    // P-367's proof (Direct3D 11; planted failures, not settings): no-dxgi14 takes the system for one without
    // IDXGIFactory4 (the swap chain is a bit-block-transfer one, as on Windows 7 and 8); fail-swap-create and
    // fail-swap-query fail the swap chain's making and its IDXGISwapChain3 query with the HRESULTs a driver gives
    kDiagnoseNoDxgi14 = std::uint64_t{1} << 49u,
    kDiagnoseFailSwapCreate = std::uint64_t{1} << 50u,
    kDiagnoseFailSwapQuery = std::uint64_t{1} << 51u,
    // walk-every-picture (G2.8's before measure, not a setting): every picture walks its list's items again, as before the
    // recorded passes (core/pass_replay.h)
    kDiagnoseWalkEveryPicture = std::uint64_t{1} << 52u,
    // replay-check (G2.8's proof, not a setting): each replayed pass is walked again at its picture and its ops compared with
    // the replay's, word for word; each pass that differs is logged ([replay-check])
    kDiagnoseReplayCheck = std::uint64_t{1} << 53u,
    // G10.15's test of the detail levels (not a setting): the level walks from all of Nebula's added detail to
    // the last level and back, kResolutionStepsPictures scene pictures each, whatever the GPU's time
    // (dynamic_resolution.h); in a run of fixed steps it replaces the held level 0
    kDiagnoseDetailSteps = std::uint64_t{1} << 54u,
    // cold-store (not a setting; N-1083's measure): the store's pages are dropped from the system's file cache as it
    // opens (posix_fadvise DONTNEED; Linux and Android), so the run loads as after a restart of the device: a page
    // nothing has read ahead is a drive read where it is first touched. Windows keeps its cache.
    kDiagnoseColdStore = std::uint64_t{1} << 55u,
    // d3d11-0 (Direct3D 11; Windows 7's path on a newer system, not a setting): the device is taken as a Direct3D 11.0
    // one, without ID3D11Device1, constant buffer offsets or ID3D11Fence, and the factory without IDXGIFactory4 (the
    // plain path, d3d11/d3d11_context.h)
    kDiagnoseD3D11Level0 = std::uint64_t{1} << 56u,
    // vk10-min (Vulkan; an Android 8 phone's driver on a newer one, not a setting): a Vulkan 1.0 instance, and of the
    // extensions only those the 1.0 path needs (swapchains, maintenance1, the physical-device queries): every optional
    // feature takes its fallback (vk/vk_context.cpp)
    kDiagnoseVulkan10Min = std::uint64_t{1} << 57u,
    // texture-refuse (not a setting; the out-of-memory degrade's proof, TextureStore::make_own): every whole texture of
    // 128x128 texels or more that can leave a level out is refused as the device refuses one for want of video memory, so
    // the store makes it smaller and the run goes on with no texture blank
    kDiagnoseTextureRefuse = std::uint64_t{1} << 58u,
    // distance-models (not a setting; the proof of a model's levels, mod tests 3213 and 3214): an actor's distance model
    // stands in where its view group says far, as on the console, whatever the far scenery governor allows
    // (NEBULA_OPTION_DISTANCE_MODELS, nebula_view_policy.h)
    kDiagnoseDistanceModels = std::uint64_t{1} << 59u,
};
// The ray tracer's developer runs (none a setting), --diagnostics names like the others but in their own word
// (LaunchArgs::rt_diagnostics): the Diagnostic word has no eight bits left for them.
enum RtDiagnostic : std::uint32_t {
    // rt-reference (the ray tracer's proof, tools/rt_verify): with ray tracing on, every frame's traced light is the
    // reference's, the sun pass at 1024 samples a pixel and no filter (core/rt_walk.h), not the real-time filter's
    kRtDiagnoseReference = 1u << 0u,
    // rt-no-history (the cut gate's proof, tools/rt_verify): with ray tracing on, every frame is traced with no history,
    // as the first frame after a camera cut must be; a separate input to the walk from its cut, so a walk that keeps its
    // history across a cut still differs from this run
    kRtDiagnoseNoHistory = 1u << 1u,
    // rt-paths (the ray tracer's ground truth): with ray tracing on, every frame's sun, lamps, sky and bounce light and
    // reflections are the path tracer's (rt_reference.hlsl, kRtPathsEach paths a pixel a frame kept over the frames while
    // the view and the world hold, every bounce traced, no cache, no filter), composed by the real-time composite (core/rt_walk.h)
    kRtDiagnosePaths = 1u << 2u,
    // rt-view-* (a developer's view of the traced composite): three bits, the view's number (core::RtFrameInput::view,
    // rt_apply.hlsl): source 1 what each pixel is shaded from, colour 2, light 3, sun 4, specular 5 the specular
    // picture, bounce 6 I as traced, bounce-own 7 I with no neighbour's reservoir
    kRtDiagnoseView = 7u << 3u,
    // rt-toggle (the tracer's start and stop under the validation layers): with ray tracing on, the tracer is stopped
    // and started again every kRtToggleFrames rendered frames (RenderCore::rt_follow_setting), as a player turning the
    // setting off and on
    kRtDiagnoseToggle = 1u << 6u,
    // rt-items (a developer's census): each traced item's pixels on screen, the middle of them and its material,
    // written with the tracer's summary (rt_glue.cpp rt_print_items): which draw a picture's pixel is
    kRtDiagnoseItems = 1u << 7u,
    // rt-pass-times (the tracer's GPU time by pass): with ray tracing on, each real-time pass of the frame graph and the
    // walk's whole stretch timed on the GPU, their means logged every core::kRtPassTimesFrames frames ("[rt] pass times",
    // tools/rt_pass_times.py makes the table)
    kRtDiagnosePassTimes = 1u << 8u,
    // rt-cold-pipelines (the cold start's measure; not a setting): the tracer's pipelines are compiled as on a machine that
    // never ran them, with no cache of the driver's emptied or written over: Direct3D 12 compiles against a root signature
    // no run had before (an unused static sampler in a space of the run's own), Vulkan without the renderer's pipeline
    // cache and, on NVIDIA and Mesa, with the driver's disk cache off for this process. The benchmark's result holds the
    // times (benchmark.h cold_compile)
    kRtDiagnoseColdPipelines = 1u << 9u,
    // rt-from-zero (a test's capture; not a setting): with ray tracing on, the tracer starts at the test's frame 0, not
    // while the harness brings the stage in (extensions::holds_menus): no picture is taken of those frames
    kRtDiagnoseFromZero = 1u << 10u,
    // rt-paths-held (with rt-paths): a frame in which the world moved traces one path a pixel, and the means start at the
    // first frame it is held, at rt-paths' own count. The held means are rt-paths' own (the same seeds, the same paths)
    kRtDiagnosePathsHeld = 1u << 11u,
    // rt-no-glow (the owner's matched captures, 12-17): no glowing part is made a lamp or an area light, and hot bodies show
    // at their art; the exposure stays the stage's, which glow never moves (rt_glue.cpp)
    kRtDiagnoseNoGlow = 1u << 12u,
    // rt-signals (the filters' measure): each of the tracer's signals measured every frame (rt_signals.hlsl: its light as
    // traced, over time and after its last filter, its history's age and why a pixel has none, its specks), told every 32
    // frames ("[rt] signal", rt_glue.cpp rt_print_signals). No pass of it runs without
    kRtDiagnoseSignals = 1u << 13u,
    // rt-signal-* (one signal shown alone): four bits, the signal's number (rt_signals.hlsl kSignal*), and three, the stage
    // it is shown at: its result, or with rt-signal-raw as traced, -time over time, -age its history's age, -lost why a
    // pixel has no history
    kRtDiagnoseSignal = 15u << 14u,
    kRtDiagnoseSignalStage = 7u << 18u,
    // rt-frame-counts (the water's proof, 12-20): every frame, the clear layer's pixels the GPU counted and this frame's
    // water rings placed and draws hidden ("[rt] frame N: counts", rt_glue.cpp), so a frame that loses its sea shows in a line
    kRtDiagnoseFrameCounts = 1u << 21u,
    // rt-lamps (the lamps' proof, gold6 playtest): each tracer frame whose game lamps differ from the frame before by their
    // ids, whose read of the game's record failed, or that follows a gap past kRtIntervalLongest, one line ("[rt] lamps",
    // rt_glue.cpp rt_takes_lamps), and every 300 frames how the record kept up with the frame lists. Nothing per frame else
    kRtDiagnoseLamps = 1u << 22u,
    // rt-dropped-pictures (the histories' proof, gold7; not a setting): the renderer leaves lists undrawn as a machine short
    // of time does (RenderCore::planted_drop): of every kRtDropEvery lists one, and half of that later three in a row
    kRtDiagnoseDroppedPictures = 1u << 23u,
};
inline constexpr unsigned kRtDiagnoseSignalShift = 14u, kRtDiagnoseSignalStageShift = 18u;
inline constexpr std::uint64_t kRtToggleFrames = 90u;
inline constexpr std::uint64_t kRtDropEvery = 120u;
inline constexpr unsigned kRtDiagnoseViewShift = 3u;  // kRtDiagnoseView's lowest bit

struct RtDiagnosticName {
    std::string_view name;
    std::uint32_t what;
};
inline constexpr RtDiagnosticName kRtDiagnosticNames[] = {
    {"rt-reference", kRtDiagnoseReference},
    {"rt-no-history", kRtDiagnoseNoHistory},
    {"rt-paths", kRtDiagnosePaths},
    {"rt-toggle", kRtDiagnoseToggle},
    {"rt-items", kRtDiagnoseItems},
    {"rt-pass-times", kRtDiagnosePassTimes},
    {"rt-cold-pipelines", kRtDiagnoseColdPipelines},
    {"rt-from-zero", kRtDiagnoseFromZero},
    {"rt-paths-held", kRtDiagnosePathsHeld},
    {"rt-no-glow", kRtDiagnoseNoGlow},
    {"rt-signals", kRtDiagnoseSignals},
    {"rt-signal-sun", 1u << kRtDiagnoseSignalShift},
    {"rt-signal-lamps", 2u << kRtDiagnoseSignalShift},
    {"rt-signal-highlights", 3u << kRtDiagnoseSignalShift},
    {"rt-signal-reflections", 4u << kRtDiagnoseSignalShift},
    {"rt-signal-bounce", 5u << kRtDiagnoseSignalShift},
    {"rt-signal-near", 6u << kRtDiagnoseSignalShift},
    {"rt-signal-clear", 7u << kRtDiagnoseSignalShift},
    {"rt-signal-air", 8u << kRtDiagnoseSignalShift},
    {"rt-signal-raw", 1u << kRtDiagnoseSignalStageShift},
    {"rt-signal-time", 2u << kRtDiagnoseSignalStageShift},
    {"rt-signal-age", 3u << kRtDiagnoseSignalStageShift},
    {"rt-signal-lost", 4u << kRtDiagnoseSignalStageShift},
    {"rt-frame-counts", kRtDiagnoseFrameCounts},
    {"rt-lamps", kRtDiagnoseLamps},
    {"rt-dropped-pictures", kRtDiagnoseDroppedPictures},
    {"rt-view-source", 1u << kRtDiagnoseViewShift},
    {"rt-view-colour", 2u << kRtDiagnoseViewShift},
    {"rt-view-light", 3u << kRtDiagnoseViewShift},
    {"rt-view-sun", 4u << kRtDiagnoseViewShift},
    {"rt-view-specular", 5u << kRtDiagnoseViewShift},
    {"rt-view-bounce", 6u << kRtDiagnoseViewShift},
    {"rt-view-bounce-own", 7u << kRtDiagnoseViewShift},
};

// gpu-ramp's shape (render_core.cpp): the extra cost of a picture at the whole render size rises linearly to the most in
// the seconds given, then starts again from nothing.
inline constexpr double kGpuRampMostMs = 24.0;
inline constexpr double kGpuRampSeconds = 40.0;

// The names --diagnostics takes, each one item or a set. "1" is the launcher's recording.
struct DiagnosticName {
    std::string_view name;
    std::uint64_t what;
};
inline constexpr std::uint64_t kDiagnoseFrames =
    kDiagnoseTimeline | kDiagnoseFrameTails | kDiagnosePointerLatency | kDiagnosePresentStats | kDiagnoseFrameTimes;
inline constexpr DiagnosticName kDiagnosticNames[] = {
    {"timeline", kDiagnoseTimeline},
    {"frame-tails", kDiagnoseFrameTails},
    {"pointer-latency", kDiagnosePointerLatency},
    {"present-stats", kDiagnosePresentStats},
    {"frame-times", kDiagnoseFrameTimes},
    {"gpu-passes", kDiagnoseGpuPasses},
    {"memory", kDiagnoseMemory},
    {"heaps", kDiagnoseMemory | kDiagnoseHeaps},
    {"thread-cpu", kDiagnoseThreadCpu},
    {"profile", kDiagnoseProfile},
    {"scene-loads", kDiagnoseSceneLoads},
    {"file-reads", kDiagnoseFileReads},
    {"pipelines", kDiagnosePipelines},
    {"device-faults", kDiagnoseDeviceFaults},
    {"telemetry", kDiagnoseTelemetry},
    {"programs-drawn", kDiagnoseProgramsDrawn},
    {"ring-stress", kDiagnoseRingStress},
    {"resolution-steps", kDiagnoseResolutionSteps},
    {"hdr-highlights", kDiagnoseHdrHighlights},
    {"frame-plans", kDiagnoseFramePlans},
    {"constants-watch", kDiagnoseConstantsWatch},
    {"slot-spin", kDiagnoseSlotSpin},
    {"old-governors", kDiagnoseOldGovernors},
    {"pace-fault", kDiagnosePaceFault},
    {"pace-depth", kDiagnosePaceDepth},
    {"material-rows", kDiagnoseMaterialRows},
    {"gpu-ramp", kDiagnoseGpuRamp},
    {"arbiter-late", kDiagnoseArbiterLate},
    {"images-min", kDiagnoseImagesMin},
    {"queue-two", kDiagnoseQueueTwo},
    {"queue-past", kDiagnoseQueuePast},
    {"vote-default", kDiagnoseVoteDefault},
    {"vote-always", kDiagnoseVoteAlways},
    {"vote-late", kDiagnoseVoteLate},
    {"battery-ignored", kDiagnoseBatteryIgnored},
    {"present-records", kDiagnosePresentRecords},
    {"timing-every", kDiagnoseTimingEvery},
    {"scene-pixels-off", kDiagnoseScenePixelsOff},
    {"first-start", kDiagnoseFirstStart},
    {"tight-whole", kDiagnoseTightWhole},
    {"frame-pass-split", kDiagnoseFramePassSplit},
    {"sf-window-above", kDiagnoseWindowAbove},
    {"present-plain", kDiagnosePresentPlain},
    {"vote-fixed", kDiagnoseVoteFixed},
    {"overlay-probe", kDiagnoseOverlayProbe},
    {"kept-steps", kDiagnoseKeptSteps},
    {"store-check", kDiagnoseStoreCheck},
    {"record-all", kDiagnoseRecordAll},
    {"cold-store", kDiagnoseColdStore},
    {"texture-refuse", kDiagnoseTextureRefuse},
    {"distance-models", kDiagnoseDistanceModels},
    {"walk-every-picture", kDiagnoseWalkEveryPicture},
    {"replay-check", kDiagnoseReplayCheck},
    {"detail-steps", kDiagnoseDetailSteps},
    {"no-dxgi14", kDiagnoseNoDxgi14},
    {"d3d11-0", kDiagnoseD3D11Level0},
    {"vk10-min", kDiagnoseVulkan10Min},
    {"fail-swap-create", kDiagnoseFailSwapCreate},
    {"fail-swap-query", kDiagnoseFailSwapQuery},
    {"frames", kDiagnoseFrames},
    {"gpu", kDiagnoseGpuPasses},
    {"threads", kDiagnoseThreadCpu | kDiagnoseProfile},
    {"loads", kDiagnoseSceneLoads | kDiagnoseFileReads},
    {"1", kDiagnoseTimeline | kDiagnoseFrameTails | kDiagnosePointerLatency | kDiagnosePresentStats | kDiagnoseGpuPasses},
    {"0", 0u},
};

// hint-share-N: Android's hint session's target as N per cent of its cycle (perf_hint.h hint_target_ns), a whole number
// from 10 to 100 written without a leading zero; 100, the whole cycle, when it is not given (G10.4m's A/B of 100, 90, 80 and 67
// kept 100).
inline constexpr std::string_view kHintShareName = "hint-share-";
inline constexpr unsigned kHintShareDefault = 100u;
inline constexpr unsigned kHintShareLeast = 10u;

// The share a `hint-share-` item gives (after the name); false when it is not a whole per cent from 10 to 100.
[[nodiscard]] constexpr bool hint_share_from_text(std::string_view text, unsigned& share) noexcept {
    if (text.empty() || text.size() > 3u || text.front() == '0') {
        return false;
    }
    unsigned value = 0u;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return false;
        }
        value = value * 10u + static_cast<unsigned>(c - '0');
    }
    if (value < kHintShareLeast || value > kHintShareDefault) {
        return false;
    }
    share = value;
    return true;
}

// The items a comma-separated list names (`what`, and the ray tracer's in `rt_what`), and the hint's share where an
// item gives it (`hint_share` is left as it is otherwise); false (and `unknown` the first item it does not take) when
// one is not a name or a share it takes.
[[nodiscard]] inline bool diagnostics_from_text(std::string_view list, std::uint64_t& what, std::uint32_t& rt_what,
                                                unsigned& hint_share, std::string_view& unknown) noexcept {
    what = 0u;
    rt_what = 0u;
    if (list.empty()) {
        return true;
    }
    for (;;) {
        const std::size_t comma = list.find(',');
        const std::string_view name = list.substr(0u, comma);
        bool known = false;
        if (name.substr(0u, kHintShareName.size()) == kHintShareName) {
            known = hint_share_from_text(name.substr(kHintShareName.size()), hint_share);
        } else {
            for (const DiagnosticName& entry : kDiagnosticNames) {
                if (entry.name == name) {
                    what |= entry.what;
                    known = true;
                    break;
                }
            }
            for (const RtDiagnosticName& entry : kRtDiagnosticNames) {
                if (!known && entry.name == name) {
                    rt_what |= entry.what;
                    known = true;
                    break;
                }
            }
        }
        if (!known) {
            unknown = name;
            return false;
        }
        if (comma == std::string_view::npos) {
            return true;
        }
        list = list.substr(comma + 1u);
    }
}

// The index of the value given to `key` wherever the option stands in the command line (-1: not given). A start's
// options are read in pairs, so after an option the game does not know (or one with no value) the pairs no longer line
// up and the folders named after it were missed: the start ended on its arguments, and its report and last_error.txt
// went to the player's own data folder in place of the --data folder given (seen on Linux, Track B). The host reads
// the folders so.
[[nodiscard]] inline int option_value_at(int argc, const char* const* argv, std::string_view key) noexcept {
    for (int i = 1; i + 1 < argc; ++i) {
        if (argv[i] != nullptr && key == argv[i]) {
            return i + 1;
        }
    }
    return -1;
}

struct LaunchArgs {
    std::filesystem::path data;         // --data: Nebula's data folder; empty: the platform's (platform_paths.h)
    std::filesystem::path settings;     // --settings: the folder of config.ini and runtime_settings.ini; empty: the data folder
    std::filesystem::path crash_dumps;  // --crash-dumps: crash dumps and reports; empty: <data>/crashes
    std::filesystem::path timeline;     // --timeline: the recorded timeline's file; empty: the diagnostics folder's
    std::uint64_t diagnostics = 0u;     // --diagnostics: Diagnostic bits
    std::uint32_t rt_diagnostics = 0u;  // --diagnostics: the ray tracer's RtDiagnostic bits
    unsigned hint_share = kHintShareDefault;  // --diagnostics hint-share-N: the hint target's share of its cycle, per cent
    unsigned gpu_validation = 0u;       // --gpu-validation: 1 the graphics API's validation layer, 2 also Direct3D 12's GPU-based
    bool console_log = false;           // --console-log 1: the log stays on the console, not logs/latest.log
    // Started with its window hidden (Windows: STARTUPINFO's SW_HIDE, as a test starts it; elsewhere --hidden 1): no
    // window, dialog or Discord status, and no keyboard, mouse, controller motor or Wii Remote of the player's.
    bool started_hidden = false;
    // --no-focus 1 (a test's visible run, Windows; every platform accepts it and ignores it elsewhere): the game window never asks for
    // the keyboard focus (shown without activating, no foreground, active or focus call), and the game runs as it does with the focus:
    // the window never counts as "not in front" (no pause or mute on focus loss, no background rendering, the fine timer held).
    bool no_focus = false;
    bool timed = false;                 // --seconds over 0: a run that ends by itself, a test's
    // --start-check N: the program's start without the game's files (host_main.cpp run_start_check): the window and the
    // renderer, which may take a software adapter when no graphics card runs it, then N frames drawn and shown.
    unsigned start_check = 0u;
    // --software-device 1: the renderer takes only a software device (Direct3D 12 and 11: Microsoft's software adapter; Vulkan: a device of
    // the processor type); where there is none, the game ends at its start (renderer_choice.h adapter_allowed). A test's run on a computer
    // with no graphics card slot to spare. Without it a software adapter is taken only by the start check.
    bool software_device = false;
    unsigned gpu_start_retry = 0u;      // --gpu-start-retry: starts so far that found no graphics memory free
    unsigned started_again = 0u;        // --started-again: starts this run made again before this one
    // --start-again-of <id>-<time> (Windows): the process this start takes over from, by its id and creation time.
    std::string start_again_of;
    // --renderer d3d12|d3d11|vulkan (0: not given, the settings' renderer, render_config.h next_start_renderer): the
    // Direct3D 12 host runs NebulaD11 for d3d11 and NebulaVk for vulkan without starting Direct3D 12 (host_main.cpp
    // hand_off_to). A renderer given here never falls back to another when no card runs it.
    unsigned renderer = 0u;  // 1 d3d12, 2 d3d11, 3 vulkan (render::RendererKind)
    std::vector<std::filesystem::path> extensions;  // --extension, each time given: host extensions (host_extension.h)
    // --achievement-hook jsonl:<file>|pipe:<name>|socket:<port> (achievement_hook.h); empty: none.
    std::string achievement_hook;
    std::string rl_session;  // --rl-session: RL_SESSION as Android hands it over (recomp_achievements.h)
    // --import, each time given: mod files or folders imported as a drop on the window imports them, the result page
    // after. "Open with" and the .luma association start the game with it; a game already running for the
    // same folder takes them (show_existing_instance).
    std::vector<std::filesystem::path> imports;
    bool safe_start = false;  // --safe-start 1: every mod off for this start, the player's choices kept
    // --shipped-mods: the folder of the .luma files that come with the game (mod_import.h install_shipped_mods); empty:
    // luma/mods in the package's folder (platform_paths.h package_directory). Android's app gives the folder it unpacks
    // them to.
    std::filesystem::path shipped_mods;
    // --luma-facts: the game's placement facts (smg_game.luma-placement.json) for the stage cook; empty: luma/ in the
    // package's folder, else beside the cooker. Android's app gives the copy it unpacks from its assets.
    std::filesystem::path luma_facts;
    // --mod-dev, each time given: a mod in dev mode (reload.md 4; `lumalink run` passes it): its reload requests
    // (<mods>/.reload/<id>.request) are taken while the game runs.
    std::vector<std::string> mod_dev;
    // Official Dev Mode (desktop only; dev_session.h): --dev-mode 1 with --dev-session <file>, the session LumaLink
    // wrote for this start. --mandatory-mod, each time given: a .luma loaded first and kept on, for the session only.
    // --dev-save isolated|main|preset:120stars: the saves it plays on (else the session's, else isolated).
    bool dev_mode = false;
    std::filesystem::path dev_session;
    std::vector<std::filesystem::path> mandatory_mods;
    std::string dev_save;
    // Android (arm64): a Vulkan driver the player imported in place of the system's (the launcher's Graphics driver).
    // --gpu-driver: its package's folder; --gpu-driver-library: the driver's library in it (the package's meta.json
    // libraryName); --gpu-driver-hooks: the app's native library folder, which holds libadrenotools' hooks. The
    // launcher puts a file named "starting" in the folder before the start; the first frame shown removes it.
    std::filesystem::path gpu_driver;
    std::string gpu_driver_library;
    std::filesystem::path gpu_driver_hooks;
};

inline LaunchArgs g_launch_args;

[[nodiscard]] inline const LaunchArgs& launch_args() noexcept {
    return g_launch_args;
}

// ring-stress: how often the upload rings are made again (frames): often enough that a run of a test's length makes
// them again hundreds of times, with frames in flight on both sides of each.
inline constexpr unsigned kRingStressFrames = 5u;

// resolution-steps: the scene pictures each step is held for (a snapshot every this many pictures lands in each).
inline constexpr unsigned kResolutionStepsPictures = 120u;

// A player's own start: shown, not timed, and with no host extension (a test driver's). Only it may choose settings for
// the player (the first start's measured height).
[[nodiscard]] inline bool ordinary_start() noexcept {
    return !g_launch_args.started_hidden && !g_launch_args.timed && g_launch_args.start_check == 0u &&
           g_launch_args.extensions.empty();
}

// Whether this run records any of `what` (Diagnostic bits).
[[nodiscard]] inline bool diagnosing(std::uint64_t what) noexcept {
    return (g_launch_args.diagnostics & what) != 0u;
}

// Whether this run is any of the ray tracer's developer runs `what` (RtDiagnostic bits).
[[nodiscard]] inline bool rt_diagnosing(std::uint32_t what) noexcept {
    return (g_launch_args.rt_diagnostics & what) != 0u;
}

}  // namespace galaxy
