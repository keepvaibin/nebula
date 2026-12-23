// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The water's waves (water_waves.h; audit 03 §5.3, O2-O4, T4, T15, T17).
#include "galaxy/render/water/water_waves.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace galaxy::render::water {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr double kPiD = std::numbers::pi;

// PCG32 (O'Neill 2014), the stream fixed by the seed: the same h~0 on every machine.
struct Pcg32 {
    std::uint64_t state = 0;
    std::uint64_t inc = 0;
    explicit Pcg32(std::uint64_t seed, std::uint64_t stream) {
        inc = (stream << 1u) | 1u;
        next();
        state += seed;
        next();
    }
    std::uint32_t next() {
        const std::uint64_t old = state;
        state = old * 6364136223846793005ULL + inc;
        const auto xorshifted = static_cast<std::uint32_t>(((old >> 18u) ^ old) >> 27u);
        const auto rot = static_cast<std::uint32_t>(old >> 59u);
        return (xorshifted >> rot) | (xorshifted << ((32u - rot) & 31u));
    }
    // (0, 1]
    double uniform() { return (static_cast<double>(next()) + 1.0) / 4294967296.0; }
};

// A standard normal pair (Box-Muller).
std::complex<double> gaussian_pair(Pcg32& rng) {
    const double u1 = rng.uniform();
    const double u2 = rng.uniform();
    const double r = std::sqrt(-2.0 * std::log(u1));
    return {r * std::cos(2.0 * kPiD * u2), r * std::sin(2.0 * kPiD * u2)};
}

