// SPDX-License-Identifier: GPL-3.0-only
// The movie pass at the output's resolution (audit 01 section 8.3), and when each movie frame is shown.
// - MV1: a movie's YCbCr (BT.601, BT.709 or BT.2020, full or studio range) to R'G'B' and on to linear light through the
//   source's transfer (the game's JPEG frames are sRGB-encoded pictures; a BT.709 video is BT.1886; an HDR10 movie is PQ
//   in BT.2020), in BT.709's primaries with the picture's white at 1 (HDR10's: 203 nits, BT.2408), lights above it kept.
// - MV2: each plane upscaled straight to the output by a separable Lanczos-3 (six taps each way, the chroma at its own
//   siting), every result held inside the four nearest source texels' range (anti-ringing: an edge never overshoots), and
//   the output quantised with a 64x64 blue-noise threshold map for 8- or 10-bit SDR and 10-bit HDR (PQ).
//   runtime/shaders/movie/movie_upscale.hlsl is the pass (a compute shader, cs_6_6, DXIL and SPIR-V); the functions
//   here are its reference, the same arithmetic in C++, and make its constants.
// - MV3-MV5: the frame each picture shows chosen at its present time from a phase locked to the movie's sound clock
//   (the game's own frame numbers, which follow the sound): a 29.97, 30 or 60 fps movie on 60, 120, 144 or 240 Hz keeps
//   the even cadence the rates allow (at 144 Hz a 30 fps movie shows 5, 5, 5, 5, 4 refreshes), never strays a frame from
//   the sound, and with a variable refresh is shown at the highest whole multiple of its rate the display reaches.
#ifndef GALAXY_RENDER_MOVIE_UPSCALE_H
#define GALAXY_RENDER_MOVIE_UPSCALE_H

#include <array>
#include <cstddef>
#include <cstdint>

