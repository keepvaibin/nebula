// SPDX-License-Identifier: GPL-3.0-only
// The movie pass's reference and constants, and the movie cadence (movie_upscale.h).
#include "galaxy/render/movie_upscale.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace galaxy::render {
namespace {

constexpr double kPi = 3.14159265358979323846;

[[nodiscard]] float clamp01(float v) noexcept { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; }

// Each channel reads the blue noise at its own place, so the three channels' noise is not one grey grain.
constexpr std::array<std::array<std::uint32_t, 2>, 3> kChannelShift = {{{0u, 0u}, {21u, 43u}, {42u, 21u}}};

}  // namespace

// ---- MV1 ----

YcbcrDecode ycbcr_decode(YcbcrMatrix matrix, YcbcrRange range) noexcept {
    const double kr = matrix == YcbcrMatrix::Bt2020 ? 0.2627 : matrix == YcbcrMatrix::Bt709 ? 0.2126 : 0.299;
    const double kb = matrix == YcbcrMatrix::Bt2020 ? 0.0593 : matrix == YcbcrMatrix::Bt709 ? 0.0722 : 0.114;
    const double kg = 1.0 - kr - kb;
    const bool studio = range == YcbcrRange::Studio;
    const double sy = studio ? 255.0 / 219.0 : 1.0;
    const double sc = studio ? 255.0 / 224.0 : 1.0;
    YcbcrDecode d;
    d.offset = {studio ? 16.0f / 255.0f : 0.0f, 128.0f / 255.0f, 128.0f / 255.0f};
    d.matrix = {static_cast<float>(sy),
                0.0f,
                static_cast<float>(2.0 * (1.0 - kr) * sc),
                static_cast<float>(sy),
                static_cast<float>(-2.0 * kb * (1.0 - kb) / kg * sc),
                static_cast<float>(-2.0 * kr * (1.0 - kr) / kg * sc),
                static_cast<float>(sy),
                static_cast<float>(2.0 * (1.0 - kb) * sc),
                0.0f};
    return d;
}

std::array<float, 3> ycbcr_to_rgb(const YcbcrDecode& d, float y, float cb, float cr) noexcept {
    const float v[3] = {y - d.offset[0], cb - d.offset[1], cr - d.offset[2]};
    std::array<float, 3> rgb{};
    for (std::size_t r = 0; r < 3u; ++r) {
        rgb[r] = d.matrix[r * 3u] * v[0] + d.matrix[r * 3u + 1u] * v[1] + d.matrix[r * 3u + 2u] * v[2];
    }
    return rgb;
}