float wave_number(std::uint32_t index, float tile) {
    return 2.0f * kPi * (static_cast<float>(index) - 128.0f) / tile;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// W0.

namespace {
float swell_phase(const SwellWave& w, float clock, float x, float z) noexcept {
    const float turned = w.turns * (clock / static_cast<float>(kWaveLoopSeconds));
    return w.kx * x + w.kz * z - 2.0f * kPi * (turned - std::floor(turned));
}
}  // namespace

float bowl_height(float clock, float share, float x, float z) noexcept {
    float h = 0.0f;
    for (const SwellWave& w : kSwell) {
        h += w.height * std::sin(swell_phase(w, clock, x, z));
    }
    return share * kSwellScale * h;
}

Vec2 bowl_gradient(float clock, float share, float x, float z) noexcept {
    Vec2 g{};
    for (const SwellWave& w : kSwell) {
        const float rise = w.height * std::cos(swell_phase(w, clock, x, z));
        g.x += w.kx * rise;
        g.y += w.kz * rise;
    }
    return {share * kSwellScale * g.x, share * kSwellScale * g.y};
}

float bowl_rate(float off, float radius) noexcept { return std::clamp((radius - off) / kBowlRimFade, 0.0f, 1.0f); }

float ring_bank(float across, float bank) noexcept {
    if (!(bank > 0.0f)) {
        return 1.0f;
    }
    const float t = std::clamp((1.0f - std::fabs(across) / bank) / kRingEdge, 0.0f, 1.0f);
    return std::sin(0.5f * std::numbers::pi_v<float> * t);
}

Vec3 ring_normal(Vec3 normal, float bank) noexcept { return normal * (1.0f + kRingBankShare * std::max(bank, 0.0f)); }

float ring_height(float theta1, float theta2, float height1, float height2, float across, float along,
                  float rate, std::array<float, 2> turns) noexcept {
    // WaterPoint::calcHeight: mHeight * (h1 sin(t1 + 0.003 across + 0.0003 along) + h2 sin(t2 + 0.0025 along)).
    return rate * (height1 * std::sin(theta1 + 0.003f * across + turns[0] * along) +
                   height2 * std::sin(theta2 + turns[1] * along));
}

std::array<float, 2> ring_turns(float length, float game_length) noexcept {
    std::array<float, 2> out = kRingTurns;
    if (length > 0.0f) {
        constexpr float kWhole = 2.0f * std::numbers::pi_v<float>;
        for (float& turn : out) {
            turn = std::round(turn * game_length / kWhole) * kWhole / length;
        }
    }
    return out;
}

float ring_share(float bank, float level, float away) noexcept {
    const auto ease = [](float from, float to, float x) {
        const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float flat = std::clamp(level, 0.0f, 1.0f);
    const float far_share = (kRingNarrowShare + (1.0f - kRingNarrowShare) * ease(kRingNarrow, kRingWide, bank)) * flat * flat;
    return 1.0f + (far_share - 1.0f) * ease(kRingNear, kRingFar, away);
}

Vec3 rail_way(Vec3 before, Vec3 after) noexcept {
    const float a = length(before), b = length(after);
    if (a < 1e-3f || b < 1e-3f) {
        return (a < 1e-3f ? after : before) * (1.0f / std::max(std::max(a, b), 1e-6f));
    }
    return normalize(before * (b / a) + after * (a / b));
}

Vec3 rail_curve(Vec3 from, Vec3 to, Vec3 way_from, Vec3 way_to, float share, Vec3& way) noexcept {
    const float reach = length(to - from), s = share, r = 1.0f - share;
    way = (to - from) * (6.0f * s * r) + (way_from * (r * (1.0f - 3.0f * s)) - way_to * (s * (2.0f - 3.0f * s))) * reach;
    return from + (to - from) * (s * s * (3.0f - 2.0f * s)) + (way_from * r - way_to * s) * (reach * s * r);
}

RailSpot rail_spot(std::span<const Vec3> rows, std::span<const float> along, bool closed, Vec3 at, std::uint32_t first, bool every) noexcept {
    RailSpot out;
    if (rows.size() < 2u || along.size() != rows.size()) {
        return out;
    }
    const auto stretches = static_cast<std::uint32_t>(rows.size() - 1u);
    float nearest = std::numeric_limits<float>::max();
    for (std::uint32_t k = std::min(first, stretches - 1u); k < stretches; ++k) {
        const Vec3 chord = rows[k + 1u] - rows[k];
        const float s = std::clamp(dot(at - rows[k], chord) / std::max(dot(chord, chord), 1e-6f), 0.0f, 1.0f);
        const Vec3 off = at - rows[k] - chord * s;
        const float far = dot(off, off);
        if (far < nearest || (!every && far == nearest)) {
            nearest = far;
            out.stretch = k;
            out.share = s;
        } else if (!every) {
            break;
        }
    }
    const std::uint32_t k = out.stretch;
    const Vec3 before = rows[k] - rows[k != 0u ? k - 1u : closed ? stretches - 1u : 0u];
    const Vec3 after = rows[k + 2u <= stretches ? k + 2u : closed ? 1u : stretches] - rows[k + 1u];
    const Vec3 chord = rows[k + 1u] - rows[k];
    const Vec3 from = rail_way(before, chord), to = rail_way(chord, after);
    out.place = rail_curve(rows[k], rows[k + 1u], from, to, out.share, out.way);
    out.share = std::clamp(out.share + dot(at - out.place, out.way) / std::max(dot(out.way, out.way), 1e-6f), -0.25f, 1.25f);
    out.place = rail_curve(rows[k], rows[k + 1u], from, to, out.share, out.way);
    out.way = normalize(out.way);
    out.along = along[k] + (along[k + 1u] - along[k]) * out.share;
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// The spectrum.

float dispersion(float k, float depth) noexcept {
    return std::sqrt(kGravity * k * std::tanh(std::min(k * depth, 20.0f)));
}

float jonswap(const WaveSpectrum& s, float omega) noexcept {
    if (omega <= 0.0f) {
        return 0.0f;
    }
    const double g = kGravity;
    const double u = s.wind_speed;
    const double f = s.fetch;
    const double alpha = 0.076 * std::pow(u * u / (f * g), 0.22);
    const double wp = 22.0 * std::cbrt(g * g / (u * f));
    const double w = omega;
    const double sigma = w <= wp ? 0.07 : 0.09;
    const double r = std::exp(-(w - wp) * (w - wp) / (2.0 * sigma * sigma * wp * wp));
    const double pm = alpha * g * g / std::pow(w, 5.0) * std::exp(-1.25 * std::pow(wp / w, 4.0));
    return static_cast<float>(pm * std::pow(static_cast<double>(s.peak_enhancement), r));
}

float spread_lobe(float spread, float angle) noexcept {
    double d = static_cast<double>(angle);
    while (d > kPiD) {
        d -= 2.0 * kPiD;
    }
    while (d < -kPiD) {
        d += 2.0 * kPiD;
    }
    const double sp = spread;
    // Q(s) = 2^(2s-1) Gamma(s+1)^2 / (pi Gamma(2s+1)), so the integral over [-pi, pi] is 1.
    const double log_q = (2.0 * sp - 1.0) * std::log(2.0) + 2.0 * std::lgamma(sp + 1.0) - std::log(kPiD) -
                         std::lgamma(2.0 * sp + 1.0);
    return static_cast<float>(std::exp(log_q) * std::pow(std::cos(0.5 * d), 2.0 * sp));
}

float directional_spread(const WaveSpectrum& s, float theta) noexcept {
    const float d = theta - s.direction;
    const float sp = std::min(s.spread, kSpreadMost);
    return kSpreadOwn * spread_lobe(sp, d) +
           0.5f * kSpreadCross * (spread_lobe(sp, d - kSpreadCrossTurn) + spread_lobe(sp, d + kSpreadCrossTurn)) +
           kSpreadBehind * spread_lobe(sp, d - static_cast<float>(kPiD));
}

float wave_shape(float k) noexcept {
    if (!(k > 0.0f)) return kLongWaveGain;
    const float length = 2.0f * kPi / k;
    // From one size of wave to the next shorter one: 0 at `from`, 1 at `to`.
    const auto eased = [length](float from, float to) {
        const float a = std::clamp(std::log(from / length) / std::log(from / to), 0.0f, 1.0f);
        return a * a * (3.0f - 2.0f * a);
    };
    if (length > kMidWaveTo) {
        return kLongWaveGain + (kMidWaveShare - kLongWaveGain) * eased(kLongWaveFrom, kMidWaveFrom);
    }
    return kMidWaveShare + (kShortWaveShare - kMidWaveShare) * eased(kMidWaveTo, kShortWaveFrom);
}

std::array<CascadeBand, 3> cascade_bands() noexcept {
    const auto& tiles = WaveSpectrum::kTiles;
    // A finer cascade carries the wavelengths of at most a sixth of its tile (six periods a tile, so its repeat does
    // not read); the coarser one carries everything up to there.
    const float split01 = 2.0f * kPi * 6.0f / tiles[1];
    const float split12 = 2.0f * kPi * 6.0f / tiles[2];
    const float nyquist2 = 2.0f * kPi * 128.0f / tiles[2];
    return {CascadeBand{2.0f * kPi / tiles[0], split01}, CascadeBand{split01, split12}, CascadeBand{split12, nyquist2}};
}

std::vector<std::complex<float>> initial_spectrum(const WaveSpectrum& spectrum, std::uint32_t cascade,
                                                  std::uint32_t seed) {
    constexpr std::uint32_t n = WaveSpectrum::kSize;
    std::vector<std::complex<float>> h0(static_cast<std::size_t>(n) * n);
    const float tile = WaveSpectrum::kTiles[cascade];
    const CascadeBand band = cascade_bands()[cascade];
    const double dk = 2.0 * kPiD / tile;
    Pcg32 rng(seed, 0x9E3779B97F4A7C15ULL + cascade);
    for (std::uint32_t m = 0; m < n; ++m) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::complex<double> xi = gaussian_pair(rng);  // drawn for every cell: the field is seed-stable
            const float kx = wave_number(i, tile);
            const float kz = wave_number(m, tile);
            const float k = std::sqrt(kx * kx + kz * kz);
            if (k <= 0.0f || k < band.k_min || k >= band.k_max) {
                continue;
            }
            const float w = dispersion(k);
            const float dwdk = kGravity / (2.0f * w);
            // S(kx, kz) = S(w) dw/dk / k D(theta): the spectrum per unit wave-vector area.
            const double sk = static_cast<double>(jonswap(spectrum, w)) * dwdk / k *
                              directional_spread(spectrum, std::atan2(kz, kx));
            // The wave vector and its opposite each carry this much into the field (evaluate_cascade: h0(k) and conj(h0(-k))),
            // and xi's square is 2 on the mean: a quarter, so the sea's variance is the spectrum's. (By half, the sea stood
            // 1.4 times its wind's height.)
            const double amp = std::sqrt(sk * dk * dk / 4.0) * static_cast<double>(wave_shape(k));
            h0[static_cast<std::size_t>(m) * n + i] =
                std::complex<float>(static_cast<float>(xi.real() * amp), static_cast<float>(xi.imag() * amp));
        }
    }
    return h0;
}

CascadeConstants cascade_constants(const std::vector<std::complex<float>>& h0, std::uint32_t cascade) {
    constexpr std::uint32_t n = WaveSpectrum::kSize;
    CascadeConstants c;
    c.tile = WaveSpectrum::kTiles[cascade];
    double m0 = 0.0;
    double mk = 0.0;
    double slope = 0.0;
    std::array<double, 9> filtered{};
    for (std::uint32_t m = 0; m < n; ++m) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const double e = 2.0 * std::norm(h0[static_cast<std::size_t>(m) * n + i]);  // E|h~(k, t)|^2
            if (e == 0.0) {
                continue;
            }
            const double kx = wave_number(i, c.tile);
            const double kz = wave_number(m, c.tile);
            const double k2 = kx * kx + kz * kz;
            m0 += e;
            mk += std::sqrt(k2) * e;
            slope += k2 * e;
            const int ix = std::abs(static_cast<int>(i) - 128);
            const int iz = std::abs(static_cast<int>(m) - 128);
            for (int level = 1; level < 9; ++level) {
                const int nyq = 128 >> level;
                if (ix > nyq || iz > nyq) {
                    filtered[static_cast<std::size_t>(level)] += k2 * e;
                }
            }
        }
    }
    c.k_mean = m0 > 0.0 ? static_cast<float>(mk / m0) : 0.0f;
    c.significant_height = static_cast<float>(4.0 * std::sqrt(m0));
    c.slope_rms = static_cast<float>(std::sqrt(slope));
    for (std::size_t l = 0; l < filtered.size(); ++l) {
        c.filtered_slope_variance[l] = static_cast<float>(filtered[l]);
    }
    return c;
}

