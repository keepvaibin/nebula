// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// The water's GPU pass (audit 03 §5-§6, W3 pillar 4): what turns a stage's fluid pak and the frame's compute plan into
// work on a device, for Direct3D 12 and Vulkan alike.
//
//   The stage. WaterGpuStage holds a stage's NFLD pak (cook/fluid_embed.rs: NebulaData/Fluid/<stage>/Fluid.nfld, or
//   FluidMobile.nfld on the mobile tier), validated by load_water_pak, and gives what the tracer's clear layer reads of
//   it: the water's medium (core/rt_walk.h RtFrameInput water_medium) and the falls' table, three RGBA32F texels a fall
//   (RtFrameInput falls, the clear layer's t8: rt_waves.hlsli g_falls), made once a stage as a texture the device fills.
//
//   The programs. Every water compute entry (runtime/shaders/water) with the bindings its file declares, so a back end
//   makes one pipeline layout a file (Direct3D 12: a root signature with root constant buffers, one SRV table, one UAV
//   table and static samplers; Vulkan: one descriptor set layout a space) from the table alone. galaxy_water_tests
//   holds the table to the shaders' own register declarations and thread groups.
//
//   The constants. Each program's constant block, laid out as HLSL lays out a constant buffer (16-byte registers, no
//   member across one, structs and array elements on one), held to the shaders' structs by galaxy_water_tests, and
//   filled from the plan, the stage and the frame (WaterFrameState: what the game and the camera give each frame).
//
//   The recording. WaterGpuPass::record_async walks plan_water_compute's dispatches in order onto the async compute
//   queue (or the graphics queue when the plan is serial), each with its program, its resources (double-buffered by
//   frame parity) and its constants, then its barriers: the compute queue's signal after its last dispatch, the
//   graphics queue's wait on that value before the TLAS build, the acquire of what the compute family wrote, or the
//   serial plan's UAV-to-read barriers.
//
// The device is WaterGpuDevice; the tracer's back ends give one (render/rt/rt_water_device.h), the tests a recorder.

#include "galaxy/render/water/water_compute.h"
#include "galaxy/render/water/water_geometry.h"
#include "galaxy/render/water/water_pak.h"
#include "galaxy/render/water/water_types.h"
#include "galaxy/render/water/water_waves.h"

#include <array>
#include <cstddef>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace galaxy::render::water {

// ---- Where the clear layer reads the falls (core/rt_walk.cpp binds.textures[kFallsPassTexture] = in.falls).

inline constexpr std::uint32_t kPassTextureBase = 5u;    // rt_backend.h PassBinds: textures at t5-t8
inline constexpr std::uint32_t kFallsPassTexture = 3u;   // the fourth: t8
inline constexpr std::uint32_t kFallsRegister = kPassTextureBase + kFallsPassTexture;  // rt_waves.hlsli g_falls : register(t8)
inline constexpr std::uint32_t kFallTexelBytes = 16u;    // RGBA32F
static_assert(kFallsRegister == 8u, "the clear layer's falls are t8");

// The store path of a stage's pak (cook/fluid_embed.rs stage_pak_path, held to it by galaxy_water_tests).
inline constexpr std::string_view kFluidFolder = "NebulaData/Fluid";
[[nodiscard]] std::string stage_pak_path(std::string_view stage, bool mobile);

// ---- The stage.

// A stage's waves before any run: its spectrum's cascades at rest, as the planner reads them (cascades) and as the FFT's first pass
// does (texels: kCascades layers of 256 x 256 RGBA32F, (h0(k), conj(h0(-k)))). Some 70 ms of work, done once, where the pak is
// read (WaterGpuStage::load), never in a frame.
struct WaterWaves {
    std::array<CascadeConstants, 3> cascades{};
    float choppiness = 0.0f;
    std::vector<float> texels;
};
[[nodiscard]] WaterWaves stage_waves(const WaterStageData& data, std::uint32_t seed = 1u);