float transfer_to_linear(TransferCurve curve, float encoded) noexcept {
    const float v = clamp01(encoded);
    if (curve == TransferCurve::Bt1886) return std::pow(v, 2.4f);
    if (curve == TransferCurve::Pq) return movie_pq_nits(v) / kHdrReferenceWhite;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

float linear_to_srgb(float linear) noexcept {
    const float v = clamp01(linear);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

float movie_pq_signal(float nits) noexcept {
    constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
    constexpr double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
    const double y = std::isfinite(nits) ? std::clamp(static_cast<double>(nits) / 10000.0, 0.0, 1.0) : 0.0;
    const double p = std::pow(y, m1);
    return static_cast<float>(std::pow((c1 + c2 * p) / (1.0 + c3 * p), m2));
}

float movie_pq_nits(float signal) noexcept {
    constexpr double m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
    constexpr double c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
    const double p = std::pow(static_cast<double>(clamp01(signal)), 1.0 / m2);
    return static_cast<float>(10000.0 * std::pow(std::max(p - c1, 0.0) / (c2 - c3 * p), 1.0 / m1));
}

std::array<float, 3> bt2020_to_bt709(const std::array<float, 3>& c) noexcept {
    return {1.660491f * c[0] - 0.587641f * c[1] - 0.072850f * c[2], -0.124550f * c[0] + 1.132900f * c[1] - 0.008349f * c[2],
            -0.018151f * c[0] - 0.100579f * c[1] + 1.118730f * c[2]};
}

std::array<float, 3> bt709_to_bt2020(const std::array<float, 3>& c) noexcept {
    return {0.627404f * c[0] + 0.329283f * c[1] + 0.043313f * c[2], 0.069097f * c[0] + 0.919540f * c[1] + 0.011362f * c[2],
            0.016391f * c[0] + 0.088013f * c[1] + 0.895595f * c[2]};
}

std::array<float, 3> movie_highlights(const std::array<float, 3>& light) noexcept {
    constexpr float knee = 0.75f;
    const float most = std::max({light[0], light[1], light[2]});
    if (!(most > knee)) return light;
    const float scale = (1.0f - (1.0f - knee) * std::exp(-(most - knee) / (1.0f - knee))) / most;
    return {light[0] * scale, light[1] * scale, light[2] * scale};
}

// ---- MV2 ----

float lanczos3(float x) noexcept {
    const double a = std::fabs(static_cast<double>(x));
    if (a < 1e-7) return 1.0f;
    if (a >= 3.0) return 0.0f;
    const double px = kPi * a;
    return static_cast<float>(3.0 * std::sin(px) * std::sin(px / 3.0) / (px * px));
}

std::array<float, 6> lanczos3_weights(float f) noexcept {
    std::array<float, 6> w{};
    float sum = 0.0f;
    for (int k = 0; k < 6; ++k) {
        w[static_cast<std::size_t>(k)] = lanczos3(static_cast<float>(k - 2) - f);
        sum += w[static_cast<std::size_t>(k)];
    }
    for (float& v : w) v /= sum;
    return w;
}

float source_position(std::uint32_t out, std::uint32_t source, std::uint32_t output, float siting) noexcept {
    if (output == 0u) return 0.0f;
    return (static_cast<float>(out) + 0.5f) * static_cast<float>(source) / static_cast<float>(output) - 0.5f + siting;
}

float sample_lanczos3(const float* plane, std::uint32_t width, std::uint32_t height, float x, float y,
                      bool anti_ringing) noexcept {
    if (plane == nullptr || width == 0u || height == 0u) return 0.0f;
    const float fx = std::floor(x), fy = std::floor(y);
    const auto ix = static_cast<int>(fx), iy = static_cast<int>(fy);
    const std::array<float, 6> wx = lanczos3_weights(x - fx);
    const std::array<float, 6> wy = lanczos3_weights(y - fy);
    const auto at = [&](int cx, int cy) {
        cx = std::clamp(cx, 0, static_cast<int>(width) - 1);
        cy = std::clamp(cy, 0, static_cast<int>(height) - 1);
        return plane[static_cast<std::size_t>(cy) * width + static_cast<std::size_t>(cx)];
    };
    float sum = 0.0f;
    for (int j = 0; j < 6; ++j) {
        float row = 0.0f;
        for (int i = 0; i < 6; ++i) row += wx[static_cast<std::size_t>(i)] * at(ix - 2 + i, iy - 2 + j);
        sum += wy[static_cast<std::size_t>(j)] * row;
    }
    if (anti_ringing) {
        const float a = at(ix, iy), b = at(ix + 1, iy), c = at(ix, iy + 1), d = at(ix + 1, iy + 1);
        sum = std::clamp(sum, std::min({a, b, c, d}), std::max({a, b, c, d}));
    }
    return sum;
}

const std::array<std::uint16_t, kBlueNoiseSize * kBlueNoiseSize>& blue_noise_ranks() {
    static const std::array<std::uint16_t, kBlueNoiseSize * kBlueNoiseSize> ranks = [] {
        constexpr int n = static_cast<int>(kBlueNoiseSize);
        constexpr int count = n * n;
        constexpr double sigma = 1.5;
        // The Gaussian at each toroidal offset.
        std::vector<double> g(static_cast<std::size_t>(count));
        for (int dy = 0; dy < n; ++dy) {
            for (int dx = 0; dx < n; ++dx) {
                const int ox = std::min(dx, n - dx), oy = std::min(dy, n - dy);
                g[static_cast<std::size_t>(dy * n + dx)] = std::exp(-(ox * ox + oy * oy) / (2.0 * sigma * sigma));
            }
        }
        std::vector<std::uint8_t> on(static_cast<std::size_t>(count), 0u);
        std::vector<double> energy(static_cast<std::size_t>(count), 0.0);
        const auto change = [&](std::vector<std::uint8_t>& bits, std::vector<double>& e, int p, bool add) {
            bits[static_cast<std::size_t>(p)] = add ? 1u : 0u;
            const int px = p % n, py = p / n;
            const double s = add ? 1.0 : -1.0;
            for (int y = 0; y < n; ++y) {
                const int dy = (y - py + n) % n;
                for (int x = 0; x < n; ++x) {
                    e[static_cast<std::size_t>(y * n + x)] += s * g[static_cast<std::size_t>(dy * n + (x - px + n) % n)];
                }
            }
        };
        const auto tightest = [&](const std::vector<std::uint8_t>& bits, const std::vector<double>& e) {
            int best = -1;
            for (int p = 0; p < count; ++p) {
                if (bits[static_cast<std::size_t>(p)] != 0u && (best < 0 || e[static_cast<std::size_t>(p)] > e[static_cast<std::size_t>(best)])) best = p;
            }
            return best;
        };
        const auto emptiest = [&](const std::vector<std::uint8_t>& bits, const std::vector<double>& e) {
            int best = -1;
            for (int p = 0; p < count; ++p) {
                if (bits[static_cast<std::size_t>(p)] == 0u && (best < 0 || e[static_cast<std::size_t>(p)] < e[static_cast<std::size_t>(best)])) best = p;
            }
            return best;
        };
        // A tenth of the points at random (a fixed generator: the map is the same every run), then moved from the
        // tightest cluster to the largest void until a move would put it back.
        std::uint32_t seed = 0x2545F491u;
        int placed = 0;
        while (placed < count / 10) {
            seed = seed * 1664525u + 1013904223u;
            const int p = static_cast<int>((seed >> 8) % static_cast<std::uint32_t>(count));
            if (on[static_cast<std::size_t>(p)] == 0u) {
                change(on, energy, p, true);
                ++placed;
            }
        }
        for (int guard = 0; guard < count * 4; ++guard) {
            const int c = tightest(on, energy);
            change(on, energy, c, false);
            const int v = emptiest(on, energy);
            if (v == c) {
                change(on, energy, c, true);
                break;
            }
            change(on, energy, v, true);
        }
        std::array<std::uint16_t, kBlueNoiseSize * kBlueNoiseSize> out{};
        // Ranks below the prototype's count: its points taken away tightest first.
        std::vector<std::uint8_t> bits = on;
        std::vector<double> e = energy;
        for (int rank = placed - 1; rank >= 0; --rank) {
            const int c = tightest(bits, e);
            change(bits, e, c, false);
            out[static_cast<std::size_t>(c)] = static_cast<std::uint16_t>(rank);
        }
        // The rest: the largest void filled each time (past half, the zeros' tightest cluster is the same point).
        bits = on;
        e = energy;
        for (int rank = placed; rank < count; ++rank) {
            const int v = emptiest(bits, e);
            change(bits, e, v, true);
            out[static_cast<std::size_t>(v)] = static_cast<std::uint16_t>(rank);
        }
        return out;
    }();
    return ranks;
}

float blue_noise_offset(const std::array<std::uint16_t, kBlueNoiseSize * kBlueNoiseSize>& ranks, std::uint32_t x,
                        std::uint32_t y, std::uint32_t frame) noexcept {
    const std::uint32_t r = ranks[(y % kBlueNoiseSize) * kBlueNoiseSize + x % kBlueNoiseSize];
    double t = (static_cast<double>(r) + 0.5) / static_cast<double>(kBlueNoiseSize * kBlueNoiseSize);
    t += static_cast<double>(frame % 4096u) * 0.6180339887498949;
    t -= std::floor(t);
    return static_cast<float>(t - 0.5);
}

std::uint32_t quantize(float value, std::uint32_t bits, float offset) noexcept {
    const std::uint32_t most = bits >= 31u ? 0x7FFFFFFFu : (1u << bits) - 1u;
    const double q = std::floor(static_cast<double>(clamp01(value)) * most + 0.5 + static_cast<double>(offset));
    return static_cast<std::uint32_t>(std::clamp(q, 0.0, static_cast<double>(most)));
}

MovieSource cooked_movie_source(std::uint32_t width, std::uint32_t height) noexcept {
    MovieSource s;
    s.width = width;
    s.height = height;
    s.chroma_width = (width + 1u) / 2u;
    s.chroma_height = (height + 1u) / 2u;
    return s;
}

MovieSource video_movie_source(std::uint32_t width, std::uint32_t height, bool bt709, bool full_range) noexcept {
    MovieSource s = cooked_movie_source(width, height);
    s.matrix = bt709 ? YcbcrMatrix::Bt709 : YcbcrMatrix::Bt601;
    s.range = full_range ? YcbcrRange::Full : YcbcrRange::Studio;
    s.transfer = bt709 ? TransferCurve::Bt1886 : TransferCurve::Srgb;
    s.chroma_siting_x = 0.25f;  // MPEG-2 / H.264: chroma co-sited with the left luma sample
    return s;
}

MovieSource hdr10_movie_source(std::uint32_t width, std::uint32_t height) noexcept {
    MovieSource s = video_movie_source(width, height, true, false);
    s.matrix = YcbcrMatrix::Bt2020;
    s.transfer = TransferCurve::Pq;
    return s;
}

MovieUpscaleConstants make_movie_constants(const MovieSource& source, std::uint32_t output_width, std::uint32_t output_height,
                                           MovieOutput output, float paper_white_nits, std::uint32_t frame,
                                           bool anti_ringing) noexcept {
    MovieUpscaleConstants c{};
    YcbcrDecode d = ycbcr_decode(source.matrix, source.range);
    if (source.transfer == TransferCurve::Pq) {
        // Ten-bit codes over 1023 (studio: Y 64 to 940, C 64 to 960): four times the eight-bit codes, not 1023 / 255.
        for (float& m : d.matrix) m *= 1023.0f / 1020.0f;
        for (float& o : d.offset) o *= 1020.0f / 1023.0f;
    }
    float* rows[3] = {c.decode_row0, c.decode_row1, c.decode_row2};
    for (std::size_t r = 0; r < 3u; ++r) {
        rows[r][0] = d.matrix[r * 3u];
        rows[r][1] = d.matrix[r * 3u + 1u];
        rows[r][2] = d.matrix[r * 3u + 2u];
        rows[r][3] = d.offset[r];
    }
    c.luma_size[0] = source.width;
    c.luma_size[1] = source.height;
    c.chroma_size[0] = source.chroma_width;
    c.chroma_size[1] = source.chroma_height;
    c.output_size[0] = output_width;
    c.output_size[1] = output_height;
    c.chroma_siting[0] = source.chroma_siting_x;
    c.chroma_siting[1] = source.chroma_siting_y;
    c.transfer = static_cast<std::uint32_t>(source.transfer);
    c.output = static_cast<std::uint32_t>(output);
    c.paper_white_nits = std::isfinite(paper_white_nits) ? std::clamp(paper_white_nits, 80.0f, 1000.0f) : 203.0f;
    c.frame = frame;
    c.anti_ringing = anti_ringing ? 1u : 0u;
    return c;
}

std::array<std::uint32_t, 3> movie_dispatch(std::uint32_t output_width, std::uint32_t output_height) noexcept {
    return {(output_width + 7u) / 8u, (output_height + 7u) / 8u, 1u};
}

std::array<float, 4> movie_reference_pixel(const MovieUpscaleConstants& c, const float* y_plane, const float* cb_plane,
                                           const float* cr_plane, std::uint32_t x, std::uint32_t y) noexcept {
    const bool anti = c.anti_ringing != 0u;
    const float lx = source_position(x, c.luma_size[0], c.output_size[0], 0.0f);
    const float ly = source_position(y, c.luma_size[1], c.output_size[1], 0.0f);
    const float cx = source_position(x, c.chroma_size[0], c.output_size[0], c.chroma_siting[0]);
    const float cy = source_position(y, c.chroma_size[1], c.output_size[1], c.chroma_siting[1]);
    const float yv = sample_lanczos3(y_plane, c.luma_size[0], c.luma_size[1], lx, ly, anti);
    const float cb = sample_lanczos3(cb_plane, c.chroma_size[0], c.chroma_size[1], cx, cy, anti);
    const float cr = sample_lanczos3(cr_plane, c.chroma_size[0], c.chroma_size[1], cx, cy, anti);
    const float* rows[3] = {c.decode_row0, c.decode_row1, c.decode_row2};
    const float v[3] = {yv, cb, cr};
    std::array<float, 4> out{0.0f, 0.0f, 0.0f, 1.0f};
    const auto curve = static_cast<TransferCurve>(c.transfer);
    const auto mode = static_cast<MovieOutput>(c.output);
    const auto& ranks = blue_noise_ranks();
    std::array<float, 3> light{};
    for (std::size_t r = 0; r < 3u; ++r) {
        const float encoded = rows[r][0] * (v[0] - rows[0][3]) + rows[r][1] * (v[1] - rows[1][3]) + rows[r][2] * (v[2] - rows[2][3]);
        light[r] = transfer_to_linear(curve, encoded);
    }
    if (curve == TransferCurve::Pq) {
        light = bt2020_to_bt709(light);
        for (float& l : light) l = std::max(l, 0.0f);
        if (mode == MovieOutput::Sdr8 || mode == MovieOutput::Sdr10) light = movie_highlights(light);
    }
    if (mode == MovieOutput::Hdr10) light = bt709_to_bt2020(light);
    for (std::size_t r = 0; r < 3u; ++r) {
        if (mode == MovieOutput::LinearFloat) {
            out[r] = light[r];
            continue;
        }
        const float signal = mode == MovieOutput::Hdr10 ? movie_pq_signal(light[r] * c.paper_white_nits) : linear_to_srgb(light[r]);
        const std::uint32_t bits = mode == MovieOutput::Sdr8 ? 8u : 10u;
        const float offset = blue_noise_offset(ranks, x + kChannelShift[r][0], y + kChannelShift[r][1], c.frame);
        out[r] = static_cast<float>(quantize(signal, bits, offset)) / static_cast<float>((1u << bits) - 1u);
    }
    return out;
}

// ---- MV3-MV5 ----

MovieRate movie_rate_from_fps(float fps) noexcept {
    if (!std::isfinite(fps) || fps <= 0.0f) return {30u, 1u};
    for (const MovieRate ntsc : {MovieRate{24000u, 1001u}, MovieRate{30000u, 1001u}, MovieRate{60000u, 1001u},
                                 MovieRate{120000u, 1001u}}) {
        if (std::fabs(static_cast<double>(fps) - ntsc.hz()) < 0.01) return ntsc;
    }
    const double whole = std::round(static_cast<double>(fps));
    if (std::fabs(static_cast<double>(fps) - whole) < 0.01) return {static_cast<std::uint32_t>(whole), 1u};
    return {static_cast<std::uint32_t>(std::lround(static_cast<double>(fps) * 1000.0)), 1000u};
}

double movie_present_hz(MovieRate rate, const DisplayTiming& display) noexcept {
    if (!display.variable) return display.refresh_hz;
    const double hz = rate.hz();
    if (hz <= 0.0) return display.max_hz;
    for (auto m = static_cast<int>(std::floor(display.max_hz / hz + 1e-9)); m >= 1; --m) {
        const double at = m * hz;
        if (at >= display.min_hz - 1e-9) return at;
    }
    return display.max_hz;
}

void MovieCadence::reset(MovieRate rate) noexcept {
    const double refresh = refresh_hz_;
    *this = MovieCadence{};
    rate_ = rate.numerator == 0u || rate.denominator == 0u ? MovieRate{} : rate;
    refresh_hz_ = refresh;
}

void MovieCadence::set_refresh(double hz) noexcept {
    const double next = std::isfinite(hz) && hz > 0.0 ? hz : 0.0;
    if (next != refresh_hz_) {
        refresh_hz_ = next;
        pictures_placed_ = false;  // centred again for the new refresh at the next picture
    }
}

bool MovieCadence::fit_at(double seconds, double& phase, double& slope) const noexcept {
    if (s0_ < 2.5) return false;
    const double sxx = s2_ - s1_ * s1_ / s0_;
    if (!(sxx > 1e-9)) return false;
    slope = (sxy_ - s1_ * sy_ / s0_) / sxx;
    const double x = seconds - origin_seconds_;
    phase = origin_phase_ + sy_ / s0_ + slope * (x - s1_ / s0_);
    return std::isfinite(phase) && std::isfinite(slope);
}

double MovieCadence::sound_phase_at(double seconds) const noexcept {
    double phase = 0.0, slope = 0.0;
    if (fit_at(seconds, phase, slope)) return phase;
    return last_position_ + (seconds - last_seconds_) * rate_.hz() * ratio_;
}

double MovieCadence::picture_phase_at(double seconds) const noexcept {
    return picture_phase_ + (seconds - picture_seconds_) * rate_.hz() * ratio_;
}

void MovieCadence::observe_position(double seconds, double position) noexcept {
    if (!std::isfinite(seconds) || !std::isfinite(position) || position < 0.0) return;
    const auto frame = static_cast<std::int64_t>(std::floor(position));
    const double error = locked_ ? position - sound_phase_at(seconds) : 0.0;
    if (!locked_ || std::fabs(error) > kResync || frame < last_observed_ || seconds < last_seconds_) {
        // A start, a seek, a pause or a stall: the fit starts again at the sound, the pictures' line is placed again.
        // A pause or a step forward keeps the frame shown as the floor (the picture never steps back a frame on a
        // pause); a seek back starts again.
        origin_seconds_ = seconds;
        origin_phase_ = position;
        last_x_ = 0.0;
        s0_ = s1_ = s2_ = sy_ = sxy_ = syy_ = 0.0;
        ratio_ = 1.0;
        if (locked_) ++resyncs_;
        locked_ = true;
        locked_seconds_ = seconds;
        pictures_placed_ = false;
        if (frame < last_shown_ - 1) last_shown_ = -1;
    }
    // The observation into the fit, the older ones weighed down by their age; the origin follows a long movie (x and y
    // stay small, the sums exact): x moved by `move`, y by the fit's phase there.
    double x = seconds - origin_seconds_;
    if (x > 100.0) {
        const double move = x;
        double phase = 0.0, slope = 0.0;
        const double lift = fit_at(seconds, phase, slope) ? phase - origin_phase_ : position - origin_phase_;
        s2_ += -2.0 * move * s1_ + move * move * s0_;
        sxy_ -= move * sy_;
        s1_ -= move * s0_;
        syy_ += -2.0 * lift * sy_ + lift * lift * s0_;
        sxy_ -= lift * s1_;
        sy_ -= lift * s0_;
        origin_seconds_ += move;
        origin_phase_ += lift;
        last_x_ -= move;
        x = 0.0;
    }
    const double keep = std::exp(-std::max(0.0, x - last_x_) / kFitSeconds);
    s0_ *= keep;
    s1_ *= keep;
    s2_ *= keep;
    sy_ *= keep;
    sxy_ *= keep;
    syy_ *= keep;
    const double y = position - origin_phase_;
    s0_ += 1.0;
    s1_ += x;
    s2_ += x * x;
    sy_ += y;
    sxy_ += x * y;
    syy_ += y * y;
    last_x_ = x;
    last_seconds_ = seconds;
    last_position_ = position;
    last_observed_ = frame;
    // The pictures' line takes the fit's rate once the fit is sure of a different one.
    double phase = 0.0, slope = 0.0;
    if (fit_at(seconds, phase, slope) && rate_.hz() > 0.0) {
        const double sxx = s2_ - s1_ * s1_ / s0_;
        const double fitted = slope / rate_.hz();
        // The observations' variance about the line (weighted; two of the weight spent on the line itself).
        const double residual = std::max(0.0, syy_ - sy_ * sy_ / s0_ - slope * slope * sxx) / std::max(s0_ - 2.0, 0.5);
        const double variance = std::max(kLeastObservationVariance, residual);
        const double standard_error = std::sqrt(variance / sxx) / rate_.hz();
        if (std::fabs(fitted - ratio_) > std::max(kLeastRateStep, kRateConfidence * standard_error)) {
            if (pictures_placed_) {
                picture_phase_ = picture_phase_at(seconds);
                picture_seconds_ = seconds;
            }
            ratio_ = std::clamp(fitted, 1.0 - kMostRateError, 1.0 + kMostRateError);
        }
    }
    if (pictures_placed_ && std::fabs(sound_phase_at(seconds) - picture_phase_at(seconds)) > kDeadband) {
        pictures_placed_ = false;
        ++corrections_;
    }
}

void MovieCadence::observe(double seconds, std::int64_t frame) noexcept {
    if (frame < 0) return;
    observe_position(seconds, static_cast<double>(frame) + 0.5);
}

void MovieCadence::place_pictures(double seconds) noexcept {
    const double at = sound_phase_at(seconds);
    double shift = 0.0;
    if (refresh_hz_ > 0.0) {
        // The refreshes from this one on fall at phases at + k d (d frames a refresh); a frame's edge is a whole phase.
        // Their fractions over a second of refreshes, sorted, leave gaps: the line moves (by the least, at most
        // kMostCentring) so that a whole phase falls in the middle of one of the widest, every refresh then as far from
        // a frame's edge as the rates allow.
        const double d = rate_.hz() * ratio_ / refresh_hz_;
        const auto count = static_cast<std::size_t>(std::clamp(std::ceil(refresh_hz_), 2.0, 480.0));
        std::vector<double> fractions(count);
        for (std::size_t k = 0; k < count; ++k) {
            const double v = static_cast<double>(k) * d;
            fractions[k] = v - std::floor(v);
        }
        std::sort(fractions.begin(), fractions.end());
        double widest = 0.0;
        for (std::size_t k = 0; k < count; ++k) {
            const double next = k + 1u < count ? fractions[k + 1u] : fractions[0] + 1.0;
            widest = std::max(widest, next - fractions[k]);
        }
        // A whole phase at at + shift + k d means -(at + shift) mod 1 is one of the fractions: put it mid-gap.
        const double now = -at - std::floor(-at);
        double best = 1.0;
        for (std::size_t k = 0; k < count; ++k) {
            const double next = k + 1u < count ? fractions[k + 1u] : fractions[0] + 1.0;
            if (next - fractions[k] < 0.5 * widest) continue;
            const double middle = 0.5 * (fractions[k] + next);
            double move = now - middle;  // shift: -(at + shift) = middle (mod 1)
            move -= std::round(move);
            if (std::fabs(move) < std::fabs(best)) best = move;
        }
        if (std::fabs(best) <= kMostCentring) shift = best;
    }
    picture_seconds_ = seconds;
    picture_phase_ = at + shift;
    pictures_placed_ = true;
}

std::int64_t MovieCadence::frame_at(double seconds) noexcept {
    if (!locked_ || !std::isfinite(seconds)) return last_observed_;
    const bool settled = last_seconds_ - locked_seconds_ >= kSettleSeconds;
    if (settled && !pictures_placed_) place_pictures(seconds);
    const auto sound = static_cast<std::int64_t>(std::floor(sound_phase_at(seconds)));
    auto f = settled ? static_cast<std::int64_t>(std::floor(picture_phase_at(seconds))) : sound;
    const std::int64_t most = std::min(sound + 1, last_observed_ + 2);
    f = std::clamp(f, std::min(sound - 1, most), most);
    f = std::max<std::int64_t>({f, std::min(last_shown_, most), 0});
    last_shown_ = f;
    return f;
}

void MovieFrameClock::close() noexcept {
    if (open_) retired_resyncs_ += cadence_.resyncs();
    cadence_ = {};
    open_ = false;
    step_seconds_ = -1.0;
}

std::int32_t MovieFrameClock::frame(std::int32_t frame, float frame_rate, double step_seconds, double present_seconds,
                                    double refresh_hz) noexcept {
    const bool timed = frame >= 0 && std::isfinite(frame_rate) && frame_rate > 0.0f && std::isfinite(step_seconds) &&
                       step_seconds >= 0.0 && std::isfinite(present_seconds) && present_seconds >= 0.0;
    if (!timed) return frame;
    const MovieRate rate = movie_rate_from_fps(frame_rate);
    if (!open_ || rate.numerator != cadence_.rate().numerator || rate.denominator != cadence_.rate().denominator) {
        close();
        cadence_.reset(rate);
        open_ = true;
    }
    cadence_.set_refresh(refresh_hz);
    if (step_seconds != step_seconds_) {
        cadence_.observe(step_seconds, frame);
        step_seconds_ = step_seconds;
    }
    const std::int64_t shown = cadence_.frame_at(present_seconds);
    return shown < 0 ? frame : static_cast<std::int32_t>(std::min<std::int64_t>(shown, 0x7FFFFFFF));
}

}  // namespace galaxy::render