void stockham_radix4_inverse_256(std::array<std::complex<float>, 256>& data) noexcept {
    std::array<std::complex<float>, 256> a = data;
    std::array<std::complex<float>, 256> b{};
    for (std::uint32_t ns = 1; ns < 256; ns *= 4) {
        for (std::uint32_t j = 0; j < 64; ++j) {
            const float angle = 2.0f * kPi * static_cast<float>(j % ns) / static_cast<float>(ns * 4);
            std::complex<float> v[4];
            for (std::uint32_t r = 0; r < 4; ++r) {
                const float ar = angle * static_cast<float>(r);
                v[r] = a[j + r * 64] * std::complex<float>(std::cos(ar), std::sin(ar));
            }
            // The inverse radix-4 butterfly (e^{+2 pi i r m / 4}).
            const std::complex<float> a0 = v[0] + v[2];
            const std::complex<float> a1 = v[0] - v[2];
            const std::complex<float> a2 = v[1] + v[3];
            const std::complex<float> d = v[1] - v[3];
            const std::complex<float> a3(-d.imag(), d.real());  // i (v1 - v3)
            const std::uint32_t idx = (j / ns) * ns * 4 + (j % ns);
            b[idx] = a0 + a2;
            b[idx + ns] = a1 + a3;
            b[idx + 2 * ns] = a0 - a2;
            b[idx + 3 * ns] = a1 - a3;
        }
        a = b;
    }
    data = a;
}

