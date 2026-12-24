// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The water's GPU pass (water_gpu_pass.h): the stage's pak, the program table, the constant blocks and the recording.

#include "galaxy/render/water/water_gpu_pass.h"
#include "galaxy/render/water/water_plan.h"

#include "galaxy/render/water/water_waves.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>

namespace galaxy::render::water {

std::string stage_pak_path(std::string_view stage, bool mobile) {
    std::string path(kFluidFolder);
    path += '/';
    path += stage;
    path += mobile ? "/FluidMobile.nfld" : "/Fluid.nfld";
    return path;
}

// ---- The stage.

PakError WaterGpuStage::load(std::span<const std::byte> nfld) {
    clear();
    blob_.resize((nfld.size() + kNfldAlign - 1u) / kNfldAlign);
    if (!nfld.empty()) {
        std::memcpy(blob_.data(), nfld.data(), nfld.size());
    }
    const PakError error = load_water_pak(std::span<const std::byte>(reinterpret_cast<const std::byte*>(blob_.data()), nfld.size()), data_);
    if (error != PakError::None) {
        clear();
        return error;
    }
    medium_ = rt_water_medium(data_);
    waves_ = stage_waves(data_);
    const std::vector<std::array<float, 4>> texels = rt_fall_texels(data_);
    falls_ = static_cast<std::uint32_t>(texels.size() / kRtFallTexels);
    falls_bytes_.resize(texels.size() * kFallTexelBytes);
    if (!texels.empty()) {
        std::memcpy(falls_bytes_.data(), texels.data(), falls_bytes_.size());
    }
    loaded_ = true;
    return PakError::None;
}

void WaterGpuStage::clear() noexcept {
    data_ = WaterStageData{};
    medium_ = RtWaterMedium{};
    waves_ = WaterWaves{};
    falls_ = 0u;
    falls_bytes_.clear();
    blob_.clear();
    loaded_ = false;
}

// ---- The programs: each file's bindings, as its register declarations give them.

namespace {

constexpr std::uint32_t kFftSize = WaveSpectrum::kSize;   // 256
constexpr std::uint32_t kCascades = static_cast<std::uint32_t>(WaveSpectrum::kTiles.size());
constexpr float kChoppiness = 0.8f;                       // water_common.hlsli kChoppiness
// How far the crests draw the water together, over the cook's 0.8: 1.28 on an open sea, peaked crests and broad troughs. Past
// kChoppinessMost the sea would fold over itself (water_tests.cpp test_choppiness).
constexpr float kChoppinessGain = 1.6f, kChoppinessMost = 1.45f;

}  // namespace

WaterWaves stage_waves(const WaterStageData& data, std::uint32_t seed) {
    // The stage's first body with waves: the cascades are the stage's, each body takes its share.
    std::uint32_t spectral = 0u;
    for (std::uint32_t i = 0; i < data.bodies().size(); ++i) {
        if (data.body_desc(i).waves > 0.0f) {
            spectral = i;
            break;
        }
    }
    const WaveSpectrum spectrum = data.bodies().empty() ? WaveSpectrum{} : data.spectrum(spectral);
    WaterWaves out;
    // The cook gives the open sea's choppiness by the body's share of its waves; every shader takes the shift by that share again
    // (sea_heights), so it comes out here: twice, a lagoon at 0.45 kept a fifth of the open sea's and its crests stayed round.
    const float share = spectral < data.bodies().size() ? data.bodies()[spectral].waves : 1.0f;  // the cook's own share, which its choppiness holds
    const float cooked = spectrum.choppiness > 0.0f ? spectrum.choppiness / (share > 0.0f ? share : 1.0f) : kChoppiness;
    // Less than nothing: the transform's shift is -i k/|k| h~(k) under e^{+i k x} (water_fft_batched.hlsl), which runs away from a
    // crest. By a positive share the crests spread out, round, and the troughs were drawn to peaks.
    out.choppiness = -std::min(cooked * kChoppinessGain, kChoppinessMost);
    out.texels.resize(static_cast<std::size_t>(kFftSize) * kFftSize * kCascades * 4u);
    for (std::uint32_t c = 0; c < kCascades; ++c) {
        const std::vector<std::complex<float>> h0 = initial_spectrum(spectrum, c, seed);
        out.cascades[c] = cascade_constants(h0, c);
        for (std::uint32_t m = 0; m < kFftSize; ++m) {
            for (std::uint32_t n = 0; n < kFftSize; ++n) {
                // (h0(k), conj(h0(-k))): water_fft_batched.hlsl's h0.xy and h0.zw.
                const std::uint32_t mm = (kFftSize - m) % kFftSize, nn = (kFftSize - n) % kFftSize;
                const std::complex<float> a = h0[static_cast<std::size_t>(m) * kFftSize + n];
                const std::complex<float> b = std::conj(h0[static_cast<std::size_t>(mm) * kFftSize + nn]);
                float* t = &out.texels[((static_cast<std::size_t>(c) * kFftSize + m) * kFftSize + n) * 4u];
                t[0] = a.real();
                t[1] = a.imag();
                t[2] = b.real();
                t[3] = b.imag();
            }
        }
    }
    return out;
}

namespace {

using B = WaterBinding;
using K = WaterBind;
using D = WaterDim;
using S = WaterSampler;

constexpr WaterBinding kFftBindings[] = {
    {K::Constants, 0, 0, 1, "g_fft"},
    {K::Texture, 0, 0, 1, "g_h0", D::Tex2DArray},
    {K::RwTexture, 0, 0, 1, "g_rows", D::Tex2DArray},
    {K::RwTexture, 1, 0, 1, "g_displacement", D::Tex2DArray},
    {K::RwTexture, 2, 0, 1, "g_slopes", D::Tex2DArray},
    {K::Texture, 1, 0, 1, "g_displacement_read", D::Tex2DArray},
    {K::Texture, 2, 0, 1, "g_slopes_read", D::Tex2DArray},
    {K::RwTexture, 3, 0, kFftMips - 1u, "g_displacement_mips", D::Tex2DArray},
    {K::RwTexture, 11, 0, kFftMips - 1u, "g_slopes_mips", D::Tex2DArray},
    {K::RwBuffer, 19, 0, 1, "g_spd"},
};
constexpr WaterBinding kRippleBindings[] = {
    {K::Constants, 0, 0, 1, "g_ripple"},
    {K::Texture, 0, 0, 1, "g_state_read", D::Tex2DArray},
    {K::Buffer, 1, 0, 1, "g_splashes", D::None, S::None, 32u},
    {K::RwTexture, 0, 0, 1, "g_state_write", D::Tex2DArray},
    {K::RwTexture, 1, 0, 1, "g_shade", D::Tex2DArray},
};
constexpr WaterBinding kDisplaceBindings[] = {
    {K::Constants, 0, 0, 1, "g_displace"},
    {K::Buffer, 0, 0, 1, "g_clip", D::None, S::None, 24u},
    {K::Buffer, 0, 1, 1, "g_surface", D::None, S::None, 32u},
    {K::Texture, 1, 0, 1, "g_cascade_displacement", D::Tex2DArray},
    {K::Texture, 2, 0, 1, "g_cascade_slopes", D::Tex2DArray},
    {K::Texture, 3, 0, 1, "g_depth", D::Tex2D},
    {K::Texture, 4, 0, 1, "g_ripple_shade", D::Tex2DArray},
    {K::Sampler, 0, 0, 1, "g_wrap", D::None, S::Wrap},
    {K::RwBuffer, 0, 0, 1, "g_out", D::None, S::None, 32u},
    {K::Constants, 1, 0, 1, "g_gather"},
    {K::Buffer, 5, 0, 1, "g_slot_corners", D::None, S::None, 4u},
    {K::Buffer, 6, 0, 1, "g_displaced", D::None, S::None, 32u},
    {K::RwBuffer, 1, 0, 1, "g_blas_vertices"},
};
constexpr WaterBinding kRibbonBindings[] = {
    {K::Constants, 0, 0, 1, "g_ribbon"},
    {K::RwBuffer, 0, 0, 1, "g_splashes", D::None, S::None, 32u},
};

constexpr std::uint32_t kFftLayout = 0, kRippleLayout = 1, kDisplaceLayout = 2, kRibbonLayout = 3;
const WaterLayout kLayouts[] = {
    {"water_fft_batched.hlsl", kFftBindings},
    {"water_ripple_fused.hlsl", kRippleBindings},
    {"water_displace_clipmap.hlsl", kDisplaceBindings},
    {"waterfall_ribbon.hlsl", kRibbonBindings},
};
static_assert(std::size(kDisplaceBindings) <= kWaterBindingsMost);

constexpr const char* kUsesFftRows[] = {"g_fft", "g_h0", "g_rows"};
constexpr const char* kUsesFftColumns[] = {"g_fft", "g_rows", "g_displacement", "g_slopes"};
constexpr const char* kUsesFftMips[] = {"g_fft", "g_displacement_read", "g_slopes_read", "g_displacement_mips", "g_slopes_mips", "g_spd"};
constexpr const char* kUsesRipple[] = {"g_ripple", "g_state_read", "g_splashes", "g_state_write", "g_shade"};
constexpr const char* kUsesDisplaceClipmap[] = {"g_displace",     "g_clip",  "g_cascade_displacement", "g_cascade_slopes",
                                                "g_depth",        "g_ripple_shade", "g_wrap",          "g_out"};
constexpr const char* kUsesDisplaceSurface[] = {"g_displace",       "g_surface", "g_cascade_displacement", "g_cascade_slopes",
                                                "g_ripple_shade",   "g_wrap",    "g_out"};
constexpr const char* kUsesGather[] = {"g_gather", "g_slot_corners", "g_displaced", "g_blas_vertices"};
constexpr const char* kUsesRibbonPlunge[] = {"g_ribbon", "g_splashes"};
const WaterProgramDesc kPrograms[kWaterPrograms] = {
    {WaterProgram::FftRows, kFftLayout, "fft_rows", "water_fft_rows", {64, 1, 1}, kUsesFftRows},
    {WaterProgram::FftColumns, kFftLayout, "fft_columns", "water_fft_columns", {64, 1, 1}, kUsesFftColumns},
    {WaterProgram::FftMips, kFftLayout, "fft_mips", "water_fft_mips", {256, 1, 1}, kUsesFftMips},
    {WaterProgram::RippleFused, kRippleLayout, "ripple_fused", "water_ripple_fused", {16, 16, 1}, kUsesRipple},
    {WaterProgram::DisplaceClipmap, kDisplaceLayout, "displace_clipmap", "water_displace_clipmap", {64, 1, 1}, kUsesDisplaceClipmap},
    {WaterProgram::DisplaceSurface, kDisplaceLayout, "displace_surface", "water_displace_surface", {64, 1, 1}, kUsesDisplaceSurface},
    {WaterProgram::GatherBlas, kDisplaceLayout, "gather_blas", "water_gather_blas", {64, 1, 1}, kUsesGather},
    {WaterProgram::RibbonPlunge, kRibbonLayout, "ribbon_plunge", "water_ribbon_plunge", {64, 1, 1}, kUsesRibbonPlunge},
};

void put3(float (&out)[3], Vec3 v) noexcept {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
}
template <class T>
std::vector<std::uint8_t> bytes_of(const T& value) {
    std::vector<std::uint8_t> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}
template <typename T>
std::span<const std::uint8_t> bytes_of_list(const std::vector<T>& list) noexcept {
    return {reinterpret_cast<const std::uint8_t*>(list.data()), list.size() * sizeof(T)};
}
std::uint32_t pack_size(std::uint32_t w, std::uint32_t h) noexcept { return (w & 0xFFFFu) | (h << 16u); }
std::int32_t snap_origin(float centre, float texel) noexcept {
    return static_cast<std::int32_t>(std::floor(centre / texel)) - static_cast<std::int32_t>(kRippleSize / 2u);
}
// The single-scattering albedo of a medium (near white for clear water).

}  // namespace

std::span<const WaterLayout> water_layouts() noexcept { return kLayouts; }

const WaterProgramDesc& water_program(WaterProgram program) noexcept {
    const auto i = static_cast<std::uint32_t>(program);
    return kPrograms[i < kWaterPrograms ? i : 0u];
}

const WaterLayout& water_layout_of(WaterProgram program) noexcept { return kLayouts[water_program(program).layout]; }

std::optional<std::uint32_t> water_binding(WaterProgram program, std::string_view name) noexcept {
    const WaterLayout& layout = water_layout_of(program);
    for (std::uint32_t i = 0; i < layout.bindings.size(); ++i) {
        if (name == layout.bindings[i].name) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<WaterProgram> water_program_of(WaterPass pass) noexcept {
    switch (pass) {
    case WaterPass::FftRows: return WaterProgram::FftRows;
    case WaterPass::FftColumns: return WaterProgram::FftColumns;
    case WaterPass::FftMips: return WaterProgram::FftMips;
    case WaterPass::RippleFused: return WaterProgram::RippleFused;
    case WaterPass::DisplaceClipmap: return WaterProgram::DisplaceClipmap;
    case WaterPass::DisplaceSurface: return WaterProgram::DisplaceSurface;
    case WaterPass::BlasGather: return WaterProgram::GatherBlas;
    case WaterPass::BlasRefit: return std::nullopt;
    case WaterPass::RibbonPlunge: return WaterProgram::RibbonPlunge;
    }
    return std::nullopt;
}

std::uint32_t water_constants_size(std::string_view s) noexcept {
    struct Row {
        std::string_view name;
        std::uint32_t size;
    };
    static constexpr Row kRows[] = {
        {"DepthFieldView", sizeof(DepthFieldViewC)},   {"RippleView", sizeof(RippleViewC)},
        {"FftConstants", sizeof(FftConstantsC)},       {"RippleGridConstants", sizeof(RippleGridConstantsC)},
        {"RippleConstants", sizeof(RippleConstantsC)}, {"DisplaceConstants", sizeof(DisplaceConstantsC)},
        {"GatherConstants", sizeof(GatherConstantsC)}, {"RibbonConstants", sizeof(RibbonConstantsC)},
        {"SeaField", sizeof(SeaFieldC)},               {"SeaBody", sizeof(SeaBodyC)},
    };
    for (const Row& r : kRows) {
        if (r.name == s) {
            return r.size;
        }
    }
    return 0u;
}

std::uint32_t water_format_bytes(WaterFormat format) noexcept {
    switch (format) {
    case WaterFormat::Rgba16f: return 8u;
    case WaterFormat::Rg16f: return 4u;
    case WaterFormat::Rg32f: return 8u;
    case WaterFormat::R32ui: return 4u;
    case WaterFormat::Rgba32f: return 16u;
    case WaterFormat::R16ui: return 2u;
    }
    return 4u;
}

// ---- The pass.

WaterHandle WaterGpuPass::resource(WaterResource r, std::uint32_t buffer) const noexcept {
    const auto i = static_cast<std::size_t>(r);
    return i < resources_.size() && buffer < 2u ? resources_[i][buffer] : kNoWaterHandle;
}

bool WaterGpuPass::begin_stage(WaterGpuDevice& device, const WaterGpuStage& stage) {
    beginning_ = {};
    return begin_stage_some(device, stage, nullptr) == Begun::Ready;
}

WaterGpuPass::Begun WaterGpuPass::begin_stage_some(WaterGpuDevice& device, const WaterGpuStage& stage,
                                                   const std::chrono::steady_clock::time_point* until) {
    if (beginning_.stage != &stage) {
        end_stage(device);
        if (!stage.loaded()) {
            return Begun::Refused;
        }
        for (auto& pair : resources_) {
            pair = {kNoWaterHandle, kNoWaterHandle};
        }
        bodies_.assign(stage.data().bodies().size(), Body{});
        beginning_.stage = &stage;
    }
    bool ok = true;
    const auto image = [&](WaterImageDesc desc) {
        const WaterHandle h = device.make_image(desc);
        ok = ok && h != kNoWaterHandle;
        return h;
    };
    const WaterStageData& data = stage.data();
    const auto bodies = static_cast<std::uint32_t>(bodies_.size());
    auto& beds = beginning_.beds;

    // One thing a turn, in this order: the stand-in, the falls' table, each body, the beds they gathered, the waves' spectrum, the
    // images it turns into, the simulation's five pairs by halves.
    const std::uint32_t after_bodies = 2u + bodies;
    const std::uint32_t pairs_from = after_bodies + 3u, turns = pairs_from + 10u;
    for (bool any = false; beginning_.next < turns && ok; ++beginning_.next, any = true) {
        if (any && until != nullptr && std::chrono::steady_clock::now() >= *until) {
            return Begun::More;
        }
        const std::uint32_t turn = beginning_.next;
        if (turn == 0u) {
            // The stand-in for a field the stage has none of.
            {
                const std::uint16_t deep = 0xFFFFu;  // water_common.hlsli kDepthDeep
                WaterImageDesc d;
                d.format = WaterFormat::R16ui;
                d.width = d.height = 1u;
                d.name = "Nebula Water No Field";
                no_depth_ = device.make_filled_image(d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(&deep), sizeof deep));
                ok = ok && no_depth_ != kNoWaterHandle;
            }

        } else if (turn == 1u) {
            // The falls' table: the clear layer's t8.
            if (stage.falls() > 0u) {
                WaterImageDesc d;
                d.format = WaterFormat::Rgba32f;
                d.width = static_cast<std::uint32_t>(kRtFallTexels);
                d.height = stage.falls();
                d.name = "Nebula Water Falls";
                falls_ = device.make_filled_image(d, stage.falls_texels());
                ok = ok && falls_ != kNoWaterHandle;
            }

        } else if (turn < after_bodies) {
            // The bodies: their frames, media, depth fields and falls.
            const std::uint32_t i = turn - 2u;
            Body& b = bodies_[i];
            const NfldBody& raw = data.bodies()[i];
            b.desc = data.body_desc(i);
            b.rise = kWaterRises * body_amplitude(b.desc, stage.waves().cascades) + kWaterStirred;
            b.fall = (raw.flags & kNfldBodyFall) != 0u;
            if (b.fall) {
                b.ribbon = data.fall_desc(i);
            }
            const DepthFieldView field = data.field_of(raw);
            if (field.header != nullptr && !field.fine.empty()) {
                const Vec3 o{field.header->origin[0], field.header->origin[1], field.header->origin[2]};
                b.depth.origin[0] = dot(o - b.desc.origin, b.desc.side);
                b.depth.origin[1] = dot(o - b.desc.origin, b.desc.front);
                b.depth.texel = field.header->texel;
                b.depth.size = pack_size(field.header->width, field.header->height);
                WaterImageDesc d;
                d.format = WaterFormat::R16ui;
                d.width = field.header->width;
                d.height = field.header->height;
                d.name = "Nebula Water Depth Field";
                b.depth_image = device.make_filled_image(
                    d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(field.fine.data()), field.fine.size_bytes()));
                ok = ok && b.depth_image != kNoWaterHandle;
                b.bed_first = static_cast<std::uint32_t>(beginning_.beds.size());
                beginning_.beds.insert(beginning_.beds.end(), field.fine.begin(), field.fine.end());
            }
        } else if (turn == after_bodies) {
            {
                WaterImageDesc d;
                d.format = WaterFormat::R16ui;
                d.width = kSeaBedsAcross;
                d.height = std::max<std::uint32_t>(static_cast<std::uint32_t>((beds.size() + kSeaBedsAcross - 1u) / kSeaBedsAcross), 1u);
                d.name = "Nebula Water Beds";
                beds.resize(std::size_t{d.height} * kSeaBedsAcross, std::uint16_t{0xFFFFu});  // water_common.hlsli kDepthDeep
                beds_ = device.make_filled_image(d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(beds.data()), beds.size() * 2u));
                ok = ok && beds_ != kNoWaterHandle;
            }
        } else if (turn == after_bodies + 1u) {
            const WaterWaves& waves = stage.waves();
            choppiness_ = waves.choppiness;
            for (std::uint32_t c = 0; c < kCascades; ++c) {
                tiles_[c] = waves.cascades[c].tile;
                k_mean_[c] = waves.cascades[c].k_mean;
                lost_[c] = waves.cascades[c].filtered_slope_variance;
            }
            {
                WaterImageDesc d;
                d.format = WaterFormat::Rgba32f;
                d.dim = WaterDim::Tex2DArray;
                d.width = d.height = kFftSize;
                d.layers = kCascades;
                d.name = "Nebula Water Spectrum";
                h0_ = device.make_filled_image(d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(waves.texels.data()),
                                                                                 waves.texels.size() * sizeof(float)));
                ok = ok && h0_ != kNoWaterHandle;
            }
        } else if (turn == after_bodies + 2u) {
            // Two slices a cascade (water_fft_batched.hlsl: F0, F1 at cascade * 2, F2, F3 at cascade * 2 + 1). With one a cascade the
            // writes past the third slice were dropped on Direct3D 12 (the finest cascade and half the middle one read zero) and
            // landed in other memory on Vulkan, whose NaNs reached the rings' vertices and took the sea out of the scene.
            rows_ = image({WaterFormat::Rgba16f, WaterDim::Tex2DArray, kFftSize, kFftSize, kFftRowLayers, 1u, 1u, "Nebula Water FFT Rows"});
            // From zero: the group that counts the last of a set's sixteen writes its mips 7 and 8 and puts the count back. From
            // whatever the memory held, or with a set's count past the buffer's end, no group was the last, those mips kept what was
            // in their memory, and the far rings that read them had no place to stand (Buoy Base's sea gone on Vulkan).
            spd_ = device.make_filled_buffer(std::vector<std::uint8_t>(std::size_t{kFftMipCounterBytes} * kCascades), "Nebula Water Mip Counters");
            ok = ok && spd_ != kNoWaterHandle;
        } else {
            const std::uint32_t p = (turn - pairs_from) / 5u;
            auto& r = resources_;
            switch ((turn - pairs_from) % 5u) {
                case 0u:
                    r[static_cast<std::size_t>(WaterResource::Cascades)][p] =
                        image({WaterFormat::Rgba16f, WaterDim::Tex2DArray, kFftSize, kFftSize, kCascades, 1u, kFftMips, "Nebula Water Cascades"});
                    break;
                case 1u:
                    cascade_slopes_[p] =
                        image({WaterFormat::Rg16f, WaterDim::Tex2DArray, kFftSize, kFftSize, kCascades, 1u, kFftMips, "Nebula Water Cascade Slopes"});
                    break;
                case 2u:
                    r[static_cast<std::size_t>(WaterResource::RippleState)][p] =
                        image({WaterFormat::Rg32f, WaterDim::Tex2DArray, kRippleSize, kRippleSize, 2u, 1u, 1u, "Nebula Water Ripple State"});
                    break;
                case 3u:
                    r[static_cast<std::size_t>(WaterResource::RippleShade)][p] =
                        image({WaterFormat::Rgba16f, WaterDim::Tex2DArray, kRippleSize, kRippleSize, 2u, 1u, 1u, "Nebula Water Ripple Shade"});
                    break;
                default: {
                    const WaterHandle splashes = device.make_buffer(std::uint64_t{kSplashCapacity} * 32u, "Nebula Water Splashes");
                    ok = splashes != kNoWaterHandle;
                    r[static_cast<std::size_t>(WaterResource::Splashes)][p] = splashes;
                }
            }
        }
    }
    if (!ok) {
        end_stage(device);
        return Begun::Refused;
    }
    ripple_valid_ = false;
    ripple_body_ = ComputeDispatch::kNoBody;
    copies_ = {};
    stage_ = &stage;
    beginning_ = {};
    return Begun::Ready;
}