class WaterGpuStage {
public:
    // Copies `nfld` (16-byte aligned, as the loader views it in place) and validates it. On an error the stage is left
    // empty and the error says why (a truncated pak: PakError::Short or Size).
    [[nodiscard]] PakError load(std::span<const std::byte> nfld);
    void clear() noexcept;

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] const WaterStageData& data() const noexcept { return data_; }
    [[nodiscard]] const RtWaterMedium& medium() const noexcept { return medium_; }
    [[nodiscard]] const WaterWaves& waves() const noexcept { return waves_; }
    // The falls' table: falls() rows of kRtFallTexels RGBA32F texels, row-major, kFallTexelBytes each.
    [[nodiscard]] std::uint32_t falls() const noexcept { return falls_; }
    [[nodiscard]] std::span<const std::uint8_t> falls_texels() const noexcept { return falls_bytes_; }

private:
    struct alignas(kNfldAlign) Block {
        std::byte bytes[kNfldAlign];
    };
    std::vector<Block> blob_;
    WaterStageData data_{};
    RtWaterMedium medium_{};
    WaterWaves waves_{};
    std::uint32_t falls_ = 0u;
    std::vector<std::uint8_t> falls_bytes_;
    bool loaded_ = false;
};

// ---- The programs.

enum class WaterProgram : std::uint8_t {
    FftRows,
    FftColumns,
    FftMips,
    RippleFused,
    DisplaceClipmap,
    DisplaceSurface,
    GatherBlas,
    RibbonPlunge,
};
inline constexpr std::uint32_t kWaterPrograms = 8u;

enum class WaterBind : std::uint8_t {
    Constants,   // ConstantBuffer<T> (b)
    Texture,     // Texture2D / Texture2DArray / Texture3D / TextureCube (t)
    Buffer,      // StructuredBuffer / ByteAddressBuffer (t)
    RwTexture,   // RWTexture2D / RWTexture2DArray / RWTexture3D (u)
    RwBuffer,    // RWStructuredBuffer / RWByteAddressBuffer (u)
    Sampler,     // SamplerState (s)
};
enum class WaterDim : std::uint8_t { None, Tex2D, Tex2DArray, Tex3D, Cube };
enum class WaterSampler : std::uint8_t { None, Clamp, Wrap };   // linear filtering, clamped or wrapped

struct WaterBinding {
    WaterBind kind = WaterBind::Texture;
    std::uint32_t reg = 0u;     // the register's number within its kind
    std::uint32_t space = 0u;
    std::uint32_t count = 1u;   // above 1: an array (the FFT's mip views)
    const char* name = "";      // the shader's own name for it
    WaterDim dim = WaterDim::None;
    WaterSampler sampler = WaterSampler::None;
    std::uint32_t stride = 0u;  // a structured buffer's element; 0: a byte address buffer
};

// One shader file's bindings, every entry of it alike.
struct WaterLayout {
    const char* file = "";   // runtime/shaders/water/<file>
    std::span<const WaterBinding> bindings;
};

struct WaterProgramDesc {
    WaterProgram program = WaterProgram::FftRows;
    std::uint32_t layout = 0u;    // index into water_layouts()
    const char* entry = "";
    const char* table_name = "";  // its row in runtime/shaders/rt/shaders.tsv (use extra): the compiled bytes' name
    std::array<std::uint32_t, 3> threads{};
    // The bindings the entry reads or writes (itself and the functions it calls): the pass binds each of them, and
    // binds nothing else (a resource never bound as a read and a write in one dispatch).
    std::span<const char* const> uses;
};

[[nodiscard]] std::span<const WaterLayout> water_layouts() noexcept;
[[nodiscard]] const WaterProgramDesc& water_program(WaterProgram program) noexcept;
[[nodiscard]] const WaterLayout& water_layout_of(WaterProgram program) noexcept;
// The binding named `name` in the program's layout (its index), or none.
[[nodiscard]] std::optional<std::uint32_t> water_binding(WaterProgram program, std::string_view name) noexcept;
// The program a compute plan's pass runs, or none (BlasRefit: a structure refit the tracer records, no program).
[[nodiscard]] std::optional<WaterProgram> water_program_of(WaterPass pass) noexcept;