CascadeField evaluate_cascade(const std::vector<std::complex<float>>& h0, float tile, float t, float choppiness) {
    constexpr std::uint32_t n = WaveSpectrum::kSize;
    using C = std::complex<float>;
    std::array<std::vector<C>, 4> fields;
    for (auto& f : fields) {
        f.assign(static_cast<std::size_t>(n) * n, C{});
    }
    for (std::uint32_t m = 0; m < n; ++m) {
        for (std::uint32_t i = 0; i < n; ++i) {
            const float kx = wave_number(i, tile);
            const float kz = wave_number(m, tile);
            const float k = std::sqrt(kx * kx + kz * kz);
            const std::size_t at = static_cast<std::size_t>(m) * n + i;
            if (k <= 0.0f) {
                continue;
            }
            const std::size_t neg = static_cast<std::size_t>((n - m) & (n - 1)) * n + ((n - i) & (n - 1));
            const float phase = wave_phase(k, t);
            const C e(std::cos(phase), std::sin(phase));
            const C h = h0[at] * e + std::conj(h0[neg]) * std::conj(e);
            const C i_unit(0.0f, 1.0f);
            const C dx = -i_unit * (kx / k) * h;
            const C dz = -i_unit * (kz / k) * h;
            const C hx = i_unit * kx * h;
            const C hz = i_unit * kz * h;
            const C dxx = (kx * kx / k) * h;
            const C dzz = (kz * kz / k) * h;
            const C dxz = (kx * kz / k) * h;
            fields[0][at] = dx + i_unit * h;
            fields[1][at] = dz + i_unit * hx;
            fields[2][at] = hz + i_unit * dxx;
            fields[3][at] = dzz + i_unit * dxz;
        }
    }
    // Rows (along x for each z), then columns, then (-1)^(x+z) for the centred spectrum.
    std::array<C, 256> line{};
    for (auto& f : fields) {
        for (std::uint32_t m = 0; m < n; ++m) {
            for (std::uint32_t i = 0; i < n; ++i) {
                line[i] = f[static_cast<std::size_t>(m) * n + i];
            }
            stockham_radix4_inverse_256(line);
            for (std::uint32_t x = 0; x < n; ++x) {
                f[static_cast<std::size_t>(m) * n + x] = line[x];
            }
        }
        for (std::uint32_t x = 0; x < n; ++x) {
            for (std::uint32_t m = 0; m < n; ++m) {
                line[m] = f[static_cast<std::size_t>(m) * n + x];
            }
            stockham_radix4_inverse_256(line);
            for (std::uint32_t z = 0; z < n; ++z) {
                const float sign = ((x + z) & 1u) != 0 ? -1.0f : 1.0f;
                f[static_cast<std::size_t>(z) * n + x] = line[z] * sign;
            }
        }
    }
    CascadeField out;
    out.displacement.resize(static_cast<std::size_t>(n) * n);
    out.slopes.resize(static_cast<std::size_t>(n) * n);
    const float l = choppiness;
    for (std::size_t p = 0; p < out.displacement.size(); ++p) {
        const float dx = fields[0][p].real();
        const float h = fields[0][p].imag();
        const float dz = fields[1][p].real();
        const float hx = fields[1][p].imag();
        const float hz = fields[2][p].real();
        const float dxx = fields[2][p].imag();
        const float dzz = fields[3][p].real();
        const float dxz = fields[3][p].imag();
        const float jac = (1.0f + l * dxx) * (1.0f + l * dzz) - (l * dxz) * (l * dxz);
        out.displacement[p] = {l * dx, h, l * dz, jac};
        out.slopes[p] = {hx, hz};
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------------------
// O3.

float wave_clock(double seconds) noexcept {
    const double within = std::fmod(seconds, kWaveLoopSeconds);
    return static_cast<float>(within < 0.0 ? within + kWaveLoopSeconds : within);
}

float wave_turns(float k) noexcept {
    return std::max(std::round(dispersion(k) * static_cast<float>(kWaveLoopSeconds) / (2.0f * kPi)), 1.0f);
}

float wave_phase(float k, float clock) noexcept {
    const float turned = wave_turns(k) * (clock / static_cast<float>(kWaveLoopSeconds));
    return 2.0f * kPi * (turned - std::floor(turned));
}

// ---------------------------------------------------------------------------------------------------------------
// T4.

float detail_cap(float anchor_distance, float depth, float open_cap) noexcept {
    const float near_cap = std::min(kDetailCapMax, kDetailCapDepth * std::max(depth, 0.0f));
    if (anchor_distance <= kPlayerZone) {
        return near_cap;
    }
    const float f = std::clamp((anchor_distance - kPlayerZone) / kPlayerZoneFade, 0.0f, 1.0f);
    if (open_cap > 0.0f) {
        return near_cap + (std::max(open_cap, near_cap) - near_cap) * f;
    }
    if (f >= 1.0f) {
        return -1.0f;  // the full spectrum
    }
    return near_cap / (1.0f - f);
}

Vec3 capped_detail(Vec3 displacement, float ripple, float cap, float h0_slope) noexcept {
    Vec3 d{displacement.x, displacement.y + ripple, displacement.z};
    if (cap < 0.0f) {
        return d;
    }
    const float side = std::sqrt(d.x * d.x + d.z * d.z);
    const float error = std::fabs(d.y) + std::max(h0_slope, 0.0f) * side;
    const float target = kWaterlineReserve * cap;
    float scale = 1.0f;
    if (error > target) {
        scale = target / error;
    }
    if (side * scale > cap) {
        scale = cap / side;
    }
    return d * scale;
}

float bowl_slope_bound(float clock, float share, float x, float z, float cap) noexcept {
    return length(bowl_gradient(clock, share, x, z)) + 0.5f * kBowlCurvature * std::max(cap, 0.0f);
}

// ---------------------------------------------------------------------------------------------------------------
// O4, T15.

float ripple_courant(float texel, float dt) noexcept { return kRippleSpeed * dt / texel; }

RippleGrid::RippleGrid(std::uint32_t n, float texel_units, Vec2 origin_world)
    : size(n), texel(texel_units), origin(origin_world), now(static_cast<std::size_t>(n) * n, 0.0f),
      before(static_cast<std::size_t>(n) * n, 0.0f), mask(static_cast<std::size_t>(n) * n, 0) {}

namespace {

bool under_tile(const IceStepMask& tiles, Vec2 p) {
    for (std::uint32_t i = 0; i < std::min(tiles.count, IceStepMask::kMaxTiles); ++i) {
        const IceStepTile& t = tiles.tiles[i];
        const float dx = p.x - t.position.x;
        const float dz = p.y - t.position.z;
        if (dx * dx + dz * dz <= t.radius * t.radius) {
            return true;
        }
    }
    return false;
}

Vec2 texel_centre(const RippleGrid& g, std::uint32_t x, std::uint32_t y) {
    return {g.origin.x + static_cast<float>(x) * g.texel, g.origin.y + static_cast<float>(y) * g.texel};
}

}  // namespace

float RippleGrid::energy_under(const IceStepMask& tiles) const noexcept {
    double e = 0.0;
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            if (under_tile(tiles, texel_centre(*this, x, y))) {
                const std::size_t i = static_cast<std::size_t>(y) * size + x;
                e += static_cast<double>(now[i]) * now[i] + static_cast<double>(now[i] - before[i]) * (now[i] - before[i]);
            }
        }
    }
    return static_cast<float>(e);
}