void WaterGpuPass::retire(WaterHandle handle) {
    if (handle != kNoWaterHandle) {
        retired_.emplace_back(frame_, handle);
    }
}

void WaterGpuPass::free_retired(WaterGpuDevice& device, bool all) {
    std::erase_if(retired_, [&](const auto& r) {
        if (all || frame_ >= r.first + kWaterHoldFrames) {
            device.free(r.second);
            return true;
        }
        return false;
    });
}

void WaterGpuPass::end_stage(WaterGpuDevice& device) noexcept {
    const auto drop = [&](WaterHandle& h) {
        if (h != kNoWaterHandle) {
            device.free(h);
            h = kNoWaterHandle;
        }
    };
    for (Body& b : bodies_) {
        drop(b.depth_image);
        for (Stream& s : b.rings) {
            drop(s.vertices);
            drop(s.corners);
            drop(s.indices);
            for (WaterHandle& h : s.displaced) {
                drop(h);
            }
            for (WaterHandle& h : s.blas) {
                drop(h);
            }
        }
    }
    bodies_.clear();
    for (auto& pair : resources_) {
        drop(pair[0]);
        drop(pair[1]);
    }
    for (WaterHandle* h : {&falls_, &h0_, &cascade_slopes_[0], &cascade_slopes_[1], &rows_, &spd_, &no_depth_, &beds_}) {
        drop(*h);
    }
    free_retired(device, true);
    refits_.clear();
    traced_.clear();
    stage_ = nullptr;
    beginning_ = {};
}

