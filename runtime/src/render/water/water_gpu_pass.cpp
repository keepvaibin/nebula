// SPDX-License-Identifier: GPL-3.0-only
// The water's GPU pass (water_gpu_pass.h): the stage's pak, the program table, the constant blocks and the recording.

#include "galaxy/render/water/water_gpu_pass.h"
#include "galaxy/render/water/water_plan.h"

#include "galaxy/render/water/water_waves.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>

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
    out.choppiness = spectrum.choppiness > 0.0f ? spectrum.choppiness : kChoppiness;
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
constexpr WaterBinding kCausticsBindings[] = {
    {K::Constants, 0, 0, 1, "g_caustics"},
    {K::Texture, 0, 0, 1, "g_cascade_displacement", D::Tex2DArray},
    {K::Texture, 1, 0, 1, "g_cascade_slopes", D::Tex2DArray},
    {K::Texture, 2, 0, 1, "g_depth", D::Tex2D},
    {K::Texture, 3, 0, 1, "g_ripple_shade", D::Tex2DArray},
    {K::Sampler, 0, 0, 1, "g_wrap", D::None, S::Wrap},
    {K::RwTexture, 0, 0, 1, "g_accumulate", D::Tex2DArray},
    {K::RwTexture, 1, 0, 1, "g_caustics_out", D::Tex2DArray},
};
constexpr WaterBinding kRibbonBindings[] = {
    {K::Constants, 0, 0, 1, "g_ribbon"},
    {K::Texture, 0, 0, 1, "g_detail_normals", D::Tex2D},
    {K::Sampler, 0, 0, 1, "g_wrap", D::None, S::Wrap},
    {K::RwTexture, 0, 0, 1, "g_normal_roughness", D::Tex2D},
    {K::RwTexture, 1, 0, 1, "g_albedo_opacity", D::Tex2D},
    {K::RwBuffer, 2, 0, 1, "g_splashes", D::None, S::None, 32u},
};
constexpr WaterBinding kFroxelBindings[] = {
    {K::Constants, 0, 0, 1, "g_froxels"},
    {K::Texture, 0, 0, 1, "g_last", D::Tex3D},
    {K::Texture, 1, 0, 1, "g_caustics_in", D::Tex2DArray},
    {K::Texture, 2, 0, 1, "g_depth", D::Tex2D},
    {K::Texture, 3, 0, 1, "g_sun_depth", D::Tex2D},
    {K::Sampler, 0, 0, 1, "g_clamp", D::None, S::Clamp},
    {K::RwTexture, 0, 0, 1, "g_inject", D::Tex3D},
    {K::RwTexture, 1, 0, 1, "g_integrated", D::Tex3D},
};
constexpr WaterBinding kEnhancedBindings[] = {
    {K::Constants, 0, 0, 1, "g_enhanced"},
    {K::Texture, 0, 0, 1, "g_scene", D::Tex2D},
    {K::Texture, 1, 0, 1, "g_scene_depth", D::Tex2D},
    {K::Texture, 2, 0, 1, "g_water_depth", D::Tex2D},
    {K::Texture, 3, 0, 1, "g_water_normal", D::Tex2D},
    {K::Texture, 4, 0, 1, "g_water_id", D::Tex2D},
    {K::Texture, 5, 0, 1, "g_planar", D::Tex2D},
    {K::Texture, 6, 0, 1, "g_sky", D::Cube},
    {K::Texture, 7, 0, 1, "g_caustics", D::Tex2DArray},
    {K::Texture, 8, 0, 1, "g_ripple_shade", D::Tex2DArray},
    {K::Texture, 9, 0, 1, "g_cascade_slopes", D::Tex2DArray},
    {K::Texture, 10, 0, 1, "g_fall_normal", D::Tex2DArray},
    {K::Texture, 11, 0, 1, "g_fall_albedo", D::Tex2DArray},
    {K::Buffer, 12, 0, 1, "g_bodies", D::None, S::None, 128u},
    {K::Texture, 13, 0, 1, "g_depth_field", D::Tex2D},
    {K::Texture, 14, 0, 1, "g_shafts", D::Tex3D},
    {K::Sampler, 0, 0, 1, "g_clamp", D::None, S::Clamp},
    {K::Sampler, 1, 0, 1, "g_wrap", D::None, S::Wrap},
    {K::RwTexture, 0, 0, 1, "g_out", D::Tex2D},
};

constexpr std::uint32_t kFftLayout = 0, kRippleLayout = 1, kDisplaceLayout = 2, kCausticsLayout = 3, kRibbonLayout = 4, kFroxelLayout = 5,
                        kEnhancedLayout = 6;
const WaterLayout kLayouts[] = {
    {"water_fft_batched.hlsl", kFftBindings},     {"water_ripple_fused.hlsl", kRippleBindings},
    {"water_displace_clipmap.hlsl", kDisplaceBindings}, {"water_caustics_splat.hlsl", kCausticsBindings},
    {"waterfall_ribbon.hlsl", kRibbonBindings},   {"water_froxels.hlsl", kFroxelBindings},
    {"water_enhanced.hlsl", kEnhancedBindings},
};
static_assert(std::size(kEnhancedBindings) <= kWaterBindingsMost && std::size(kDisplaceBindings) <= kWaterBindingsMost);