namespace galaxy::render {

// ---- MV1 ----

enum class YcbcrMatrix : std::uint8_t { Bt601, Bt709, Bt2020 };
// Full: Y and C use every code (JPEG). Studio: Y 16..235, C 16..240 (video).
enum class YcbcrRange : std::uint8_t { Full, Studio };
// The source's encoding of light: sRGB's piecewise curve, BT.1886's 2.4 power (a reference display, black at 0), or
// HDR10's (SMPTE ST 2084, absolute nits), whose primaries are BT.2020's.
enum class TransferCurve : std::uint8_t { Srgb, Bt1886, Pq };

// R'G'B' = matrix (code - offset), codes normalised to 0..1 (code / 255); row-major 3x3.
struct YcbcrDecode {
    std::array<float, 9> matrix{};
    std::array<float, 3> offset{};
};
[[nodiscard]] YcbcrDecode ycbcr_decode(YcbcrMatrix matrix, YcbcrRange range) noexcept;
// Unclamped R'G'B' (a studio code under black or over white stays under 0 or over 1).
[[nodiscard]] std::array<float, 3> ycbcr_to_rgb(const YcbcrDecode& decode, float y, float cb, float cr) noexcept;
// Encoded 0..1 to linear 0..1 (input clamped to 0..1: the light a display could make of it).
[[nodiscard]] float transfer_to_linear(TransferCurve curve, float encoded) noexcept;
[[nodiscard]] float linear_to_srgb(float linear) noexcept;
// SMPTE ST 2084: absolute nits (0..10000) to the PQ signal 0..1, in doubles, a value that is not a number black (the
// movie pass's reference; post_process_settings.h pq_encode is the post pass's, in floats).
[[nodiscard]] float movie_pq_signal(float nits) noexcept;
// And back: the signal 0..1 to nits.
[[nodiscard]] float movie_pq_nits(float signal) noexcept;
// The white of an HDR10 picture (BT.2408's reference white): 1 in linear light.
inline constexpr float kHdrReferenceWhite = 203.0f;
[[nodiscard]] std::array<float, 3> bt2020_to_bt709(const std::array<float, 3>& light) noexcept;
[[nodiscard]] std::array<float, 3> bt709_to_bt2020(const std::array<float, 3>& light) noexcept;
// A picture with lights above its white on a display that has none: every colour up to 0.75 as it is, what is above
// brought under 1 along a curve that starts at the same slope, the three channels by one scale (a light keeps its hue).
[[nodiscard]] std::array<float, 3> movie_highlights(const std::array<float, 3>& light) noexcept;

// ---- MV2 ----

// sinc(x) sinc(x / 3) for |x| < 3, else 0.
[[nodiscard]] float lanczos3(float x) noexcept;
// The six weights for a sample `f` (0..1) past texel i, on texels i - 2 .. i + 3, normalised to sum to 1.
[[nodiscard]] std::array<float, 6> lanczos3_weights(float f) noexcept;
// Where output texel `out` (its centre) falls on a source of `source` texels upscaled to `output`, in source texels
// (centres aligned: (out + 0.5) source / output - 0.5), plus `siting` (a chroma plane's offset, in its own texels).
[[nodiscard]] float source_position(std::uint32_t out, std::uint32_t source, std::uint32_t output, float siting) noexcept;
// One plane at (x, y) in its own texel coordinates: Lanczos-3 each way (edges clamped), with anti-ringing the result
// held inside the range of the four texels around the point.
[[nodiscard]] float sample_lanczos3(const float* plane, std::uint32_t width, std::uint32_t height, float x, float y,
                                    bool anti_ringing) noexcept;

inline constexpr std::uint32_t kBlueNoiseSize = 64u;
// A 64x64 blue-noise threshold map made by void and cluster (Ulichney 1993; a Gaussian of sigma 1.5 on the torus):
// every rank 0..4095 exactly once, neighbouring ranks far apart. Made once, the first call; the pass's buffer t3.
[[nodiscard]] const std::array<std::uint16_t, kBlueNoiseSize * kBlueNoiseSize>& blue_noise_ranks();
// The dither offset in (-0.5, 0.5) of a step at a pixel and frame: the map's rank there, moved each frame by the
// golden ratio (so a still picture's noise changes every frame and averages out in time).
[[nodiscard]] float blue_noise_offset(const std::array<std::uint16_t, kBlueNoiseSize * kBlueNoiseSize>& ranks,
                                      std::uint32_t x, std::uint32_t y, std::uint32_t frame) noexcept;
// 0..1 to a code of `bits` with the offset added before rounding (clamped to the codes).
[[nodiscard]] std::uint32_t quantize(float value, std::uint32_t bits, float offset) noexcept;

// What the pass writes: linear light in a float target (composited later, no dither), sRGB-encoded 8 or 10 bits, or
// HDR10 (PQ, the picture's white at paper_white_nits), each quantised with the blue noise.
enum class MovieOutput : std::uint32_t { LinearFloat = 0, Sdr8 = 1, Sdr10 = 2, Hdr10 = 3 };

// The pass's constant buffer (b0), as movie_upscale.hlsl declares it: 16-byte rows.
struct MovieUpscaleConstants {
    float decode_row0[4];  // matrix row 0, offset 0
    float decode_row1[4];
    float decode_row2[4];
    std::uint32_t luma_size[2];
    std::uint32_t chroma_size[2];
    std::uint32_t output_size[2];
    float chroma_siting[2];
    std::uint32_t transfer;  // TransferCurve (Pq: the primaries are BT.2020's)
    std::uint32_t output;    // MovieOutput
    float paper_white_nits;
    std::uint32_t frame;
    std::uint32_t anti_ringing;
    std::uint32_t pad0;
    std::uint32_t pad1;
    std::uint32_t pad2;
};
static_assert(sizeof(MovieUpscaleConstants) == 112u, "the constant buffer is seven 16-byte rows");

struct MovieSource {
    std::uint32_t width = 0;  // the luma plane
    std::uint32_t height = 0;
    std::uint32_t chroma_width = 0;
    std::uint32_t chroma_height = 0;
    YcbcrMatrix matrix = YcbcrMatrix::Bt601;
    YcbcrRange range = YcbcrRange::Full;
    TransferCurve transfer = TransferCurve::Srgb;
    // The chroma samples' place against a centre-aligned half-size grid, in chroma texels: JPEG's 4:2:0 (centred) 0, 0;
    // MPEG-2 and H.264's (left co-sited) +0.25, 0.
    float chroma_siting_x = 0.0f;
    float chroma_siting_y = 0.0f;
};
// The game's cooked movies (JPEG: full-range BT.601, centred chroma, sRGB pictures) and a BT.709 video's.
[[nodiscard]] MovieSource cooked_movie_source(std::uint32_t width, std::uint32_t height) noexcept;
[[nodiscard]] MovieSource video_movie_source(std::uint32_t width, std::uint32_t height, bool bt709, bool full_range) noexcept;
// An HDR10 movie's: ten bits as 16-bit codes (code / 1023), BT.2020 studio range, PQ.
[[nodiscard]] MovieSource hdr10_movie_source(std::uint32_t width, std::uint32_t height) noexcept;

[[nodiscard]] MovieUpscaleConstants make_movie_constants(const MovieSource& source, std::uint32_t output_width,
                                                         std::uint32_t output_height, MovieOutput output,
                                                         float paper_white_nits, std::uint32_t frame,
                                                         bool anti_ringing = true) noexcept;
// The pass's thread groups (8 x 8 threads, a pixel each) for an output.
[[nodiscard]] std::array<std::uint32_t, 3> movie_dispatch(std::uint32_t output_width, std::uint32_t output_height) noexcept;

// The pass's output pixel (x, y), in C++: its reference. y_plane, cb_plane, cr_plane hold codes / 255. Returns RGBA as
// written to the target (a UNORM target's value for the quantised outputs).
[[nodiscard]] std::array<float, 4> movie_reference_pixel(const MovieUpscaleConstants& constants, const float* y_plane,
                                                         const float* cb_plane, const float* cr_plane, std::uint32_t x,
                                                         std::uint32_t y) noexcept;

// ---- MV3-MV5 ----

// A rate as a fraction: 30000 / 1001 for 29.97.
struct MovieRate {
    std::uint32_t numerator = 30u;
    std::uint32_t denominator = 1u;
    [[nodiscard]] double hz() const noexcept { return static_cast<double>(numerator) / static_cast<double>(denominator); }
};
// A header's frames a second as the rate it stands for: within 0.01 of 23.976, 29.97, 59.94 or 119.88 the NTSC fraction,
// within 0.01 of a whole number that number, else the value to a thousandth.
[[nodiscard]] MovieRate movie_rate_from_fps(float fps) noexcept;

struct DisplayTiming {
    double refresh_hz = 60.0;
    bool variable = false;  // a variable refresh in [min_hz, max_hz]
    double min_hz = 48.0;
    double max_hz = 144.0;
};
// The rate to present at while a movie plays: a fixed refresh as it is; a variable one at the highest whole multiple
// of the movie's rate inside its range (every frame the same number of refreshes), else its top.
[[nodiscard]] double movie_present_hz(MovieRate rate, const DisplayTiming& display) noexcept;

// The frame a picture shows. The sound keeps the movie's time: observe() takes its position (in frames, with the
// fraction: MovieAudio::position()) or the game's frame number (its player shows the frame whose sound is playing; a
// frame number stands for its centre, frame + 0.5, the sound's position on average) at a moment on the presentation
// clock. Two lines follow from it:
// - the sound's: a least-squares line through the observations since the last resync, each weighed down by its age
//   (kFitSeconds): where the sound is, and its rate against the presentation clock (a sound clock running fast or slow);
// - the pictures': a straight line that frame_at() floors at each picture's present moment. A straight line shows the
//   even cadence the rates allow at any offset (at 144 Hz a 30 fps movie as 5, 5, 5, 5, 4 refreshes), so it bends only
//   when it must: its rate takes the sound's only once the fit's differs from it by more than the fit's own error could
//   (kRateConfidence standard errors, at least kLeastRateStep), and it is placed again only when the sound's line strays
//   past kDeadband from it. With the refresh known it is placed with the refreshes in the middle of a frame's span
//   (never on a frame's edge, where the slightest jitter would show a frame a refresh early or late). Until the fit has
//   kSettleSeconds of observations each picture shows the sound line's frame, and the pictures' line is placed after.
// Each picture's frame is within a frame of the sound's line, never more than two past the last observation (a pause
// shows at most that before the resync), and never behind the last picture's (a pause holds the frame shown; only a
// seek back starts again).
class MovieCadence {
public:
    static constexpr double kFitSeconds = 10.0;      // an observation's weight falls by e each this long
    static constexpr double kRateConfidence = 3.0;   // standard errors the fit's rate must stray to move the pictures'
    static constexpr double kLeastRateStep = 3e-4;   // and at least this much of the rate
    static constexpr double kMostRateError = 0.02;   // the sound clock against the presentation clock: at most 2 %
    // The least an observation's error is taken to be, as a variance (frame^2): a frame number's, uniform over its frame.
    // The fit measures its own (its residuals): a frame number read on a frame's edge (a step on the movie's own beat)
    // is a frame either way, a variance of 1/4.
    static constexpr double kLeastObservationVariance = 1.0 / 12.0;
    static constexpr double kResync = 1.5;          // frames: past this an observation is a seek, a pause or a start
    // Frames the pictures' line may stray from the sound's: past the most centring moves it and the fit's settling, and
    // under a frame (each picture within a frame of the sound).
    static constexpr double kDeadband = 0.75;
    static constexpr double kMostCentring = 0.5;    // frames the pictures' line moves to centre the refreshes
    static constexpr double kSettleSeconds = 0.5;   // of observations before the pictures' line is placed