bool WaterGpuPass::set_falls(WaterGpuDevice& device, std::span<const std::array<float, 4>> texels) {
    device.free(falls_);
    falls_ = kNoWaterHandle;
    const std::uint32_t rows = static_cast<std::uint32_t>(texels.size() / kRtFallTexels);
    if (rows == 0u) {
        return true;
    }
    WaterImageDesc d;
    d.format = WaterFormat::Rgba32f;
    d.width = static_cast<std::uint32_t>(kRtFallTexels);
    d.height = rows;
    d.name = "Nebula Water Falls";
    falls_ = device.make_filled_image(
        d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(texels.data()), std::size_t{rows} * kRtFallTexels * sizeof(texels[0])));
    return falls_ != kNoWaterHandle;
}

const void* WaterGpuPass::falls_view(WaterGpuDevice& device, std::uint32_t& format) const {
    format = 0u;
    return falls_ != kNoWaterHandle ? device.view_of(falls_, format) : nullptr;
}

std::array<WaterHandle, 4> WaterGpuPass::sea_images() const noexcept {
    return {resource(WaterResource::Cascades, copies_.waves), cascade_slopes_[copies_.waves & 1u], resource(WaterResource::RippleShade, copies_.ripples), beds_};
}

SeaFieldC WaterGpuPass::sea_field() const noexcept {
    SeaFieldC f;
    for (std::uint32_t c = 0; c < 3u; ++c) {
        f.tile[c] = tiles_[c];
        f.k_mean[c] = k_mean_[c];
        for (std::uint32_t l = 0; l < 9u; ++l) {
            f.lost[l][c] = lost_[c][l];
        }
    }
    f.ripple[0] = ripple_view(0u, ripple_body_);
    f.ripple[1] = ripple_view(1u, ripple_body_);
    f.anchors = static_cast<std::uint32_t>(std::min<std::size_t>(anchors_.size(), 8u));
    for (std::uint32_t a = 0; a < f.anchors; ++a) {
        const float row[4] = {anchors_[a].x, anchors_[a].y, anchors_[a].z, 1.0f};
        std::copy(std::begin(row), std::end(row), f.anchor[a]);
    }
    f.open_cap = open_cap_;
    return f;
}