constexpr const char* kUsesFftRows[] = {"g_fft", "g_h0", "g_rows"};
constexpr const char* kUsesFftColumns[] = {"g_fft", "g_rows", "g_displacement", "g_slopes"};
constexpr const char* kUsesFftMips[] = {"g_fft", "g_displacement_read", "g_slopes_read", "g_displacement_mips", "g_slopes_mips", "g_spd"};
constexpr const char* kUsesRipple[] = {"g_ripple", "g_state_read", "g_splashes", "g_state_write", "g_shade"};
constexpr const char* kUsesDisplaceClipmap[] = {"g_displace",     "g_clip",  "g_cascade_displacement", "g_cascade_slopes",
                                                "g_depth",        "g_ripple_shade", "g_wrap",          "g_out"};
constexpr const char* kUsesDisplaceSurface[] = {"g_displace",       "g_surface", "g_cascade_displacement", "g_cascade_slopes",
                                                "g_ripple_shade",   "g_wrap",    "g_out"};
constexpr const char* kUsesGather[] = {"g_gather", "g_slot_corners", "g_displaced", "g_blas_vertices"};
constexpr const char* kUsesCausticsClear[] = {"g_caustics", "g_accumulate"};
constexpr const char* kUsesCausticsSplat[] = {"g_caustics", "g_cascade_displacement", "g_cascade_slopes", "g_depth",
                                              "g_ripple_shade", "g_wrap", "g_accumulate"};
constexpr const char* kUsesCausticsResolve[] = {"g_caustics", "g_accumulate", "g_caustics_out"};
constexpr const char* kUsesRibbonMaterial[] = {"g_ribbon", "g_detail_normals", "g_wrap", "g_normal_roughness", "g_albedo_opacity"};
constexpr const char* kUsesRibbonPlunge[] = {"g_ribbon", "g_splashes"};
constexpr const char* kUsesFroxelInject[] = {"g_froxels", "g_last", "g_caustics_in", "g_depth", "g_sun_depth", "g_clamp", "g_inject"};
constexpr const char* kUsesFroxelIntegrate[] = {"g_froxels", "g_inject", "g_integrated"};
constexpr const char* kUsesEnhanced[] = {"g_enhanced",  "g_scene",       "g_scene_depth",  "g_water_depth", "g_water_normal",
                                         "g_water_id",  "g_planar",      "g_sky",          "g_caustics",    "g_ripple_shade",
                                         "g_cascade_slopes", "g_fall_normal", "g_fall_albedo", "g_bodies",      "g_depth_field",
                                         "g_shafts",    "g_clamp",       "g_wrap",         "g_out"};

const WaterProgramDesc kPrograms[kWaterPrograms] = {
    {WaterProgram::FftRows, kFftLayout, "fft_rows", "water_fft_rows", {64, 1, 1}, kUsesFftRows},
    {WaterProgram::FftColumns, kFftLayout, "fft_columns", "water_fft_columns", {64, 1, 1}, kUsesFftColumns},
    {WaterProgram::FftMips, kFftLayout, "fft_mips", "water_fft_mips", {256, 1, 1}, kUsesFftMips},
    {WaterProgram::RippleFused, kRippleLayout, "ripple_fused", "water_ripple_fused", {16, 16, 1}, kUsesRipple},
    {WaterProgram::DisplaceClipmap, kDisplaceLayout, "displace_clipmap", "water_displace_clipmap", {64, 1, 1}, kUsesDisplaceClipmap},
    {WaterProgram::DisplaceSurface, kDisplaceLayout, "displace_surface", "water_displace_surface", {64, 1, 1}, kUsesDisplaceSurface},
    {WaterProgram::GatherBlas, kDisplaceLayout, "gather_blas", "water_gather_blas", {64, 1, 1}, kUsesGather},
    {WaterProgram::CausticsClear, kCausticsLayout, "caustics_clear", "water_caustics_clear", {16, 16, 1}, kUsesCausticsClear},
    {WaterProgram::CausticsSplat, kCausticsLayout, "caustics_splat", "water_caustics_splat", {16, 16, 1}, kUsesCausticsSplat},
    {WaterProgram::CausticsResolve, kCausticsLayout, "caustics_resolve", "water_caustics_resolve", {16, 16, 1}, kUsesCausticsResolve},
    {WaterProgram::RibbonMaterial, kRibbonLayout, "ribbon_material", "water_ribbon_material", {8, 8, 1}, kUsesRibbonMaterial},
    {WaterProgram::RibbonPlunge, kRibbonLayout, "ribbon_plunge", "water_ribbon_plunge", {64, 1, 1}, kUsesRibbonPlunge},
    {WaterProgram::FroxelInject, kFroxelLayout, "froxel_inject", "water_froxel_inject", {8, 8, 1}, kUsesFroxelInject},
    {WaterProgram::FroxelIntegrate, kFroxelLayout, "froxel_integrate", "water_froxel_integrate", {8, 8, 1}, kUsesFroxelIntegrate},
    {WaterProgram::Enhanced, kEnhancedLayout, "water_enhanced", "water_enhanced", {8, 8, 1}, kUsesEnhanced},
};