// ---- The constant blocks (HLSL constant buffer layout; float4x4 column-major, as HLSL reads it by default).

struct DepthFieldViewC {
    float origin[2]{};
    float texel = 0.0f;
    std::uint32_t size = 0u;   // width | height << 16; 0: no field
};
struct RippleViewC {
    std::int32_t origin[2]{};
    float texel = 0.0f;
    float valid = 0.0f;
    std::uint32_t slice = 0u;
    std::uint32_t pad[3]{};
};
struct FftConstantsC {
    float time[4]{};
    float tile[4]{};
    std::uint32_t cascade_list[4]{};
    std::uint32_t running = 0u;
    float choppiness = 0.0f;
    float pad[2]{};
};
struct RippleGridConstantsC {
    std::int32_t origin[2]{};
    std::int32_t last_origin[2]{};
    float texel = 0.0f;
    float courant2 = 0.0f;
    float damping = 0.0f;
    std::uint32_t substeps = 0u;
};
inline constexpr std::uint32_t kContactsMost = 32u;
inline constexpr std::uint32_t kIceTilesMost = 20u;   // MarioActorParts.cpp cIceStepNum
struct RippleConstantsC {
    RippleGridConstantsC grid[2]{};
    std::uint32_t splashes = 0u;      // the falls' plunge records in t1
    std::uint32_t contacts = 0u;      // in contact[]
    std::uint32_t ice_tiles = 0u;     // in ice[]
    std::uint32_t pad0 = 0u;
    float time = 0.0f;
    float pad[3]{};
    float contact[kContactsMost][4]{};   // the place on the window's plane, the radius, the height it adds at its middle
    float ice[kIceTilesMost][4]{};       // the place, the radius
};
struct DisplaceConstantsC {
    float origin[3]{};
    std::uint32_t kind = 0u;
    float side[3]{};
    float waves = 0.0f;
    float up[3]{};
    float open_cap = 0.0f;
    float front[3]{};
    std::uint32_t ring = 0u;
    float ring_centre[2]{};
    float quad = 0.0f;
    std::uint32_t vertex_count = 0u;
    float eye[2]{};
    float bowl_clock = 0.0f;
    float bowl_share = 0.0f;
    float ring_wave[4]{};
    float ring_rate = 0.0f;
    std::uint32_t anchors = 0u;
    float bowl_radius = 0.0f;
    float pad0 = 0.0f;
    float tile[4]{};
    float k_mean[4]{};
    float anchor[8][4]{};
    DepthFieldViewC depth{};
    RippleViewC ripple[2]{};
};
// The sea as the tracer reads it (rt/rt_sea.hlsli SeaField, SeaBody): what every body shares, and a body's own words. The same
// numbers the mesh was displaced by (DisplaceConstantsC), so the light lies on the waves that stand there.
struct SeaFieldC {
    float tile[4]{};
    float k_mean[4]{};
    float lost[9][4]{};          // the slope variance a wave set's mip no longer shows, by mip
    RippleViewC ripple[2]{};
    float anchor[8][4]{};
    std::uint32_t anchors = 0u;
    float open_cap = 0.0f;
    std::uint32_t pad[2]{};
};
struct SeaBodyC {
    float origin[3]{};
    std::uint32_t kind = 0u;
    float side[3]{};
    float waves = 0.0f;
    float up[3]{};
    float rippled = 0.0f;
    float front[3]{};
    float rate = 0.0f;
    float swell[4]{};            // a bowl's clock and share, or a ring's thetas and heights
    float bed_origin[2]{};
    float bed_texel = 0.0f;
    std::uint32_t bed_size = 0u;
    std::uint32_t bed_first = 0u;
    float radius = 0.0f;         // a bowl's rim
    std::uint32_t pad[2]{};
};
// The stage's bed depths in one image, this many texels a row, field after field (rt_sea.hlsli kSeaBedsAcross).
inline constexpr std::uint32_t kSeaBedsAcross = 4096u;
struct GatherConstantsC {
    float instance[3]{};
    std::uint32_t slots = 0u;
    float side[3]{};
    float quad = 0.0f;
    float front[3]{};
    std::uint32_t pad0 = 0u;
};
struct RibbonConstantsC {
    float plunge_from[2]{};            // the line it falls to, on the ripple window's plane
    float plunge_to[2]{};
    float plunge_radius = 0.0f;
    float plunge_frequency = 0.0f;
    float plunge_strength = 0.0f;
    std::uint32_t plunge_samples = 0u;
    std::uint32_t splash_first = 0u;   // where its records start in g_splashes
    std::uint32_t pad[3]{};
};
static_assert(sizeof(SeaFieldC) == 384 && sizeof(SeaBodyC) == 112, "the sea's words are rt_sea.hlsli's");
static_assert(sizeof(DepthFieldViewC) == 16 && sizeof(RippleViewC) == 32 && sizeof(FftConstantsC) == 64 && sizeof(RippleConstantsC) == 928 &&
                  sizeof(DisplaceConstantsC) == 368 && sizeof(GatherConstantsC) == 48 && sizeof(RibbonConstantsC) == 48,
              "the constant blocks are the shaders' (galaxy_water_tests computes each from the HLSL)");