SeaBodyC WaterGpuPass::sea_body(std::uint32_t body) const noexcept {
    SeaBodyC s;
    if (body >= bodies_.size()) {
        return s;
    }
    const Body& b = bodies_[body];
    put3(s.origin, body_surface(b.desc));
    s.kind = static_cast<std::uint32_t>(b.desc.kind);
    put3(s.side, b.desc.side);
    s.waves = b.desc.waves;
    put3(s.up, b.desc.up);
    s.rippled = ripple_view(0u, body).valid;
    put3(s.front, b.desc.front);
    if (body < states_.size()) {
        const WaterBodyState& st = states_[body];
        s.rate = st.ring_rate;
        if (b.desc.kind == FluidBodyKind::Bowl) {
            s.swell[0] = st.bowl_clock;
            s.swell[1] = st.bowl_share;
        } else {
            std::copy(st.ring_wave.begin(), st.ring_wave.end(), s.swell);
            // Its waves' turns (rt_water_scene.cpp channel_state) come where a bowl's swell has its own (SeaBody turns).
            s.pad[0] = std::bit_cast<std::uint32_t>(st.bowl_clock);
            s.pad[1] = std::bit_cast<std::uint32_t>(st.bowl_share);
        }
    }
    s.bed_origin[0] = b.depth.origin[0];
    s.bed_origin[1] = b.depth.origin[1];
    s.bed_texel = b.depth.texel;
    s.bed_size = b.depth.size;
    s.bed_first = b.bed_first;
    s.radius = b.desc.size.x;
    return s;
}

