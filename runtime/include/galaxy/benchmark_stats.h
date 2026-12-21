// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The benchmark's arithmetic (benchmark.h), kept apart from the run so it is tested on its own: frame-time statistics,
// the cause given to a slow frame, and the frame-list file that keeps every frame time of a run for the results
// screen's graph.
//
// The statistics follow the frame-analysis tools' definitions (PresentMon, CapFrameX, OCAT):
//   average FPS    frames / the time they took (never the average of per-frame FPS)
//   percentiles    nearest rank over the frame times
//   1% low         1000 / the average time of the slowest 1% of frames (at least one frame); 0.1% low likewise
//   stutter        a frame that took longer than kStutterMs

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::bench {

// The result file's schema (benchmark.cpp write_result; benchmark_results.h, benchmark_recommend.h and diag_report.cpp
// read it).
inline constexpr unsigned kResultSchema = 4u;  // 4: the recommendation's predicted_vram_mb and memory_fits (2D)

inline constexpr double kStutterMs = 25.0;

// How a run presents its pictures. AsPlayed: as the player's settings do (their frame rate limit, VSync, the pictures
// between the game's and frame generation), so a rate a limit holds is said to be held. Throughput: without VSync, with
// no limit and no frame generation (render_config.h apply_benchmark_presenting), what the device can draw. The two
// measure different things: a result names its mode, and one is never read as the other.
enum class TestMode : unsigned { AsPlayed, Throughput };
inline constexpr const char* kTestModeNames[] = {"as_played", "throughput"};

struct FrameStats {
    std::size_t frames = 0u;      // frame times
    double seconds = 0.0;         // their sum
    double average_fps = 0.0;
    double average_ms = 0.0;
    double p50_ms = 0.0, p95_ms = 0.0, p99_ms = 0.0, p999_ms = 0.0, worst_ms = 0.0;
    double low_10_fps = 0.0;  // the FPS over the slowest 10% of frames, 1% and 0.1% likewise
    double low_1_fps = 0.0;
    double low_01_fps = 0.0;
    std::uint32_t stutters = 0u;
};
// Frame times in milliseconds (any order; zero and negative ones left out).
[[nodiscard]] FrameStats frame_stats(const std::vector<double>& frame_ms);

// A 1% low this high holds 60 a second (a 3% allowance for timer noise).
inline constexpr double kFitsLowFps = 58.0;
// The result's headline from the shown pictures' and the game steps' times: "none" without either; "fits" when both
// 1% lows hold kFitsLowFps (interpolation keeps pictures coming while the game's steps fall behind, so the pictures
// alone cannot say the game is smooth); else "cpu_bound" when a thread bounds them (`thread_bound`), "below_target"
// when not.
[[nodiscard]] const char* verdict_of(const FrameStats& pictures, const FrameStats& steps, bool thread_bound) noexcept;

// The steps a verdict judges. The game's steps keep to a clock of fixed moments: a step woken late is followed by one
// woken early (the next moment does not move), and one that took too long by one run at once, so the time between two
// steps measures the system's wake-up and a single slow step as much as whether the game keeps its rate. A span of
// kStepSpan steps (a tenth of a second) cancels both and keeps a game that cannot keep its rate (every step of the
// span late, the clock falling behind); single slow frames are the pictures' stutters. Each span's time per step,
// spans overlapping, from the times between steps in order; none when there are fewer than kStepSpan.
inline constexpr std::size_t kStepSpan = 6u;
[[nodiscard]] std::vector<double> step_spans(const std::vector<double>& step_ms);

// What bounds the pictures' rate, by the name a result gives it ("gpu", "render thread", "game thread", "display", "game
// frames", "waiting"), from one part's own figures.
struct RateLimits {
    double refresh_hz = 0.0;       // the display's; 0 not known
    unsigned vsync_interval = 0u;  // 0 the presents do not wait for the display; 2 they wait for every second refresh
    double frame_limit = 0.0;      // the frame rate limit in use, in pictures a second; 0 none
    bool game_paced = false;       // that limit is the game's own 60 under frame generation, not the player's
    bool generated = false;        // pictures came between the game's own
};
// The rate the pictures stood at (average and median alike) when it is one they cannot pass. A limit the player set at 60 is
// theirs: without it the renderer would make pictures between the game's. "game frames" is for the 60 nobody chose: no limit
// or a higher one, and no picture came between two steps (or frame generation makes the others).
struct Ceiling {
    const char* limiter = nullptr;  // "display", "game frames" (60, the game's steps), "waiting" (frame_limit); nullptr none
    bool frame_limit = false;       // the player's frame rate limit holds it
};
inline constexpr double kRateTolerance = 0.03;  // a frame rate this close to a limit is at it
[[nodiscard]] Ceiling ceiling_of(const FrameStats& frames, const RateLimits& limits) noexcept;
// The ceiling's, else the busiest of the GPU and the two threads when it took at least half the average frame, as cause_of
// judges a frame, else "waiting". A cost below 0 is not known.
[[nodiscard]] const char* limiter_of(double frame_ms, double gpu_ms, double render_ms, double game_ms, const Ceiling& ceiling) noexcept;
// How far a limiter can be trusted: Measured; Estimated, a thread named while the GPU told no times, so the GPU may be
// the busier; Undetermined, nothing named and the GPU told no times.
enum class LimiterBasis : unsigned { Measured, Estimated, Undetermined };
inline constexpr const char* kLimiterBasisNames[] = {"measured", "estimated", "undetermined"};
[[nodiscard]] LimiterBasis limiter_basis(std::string_view limiter, bool gpu_timed, bool frame_limit) noexcept;
// Whether a limiter says that a thread holds the pictures back: one named from measured times. The steps falling behind say
// nothing of why (Simulation), and a thread named while the GPU told no times may stand beside a busier GPU.
[[nodiscard]] bool thread_bound(std::string_view limiter, LimiterBasis basis) noexcept;

// Whether the game's own steps kept their 60 a second, judged on step_spans: apart from the pictures and from what limits
// them.
enum class Simulation : unsigned { Unknown, Holds, Behind };
inline constexpr const char* kSimulationNames[] = {"unknown", "holds", "behind"};
[[nodiscard]] Simulation simulation_of(const FrameStats& step_spans) noexcept;

// The nearest-rank percentile `p` (0 to 1) of `sorted` (ascending); 0 when empty.
[[nodiscard]] double percentile(const std::vector<double>& sorted, double p) noexcept;

// A per-frame cost's average, 99th percentile and largest (GPU time, a thread's CPU time).
struct Spread {
    double average = 0.0, p99 = 0.0, worst = 0.0;
    std::size_t count = 0u;
};
[[nodiscard]] Spread spread(std::vector<double> values);

// What made a slow frame slow. Work that came with the frame names it first (a pipeline built, the disc read, a
// texture made), then the busiest of the GPU and the two threads when it took at least half the frame; Waiting when
// none did (the system or the driver held the frame).
enum class Cause : unsigned { Pipeline, DiscRead, Texture, Gpu, RenderThread, GameThread, Waiting };
[[nodiscard]] const char* cause_name(Cause cause) noexcept;
struct FrameFacts {
    double frame_ms = 0.0;
    double gpu_ms = -1.0;     // < 0: not known
    double render_ms = -1.0;
    double game_ms = -1.0;
    std::uint32_t pipelines = 0u;    // built during the frame
    std::uint64_t read_bytes = 0u;   // read from the disc during the frame
    std::uint32_t textures = 0u;     // texture images made or rewritten during the frame
};
[[nodiscard]] Cause cause_of(const FrameFacts& facts) noexcept;

// The frame-list file beside a result (<result>.frames): each measured stage's frame times. Little-endian:
//   "NBFR", u32 version 1, u32 lists; per list: u8 part (0 the player's settings, 1 the standard), u8 stage name
//   length, its bytes (printable ASCII), u32 frames, then each frame time as u16 in 10 microsecond units (655.35 ms
//   at most: a longer frame is stored as that).
inline constexpr double kFrameUnitMs = 0.01;
inline constexpr std::uint32_t kMostFramesPerList = 1u << 20;
struct FrameList {
    unsigned part = 0u;
    std::string stage;
    std::vector<double> frame_ms;
};
[[nodiscard]] std::string encode_frame_lists(const std::vector<FrameList>& lists);
// False (and `lists` empty) for anything that is not such a file, whole.
[[nodiscard]] bool decode_frame_lists(std::string_view bytes, std::vector<FrameList>& lists);

}  // namespace galaxy::bench