float RippleGrid::total_energy() const noexcept {
    double e = 0.0;
    for (std::size_t i = 0; i < now.size(); ++i) {
        e += static_cast<double>(now[i]) * now[i] + static_cast<double>(now[i] - before[i]) * (now[i] - before[i]);
    }
    return static_cast<float>(e);
}

void rasterize_ice_mask(RippleGrid& grid, const IceStepMask& tiles) noexcept {
    for (std::uint32_t y = 0; y < grid.size; ++y) {
        for (std::uint32_t x = 0; x < grid.size; ++x) {
            grid.mask[static_cast<std::size_t>(y) * grid.size + x] = under_tile(tiles, texel_centre(grid, x, y)) ? 1 : 0;
        }
    }
}

float ripple_damping(float dt, bool resting) noexcept {
    return 1.0f - std::exp(-(resting ? kRippleRestDampingRate : kRippleDampingRate) * dt);
}

void contact_ripples(Vec3 last, Vec3 now, float radius, std::vector<RippleInjector>& out) noexcept {
    const Vec3 way = now - last;
    const float gone = length(way);
    if (!(radius > 0.0f) || !(gone > 0.0f) || !(gone <= kContactJump)) {
        return;
    }
    const auto draft = [&](float y) {
        const float off = y / (1.5f * radius), in = std::max(1.0f - off * off, 0.0f);
        return kContactDraft * radius * in * in;
    };
    if (const float d = draft(last.y); d > 0.0f) {
        out.push_back({last, radius, d});
    }
    if (const float d = draft(now.y); d > 0.0f) {
        out.push_back({now, radius, -d});
    }
}