// `body`: whose surface it is laid on; the grids lie on one body's plane.
RippleViewC WaterGpuPass::ripple_view(std::uint32_t grid, std::uint32_t body) const noexcept {
    RippleViewC v;
    v.origin[0] = ripple_origin_[grid][0];
    v.origin[1] = ripple_origin_[grid][1];
    v.texel = grid == 0u ? kRippleTexel : kWakeTexel;
    v.valid = ripple_valid_ && body == ripple_body_ ? 1.0f : 0.0f;
    v.slice = grid;
    return v;
}

// The plunge records a plan's falls write, each fall's after the last's: how many come before `d`'s (null: all of them).
static std::uint32_t plunge_records(const WaterComputePlan& plan, const ComputeDispatch* d) noexcept {
    std::uint32_t n = 0u;
    for (const ComputeDispatch& p : plan.dispatches) {
        if (&p == d || (d != nullptr && p.pass == d->pass && p.body == d->body)) {
            break;
        }
        n += p.pass == WaterPass::RibbonPlunge ? p.groups[0] * 64u : 0u;
    }
    return std::min(n, kSplashCapacity);
}

std::array<std::vector<std::uint8_t>, 2> WaterGpuPass::constants_for(const ComputeDispatch& d, const WaterComputePlan& plan,
                                                                     const WaterComputeInput& input, const WaterFrameState& frame) const {
    std::array<std::vector<std::uint8_t>, 2> out;
    const auto tile4 = [&](float (&t)[4], float (&k)[4]) {
        for (std::uint32_t c = 0; c < 3u; ++c) {
            t[c] = tiles_[c];
            k[c] = k_mean_[c];
        }
    };
    const Body* body = d.body < bodies_.size() ? &bodies_[d.body] : nullptr;
    switch (d.pass) {
    case WaterPass::FftRows:
    case WaterPass::FftColumns:
    case WaterPass::FftMips: {
        FftConstantsC c;
        for (std::uint32_t i = 0; i < 3u; ++i) {
            c.time[i] = frame.time;
            c.tile[i] = tiles_[i];
        }
        // Every set (group y indexes the list, the downsampler's group z).
        const std::uint32_t running = std::min(d.groups[d.pass == WaterPass::FftMips ? 2u : 1u], 3u);
        c.running = running;
        for (std::uint32_t i = 0; i < running; ++i) {
            c.cascade_list[i] = i;
        }
        c.choppiness = choppiness_;
        out[0] = bytes_of(c);
        break;
    }
    case WaterPass::RippleFused: {
        RippleConstantsC c;
        for (std::uint32_t g = 0; g < 2u; ++g) {
            RippleGridConstantsC& grid = c.grid[g];
            const float texel = g == 0u ? kRippleTexel : kWakeTexel;
            grid.origin[0] = ripple_origin_[g][0];
            grid.origin[1] = ripple_origin_[g][1];
            grid.last_origin[0] = ripple_last_origin_[g][0];
            grid.last_origin[1] = ripple_last_origin_[g][1];
            grid.texel = texel;
            // The ripple grid takes two substeps a game step; the wake one substep every second step (groups.z 2).
            const float dt = g == 0u ? frame.step_seconds / static_cast<float>(kRippleSubsteps) : 2.0f * frame.step_seconds;
            const float courant = ripple_courant(texel, dt);
            grid.courant2 = courant * courant;
            grid.damping = ripple_damping(dt, plan.ripple_decay);
            grid.substeps = g == 0u ? kRippleSubsteps : (plan.wake_substep ? 1u : 0u);
        }
        c.splashes = plunge_records(plan, nullptr);
        c.contacts = static_cast<std::uint32_t>(std::min<std::size_t>(frame.contacts.size(), kContactsMost));
        for (std::uint32_t i = 0; i < c.contacts; ++i) {
            const RippleInjector& j = frame.contacts[i];
            const float row[4] = {j.position.x, j.position.z, j.radius, j.strength};
            std::copy(std::begin(row), std::end(row), c.contact[i]);
        }
        c.ice_tiles = static_cast<std::uint32_t>(std::min<std::size_t>(frame.ice.size(), kIceTilesMost));
        for (std::uint32_t i = 0; i < c.ice_tiles; ++i) {
            const float row[4] = {frame.ice[i].position.x, frame.ice[i].position.z, frame.ice[i].radius, 0.0f};
            std::copy(std::begin(row), std::end(row), c.ice[i]);
        }
        c.time = frame.time;
        out[0] = bytes_of(c);
        break;
    }
    case WaterPass::DisplaceClipmap:
    case WaterPass::DisplaceSurface: {
        if (body == nullptr) {
            break;
        }
        DisplaceConstantsC c;
        put3(c.origin, body_surface(body->desc));
        c.kind = static_cast<std::uint32_t>(body->desc.kind);
        put3(c.side, body->desc.side);
        c.waves = body->desc.waves;
        put3(c.up, body->desc.up);
        c.open_cap = frame.open_cap;
        put3(c.front, body->desc.front);
        c.ring = d.ring;
        const Stream& s = body->rings[d.pass == WaterPass::DisplaceClipmap ? d.ring : 0u];
        c.bowl_radius = body->desc.size.x;
        const Vec2 eye = d.body < input.body_eyes.size() ? input.body_eyes[d.body] : Vec2{};
        const Vec2 centre = ring_centre(d.ring, eye);
        c.ring_centre[0] = centre.x;
        c.ring_centre[1] = centre.y;
        c.quad = d.pass == WaterPass::DisplaceClipmap ? ring_quad(d.ring) : s.spacing;
        c.vertex_count = s.vertex_count;
        c.eye[0] = eye.x;
        c.eye[1] = eye.y;
        if (d.body < frame.bodies.size()) {
            const WaterBodyState& st = frame.bodies[d.body];
            c.bowl_clock = st.bowl_clock;
            c.bowl_share = st.bowl_share;
            std::copy(st.ring_wave.begin(), st.ring_wave.end(), c.ring_wave);
            c.ring_rate = st.ring_rate;
        }
        c.anchors = static_cast<std::uint32_t>(std::min<std::size_t>(frame.anchors.size(), 8u));
        for (std::uint32_t a = 0; a < c.anchors; ++a) {
            c.anchor[a][0] = frame.anchors[a].x;
            c.anchor[a][1] = frame.anchors[a].y;
            c.anchor[a][2] = frame.anchors[a].z;
            c.anchor[a][3] = 1.0f;
        }
        tile4(c.tile, c.k_mean);
        c.depth = body->depth;
        c.ripple[0] = ripple_view(0u, d.body);
        c.ripple[1] = ripple_view(1u, d.body);
        out[0] = bytes_of(c);
        break;
    }
    case WaterPass::BlasGather: {
        if (body == nullptr) {
            break;
        }
        GatherConstantsC c;
        for (const TlasInstanceSnap& snap : plan.instances) {
            if (snap.body == d.body && snap.ring == d.ring) {
                put3(c.instance, snap.world_translation);
            }
        }
        c.slots = body->rings[d.ring].slots;
        put3(c.side, body->desc.side);
        c.quad = ring_quad(d.ring);
        put3(c.front, body->desc.front);
        out[1] = bytes_of(c);   // b1 (g_gather)
        break;
    }
    case WaterPass::RibbonPlunge: {
        if (body == nullptr || !body->fall || body->ribbon.lip.empty()) {
            break;
        }
        const WaterfallRibbonDesc& r = body->ribbon;
        RibbonConstantsC c;
        bool meets = false;
        const float width = length(r.lip.back() - r.lip.front());
        c.splash_first = plunge_records(plan, &d);
        c.plunge_samples = std::min(d.groups[0] * 64u, kSplashCapacity - c.splash_first);
        // Where its foot meets the ripple window's plane; a fall that ends well off that plane falls into another water.
        if (ripple_body_ < bodies_.size()) {
            const FluidBodyDesc& on = bodies_[ripple_body_].desc;
            const Vec3 from = r.lip.front() + r.down * r.drop - on.origin, to = r.lip.back() + r.down * r.drop - on.origin;
            const Vec2 a{dot(from, on.side), dot(from, on.front)}, b{dot(to, on.side), dot(to, on.front)};
            c.plunge_from[0] = a.x;
            c.plunge_from[1] = a.y;
            c.plunge_to[0] = b.x;
            c.plunge_to[1] = b.y;
            meets = std::fabs(dot((from + to) * 0.5f, on.up)) < kPlungeReach;
        }
        c.plunge_radius = 0.5f * WaterfallRibbonDesc::kThicknessBase;
        c.plunge_frequency = kPlungeFrequency;
        c.plunge_strength = meets ? plunge_strength(r.v0, r.drop, width, c.plunge_samples, c.plunge_radius, kPlungeFrequency, frame.step_seconds) : 0.0f;
        out[0] = bytes_of(c);
        break;
    }
    case WaterPass::BlasRefit: break;
    }
    return out;
}