// A constant block's size, by the HLSL struct's name (the table galaxy_water_tests compares with its own layout of the
// shader's text); 0 for a name it does not hold.
[[nodiscard]] std::uint32_t water_constants_size(std::string_view hlsl_struct) noexcept;

// ---- What the game and the camera give each frame.

struct WaterBodyState {
    float bowl_clock = 0.0f;         // a bowl's swell: its clock (the waves' own) and its share (0: a still sea)
    float bowl_share = 0.0f;
    std::array<float, 4> ring_wave{};  // OceanRing: theta1, theta2, height1, height2
    float ring_rate = 0.0f;
};
struct WaterFrameState {
    float time = 0.0f;               // seconds
    float step_seconds = 1.0f / kGameStepRate;
    Vec3 eye{};                      // world
    // The body the ripple and wake grids lie on (the one nearest Mario) and their centre in its own plane (side, front). A
    // window laid over the world's x and z stretched every ring of a tilted body's water. kNoBody: no ripples.
    std::uint32_t ripple_body = ComputeDispatch::kNoBody;
    Vec2 ripple_centre{};
    std::vector<RippleInjector> contacts;   // what moves through the surface this step, each on that plane (contact_ripple)
    std::vector<IceStepTile> ice;           // the live IceStep tiles, on that plane (x side, z front)
    std::vector<Vec3> anchors;       // Mario and the floaters (the first eight)
    std::vector<WaterBodyState> bodies;   // by body index
    float open_cap = 0.0f;           // WaveSpectrum amplitude_cap_open (0: the full spectrum)
};

// A clipmap body's ring and its BLAS slot map.
struct NetRing {
    ClipmapRing ring;
    RingBlasSlots slots;
};
// A surface body's vertices as displace_surface reads them (place, across; normal, along), its triangles, and its mean edge: the
// shortest wave those can carry is twice it.
struct SurfaceStream {
    std::vector<std::array<float, 8>> vertices;
    std::vector<std::uint32_t> indices;
    float spacing = 0.0f;
};
[[nodiscard]] SurfaceStream surface_stream(SurfaceMesh mesh, FluidBodyKind kind);
// The water geometry the caller builds for its draws and the planner counted (WaterComputeBody's vertex counts): a clipmap body's six
// rings, or a surface body's mesh. What was uploaded stays uploaded for as long as the same ring or surface is given.
struct WaterBodyGeometry {
    std::array<std::shared_ptr<const NetRing>, kClipmapRings> rings{};
    std::shared_ptr<const SurfaceStream> surface;
};