    void reset(MovieRate rate) noexcept;
    // The refresh the pictures are presented at (movie_present_hz); 0 or not finite: not known (no centring).
    void set_refresh(double hz) noexcept;
    // The sound's position, in frames, at `seconds` on the presentation clock (not finite or below 0: ignored).
    void observe_position(double seconds, double position) noexcept;
    // The game's frame at a step at `seconds`: its centre observed.
    void observe(double seconds, std::int64_t frame) noexcept;
    // The frame for a picture presented at `seconds`. Before any observation: -1.
    [[nodiscard]] std::int64_t frame_at(double seconds) noexcept;
    [[nodiscard]] double sound_phase_at(double seconds) const noexcept;
    [[nodiscard]] double picture_phase_at(double seconds) const noexcept;
    [[nodiscard]] double rate_ratio() const noexcept { return ratio_; }
    [[nodiscard]] bool locked() const noexcept { return locked_; }
    [[nodiscard]] std::uint64_t resyncs() const noexcept { return resyncs_; }
    // The pictures' line placed again after straying from the sound (a frame shown a refresh early or late).
    [[nodiscard]] std::uint64_t corrections() const noexcept { return corrections_; }
    [[nodiscard]] MovieRate rate() const noexcept { return rate_; }
    [[nodiscard]] double refresh() const noexcept { return refresh_hz_; }

private:
    void place_pictures(double seconds) noexcept;