bool WaterGpuPass::bind_dispatch(const ComputeDispatch& d, const WaterComputePlan& plan, WaterBinds& binds) const {
    const std::optional<WaterProgram> program = water_program_of(d.pass);
    if (!program.has_value()) {
        return false;
    }
    // What every frame writes by the frame; what lasts where it was written last (WaterCopies).
    const std::uint32_t buffer = plan.buffer, waves = plan.now.waves, ripples = plan.now.ripples;
    const auto set = [&](const char* name, WaterRef ref) {
        if (const auto at = water_binding(*program, name); at.has_value()) {
            binds.refs[*at] = ref;
        }
    };
    const auto res = [&](WaterResource r, std::uint32_t b) { return resources_[static_cast<std::size_t>(r)][b]; };
    const Body* body = d.body < bodies_.size() ? &bodies_[d.body] : nullptr;
    const WaterHandle cascades = res(WaterResource::Cascades, waves);
    switch (*program) {
    case WaterProgram::FftRows:
        set("g_h0", WaterRef::image(h0_));
        set("g_rows", WaterRef::image(rows_));
        break;
    case WaterProgram::FftColumns:
        set("g_rows", WaterRef::image(rows_));
        set("g_displacement", WaterRef::image(cascades));
        set("g_slopes", WaterRef::image(cascade_slopes_[waves]));
        break;
    case WaterProgram::FftMips:
        set("g_displacement_read", WaterRef::image(cascades));
        set("g_slopes_read", WaterRef::image(cascade_slopes_[waves]));
        set("g_displacement_mips", WaterRef::image(cascades, 1u));
        set("g_slopes_mips", WaterRef::image(cascade_slopes_[waves], 1u));
        set("g_spd", WaterRef::buffer(spd_));
        break;
    case WaterProgram::RippleFused:
        // The last step's state read, this step's written.
        set("g_state_read", WaterRef::image(res(WaterResource::RippleState, ripples ^ 1u)));
        set("g_splashes", WaterRef::buffer(res(WaterResource::Splashes, buffer)));
        set("g_state_write", WaterRef::image(res(WaterResource::RippleState, ripples)));
        set("g_shade", WaterRef::image(res(WaterResource::RippleShade, ripples)));
        break;
    case WaterProgram::DisplaceClipmap:
    case WaterProgram::DisplaceSurface: {
        if (body == nullptr) {
            return false;
        }
        const Stream& s = body->rings[*program == WaterProgram::DisplaceClipmap ? d.ring : 0u];
        if (s.vertices == kNoWaterHandle || s.displaced[buffer] == kNoWaterHandle) {
            return false;
        }
        set(*program == WaterProgram::DisplaceClipmap ? "g_clip" : "g_surface", WaterRef::buffer(s.vertices));
        set("g_cascade_displacement", WaterRef::image(cascades));
        set("g_cascade_slopes", WaterRef::image(cascade_slopes_[waves]));
        if (*program == WaterProgram::DisplaceClipmap) {
            set("g_depth", WaterRef::image(body->depth_image != kNoWaterHandle ? body->depth_image : no_depth_));
        }
        set("g_ripple_shade", WaterRef::image(res(WaterResource::RippleShade, ripples)));
        set("g_out", WaterRef::buffer(s.displaced[buffer]));
        break;
    }
    case WaterProgram::GatherBlas: {
        if (body == nullptr) {
            return false;
        }
        const Stream& s = body->rings[d.ring];
        if (s.corners == kNoWaterHandle || s.displaced[buffer] == kNoWaterHandle || s.blas[buffer] == kNoWaterHandle) {
            return false;
        }
        set("g_slot_corners", WaterRef::buffer(s.corners));
        set("g_displaced", WaterRef::buffer(s.displaced[buffer]));
        set("g_blas_vertices", WaterRef::buffer(s.blas[buffer]));
        break;
    }
    case WaterProgram::RibbonPlunge:
        set("g_splashes", WaterRef::buffer(res(WaterResource::Splashes, buffer)));
        break;
    }
    // Samplers are the layout's own (static samplers): given to the entries that sample.
    const WaterLayout& layout = water_layout_of(*program);
    const WaterProgramDesc& desc = water_program(*program);
    for (std::uint32_t i = 0; i < layout.bindings.size(); ++i) {
        const bool used = std::any_of(desc.uses.begin(), desc.uses.end(), [&](const char* u) { return std::strcmp(u, layout.bindings[i].name) == 0; });
        if (layout.bindings[i].kind == WaterBind::Sampler && used) {
            binds.refs[i] = WaterRef{WaterRef::Kind::Image, kNoWaterHandle, 0u, WaterRef::kAllLayers, nullptr, 0u};
        }
    }
    return true;
}