// The pass's own tuning of the falls (waterfall_ribbon.hlsl): the splash records a frame holds, and the plunge's ring wave.
inline constexpr std::uint32_t kSplashCapacity = 1024u;
inline constexpr float kPlungeFrequency = 9.42477796f;      // radians/s (1.5 Hz)
inline constexpr float kPlungeReach = 300.0f;               // units a fall's foot may stand off the water it falls to
inline constexpr std::uint32_t kFftMips = 9u;               // 256 down to 1
// The transposed rows between the FFT's two passes (water_fft_batched.hlsl g_rows): two slices a wave set, F0 and F1 packed in
// the first, F2 and F3 in the second.
inline constexpr std::uint32_t kFftRowSlicesPerCascade = 2u;
inline constexpr std::uint32_t kFftRowLayers = kFftRowSlicesPerCascade * static_cast<std::uint32_t>(WaveSpectrum::kTiles.size());
// What the downsampler keeps a wave set (water_fft_batched.hlsl kSpdStride): the count of groups done, then each group's mip-6
// texel (its displacement and slopes, 6 words).
inline constexpr std::uint32_t kFftMipGroupsDone = 16u;
inline constexpr std::uint32_t kFftMipCounterBytes = 4u + kFftMipGroupsDone * 24u;
// A handle the pass replaced is freed this many frames later, when no frame in flight can read it.
inline constexpr std::uint64_t kWaterHoldFrames = 3u;
// How far a sheet's points may stand off their rest (TracedRing's box): so many times the body's largest wave amplitude, and what a stroke, a fall's
// foot and a splash lift, in units.
inline constexpr float kWaterRises = 4.0f, kWaterStirred = 400.0f;

// ---- The device.

using WaterHandle = std::uint32_t;
inline constexpr WaterHandle kNoWaterHandle = 0xFFFFFFFFu;
enum class WaterFormat : std::uint8_t { Rgba16f, Rg16f, Rg32f, R32ui, Rgba32f, R16ui };
[[nodiscard]] std::uint32_t water_format_bytes(WaterFormat format) noexcept;

struct WaterImageDesc {
    WaterFormat format = WaterFormat::Rgba16f;
    WaterDim dim = WaterDim::Tex2D;
    std::uint32_t width = 0u, height = 0u;
    std::uint32_t layers = 1u;   // Tex2DArray
    std::uint32_t depth = 1u;    // Tex3D
    std::uint32_t mips = 1u;
    const char* name = "";
};

// What a binding of a program is given: an image of the device's (and its first mip: a mip array's views count up from
// it), a buffer of the device's, or a view of the renderer's (`external`: its back end's TextureView, read only).
struct WaterRef {
    enum class Kind : std::uint8_t { None, Image, Buffer, External } kind = Kind::None;
    WaterHandle handle = kNoWaterHandle;
    std::uint32_t mip = 0u;
    std::uint32_t layer = kAllLayers;   // a 2D binding of one layer of an array image; kAllLayers: the whole image
    const void* external = nullptr;
    std::uint32_t external_format = 0u;
    static constexpr std::uint32_t kAllLayers = 0xFFFFFFFFu;
    [[nodiscard]] static WaterRef image(WaterHandle h, std::uint32_t mip = 0u, std::uint32_t layer = kAllLayers) noexcept {
        return {Kind::Image, h, mip, layer, nullptr, 0u};
    }
    [[nodiscard]] static WaterRef buffer(WaterHandle h) noexcept { return {Kind::Buffer, h, 0u, kAllLayers, nullptr, 0u}; }
    [[nodiscard]] static WaterRef view(const void* v, std::uint32_t format) noexcept {
        return {Kind::External, kNoWaterHandle, 0u, kAllLayers, v, format};
    }
    [[nodiscard]] bool bound() const noexcept { return kind != Kind::None; }
};
inline constexpr std::uint32_t kWaterBindingsMost = 24u;
struct WaterBinds {
    std::array<WaterRef, kWaterBindingsMost> refs{};   // by binding index in the program's layout
    std::array<std::vector<std::uint8_t>, 2> constants;   // b0, b1
};