float plunge_height(float v0, float drop, float frequency) noexcept {
    // 4 units for a fall of 13 m, and never steeper than water stands: a wave of this frequency breaks past a k of 0.3.
    const float impact = std::sqrt(v0 * v0 + 2.0f * kGravity * std::max(drop, 0.0f));
    return std::min(0.0025f * impact, 0.3f * kRippleSpeed / frequency);
}

float plunge_strength(float v0, float drop, float width, std::uint32_t samples, float radius, float frequency, float step_seconds) noexcept {
    if (samples == 0u || !(width > 0.0f) || !(radius > 0.0f) || !(frequency > 0.0f)) {
        return 0.0f;
    }
    // A point adding s sin(wt) a step drives the surface by w s / dt; over a bump of radius r it answers with that over
    // (w^2 + (2 c / r)^2). Points closer than their bumps add up as the root of their number, their phases being chance.
    const float spread = 2.0f * kRippleSpeed / radius;
    const float together = std::sqrt(std::max(static_cast<float>(samples) * 2.0f * radius / width, 1.0f));
    return plunge_height(v0, drop, frequency) * step_seconds * (frequency * frequency + spread * spread) / (frequency * together);
}

void inject_ripples(RippleGrid& grid, const std::vector<RippleInjector>& injectors) noexcept {
    for (const RippleInjector& j : injectors) {
        const float r = std::max(j.radius, grid.texel);
        const int cx = static_cast<int>(std::lround((j.position.x - grid.origin.x) / grid.texel));
        const int cy = static_cast<int>(std::lround((j.position.z - grid.origin.y) / grid.texel));
        const int reach = static_cast<int>(std::ceil(r / grid.texel));
        for (int y = cy - reach; y <= cy + reach; ++y) {
            for (int x = cx - reach; x <= cx + reach; ++x) {
                if (x < 0 || y < 0 || x >= static_cast<int>(grid.size) || y >= static_cast<int>(grid.size)) {
                    continue;
                }
                const Vec2 p = texel_centre(grid, static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                const float d = std::sqrt((p.x - j.position.x) * (p.x - j.position.x) +
                                          (p.y - j.position.z) * (p.y - j.position.z));
                if (d >= r) {
                    continue;
                }
                const float c = std::cos(0.5f * kPi * d / r);
                const std::size_t i = static_cast<std::size_t>(y) * grid.size + static_cast<std::size_t>(x);
                grid.now[i] += j.strength * c * c;
                grid.before[i] += j.strength * c * c;
            }
        }
    }
    for (std::size_t i = 0; i < grid.now.size(); ++i) {
        if (grid.mask[i] != 0) {
            grid.now[i] = 0.0f;
            grid.before[i] = 0.0f;
        }
    }
}

void ripple_substep(RippleGrid& grid, float dt, bool use_mask) noexcept {
    const float courant = ripple_courant(grid.texel, dt);
    const float c2 = courant * courant;
    const float kept = 1.0f - ripple_damping(dt);
    const std::uint32_t n = grid.size;
    std::vector<float> next(grid.now.size(), 0.0f);
    const auto at = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= static_cast<int>(n) || y >= static_cast<int>(n)) {
            return 0.0f;  // the grid's edge: a fixed zero
        }
        return grid.now[static_cast<std::size_t>(y) * n + static_cast<std::size_t>(x)];
    };
    for (std::uint32_t y = 0; y < n; ++y) {
        for (std::uint32_t x = 0; x < n; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * n + x;
            if (use_mask && grid.mask[i] != 0) {
                next[i] = 0.0f;
                continue;
            }
            const int ix = static_cast<int>(x);
            const int iy = static_cast<int>(y);
            const float lap = at(ix - 1, iy) + at(ix + 1, iy) + at(ix, iy - 1) + at(ix, iy + 1) - 4.0f * grid.now[i];
            next[i] = grid.now[i] + (grid.now[i] - grid.before[i]) * kept + c2 * lap;
        }
    }
    grid.before = grid.now;
    grid.now = std::move(next);
}

}  // namespace galaxy::render::water