SurfaceStream surface_stream(SurfaceMesh m, FluidBodyKind kind) {
    SurfaceStream out;
    out.vertices.resize(m.positions.size());
    // A channel's rows run from bank to bank (build_channel): the first place across a row is how far off its bank is.
    const bool ring = kind == FluidBodyKind::Ring && m.coords.size() == m.positions.size();
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        const Vec3 still = i < m.normals.size() ? m.normals[i] : Vec3{0.0f, 1.0f, 0.0f};
        const Vec3 n = ring ? ring_normal(still, std::fabs(m.coords[i - i % (kChannelAcross + 1u)].x)) : still;
        const Vec2 at = i < m.coords.size() ? m.coords[i] : Vec2{};
        out.vertices[i] = {m.positions[i].x, m.positions[i].y, m.positions[i].z, at.x, n.x, n.y, n.z, at.y};
    }
    double edges = 0.0;
    for (std::size_t k = 0; k + 2u < m.indices.size(); k += 3u) {
        const auto at = [&](std::size_t n) { return m.positions[m.indices[k + n]]; };
        edges += double{length(at(1u) - at(0u))} + double{length(at(2u) - at(1u))} + double{length(at(0u) - at(2u))};
    }
    out.spacing = m.indices.empty() ? 0.0f : static_cast<float>(edges / static_cast<double>(m.indices.size()));
    out.indices = std::move(m.indices);
    return out;
}

bool WaterGpuPass::upload_streams(WaterGpuDevice& device, const WaterComputePlan& plan, const std::vector<WaterBodyGeometry>& geometry) {
    bool ok = true;
    for (const ComputeDispatch& d : plan.dispatches) {
        const bool clip = d.pass == WaterPass::DisplaceClipmap;
        if ((!clip && d.pass != WaterPass::DisplaceSurface) || d.body >= bodies_.size() || d.body >= geometry.size()) {
            continue;
        }
        const WaterBodyGeometry& g = geometry[d.body];
        const NetRing* const ring = clip ? g.rings[d.ring].get() : nullptr;
        const SurfaceStream* const surface = clip ? nullptr : g.surface.get();
        if (ring == nullptr && surface == nullptr) {
            ok = false;
            continue;
        }
        Stream& s = bodies_[d.body].rings[clip ? d.ring : 0u];
        if (s.source.get() == (clip ? static_cast<const void*>(ring) : surface)) {
            continue;
        }
        // What is read is replaced: the old freed once no frame in flight reads it. What the shaders write is written anew every
        // frame, so those buffers stay while they are large enough.
        const auto fill = [&](WaterHandle& handle, std::span<const std::uint8_t> bytes, const char* name) {
            retire(handle);
            handle = bytes.empty() ? kNoWaterHandle : device.make_filled_buffer(bytes, name);
        };
        const std::vector<std::uint32_t> none;
        const std::vector<std::uint32_t>& corners = clip ? ring->slots.corners : none;
        const std::vector<std::uint32_t>& indices = clip ? none : surface->indices;
        fill(s.vertices, clip ? bytes_of_list(ring->ring.vertices) : bytes_of_list(surface->vertices),
             clip ? "Nebula Water Ring Vertices" : "Nebula Water Surface Vertices");
        fill(s.corners, bytes_of_list(corners), "Nebula Water Ring Slots");
        fill(s.indices, bytes_of_list(indices), "Nebula Water Surface Indices");   // its structure is refitted straight from its displaced vertices
        s.vertex_count = static_cast<std::uint32_t>(clip ? ring->ring.vertices.size() : surface->vertices.size());
        s.index_count = static_cast<std::uint32_t>(indices.size());
        s.spacing = clip ? 0.0f : surface->spacing;
        s.low = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        s.high = -s.low;
        const auto rests = [&s](Vec3 p) {
            s.low = {std::min(s.low.x, p.x), std::min(s.low.y, p.y), std::min(s.low.z, p.z)};
            s.high = {std::max(s.high.x, p.x), std::max(s.high.y, p.y), std::max(s.high.z, p.z)};
        };
        if (clip) {
            for (const ClipVertex& v : ring->ring.vertices) {
                rests({v.local.x, 0.0f, v.local.y});
                rests({v.morph_target.x, 0.0f, v.morph_target.y});
            }
        } else {
            for (const std::array<float, 8>& v : surface->vertices) {
                rests({v[0], v[1], v[2]});
            }
        }
        const std::uint32_t slots = static_cast<std::uint32_t>(corners.size() / 3u);
        const bool more = s.vertex_count > s.room, other = slots != s.slots;
        s.room = more ? s.vertex_count + s.vertex_count / 4u : s.room;
        s.slots = slots;
        for (std::uint32_t p = 0; p < 2u; ++p) {
            if (more) {
                retire(s.displaced[p]);
                s.displaced[p] = device.make_buffer(std::uint64_t{s.room} * sizeof(float) * 8u, "Nebula Water Displaced");
            }
            if (other) {
                retire(s.blas[p]);
                s.blas[p] = slots > 0u ? device.make_buffer(std::uint64_t{slots} * 3u * 12u, "Nebula Water BLAS Vertices") : kNoWaterHandle;
            }
        }
        s.revision = ++uploads_;
        if (s.vertices != kNoWaterHandle && s.displaced[0] != kNoWaterHandle && s.displaced[1] != kNoWaterHandle) {
            s.source = clip ? std::shared_ptr<const void>(g.rings[d.ring]) : g.surface;
        } else {
            s.source.reset();   // asked again next frame
            s.room = 0u;
            ok = false;
        }
    }
    return ok;
}