class WaterGpuDevice {
public:
    virtual ~WaterGpuDevice() = default;
    [[nodiscard]] virtual bool async_compute() const noexcept = 0;
    [[nodiscard]] virtual bool separate_families() const noexcept = 0;
    [[nodiscard]] virtual WaterHandle make_image(const WaterImageDesc& desc) = 0;
    // An image filled from the CPU: every layer's (or slice's) rows of mip 0, tightly packed, layer after layer.
    [[nodiscard]] virtual WaterHandle make_filled_image(const WaterImageDesc& desc, std::span<const std::uint8_t> texels) = 0;
    [[nodiscard]] virtual WaterHandle make_buffer(std::uint64_t bytes, const char* name) = 0;
    [[nodiscard]] virtual WaterHandle make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) = 0;
    virtual void free(WaterHandle handle) noexcept = 0;
    // A view of an image for the renderer and the tracer (the falls' table at the clear layer's t8): the back end's
    // TextureView of it, null for none.
    [[nodiscard]] virtual const void* view_of(WaterHandle image, std::uint32_t& format) = 0;
    // Records one dispatch of `program` on `queue` with `binds`; false when the device could not (its pipeline not made).
    virtual bool dispatch(WaterQueue queue, WaterProgram program, const WaterBinds& binds, std::array<std::uint32_t, 3> groups) = 0;
    // The compute queue's submission of what it recorded, signalling `value`; the graphics queue's wait on it before
    // the phase named; the acquire of images and buffers the compute family wrote; a serial plan's UAV-to-read barrier.
    virtual void signal(std::uint64_t value) = 0;
    virtual void wait(std::uint64_t value, GraphicsPhase before) = 0;
    virtual void acquire(std::span<const WaterHandle> written) = 0;
    virtual void uav_to_read(std::span<const WaterHandle> written, GraphicsPhase before) = 0;
    // A plan's recording begins on `queue`: what is made and filled from here until signal (the streams' uploads) goes
    // into that queue's commands, ahead of the dispatches that read it. A device with one queue does nothing.
    virtual void begin_record(WaterQueue queue) { (void)queue; }
};

// ---- The pass.

struct WaterGpuStats {
    std::uint32_t dispatches = 0u;      // recorded this frame
    std::uint32_t refused = 0u;         // a dispatch the device refused (its pipeline not made yet)
    std::uint32_t refits = 0u;          // structure refits handed to the tracer (BlasRefit)
    std::uint32_t barriers = 0u;
};

class WaterGpuPass {
public:
    // The stage's resources on `device`: its falls' table, its bodies, its depth fields, its spectra, and the
    // simulation's double-buffered images and buffers. False (and nothing held) when the device has no memory.
    [[nodiscard]] bool begin_stage(WaterGpuDevice& device, const WaterGpuStage& stage);
    // The same over several frames (ray tracing's warming, core/rt_warming.h): one thing at least a call, none begun past `until`
    // (null: no limit). More: called again with the same stage; another stage, or end_stage, begins it anew. The stage's water is
    // recorded only once this said Ready.
    enum class Begun : std::uint8_t { More, Ready, Refused };
    [[nodiscard]] Begun begin_stage_some(WaterGpuDevice& device, const WaterGpuStage& stage, const std::chrono::steady_clock::time_point* until);
    void end_stage(WaterGpuDevice& device) noexcept;

    // The falls' table (the clear layer's t8 view: core/rt_walk.h RtFrameInput falls), null without falls.
    [[nodiscard]] const void* falls_view(WaterGpuDevice& device, std::uint32_t& format) const;
    // The falls' table made again from `texels` (rt_fall_texels' rows, RGBA32F): the chosen scenario's falls once the
    // game names its zones. The table before is freed (the device keeps it until the frames that read it are done); no
    // rows leave none. False when the device would not make it.
    [[nodiscard]] bool set_falls(WaterGpuDevice& device, std::span<const std::array<float, 4>> texels);
    [[nodiscard]] WaterHandle falls_image() const noexcept { return falls_; }

