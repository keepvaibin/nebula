// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The water's waves (audit 03 §5.3, §11.7 O2-O4): the gameplay height functions (W0, ported from the game, never fed
// back), the JONSWAP spectrum's initial field h~0 for the FFT cascades, the Stockham radix-4 transform the shader runs
// (here as its reference), the cascade stagger by wave period (O3, T17), the player-zone amplitude cap (T4), and the
// ripple simulation with its IceStep mask (O4, T15), each the CPU twin of its HLSL.

#include "galaxy/render/water/water_types.h"

#include <array>
#include <optional>
#include <complex>
#include <cstdint>
#include <span>
#include <vector>

namespace galaxy::render::water {

// ---------------------------------------------------------------------------------------------------------------
// W0: the gameplay height functions, from the game's own constants.

// The long swell under a bowl of sea's wind waves. The game has only OceanBowlPoint::calcHeightStatic: two sines, 30 and 40 high, that
// both turn 0.04 a game step. It was the console's whole sea; laid under a full spectrum it stood 1.1 Marios from trough to crest (a
// significant height of 180 units, the spectrum's 26), carried 97 % of the waves' energy and came back the same every 2.6 s. A bowl is a
// sheltered sea: what reaches it from outside is low and long. Six waves of 10 to 33 m, each at the speed deep water
// carries its length, no two in step: 14 units of significant height together, and no moment of them returns in a minute. They come
// from every side (41, 128, 333, 196, 74 and 287 degrees, no two more than 159 apart, so none stands against another): a bowl's
// sea is met from all round, and one heading for all six made them march across it in rows (to 12-20). The game
// keeps its own height for Mario's slow bob (MarioSwim mSurfaceOffset); where he meets the water is the still plane, in both.
struct SwellWave {
    float kx = 0.0f, kz = 0.0f;   // its wave vector over the world's x and z
    float height = 0.0f;          // units
    float turns = 0.0f;           // in kWaveLoopSeconds, whole
};
inline constexpr std::array<SwellWave, 6> kSwell{{
    {0.0031396f, 0.0027537f, 2.9f, 82.0f},
    {-0.0032360f, 0.0041417f, 2.5f, 93.0f},
    {0.0058929f, -0.0030026f, 2.2f, 104.0f},
    {-0.0080047f, -0.0022953f, 1.7f, 116.0f},
    {0.0029084f, 0.0101431f, 1.2f, 131.0f},
    {0.0038861f, -0.0127107f, 0.9f, 147.0f},
}};
// Every height above by kSwellScale (gold7: at 1 the swell rose 1 to 3 cm over 10 to 33 m and was not seen). What the eye takes
// for a hill of water is its slope: at this scale the six together stand up to 24 units, and over 470 to 1500 units each (gold6's
// were 1040 to 3310) they slope 5 % on the mean, hills and hollows that a player on the shore sees roll in under the wind's
// waves. water_common.hlsli has the same.
inline constexpr float kSwellScale = 2.1f;
inline constexpr float kSwellMost = 11.4f * kSwellScale;   // every wave's crest at one place
// Its rise at the world's x and z, at the waves' clock (wave_clock), times `share`.
[[nodiscard]] float bowl_height(float clock, float share, float x, float z) noexcept;
// Its gradient (d/dx, d/dz), for the waterline bound of the cap (T4).
[[nodiscard]] Vec2 bowl_gradient(float clock, float share, float x, float z) noexcept;
// A bowl's share of its swell `off` units from its middle: whole kBowlRimFade units inside its rim, none at it
// (OceanBowl::resetPoint, sPointWaveRateDistMax).
inline constexpr float kBowlRimFade = 500.0f;
[[nodiscard]] float bowl_rate(float off, float radius) noexcept;
// WaterPoint::calcHeight (WaterPoint.cpp): rate * (h1 sin(t1 + 0.003 across + 0.0003 along) + h2 sin(t2 + 0.0025 along)).
// OceanRing's banks: what they leave of its waves `across` from the rail, `bank` from the rail to its bank (0: no bank): none on
// it, the whole a third of the way in (water_common.hlsli ring_bank).
inline constexpr float kRingEdge = 2.0f / 7.0f;
[[nodiscard]] float ring_bank(float across, float bank) noexcept;
// How far off its bank is goes to the shaders with the still surface's normal, as its length (water_common.hlsli ring_bank_of).
inline constexpr float kRingBankShare = 1e-4f;
[[nodiscard]] Vec3 ring_normal(Vec3 normal, float bank) noexcept;
inline constexpr std::array<float, 2> kRingTurns{0.0003f, 0.0025f};   // its two waves' turn a unit along, the game's
[[nodiscard]] float ring_height(float theta1, float theta2, float height1, float height2, float across, float along,
                                float rate, std::array<float, 2> turns = kRingTurns) noexcept;
// Those of a channel `length` units round that closes on itself (0: one with two ends, the game's): the nearest that go round it a
// whole number of times, so its waves meet where its ends do. The game's count along `game_length`.
[[nodiscard]] std::array<float, 2> ring_turns(float length, float game_length) noexcept;
// What stands of a ring's waves away from Mario (water_common.hlsli ring_share).
inline constexpr float kRingNear = 3000.0f, kRingFar = 6000.0f, kRingNarrow = 900.0f, kRingWide = 1800.0f, kRingNarrowShare = 0.35f;
[[nodiscard]] float ring_share(float bank, float level, float away) noexcept;
// A channel's rail between the rows the light has of it, as the curve it is (water_common.hlsli rail_way, rail_curve).
[[nodiscard]] Vec3 rail_way(Vec3 before, Vec3 after) noexcept;
[[nodiscard]] Vec3 rail_curve(Vec3 from, Vec3 to, Vec3 way_from, Vec3 way_to, float share, Vec3& way) noexcept;
// Where `at` stands by the rail through `rows` (each a place on it, in order; `closed`: the last is the first again), as the light
// finds it (rt_sea.hlsli sea_rail): the nearest of the stretches `first` on (`every`: of all; else from it on while each next is as near),
// its share of it, how far along the straight lines that is, the rail's place there and the way it runs.
struct RailSpot {
    std::uint32_t stretch = 0u;
    float share = 0.0f;
    float along = 0.0f;
    Vec3 place{}, way{};
};
[[nodiscard]] RailSpot rail_spot(std::span<const Vec3> rows, std::span<const float> along, bool closed, Vec3 at, std::uint32_t first = 0u,
                                 bool every = true) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// The spectrum (Tessendorf 2001; JONSWAP, Hasselmann et al. 1973; Mitsuyasu spreading).

// The angular frequency of a wave number in deep water and in depth d: w^2 = g k tanh(k d).
[[nodiscard]] float dispersion(float k, float depth = 1.0e9f) noexcept;
// S(w) of JONSWAP for the spectrum's wind and fetch (units^2 s).
[[nodiscard]] float jonswap(const WaveSpectrum& spectrum, float omega) noexcept;
// The directional spread D(theta) (normalised over [-pi, pi]): a sea of several headings, not one. The wind's own lobe takes
// kSpreadOwn of the energy at a spreading of at most kSpreadMost (cos^2s(theta / 2)), a cross sea kSpreadCross (half each side,
// kSpreadCrossTurn off the wind) and a soft sea from behind kSpreadBehind, each lobe normalised, so their sum is too. The
// cooked spreading (8: cos^16, 0.4 % of the peak at a right angle, none from behind) made the cascades rows of parallel bars
// that marched one way (to 12-20); the pak keeps it, the runtime softens it. At 2.4 and 0.76 / 0.18 / 0.06 the crests still ran long
// and side by side: from a shore Beach Bowl's bay was ruled with parallel lines. A lobe this wide makes crests about as long as
// the waves are apart. (An even waffle, as gold6 had of it, comes of two equal copies at one size: water_common.hlsli kSeaShare.)
inline constexpr float kSpreadMost = 1.35f;
inline constexpr float kSpreadOwn = 0.62f, kSpreadCross = 0.28f, kSpreadBehind = 0.10f;
inline constexpr float kSpreadCrossTurn = 1.30899694f;   // 75 degrees
[[nodiscard]] float directional_spread(const WaveSpectrum& spectrum, float theta) noexcept;
// One lobe: cos^2s(d / 2) normalised over [-pi, pi], d wrapped there.
[[nodiscard]] float spread_lobe(float spread, float d) noexcept;
// The spectrum's shape over its wind's (gold6 playtest: the owner asked for fewer waves on Beach Bowl, larger ones with a few
// smaller between). What is seen of a sea is its slope, and the slope sits in its short waves. Three sizes of wave:
//   longer than kLongWaveFrom: the peak's own, kLongWaveGain of their height. Both cooked winds have theirs there (900 over
//     300000 units: 546; a lagoon's 600 over 150000: 263, which gold6's 400 left out, so Beach Bowl lay flat);
//   kMidWaveFrom to kMidWaveTo: the busy chop between, kMidWaveShare of it;
//   shorter than kShortWaveFrom: the wind's fine ripples, kShortWaveShare. At gold6's 0.2 the water read as gel.
// Between two sizes the scale eases from one to the other (smoothstep in the wave number's log). Every stage's spectrum.
inline constexpr float kLongWaveGain = 2.1f;
inline constexpr float kLongWaveFrom = 262.0f;    // units of wavelength
inline constexpr float kMidWaveShare = 0.4f;
inline constexpr float kMidWaveFrom = 165.0f, kMidWaveTo = 110.0f;   // units of wavelength
inline constexpr float kShortWaveShare = 0.5f;
inline constexpr float kShortWaveFrom = 70.0f;    // units of wavelength
[[nodiscard]] float wave_shape(float k) noexcept;

// The band of wave numbers a cascade carries, so no energy is counted twice: cascade 0 from its tile's fundamental up
// to cascade 1's band start, and so on; the last up to its Nyquist.
struct CascadeBand {
    float k_min = 0.0f;
    float k_max = 0.0f;
};
[[nodiscard]] std::array<CascadeBand, 3> cascade_bands() noexcept;

// h~0(k) of one cascade, 256 x 256, row-major (index = kz * 256 + kx, k = 2 pi (n - 128) / L), complex FP32
// (the "h~0 kept in FP32" of O2). Deterministic from the seed (Box-Muller over PCG32).
[[nodiscard]] std::vector<std::complex<float>> initial_spectrum(const WaveSpectrum& spectrum, std::uint32_t cascade,
                                                                std::uint32_t seed);

// The cascade constants the shaders read: its tile, the energy-weighted wave number (for tanh(k d), §5.3), the
// significant height (4 sqrt(m0)), the steepest slope's RMS, and the slope variance each mip level filters out
// (LEAN roughness, §5.3 anti-aliasing).
struct CascadeConstants {
    float tile = 0.0f;
    float k_mean = 0.0f;
    float significant_height = 0.0f;
    float slope_rms = 0.0f;
    std::array<float, 9> filtered_slope_variance{};  // mip 0..8 of 256
};
[[nodiscard]] CascadeConstants cascade_constants(const std::vector<std::complex<float>>& h0, std::uint32_t cascade);

// The shader's transform (water_fft_batched.hlsl): the inverse DFT of 256 points by Stockham radix 4, four stages,
// 64 "threads" of 4 points each, autosorting (no bit reversal). out[x] = sum_k in[k] e^{+2 pi i k x / 256}.
void stockham_radix4_inverse_256(std::array<std::complex<float>, 256>& data) noexcept;

// The field of one cascade at time t on the 256^2 grid, as the shader's two passes leave it: displacement (Dx * lambda,
// h, Dz * lambda, Jacobian) and slopes (dh/dx, dh/dz). The packing of O2 (Dx + i h, Dz + i dh/dx, dh/dz + i dDx/dx,
// dDz/dz + i dDx/dz): four complex transforms for eight real fields.
struct CascadeField {
    std::vector<std::array<float, 4>> displacement;
    std::vector<std::array<float, 2>> slopes;
};
[[nodiscard]] CascadeField evaluate_cascade(const std::vector<std::complex<float>>& h0, float tile, float t,
                                            float choppiness);

// ---------------------------------------------------------------------------------------------------------------
// The waves' clock. Every wave turns a whole number of times in kWaveLoopSeconds (its frequency moved by 0.7 % at most, the
// longest's; a short one's by far less), so the sea at the loop's end is the sea at its start and a clock held within the loop
// never jumps, and keeps its precision however long the stage is played.

inline constexpr double kWaveLoopSeconds = 256.0;
// The clock within the loop.
[[nodiscard]] float wave_clock(double seconds) noexcept;
// How many times a wave of wave number k turns in the loop, and its phase (radians) at a clock within it.
[[nodiscard]] float wave_turns(float k) noexcept;
[[nodiscard]] float wave_phase(float k, float clock) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// T4: the player-zone detail cap.

inline constexpr float kPlayerZone = 600.0f;       // units around Mario and every floater
inline constexpr float kPlayerZoneFade = 600.0f;   // the fade to the full spectrum beyond
inline constexpr float kDetailCapMax = 12.0f;      // units
inline constexpr float kDetailCapDepth = 0.2f;     // x the water depth

// The cap at a point: min(12, 0.2 d) within 600 units of the nearest anchor, rising to `open_cap` (0: none) over the
// next 600. Returns a negative value for no cap.
[[nodiscard]] float detail_cap(float anchor_distance, float depth, float open_cap = 0.0f) noexcept;

// The detail (FFT displacement + ripple height) as the shader caps it: one scale for the whole vector, so the shape is
// kept, chosen so the waterline error |Dy| + s |Dxz| is within kWaterlineReserve x the cap and the sideways shift
// |Dxz| within the cap, where s is the gameplay surface's slope bound at the point (bowl_slope_bound). The reserve is
// the mesh's own error: ring 0's triangles (6.25 units) interpolate the curved gameplay surface within 0.01 units.
inline constexpr float kWaterlineReserve = 0.995f;
[[nodiscard]] Vec3 capped_detail(Vec3 displacement, float ripple, float cap, float h0_slope) noexcept;
// The bowl's slope bound for the cap: |grad h0| plus half its curvature bound times the cap, so the
// waterline error stays within the cap to second order for any sideways shift up to the cap.
inline constexpr float kBowlCurvature = 1.42e-3f;  // kSwell: each height by its wave number squared, summed (1.32e-3 at kSwellScale 2.1)
[[nodiscard]] float bowl_slope_bound(float clock, float share, float x, float z, float cap) noexcept;

// ---------------------------------------------------------------------------------------------------------------
// O4: the ripple simulation, and its IceStep mask (T15).

inline constexpr std::uint32_t kRippleSize = 512;
inline constexpr float kRippleTexel = 4.0f;    // units (2048 across)
inline constexpr float kWakeTexel = 16.0f;     // units (8192 across)
inline constexpr std::uint32_t kRippleSubsteps = 2;
inline constexpr float kRippleSpeed = 160.0f;  // units/s
inline constexpr float kRippleDampingRate = 1.44f;      // the share of a ripple's motion lost a second
inline constexpr float kRippleRestDampingRate = 4.8f;   // while they come to rest with no one near: 1/1300 left after 3 s
[[nodiscard]] float ripple_damping(float dt, bool resting = false) noexcept;   // over one substep of dt seconds
// What a body moving through the surface does to the ripple grids in a game step: it presses the water down by its draft, so a
// step lifts the water where it was (`last`) by the draft it had there and presses it down where it is (`now`). No water is
// made, a body at rest does nothing, and the same way gone in more steps presses the same. Both are its middle on the grids'
// plane (x side, y over the surface, z front); a draft is 0.3 of the radius at the surface, none from 1.5 radii off it. A body
// that went over kContactJump in the step was put there by the game (a pipe, a respawn): no stroke.
inline constexpr float kContactDraft = 0.3f;
inline constexpr float kContactJump = 100.0f;   // units a game step
void contact_ripples(Vec3 last, Vec3 now, float radius, std::vector<RippleInjector>& out) noexcept;
// The height each of a fall's `samples` plunge points adds in a step, for a chop of plunge_height at its foot: a fall `drop`
// high with speed `v0` at its lip, over `width`, the points swinging at `frequency` (radians/s) over `radius`.
[[nodiscard]] float plunge_height(float v0, float drop, float frequency) noexcept;
[[nodiscard]] float plunge_strength(float v0, float drop, float width, std::uint32_t samples, float radius, float frequency, float step_seconds) noexcept;
inline constexpr std::uint32_t kRippleTile = 16;
inline constexpr std::uint32_t kRippleHalo = 2;   // one texel per fused substep

// The Courant number of a grid: c dt / dx. The wave equation is stable below 1/sqrt(2).
[[nodiscard]] float ripple_courant(float texel, float dt) noexcept;

// The grid the shader runs, on the CPU: heights now and one substep before (the RG16F state), player-centred.
struct RippleGrid {
    std::uint32_t size = 0;
    float texel = kRippleTexel;
    Vec2 origin{};                  // world (x, z) of texel (0, 0)'s centre
    std::vector<float> now;
    std::vector<float> before;
    std::vector<std::uint8_t> mask; // 1: held at zero (an IceStep tile's footprint)

    RippleGrid(std::uint32_t n, float texel_units, Vec2 origin_world);
    [[nodiscard]] float energy_under(const IceStepMask& tiles) const noexcept;
    [[nodiscard]] float total_energy() const noexcept;
};

// Writes the footprints of the live tiles into the grid's mask (the shader evaluates the same test per texel).
void rasterize_ice_mask(RippleGrid& grid, const IceStepMask& tiles) noexcept;
// Adds the injectors' bumps (a smooth cos^2 of the injector's radius): the surface moved, not given a speed.
void inject_ripples(RippleGrid& grid, const std::vector<RippleInjector>& injectors) noexcept;
// One substep of the damped wave equation, the mask a fixed zero boundary (water_ripple_fused.hlsl ripple_substep).
void ripple_substep(RippleGrid& grid, float dt, bool use_mask = true) noexcept;

}  // namespace galaxy::render::water