std::vector<std::string> WaterGpuPass::record_async(WaterGpuDevice& device, const WaterComputePlan& plan,
                                                    const std::vector<WaterComputeBody>& bodies, const WaterComputeInput& input,
                                                    const std::vector<WaterBodyGeometry>& geometry, const WaterFrameState& frame) {
    stats_ = {};
    refits_.clear();
    traced_.clear();
    if (stage_ == nullptr) {
        return {"no stage begun"};
    }
    std::vector<std::string> why = validate_water_compute(plan, bodies, input);
    if (plan.serial == device.async_compute() && !plan.dispatches.empty()) {
        why.emplace_back(plan.serial ? "a serial plan on a device with an async queue" : "an async plan on a device without an async queue");
    }
    if (!why.empty()) {
        return why;
    }
    frame_ = input.frame;
    states_ = frame.bodies;
    anchors_ = frame.anchors;
    open_cap_ = frame.open_cap;
    if (!plan.dispatches.empty()) {
        // Everything below (the streams' uploads too) is the plan's queue's: an upload the async work reads goes in its
        // commands, not in the graphics queue's that run after it.
        device.begin_record(plan.serial ? WaterQueue::Graphics : WaterQueue::AsyncCompute);
    }
    free_retired(device, false);
    if (!upload_streams(device, plan, geometry)) {
        return {"the water's streams could not be made (no memory or no geometry for a displaced body)"};
    }
    // The ripple windows follow Mario over the plane of the body nearest him: this step's window snapped to each grid's
    // texel, the last one kept. Laid on another body, or after a rest, they start still: no texel was in the last window.
    const bool stepping = std::any_of(plan.dispatches.begin(), plan.dispatches.end(), [](const ComputeDispatch& d) { return d.pass == WaterPass::RippleFused; });
    if (frame.ripple_body != ripple_body_ || !plan.now.ripples_made) {
        ripple_body_ = frame.ripple_body;
        ripple_valid_ = false;
    }
    if (stepping) {
        for (std::uint32_t g = 0; g < 2u; ++g) {
            const float texel = g == 0u ? kRippleTexel : kWakeTexel;
            const std::array<std::int32_t, 2> now{snap_origin(frame.ripple_centre.x, texel), snap_origin(frame.ripple_centre.y, texel)};
            constexpr std::int32_t kAway = 4 * static_cast<std::int32_t>(kRippleSize);
            ripple_last_origin_[g] = ripple_valid_ ? ripple_origin_[g] : std::array<std::int32_t, 2>{now[0] + kAway, now[1] + kAway};
            ripple_origin_[g] = now;
        }
        ripple_valid_ = true;
    }
    for (const ComputeDispatch& d : plan.dispatches) {
        if (d.pass == WaterPass::BlasRefit) {
            ++stats_.refits;
            continue;   // the tracer refits the ring's BLAS from its gathered vertices (plan.blas)
        }
        WaterBinds binds;
        if (!bind_dispatch(d, plan, binds)) {
            ++stats_.refused;
            continue;
        }
        binds.constants = constants_for(d, plan, input, frame);
        if (device.dispatch(d.queue, *water_program_of(d.pass), binds, d.groups)) {
            ++stats_.dispatches;
        } else {
            ++stats_.refused;
        }
    }
    copies_ = plan.now;
    refits_ = plan.blas;
    // What the tracer refits from (TracedRing): each refit's stream in this frame's buffer, and its instance's place.
    for (const BlasUpdate& u : plan.blas) {
        if (u.body >= bodies_.size() || u.ring >= kClipmapRings) {
            continue;
        }
        const Stream& s = bodies_[u.body].rings[u.ring];
        TracedRing t;
        t.body = u.body;
        t.ring = u.ring;
        t.revision = s.revision;
        if (s.slots > 0u) {
            t.vertices = s.blas[plan.buffer];
            t.stride = 12u;
            t.vertex_count = s.slots * 3u;
            for (const TlasInstanceSnap& snap : plan.instances) {
                if (snap.body == u.body && snap.ring == u.ring) {
                    t.translation = snap.world_translation;
                }
            }
        } else {
            t.vertices = s.displaced[plan.buffer];
            t.stride = 32u;
            t.vertex_count = s.vertex_count;
            t.indices = s.indices;
            t.index_count = s.index_count;
        }
        {
            const Body& b = bodies_[u.body];
            float rise = b.rise;
            if (u.body < frame.bodies.size()) {
                rise += std::fabs(frame.bodies[u.body].ring_wave[2]) + std::fabs(frame.bodies[u.body].ring_wave[3]);  // OceanRing's own two waves
            }
            t.low = s.low;
            t.high = s.high;
            if (s.slots > 0u) {  // the ring's square on the body's plane: its middle, and as far each way as its two sides reach
                const Vec3 half = (s.high - s.low) * 0.5f, at = (s.high + s.low) * 0.5f;
                const Vec3 middle = body_surface(b.desc) + (t.translation - b.desc.origin) + b.desc.side * at.x + b.desc.front * at.z;
                const auto reach = [&](float side, float front) { return std::fabs(side) * half.x + std::fabs(front) * half.z; };
                const Vec3 out{reach(b.desc.side.x, b.desc.front.x), reach(b.desc.side.y, b.desc.front.y), reach(b.desc.side.z, b.desc.front.z)};
                t.low = middle - out;
                t.high = middle + out;
            }
            t.low = t.low - Vec3{rise, rise, rise};
            t.high = t.high + Vec3{rise, rise, rise};
        }
        if (t.vertices != kNoWaterHandle && t.vertex_count != 0u && (s.slots > 0u || (t.indices != kNoWaterHandle && t.index_count >= 3u))) {
            traced_.push_back(t);
        }
    }
    // The barriers, in the plan's order.
    const auto handles = [&](const std::vector<WaterResource>& list) {
        std::vector<WaterHandle> out;
        for (const WaterResource r : list) {
            const std::uint32_t p = r == WaterResource::Cascades                                           ? plan.now.waves
                                    : r == WaterResource::RippleState || r == WaterResource::RippleShade ? plan.now.ripples
                                                                                                         : plan.buffer;
            switch (r) {
            case WaterResource::Cascades:
                out.push_back(resources_[static_cast<std::size_t>(r)][p]);
                out.push_back(cascade_slopes_[p]);
                break;
            case WaterResource::DisplacedVertices:
            case WaterResource::BlasVertices:
                for (const Body& b : bodies_) {
                    for (const Stream& s : b.rings) {
                        out.push_back(r == WaterResource::DisplacedVertices ? s.displaced[p] : s.blas[p]);
                    }
                }
                break;
            case WaterResource::Blas: break;   // the tracer's structure: its refit is its own
            default: out.push_back(resources_[static_cast<std::size_t>(r)][p]); break;
            }
        }
        std::erase(out, kNoWaterHandle);
        return out;
    };
    for (const WaterBarrier& b : plan.barriers) {
        ++stats_.barriers;
        switch (b.kind) {
        case BarrierKind::ComputeSignal: device.signal(b.fence_value); break;
        case BarrierKind::AsyncWait: device.wait(b.fence_value, b.before); break;
        case BarrierKind::GraphicsAcquire: device.acquire(handles(b.resources)); break;
        case BarrierKind::UavToRead: device.uav_to_read(handles(b.resources), b.before); break;
        }
    }
    return {};
}

}  // namespace galaxy::render::water