    // The sea for the tracer, as the last record_async left it: its images in rt_sea.hlsli's order (the waves' shift, their slopes,
    // the ripples, the beds), and its words. sea_made: the waves have been computed since the stage began.
    [[nodiscard]] bool sea_made() const noexcept { return stage_ != nullptr && copies_.waves_made; }
    [[nodiscard]] std::array<WaterHandle, 4> sea_images() const noexcept;
    [[nodiscard]] SeaFieldC sea_field() const noexcept;
    [[nodiscard]] SeaBodyC sea_body(std::uint32_t body) const noexcept;

    // The frame's async compute work, as `plan` orders it (validated: a plan validate_water_compute refuses records
    // nothing and returns its reasons).
    [[nodiscard]] std::vector<std::string> record_async(WaterGpuDevice& device, const WaterComputePlan& plan,
                                                        const std::vector<WaterComputeBody>& bodies, const WaterComputeInput& input,
                                                        const std::vector<WaterBodyGeometry>& geometry, const WaterFrameState& frame);
    // What the last record_async asked of the tracer: the ring BLAS refits, in order.
    [[nodiscard]] const std::vector<BlasUpdate>& refits() const noexcept { return refits_; }
    // Each refit as the tracer builds it (rt::Geometry::move_refitted): the stream its structure is refitted from in
    // this frame's double buffer (a ring's gathered slots, float3 a corner, non-indexed, relative to `translation`; a
    // surface's displaced vertices, 32 bytes each with the place first, by its index list, in the world), and where its
    // instance stands in the world (the ring's snapped TLAS translation; 0 for a surface).
    struct TracedRing {
        std::uint32_t body = 0u, ring = 0u;
        WaterHandle vertices = kNoWaterHandle;
        std::uint32_t stride = 12u, vertex_count = 0u;
        WaterHandle indices = kNoWaterHandle;
        std::uint32_t index_count = 0u;
        Vec3 translation{};
        Vec3 low{}, high{};  // the box its points lie in whatever the waves do, in the world
        // Which triangles these are: another number once the stream's own vertices, slots or triangles were replaced (a ring cut otherwise
        // where the eye moved it, its slots handed to other triangles). A structure refitted over them would keep the old ones' tree.
        std::uint64_t revision = 0u;
    };
    [[nodiscard]] const std::vector<TracedRing>& traced() const noexcept { return traced_; }
    [[nodiscard]] const WaterGpuStats& stats() const noexcept { return stats_; }
    // Where each lasting state stands (WaterComputeInput::last of the next plan).
    [[nodiscard]] const WaterCopies& copies() const noexcept { return copies_; }
    [[nodiscard]] std::uint32_t ripple_buffer() const noexcept { return copies_.ripples; }
    // The handle a resource has in the double buffer `buffer` (kNoWaterHandle outside a stage).
    [[nodiscard]] WaterHandle resource(WaterResource resource, std::uint32_t buffer) const noexcept;