void put3(float (&out)[3], Vec3 v) noexcept {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = v.z;
}
// A row-major matrix as HLSL's default (column-major) constant layout holds it.
void put_matrix(float (&out)[16], const std::array<float, 16>& row_major) noexcept {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out[c * 4 + r] = row_major[static_cast<std::size_t>(r * 4 + c)];
        }
    }
}
template <class T>
std::vector<std::uint8_t> bytes_of(const T& value) {
    std::vector<std::uint8_t> out(sizeof(T));
    std::memcpy(out.data(), &value, sizeof(T));
    return out;
}
std::uint64_t mix(std::uint64_t h, const void* data, std::size_t size) noexcept {
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        h = (h ^ p[i]) * 1099511628211ull;  // FNV-1a
    }
    return h;
}
std::uint32_t pack_size(std::uint32_t w, std::uint32_t h) noexcept { return (w & 0xFFFFu) | (h << 16u); }
std::int32_t snap_origin(float centre, float texel) noexcept {
    return static_cast<std::int32_t>(std::floor(centre / texel)) - static_cast<std::int32_t>(kRippleSize / 2u);
}
// The single-scattering albedo of a medium (near white for clear water).
Vec3 albedo_of(const FluidMedium& m) noexcept {
    const auto one = [](float s, float a) { return s + a > 0.0f ? s / (s + a) : 1.0f; };
    return {one(m.sigma_s.x, m.sigma_a.x), one(m.sigma_s.y, m.sigma_a.y), one(m.sigma_s.z, m.sigma_a.z)};
}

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
    case WaterPass::CausticsClear: return WaterProgram::CausticsClear;
    case WaterPass::CausticsSplat: return WaterProgram::CausticsSplat;
    case WaterPass::CausticsResolve: return WaterProgram::CausticsResolve;
    case WaterPass::RibbonMaterial: return WaterProgram::RibbonMaterial;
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
        {"GatherConstants", sizeof(GatherConstantsC)}, {"CausticsConstants", sizeof(CausticsConstantsC)},
        {"RibbonConstants", sizeof(RibbonConstantsC)}, {"FroxelConstants", sizeof(FroxelConstantsC)},
        {"EnhancedConstants", sizeof(EnhancedConstantsC)}, {"EnhancedBody", sizeof(EnhancedBodyC)},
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
        beginning_.enhanced.assign(bodies_.size(), EnhancedBodyC{});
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
    auto& enhanced = beginning_.enhanced;

    // One thing a turn, in this order: the stand-ins, the falls' table, each body, what they gathered, the waves' spectrum, the
    // images it turns into, the simulation's five pairs by halves, the falls' detail.
    const std::uint32_t after_bodies = 2u + bodies;
    const std::uint32_t pairs_from = after_bodies + 4u, detail_at = pairs_from + 10u;
    for (bool any = false; beginning_.next <= detail_at && ok; ++beginning_.next, any = true) {
        if (any && until != nullptr && std::chrono::steady_clock::now() >= *until) {
            return Begun::More;
        }
        const std::uint32_t turn = beginning_.next;
        if (turn == 0u) {
            // The stand-ins for a field and a shadow map the stage has none of.
            {
                const std::uint16_t deep = 0xFFFFu;  // water_common.hlsli kDepthDeep
                WaterImageDesc d;
                d.format = WaterFormat::R16ui;
                d.width = d.height = 1u;
                d.name = "Nebula Water No Field";
                no_depth_ = device.make_filled_image(d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(&deep), sizeof deep));
                const float far_away[2]{0.0f, 0.0f};
                d.format = WaterFormat::Rg32f;
                d.name = "Nebula Water No Shadow Map";
                no_sun_depth_ =
                    device.make_filled_image(d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(far_away), sizeof far_away));
                ok = ok && no_depth_ != kNoWaterHandle && no_sun_depth_ != kNoWaterHandle;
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
            b.fall = (raw.flags & kNfldBodyFall) != 0u;
            if (b.fall) {
                b.ribbon = data.fall_desc(i);
                b.fall_slot = beginning_.falls++;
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
            EnhancedBodyC& e = beginning_.enhanced[i];
            put3(e.sigma_a, b.desc.medium.sigma_a);
            e.g = b.desc.medium.g;
            put3(e.sigma_s, b.desc.medium.sigma_s);
            e.ior = b.desc.medium.ior;
            put3(e.origin, body_surface(b.desc));
            e.waves = b.desc.waves;
            put3(e.up, b.desc.up);
            e.roughness = 0.0f;
            put3(e.side, b.desc.side);
            e.fall = b.fall ? 1u + b.fall_slot : 0u;
            put3(e.front, b.desc.front);
            e.aeration_length = b.fall ? b.ribbon.aeration_length : 0.0f;
            e.fluid_class = static_cast<std::uint32_t>(b.desc.medium.fluid_class);
            e.depth = b.depth;
        } else if (turn == after_bodies) {
            falls_count_ = beginning_.falls;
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
            if (!enhanced.empty()) {
                enhanced_bodies_ = device.make_filled_buffer(
                    std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(enhanced.data()), enhanced.size() * sizeof(EnhancedBodyC)),
                    "Nebula Water Bodies");
                ok = ok && enhanced_bodies_ != kNoWaterHandle;
            }

        } else if (turn == after_bodies + 2u) {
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
        } else if (turn == after_bodies + 3u) {
            rows_ = image({WaterFormat::Rgba16f, WaterDim::Tex2DArray, kFftSize, kFftSize, kCascades, 1u, 1u, "Nebula Water FFT Rows"});
            spd_ = device.make_buffer(16u * kCascades, "Nebula Water Mip Counters");
            ok = ok && spd_ != kNoWaterHandle;
        } else if (turn < detail_at) {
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
        } else {
            // The falls' detail normals: a tiling field of crossing sine ridges (its slopes, RG32F), wrapped by the sampler.
            if (beginning_.falls > 0u) {
                std::vector<float> n(static_cast<std::size_t>(kRibbonDetailSize) * kRibbonDetailSize * 2u);
                const float k = 2.0f * 3.14159265358979f / static_cast<float>(kRibbonDetailSize);
                for (std::uint32_t y = 0; y < kRibbonDetailSize; ++y) {
                    for (std::uint32_t x = 0; x < kRibbonDetailSize; ++x) {
                        const float fx = static_cast<float>(x) * k, fy = static_cast<float>(y) * k;
                        float* t = &n[(static_cast<std::size_t>(y) * kRibbonDetailSize + x) * 2u];
                        t[0] = 0.35f * std::cos(3.0f * fx + 2.0f * fy) + 0.2f * std::cos(7.0f * fx - 5.0f * fy);
                        t[1] = 0.25f * std::cos(3.0f * fx + 2.0f * fy) - 0.15f * std::cos(7.0f * fx - 5.0f * fy);
                    }
                }
                WaterImageDesc d;
                d.format = WaterFormat::Rg32f;
                d.width = d.height = kRibbonDetailSize;
                d.name = "Nebula Water Fall Detail";
                detail_normals_ =
                    device.make_filled_image(d, std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(n.data()), n.size() * sizeof(float)));
                ok = ok && detail_normals_ != kNoWaterHandle;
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
    for (WaterHandle* h : {&falls_, &h0_, &cascade_slopes_[0], &cascade_slopes_[1], &rows_, &spd_,
                           &detail_normals_, &no_depth_, &no_sun_depth_, &beds_, &ribbon_albedo_[0], &ribbon_albedo_[1], &froxels_inject_, &froxels_[0], &froxels_[1],
                           &enhanced_bodies_}) {
        drop(*h);
    }
    free_retired(device, true);
    refits_.clear();
    traced_.clear();
    stage_ = nullptr;
    beginning_ = {};
    atlas_across_ = atlas_along_ = 0u;
    froxel_w_ = froxel_h_ = froxel_d_ = 0u;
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

// The caustics' sums and picture, made by the first plan that draws them (the raster path's: no traced shader reads them).
bool WaterGpuPass::ensure_caustics(WaterGpuDevice& device) {
    auto& sums = resources_[static_cast<std::size_t>(WaterResource::CausticsAccum)];
    auto& picture = resources_[static_cast<std::size_t>(WaterResource::Caustics)];
    bool ok = true;
    for (std::uint32_t p = 0; p < 2u; ++p) {
        if (sums[p] == kNoWaterHandle) {
            sums[p] = device.make_image(
                {WaterFormat::R32ui, WaterDim::Tex2DArray, kCausticsSize, kCausticsSize, kCausticsAccumulators, 1u, 1u, "Nebula Water Caustics Sums"});
        }
        if (picture[p] == kNoWaterHandle) {
            picture[p] = device.make_image(
                {WaterFormat::Rgba16f, WaterDim::Tex2DArray, kCausticsSize, kCausticsSize, 2u, 1u, 1u, "Nebula Water Caustics"});
        }
        ok = ok && sums[p] != kNoWaterHandle && picture[p] != kNoWaterHandle;
    }
    return ok;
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

std::uint32_t WaterGpuPass::caustics_body() const noexcept {
    // The largest body of the water class by its surface's footprint (rt_water_medium's choice of the stage's water).
    std::uint32_t best = 0u;
    float area = -1.0f;
    for (std::uint32_t i = 0; i < bodies_.size(); ++i) {
        const FluidBodyDesc& d = bodies_[i].desc;
        if (bodies_[i].fall || d.medium.fluid_class != FluidClass::Water) {
            continue;
        }
        const float a = std::fabs(d.size.x) * std::max(std::fabs(d.size.z), std::fabs(d.size.x));
        if (a > area) {
            area = a;
            best = i;
        }
    }
    return best;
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
        // Every set (group y indexes the list).
        const std::uint32_t running = std::min(d.groups[1], 3u);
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
        c.ring_centre[0] = s.centre.x;
        c.ring_centre[1] = s.centre.y;
        c.quad = d.pass == WaterPass::DisplaceClipmap ? ring_quad(d.ring) : s.spacing;
        c.vertex_count = s.vertex_count;
        const Vec2 eye = d.body < input.body_eyes.size() ? input.body_eyes[d.body] : Vec2{};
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
    case WaterPass::CausticsClear:
    case WaterPass::CausticsSplat:
    case WaterPass::CausticsResolve: {
        if (!plan.caustics.has_value() || bodies_.empty()) {
            break;
        }
        const CausticsLight& light = *plan.caustics;
        const CausticsCascade& cascade = light.cascades[d.cascade & 1u];
        const Body& b = bodies_[caustics_body()];
        CausticsConstantsC c;
        // The cascade's light-space origin carried along the light onto the body's mean surface.
        const Vec3 q = light.right * cascade.origin.x + light.up * cascade.origin.y;
        const float facing = dot(light.sun_dir, b.desc.up);
        const float t = std::fabs(facing) > 1e-4f ? dot(body_surface(b.desc) - q, b.desc.up) / facing : 0.0f;
        put3(c.light_origin, q + light.sun_dir * t);
        c.texel = cascade.texel;
        put3(c.light_right, light.right);
        c.cascade = d.cascade;
        put3(c.light_up, light.up);
        c.waves = b.desc.waves;
        put3(c.sun_dir, light.sun_dir);
        c.ior = b.desc.medium.ior;
        put3(c.sigma_t, b.desc.medium.sigma_a + b.desc.medium.sigma_s);
        c.focus_limit = kCausticsFocusLimit;
        put3(c.plane_origin, body_surface(b.desc));
        c.size = cascade.size;
        put3(c.plane_up, b.desc.up);
        c.photons_per_texel = kCausticsPhotonsPerTexel;
        put3(c.plane_side, b.desc.side);
        put3(c.plane_front, b.desc.front);
        tile4(c.tile, c.k_mean);
        c.depth = b.depth;
        c.ripple[0] = ripple_view(0u, ComputeDispatch::kNoBody);
        c.ripple[1] = ripple_view(1u, ComputeDispatch::kNoBody);
        out[0] = bytes_of(c);
        break;
    }
    case WaterPass::RibbonMaterial:
    case WaterPass::RibbonPlunge: {
        if (body == nullptr || !body->fall || body->ribbon.lip.empty()) {
            break;
        }
        const WaterfallRibbonDesc& r = body->ribbon;
        RibbonConstantsC c;
        bool meets = false;
        put3(c.lip_start, r.lip.front());
        c.drop = r.drop;
        put3(c.lip_end, r.lip.back());
        c.v0 = r.v0;
        put3(c.down, r.down);
        c.aeration_length = r.aeration_length;
        c.scroll_dir[0] = r.scroll_dir.x;
        c.scroll_dir[1] = r.scroll_dir.y;
        c.width = length(r.lip.back() - r.lip.front());
        c.time = frame.time;
        c.atlas_size[0] = atlas_across_;
        c.atlas_size[1] = atlas_along_;
        c.detail_tile = kRibbonDetailTile;
        c.flow_period = kRibbonFlowPeriod;
        put3(c.water_albedo, albedo_of(body->desc.medium));
        c.plunge_samples = d.pass == WaterPass::RibbonPlunge ? d.groups[0] * 64u : 0u;
        put3(c.foam_albedo, {kRibbonFoamAlbedo, kRibbonFoamAlbedo, kRibbonFoamAlbedo});
        if (d.pass == WaterPass::RibbonPlunge) {
            c.splash_first = plunge_records(plan, &d);
            c.plunge_samples = std::min(c.plunge_samples, kSplashCapacity - c.splash_first);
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
        }
        c.plunge_radius = 0.5f * WaterfallRibbonDesc::kThicknessBase;
        c.plunge_frequency = kPlungeFrequency;
        c.plunge_strength = meets ? plunge_strength(r.v0, r.drop, c.width, c.plunge_samples, c.plunge_radius, kPlungeFrequency, frame.step_seconds) : 0.0f;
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
    case WaterProgram::CausticsClear:
        set("g_accumulate", WaterRef::image(res(WaterResource::CausticsAccum, buffer)));
        break;
    case WaterProgram::CausticsSplat: {
        const Body& b = bodies_[caustics_body()];
        set("g_cascade_displacement", WaterRef::image(cascades));
        set("g_cascade_slopes", WaterRef::image(cascade_slopes_[waves]));
        set("g_depth", WaterRef::image(b.depth_image != kNoWaterHandle ? b.depth_image : no_depth_));
        set("g_ripple_shade", WaterRef::image(res(WaterResource::RippleShade, ripples)));
        set("g_accumulate", WaterRef::image(res(WaterResource::CausticsAccum, buffer)));
        break;
    }
    case WaterProgram::CausticsResolve:
        set("g_accumulate", WaterRef::image(res(WaterResource::CausticsAccum, buffer)));
        set("g_caustics_out", WaterRef::image(res(WaterResource::Caustics, buffer)));
        break;
    case WaterProgram::RibbonMaterial:
        if (body == nullptr || !body->fall) {
            return false;
        }
        set("g_detail_normals", WaterRef::image(detail_normals_));
        set("g_normal_roughness", WaterRef::image(res(WaterResource::RibbonAtlas, buffer), 0u, body->fall_slot));
        set("g_albedo_opacity", WaterRef::image(ribbon_albedo_[buffer], 0u, body->fall_slot));
        break;
    case WaterProgram::RibbonPlunge:
        set("g_splashes", WaterRef::buffer(res(WaterResource::Splashes, buffer)));
        break;
    case WaterProgram::FroxelInject:
    case WaterProgram::FroxelIntegrate:
    case WaterProgram::Enhanced: return false;   // record_rt_off binds these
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

bool WaterGpuPass::upload_streams(WaterGpuDevice& device, const WaterComputePlan& plan, const std::vector<WaterBodyGeometry>& geometry) {
    bool ok = true;
    for (const ComputeDispatch& d : plan.dispatches) {
        const bool clip = d.pass == WaterPass::DisplaceClipmap, surface = d.pass == WaterPass::DisplaceSurface;
        if ((!clip && !surface) || d.body >= bodies_.size() || d.body >= geometry.size()) {
            continue;
        }
        const WaterBodyGeometry& g = geometry[d.body];
        Stream& s = bodies_[d.body].rings[clip ? d.ring : 0u];
        const std::uint64_t revision = clip ? g.ring_revisions[d.ring] : g.surface_revision;
        if (revision != 0u && revision == s.revision && s.vertices != kNoWaterHandle) {
            continue;  // the producer's revision as uploaded: nothing copied or hashed
        }
        std::vector<std::uint8_t> vertices;
        std::uint32_t count = 0u;
        Vec2 centre{};
        if (clip) {
            const ClipmapRing* ring = g.rings[d.ring];
            if (ring == nullptr || ring->vertices.empty()) {
                ok = false;
                continue;
            }
            count = static_cast<std::uint32_t>(ring->vertices.size());
            vertices.resize(ring->vertices.size() * sizeof(ClipVertex));
            std::memcpy(vertices.data(), ring->vertices.data(), vertices.size());
            centre = ring->centre;
        } else {
            if (g.surface == nullptr || g.surface->positions.empty()) {
                ok = false;
                continue;
            }
            const SurfaceMesh& m = *g.surface;
            count = static_cast<std::uint32_t>(m.positions.size());
            vertices.resize(static_cast<std::size_t>(count) * 32u);
            for (std::uint32_t i = 0; i < count; ++i) {
                const float row[8] = {m.positions[i].x, m.positions[i].y, m.positions[i].z, i < m.coords.size() ? m.coords[i].x : 0.0f,
                                      i < m.normals.size() ? m.normals[i].x : 0.0f, i < m.normals.size() ? m.normals[i].y : 1.0f,
                                      i < m.normals.size() ? m.normals[i].z : 0.0f, i < m.coords.size() ? m.coords[i].y : 0.0f};
                std::memcpy(vertices.data() + static_cast<std::size_t>(i) * 32u, row, 32u);
            }
        }
        stats_.stream_bytes += vertices.size();
        const RingBlasSlots* slots = clip ? g.slots[d.ring] : nullptr;
        const std::vector<std::uint32_t>* surface_indices = clip || g.surface == nullptr ? nullptr : &g.surface->indices;
        std::uint64_t key = mix(14695981039346656037ull, vertices.data(), vertices.size());
        if (slots != nullptr) {
            key = mix(key, slots->corners.data(), slots->corners.size() * sizeof(std::uint32_t));
        }
        if (surface_indices != nullptr) {
            key = mix(key, surface_indices->data(), surface_indices->size() * sizeof(std::uint32_t));
        }
        if (key == s.key && s.vertices != kNoWaterHandle) {
            s.revision = revision;
            continue;   // unchanged since its last upload
        }
        // Replaced: the old streams freed once no frame in flight reads them.
        retire(s.vertices);
        retire(s.corners);
        retire(s.indices);
        s.indices = kNoWaterHandle;
        s.index_count = 0u;
        for (WaterHandle& h : s.displaced) {
            retire(h);
            h = kNoWaterHandle;
        }
        for (WaterHandle& h : s.blas) {
            retire(h);
            h = kNoWaterHandle;
        }
        s.vertices = device.make_filled_buffer(vertices, clip ? "Nebula Water Ring Vertices" : "Nebula Water Surface Vertices");
        s.vertex_count = count;
        s.centre = centre;
        if (surface_indices != nullptr && surface_indices->size() >= 3u) {
            double edges = 0.0;
            for (std::size_t k = 0; k + 2u < surface_indices->size(); k += 3u) {
                const auto at = [&](std::size_t n) { return g.surface->positions[(*surface_indices)[k + n]]; };
                edges += double{length(at(1u) - at(0u))} + double{length(at(2u) - at(1u))} + double{length(at(0u) - at(2u))};
            }
            s.spacing = static_cast<float>(edges / static_cast<double>(surface_indices->size()));
        }
        s.corners = kNoWaterHandle;
        s.slots = 0u;
        if (slots != nullptr && !slots->corners.empty()) {
            s.corners = device.make_filled_buffer(
                std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(slots->corners.data()), slots->corners.size() * sizeof(std::uint32_t)),
                "Nebula Water Ring Slots");
            s.slots = static_cast<std::uint32_t>(slots->corners.size() / 3u);
        }
        // A surface's triangles, for its structure (refitted straight from its displaced vertices: traced()).
        if (surface_indices != nullptr && !surface_indices->empty()) {
            s.indices = device.make_filled_buffer(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(surface_indices->data()),
                                                                                surface_indices->size() * sizeof(std::uint32_t)),
                                                  "Nebula Water Surface Indices");
            s.index_count = static_cast<std::uint32_t>(surface_indices->size());
        }
        for (std::uint32_t p = 0; p < 2u; ++p) {
            s.displaced[p] = device.make_buffer(std::uint64_t{count} * sizeof(float) * 8u, "Nebula Water Displaced");
            if (s.slots > 0u) {
                s.blas[p] = device.make_buffer(std::uint64_t{s.slots} * 3u * 12u, "Nebula Water BLAS Vertices");
            }
        }
        s.key = key;
        const bool made = s.vertices != kNoWaterHandle && s.displaced[0] != kNoWaterHandle && s.displaced[1] != kNoWaterHandle;
        s.revision = made ? revision : 0u;
        ok = ok && made;
    }
    return ok;
}

bool WaterGpuPass::ensure_atlas(WaterGpuDevice& device, const std::vector<WaterComputeBody>& bodies) {
    std::uint32_t across = atlas_across_, along = atlas_along_;
    for (const WaterComputeBody& b : bodies) {
        if (b.fall) {
            across = std::max(across, b.fall_atlas_across);
            along = std::max(along, b.fall_atlas_along);
        }
    }
    if (falls_count_ == 0u || across == 0u || along == 0u) {
        return true;
    }
    if (across == atlas_across_ && along == atlas_along_ && resources_[static_cast<std::size_t>(WaterResource::RibbonAtlas)][0] != kNoWaterHandle) {
        return true;
    }
    bool ok = true;
    for (std::uint32_t p = 0; p < 2u; ++p) {
        WaterHandle& normal = resources_[static_cast<std::size_t>(WaterResource::RibbonAtlas)][p];
        retire(normal);
        retire(ribbon_albedo_[p]);
        WaterImageDesc d{WaterFormat::Rgba16f, WaterDim::Tex2DArray, across, along, falls_count_, 1u, 1u, "Nebula Water Fall Normals"};
        normal = device.make_image(d);
        d.name = "Nebula Water Fall Albedo";
        ribbon_albedo_[p] = device.make_image(d);
        ok = ok && normal != kNoWaterHandle && ribbon_albedo_[p] != kNoWaterHandle;
    }
    atlas_across_ = across;
    atlas_along_ = along;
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
    const auto runs = [&](WaterPass pass) {
        return std::any_of(plan.dispatches.begin(), plan.dispatches.end(), [&](const ComputeDispatch& d) { return d.pass == pass; });
    };
    if (!upload_streams(device, plan, geometry) || (runs(WaterPass::RibbonMaterial) && !ensure_atlas(device, bodies)) ||
        (runs(WaterPass::CausticsSplat) && !ensure_caustics(device))) {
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
            case WaterResource::RibbonAtlas:
                out.push_back(resources_[static_cast<std::size_t>(r)][p]);
                out.push_back(ribbon_albedo_[p]);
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

bool WaterGpuPass::record_rt_off(WaterGpuDevice& device, const RasterViews& views, const WaterFrameState& frame, std::uint64_t frame_index) {
    if (stage_ == nullptr || bodies_.empty() || frame.width == 0u || frame.height == 0u || frame.froxel_width == 0u || frame.froxel_height == 0u ||
        frame.froxel_slices == 0u || !views.out.bound()) {
        return false;
    }
    frame_ = frame_index;
    free_retired(device, false);
    const std::uint32_t buffer = static_cast<std::uint32_t>(frame_index & 1u);
    // The shafts' volume: injected this frame, integrated into the volume the composite reads; last frame's the history.
    if (frame.froxel_width != froxel_w_ || frame.froxel_height != froxel_h_ || frame.froxel_slices != froxel_d_) {
        retire(froxels_inject_);
        retire(froxels_[0]);
        retire(froxels_[1]);
        WaterImageDesc d{WaterFormat::Rgba16f, WaterDim::Tex3D, frame.froxel_width, frame.froxel_height, 1u, frame.froxel_slices, 1u,
                         "Nebula Water Froxels"};
        froxels_inject_ = device.make_image(d);
        froxels_[0] = device.make_image(d);
        froxels_[1] = device.make_image(d);
        froxel_w_ = frame.froxel_width;
        froxel_h_ = frame.froxel_height;
        froxel_d_ = frame.froxel_slices;
        if (froxels_inject_ == kNoWaterHandle || froxels_[0] == kNoWaterHandle || froxels_[1] == kNoWaterHandle) {
            return false;
        }
    }
    const Body& b = bodies_[caustics_body()];
    const WaterHandle caustics = resources_[static_cast<std::size_t>(WaterResource::Caustics)][buffer];
    const WaterRef sampler{WaterRef::Kind::Image, kNoWaterHandle, 0u, WaterRef::kAllLayers, nullptr, 0u};
    const auto fill = [&](WaterProgram program, std::initializer_list<std::pair<const char*, WaterRef>> refs, WaterBinds& binds) {
        for (const auto& [name, ref] : refs) {
            if (const auto at = water_binding(program, name); at.has_value()) {
                binds.refs[*at] = ref;
            }
        }
    };
    FroxelConstantsC fc;
    put_matrix(fc.clip_to_world, frame.clip_to_world);
    put_matrix(fc.world_to_last_clip, frame.world_to_last_clip);
    put3(fc.eye, frame.eye);
    fc.near_ = frame.froxel_near;
    put3(fc.to_sun, frame.to_sun);
    fc.far_ = frame.froxel_far;
    put3(fc.sun_light, frame.sun_light);
    fc.size = pack_size(frame.froxel_width, frame.froxel_height);
    put3(fc.sky_light, frame.sky_light);
    fc.slices = frame.froxel_slices;
    put3(fc.sigma_a, b.desc.medium.sigma_a);
    fc.g = b.desc.medium.g;
    put3(fc.sigma_s, b.desc.medium.sigma_s);
    fc.ior = b.desc.medium.ior;
    put3(fc.plane_origin, body_surface(b.desc));
    fc.jitter = frame.froxel_jitter;
    put3(fc.plane_up, b.desc.up);
    fc.history = frame.froxel_history;
    put3(fc.plane_side, b.desc.side);
    fc.caustics = caustics != kNoWaterHandle ? 2u : 0u;
    put3(fc.plane_front, b.desc.front);
    fc.shadow_texel = frame.shadow_texel;
    fc.caustics_texel = kCausticsFineTexel;
    fc.caustics_size = kCausticsSize;
    fc.coarse_texel = kCausticsCoarseTexel;
    fc.shadow_bias = frame.shadow_bias;
    put3(fc.shadow_origin, frame.shadow_origin);
    fc.shadow_size = frame.shadow_size;
    put3(fc.shadow_right, frame.shadow_right);
    fc.surface_band = frame.surface_band;
    put3(fc.shadow_up, frame.shadow_up);
    fc.depth = b.depth;
    const std::optional<Vec3> toward = frame.to_sun.y != 0.0f || frame.to_sun.x != 0.0f || frame.to_sun.z != 0.0f ? std::optional<Vec3>(frame.to_sun)
                                                                                                                 : std::nullopt;
    if (toward.has_value()) {
        const CausticsLight light = caustics_light(*toward, Vec3{frame.ripple_centre.x, b.desc.origin.y, frame.ripple_centre.y});
        put3(fc.light_origin, light.right * light.cascades[0].origin.x + light.up * light.cascades[0].origin.y);
        put3(fc.light_right, light.right);
        put3(fc.light_up, light.up);
        put3(fc.coarse_origin, light.right * light.cascades[1].origin.x + light.up * light.cascades[1].origin.y);
    }
    const WaterRef depth = WaterRef::image(b.depth_image != kNoWaterHandle ? b.depth_image : no_depth_);
    const WaterRef caustics_ref = caustics != kNoWaterHandle ? WaterRef::image(caustics) : WaterRef::image(h0_);
    const std::uint32_t gx = (frame.froxel_width + 7u) / 8u, gy = (frame.froxel_height + 7u) / 8u;
    bool ok = true;
    {
        WaterBinds binds;
        fill(WaterProgram::FroxelInject,
             {{"g_last", WaterRef::image(froxels_[buffer ^ 1u])}, {"g_caustics_in", caustics_ref}, {"g_depth", depth},
              {"g_sun_depth", views.sun_depth.bound() ? views.sun_depth : WaterRef::image(no_sun_depth_)}, {"g_clamp", sampler}, {"g_inject", WaterRef::image(froxels_inject_)}},
             binds);
        binds.constants[0] = bytes_of(fc);
        ok = device.dispatch(WaterQueue::Graphics, WaterProgram::FroxelInject, binds, {gx, gy, frame.froxel_slices}) && ok;
    }
    {
        WaterBinds binds;
        fill(WaterProgram::FroxelIntegrate, {{"g_inject", WaterRef::image(froxels_inject_)}, {"g_integrated", WaterRef::image(froxels_[buffer])}}, binds);
        binds.constants[0] = bytes_of(fc);
        ok = device.dispatch(WaterQueue::Graphics, WaterProgram::FroxelIntegrate, binds, {gx, gy, 1u}) && ok;
    }
    {
        EnhancedConstantsC ec;
        put_matrix(ec.clip_to_world, frame.clip_to_world);
        put_matrix(ec.world_to_clip, frame.world_to_clip);
        put3(ec.eye, frame.eye);
        ec.size = pack_size(frame.width, frame.height);
        put3(ec.to_sun, frame.to_sun);
        ec.bodies = static_cast<std::uint32_t>(bodies_.size());
        put3(ec.sun_light, frame.sun_light);
        ec.sky_mips = frame.sky_mips;
        put3(ec.sky_light, frame.sky_light);
        ec.planar_body = views.planar.bound() ? frame.planar_body : 0xFFFFFFFFu;
        put3(ec.planar_origin, frame.planar_origin);
        ec.flags = (frame.eye_under ? kEnhancedEyeUnder : 0u) | kEnhancedShafts | (caustics != kNoWaterHandle ? kEnhancedCaustics : 0u);
        put3(ec.planar_up, frame.planar_up);
        ec.ssr_steps = frame.ssr_steps;
        for (std::uint32_t c = 0; c < 3u; ++c) {
            ec.tile[c] = tiles_[c];
            ec.k_mean[c] = k_mean_[c];
        }
        std::copy(std::begin(fc.light_origin), std::end(fc.light_origin), ec.light_origin);
        ec.caustics_texel = kCausticsFineTexel;
        std::copy(std::begin(fc.light_right), std::end(fc.light_right), ec.light_right);
        ec.caustics_size = kCausticsSize;
        std::copy(std::begin(fc.light_up), std::end(fc.light_up), ec.light_up);
        ec.froxel_near = frame.froxel_near;
        ec.froxel_far = frame.froxel_far;
        ec.froxel_slices = frame.froxel_slices;
        ec.ssr_thickness = frame.ssr_thickness;
        ec.clear_way = frame.clear_way;
        ec.ripple[0] = ripple_view(0u, ComputeDispatch::kNoBody);
        ec.ripple[1] = ripple_view(1u, ComputeDispatch::kNoBody);
        const WaterHandle atlas = resources_[static_cast<std::size_t>(WaterResource::RibbonAtlas)][buffer];
        const WaterRef fall_normal = atlas != kNoWaterHandle ? WaterRef::image(atlas) : WaterRef::image(h0_);
        const WaterRef fall_albedo = ribbon_albedo_[buffer] != kNoWaterHandle ? WaterRef::image(ribbon_albedo_[buffer]) : WaterRef::image(h0_);
        WaterBinds binds;
        fill(WaterProgram::Enhanced,
             {{"g_scene", views.scene},
              {"g_scene_depth", views.scene_depth},
              {"g_water_depth", views.water_depth},
              {"g_water_normal", views.water_normal},
              {"g_water_id", views.water_id},
              {"g_planar", views.planar.bound() ? views.planar : views.scene},
              {"g_sky", views.sky},
              {"g_caustics", caustics_ref},
              {"g_ripple_shade", WaterRef::image(resources_[static_cast<std::size_t>(WaterResource::RippleShade)][copies_.ripples])},
              {"g_cascade_slopes", WaterRef::image(cascade_slopes_[copies_.waves])},
              {"g_fall_normal", fall_normal},
              {"g_fall_albedo", fall_albedo},
              {"g_bodies", WaterRef::buffer(enhanced_bodies_)},
              {"g_depth_field", depth},
              {"g_shafts", WaterRef::image(froxels_[buffer])},
              {"g_clamp", sampler},
              {"g_wrap", sampler},
              {"g_out", views.out}},
             binds);
        binds.constants[0] = bytes_of(ec);
        ok = device.dispatch(WaterQueue::Graphics, WaterProgram::Enhanced, binds, {(frame.width + 7u) / 8u, (frame.height + 7u) / 8u, 1u}) && ok;
    }
    return ok;
}

}  // namespace galaxy::render::water