    // The fit's line at `seconds` (its slope in frames a second into `slope`); false with too few observations.
    bool fit_at(double seconds, double& phase, double& slope) const noexcept;

    MovieRate rate_{};
    double refresh_hz_ = 0.0;
    bool locked_ = false;
    double locked_seconds_ = 0.0;  // the start or the last resync
    // The fit: weighted sums of x (seconds from origin_seconds_) and y (frames from origin_phase_).
    double origin_seconds_ = 0.0;
    double origin_phase_ = 0.0;
    double last_x_ = 0.0;
    double s0_ = 0.0, s1_ = 0.0, s2_ = 0.0, sy_ = 0.0, sxy_ = 0.0, syy_ = 0.0;
    double last_seconds_ = 0.0;   // the last observation
    double last_position_ = 0.0;
    double ratio_ = 1.0;  // the pictures' line's rate against the movie's
    bool pictures_placed_ = false;
    double picture_seconds_ = 0.0;
    double picture_phase_ = 0.0;
    std::int64_t last_observed_ = -1;  // the frame the last observation falls in
    std::int64_t last_shown_ = -1;
    std::uint64_t resyncs_ = 0;
    std::uint64_t corrections_ = 0;
};

// A movie's frames as the render thread shows them (MoviePlayback): each submission's mark (the game's frame, the
// movie's rate, its step's moment) observed once, and each picture shown the cadence's frame at its present moment.
class MovieFrameClock {
public:
    // The movie closed (another opens, or none plays): the next mark starts a new cadence.
    void close() noexcept;
    // The frame a picture presented at `present_seconds` shows, of a mark naming `frame` at `step_seconds` (both on one
    // clock), presented at `refresh_hz` (0: not known). A mark with no moment, a picture with none (below 0, or not
    // finite), no rate, or a frame below 0 (the movie opening): `frame` as named.
    [[nodiscard]] std::int32_t frame(std::int32_t frame, float frame_rate, double step_seconds, double present_seconds,
                                     double refresh_hz = 0.0) noexcept;
    [[nodiscard]] std::uint64_t resyncs() const noexcept { return retired_resyncs_ + (open_ ? cadence_.resyncs() : 0u); }
    [[nodiscard]] const MovieCadence& cadence() const noexcept { return cadence_; }

private:
    MovieCadence cadence_;
    bool open_ = false;
    double step_seconds_ = -1.0;
    std::uint64_t retired_resyncs_ = 0;
};

}  // namespace galaxy::render

#endif  // GALAXY_RENDER_MOVIE_UPSCALE_H