    // The constant blocks a plan's dispatch is given (exposed for the tests).
    [[nodiscard]] std::array<std::vector<std::uint8_t>, 2> constants_for(const ComputeDispatch& d, const WaterComputePlan& plan,
                                                                         const WaterComputeInput& input, const WaterFrameState& frame) const;

private:
    // A stream of the body's (a ring's or its surface's): what it was uploaded from, the vertices, the BLAS slot
    // corners, and the double-buffered displaced vertices and BLAS vertices.
    struct Stream {
        std::shared_ptr<const void> source;
        std::uint64_t revision = 0u;  // TracedRing's
        WaterHandle vertices = kNoWaterHandle;
        std::uint32_t vertex_count = 0u;
        std::uint32_t room = 0u;      // the vertices `displaced` holds
        WaterHandle corners = kNoWaterHandle;
        std::uint32_t slots = 0u;
        std::array<WaterHandle, 2> displaced{kNoWaterHandle, kNoWaterHandle};
        std::array<WaterHandle, 2> blas{kNoWaterHandle, kNoWaterHandle};
        WaterHandle indices = kNoWaterHandle;  // a surface's triangles (its structure's index list)
        std::uint32_t index_count = 0u;
        float spacing = 0.0f;  // SurfaceStream's
        Vec3 low{}, high{};    // where its points rest: a surface's in the world, a ring's along the body's side (x) and front (z)
    };
    struct Body {
        FluidBodyDesc desc{};
        float rise = 0.0f;  // the farthest its waves carry a point of it from where it rests, units (kWaterRises)
        DepthFieldViewC depth{};
        WaterHandle depth_image = kNoWaterHandle;
        std::uint32_t bed_first = 0u;                // its field's first texel in beds_
        std::array<Stream, kClipmapRings> rings{};   // a surface body's in rings[0]
        bool fall = false;
        WaterfallRibbonDesc ribbon{};
    };
    [[nodiscard]] bool bind_dispatch(const ComputeDispatch& d, const WaterComputePlan& plan, WaterBinds& binds) const;
    [[nodiscard]] RippleViewC ripple_view(std::uint32_t grid, std::uint32_t body) const noexcept;
    bool upload_streams(WaterGpuDevice& device, const WaterComputePlan& plan, const std::vector<WaterBodyGeometry>& geometry);
    void retire(WaterHandle handle);
    void free_retired(WaterGpuDevice& device, bool all);
    std::uint64_t uploads_ = 0u;  // the last revision given a stream: never given twice, whatever the stage
    std::vector<std::pair<std::uint64_t, WaterHandle>> retired_;
    std::uint64_t frame_ = 0u;

    // A stage being begun (begin_stage_some): the next thing to make, and what the bodies before it gathered.
    struct Beginning {
        const WaterGpuStage* stage = nullptr;  // null: none
        std::uint32_t next = 0u;
        std::vector<std::uint16_t> beds;
    } beginning_;
    const WaterGpuStage* stage_ = nullptr;
    std::vector<Body> bodies_;
    WaterHandle falls_ = kNoWaterHandle;
    WaterHandle h0_ = kNoWaterHandle;
    WaterHandle cascade_slopes_[2]{kNoWaterHandle, kNoWaterHandle};
    WaterHandle rows_ = kNoWaterHandle;
    WaterHandle spd_ = kNoWaterHandle;
    // What a program reads for a body with no depth field (its shaders never sample it: the field's size is 0): a 1 x 1
    // R16ui field holding the cook's "no bed within reach".
    WaterHandle no_depth_ = kNoWaterHandle;
    WaterHandle beds_ = kNoWaterHandle;          // every field in one image, for the tracer
    std::array<std::array<WaterHandle, 2>, kWaterResources> resources_ = [] {
        std::array<std::array<WaterHandle, 2>, kWaterResources> none{};
        none.fill({kNoWaterHandle, kNoWaterHandle});  // a zero is a handle: the first stage's begin freed another's
        return none;
    }();
    std::array<float, 3> tiles_{};
    float choppiness_ = 0.8f;
    std::array<float, 3> k_mean_{};
    std::array<std::array<float, 9>, 3> lost_{};   // CascadeConstants::filtered_slope_variance
    // The frame the last record drew (sea_field, sea_body).
    std::vector<WaterBodyState> states_;
    std::vector<Vec3> anchors_;
    float open_cap_ = 0.0f;
    std::array<std::array<std::int32_t, 2>, 2> ripple_origin_{};       // this step's window, by grid
    std::array<std::array<std::int32_t, 2>, 2> ripple_last_origin_{};
    bool ripple_valid_ = false;
    std::uint32_t ripple_body_ = ComputeDispatch::kNoBody;   // whose plane the grids lie on
    WaterCopies copies_{};
    std::vector<BlasUpdate> refits_;
    std::vector<TracedRing> traced_;
    WaterGpuStats stats_{};
};

}  // namespace galaxy::render::water
