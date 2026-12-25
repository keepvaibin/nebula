// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The ray tracer's back end on Metal (docs/APPLE.md, "State"). The render core holds a tracer whatever the renderer
// (rt_backend.h) and starts it only on a device whose capabilities say it can trace (rt_caps.h), which the Metal
// renderer never reports yet. Without the CMake option NEBULA_METAL_RAY_TRACING (platform/apple/metal.cmake), or
// compiled as C++, every method is a refusal the core links against. With it, as Objective-C++: structures in
// placement heaps, bottom- and top-level builds, refits, compaction, and the passes: the tracer's shaders as MSL
// (platform/apple/tools/rt_shaders_msl.cpp; their argument indices: rt_mtl_indices.h), one compute pipeline each, images, counters.
#include "galaxy/benchmark.h"
#include "galaxy/launch_args.h"
#include "galaxy/render/rt/rt_active.h"
#include "galaxy/render/rt/rt_denoiser.h"
#include "galaxy/render/rt/rt_backend.h"
#include "galaxy/render/rt/rt_shaders.h"

#include <cstdio>

#if defined(__OBJC__) && defined(NEBULA_METAL_RAY_TRACING)
#define GALAXY_RT_METAL 1
#endif

#if defined(GALAXY_RT_METAL) && defined(GALAXY_RT_MSL)
#include "rt_shaders_msl.h"  // kRtShaders: each shader's MSL and threadgroup size, in RtShader's order
#endif

#if defined(GALAXY_RT_METAL)
#import <Metal/Metal.h>
#import <objc/message.h>
#include <TargetConditionals.h>

#include "galaxy/render/mtl/mtl_context.h"
#include "galaxy/render/mtl/shader_msl.h"
#include "render/mtl/rt_mtl_indices.h"
#include "render/gpu_pass_times_spans.h"
#include "render/rt/rt_scene.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#endif

namespace galaxy::render {

#if defined(GALAXY_RT_METAL) && defined(GALAXY_RT_MSL)
static_assert(sizeof(kRtShaders) / sizeof(kRtShaders[0]) == static_cast<unsigned>(RtShader::Count),
              "shaders.tsv and RtShader list the same shaders");

RtShaderBytes rt_shader(RtShader shader) noexcept {
    const auto index = static_cast<unsigned>(shader);
    if (index >= static_cast<unsigned>(RtShader::Count)) {
        return {};
    }
    return {kRtShaders[index].data, kRtShaders[index].size};
}

bool rt_shaders_present() noexcept { return true; }
#else
RtShaderBytes rt_shader(RtShader) noexcept { return {}; }

bool rt_shaders_present() noexcept { return false; }
#endif

namespace rt {

#if defined(GALAXY_RT_METAL)

namespace {

constexpr unsigned kShaderCount = static_cast<unsigned>(RtShader::Count);
constexpr std::uint64_t kCountersBytes = std::uint64_t{kCounterWords} * 4u;  // the occluder bins after the counters
// Bytes a buffer slot the pass leaves empty reads (zeros, as Direct3D 12's null descriptors and Vulkan's robust ones).
constexpr std::uint64_t kNullBufferBytes = 4096u;

// A shader's library and pipeline from its MSL (MSL 3.1: rt_shaders_msl.cpp), with the indices it declares (its
// pipeline's binding reflection) so a pass's empty slots get an object of the declared kind. Nil and a reason when the
// device refuses it.
// Metal's texture argument table holds 128 entries on Apple's GPUs (the water's programs number theirs from 0 in register
// order, translate_rt_shaders_msl.py place_water); buffers 31, samplers 16.
constexpr std::uint32_t kTextureIndices = 128u;

struct Pipeline {
    id<MTLComputePipelineState> state = nil;
    std::uint32_t buffers = 0u;   // bit n: [[buffer(n)]] declared
    std::uint32_t samplers = 0u;  // bit n: [[sampler(n)]] declared
    std::array<bool, kTextureIndices> textures{};  // [[texture(n)]] declared
    std::array<MTLTextureType, kTextureIndices> texture_type{};
    std::array<bool, kTextureIndices> texture_uint{};
    unsigned threads[3]{};
};

// A compute pipeline from MSL text (MSL 3.1, entry main0) with the indices it declares (its binding reflection), so a
// dispatch's empty slots get an object of the declared kind. Nil and a reason when the device refuses it.
// `stated`: the arithmetic is compiled as the text states it. Metal's default is its fast mode, which may reorder it and
// takes no value for infinite or not a number.
Pipeline make_compute(id<MTLDevice> device, const char* text, std::size_t size, const unsigned (&threads)[3], const char* label,
                      const char*& why, bool stated = false) API_AVAILABLE(macos(14.0), ios(17.0));
Pipeline make_compute(id<MTLDevice> device, const char* text, std::size_t size, const unsigned (&threads)[3], const char* label,
                      const char*& why, bool stated) {
    Pipeline made;
    @autoreleasepool {
        NSString* source = [[NSString alloc] initWithBytes:text length:size encoding:NSUTF8StringEncoding];
        MTLCompileOptions* options = [MTLCompileOptions new];
        options.languageVersion = MTLLanguageVersion3_1;
        if (stated) {
            if (@available(macOS 15.0, iOS 18.0, *)) {
                options.mathMode = MTLMathModeSafe;
            } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                options.fastMathEnabled = NO;
#pragma clang diagnostic pop
            }
        }
        NSError* error = nil;
        id<MTLLibrary> library = source != nil ? [device newLibraryWithSource:source options:options error:&error] : nil;
        id<MTLFunction> function = library != nil ? [library newFunctionWithName:@"main0"] : nil;
        if (function == nil) {
            why = "the MSL does not compile";
            if (error != nil) {
                std::fprintf(stderr, "[rt] metal: %s: %s\n", label, error.localizedDescription.UTF8String);
            }
            return made;
        }
        MTLComputePipelineDescriptor* descriptor = [MTLComputePipelineDescriptor new];
        descriptor.computeFunction = function;
        descriptor.label = [NSString stringWithUTF8String:label];
        MTLComputePipelineReflection* reflection = nil;
        made.state = [device newComputePipelineStateWithDescriptor:descriptor
                                                           options:MTLPipelineOptionBindingInfo
                                                        reflection:&reflection
                                                             error:&error];
        if (made.state == nil) {
            why = "the pipeline is refused";
            if (error != nil) {
                std::fprintf(stderr, "[rt] metal: %s: %s\n", label, error.localizedDescription.UTF8String);
            }
            return made;
        }
        const unsigned group = threads[0] * threads[1] * threads[2];
        if (group == 0u || group > made.state.maxTotalThreadsPerThreadgroup) {
            why = "its threadgroup is larger than the pipeline takes";
            made.state = nil;
            return made;
        }
        std::memcpy(made.threads, threads, sizeof(made.threads));
        for (id<MTLBinding> binding in reflection.bindings) {
            const NSUInteger at = binding.index;
            // The scene is a binding of its own type at its buffer index.
            if (binding.type == MTLBindingTypeBuffer || binding.type == MTLBindingTypeInstanceAccelerationStructure) {
                made.buffers |= at < 32u ? 1u << at : 0u;
            } else if (binding.type == MTLBindingTypeSampler) {
                made.samplers |= at < 32u ? 1u << at : 0u;
            } else if (binding.type == MTLBindingTypeTexture && at < kTextureIndices) {
                made.textures[at] = true;
                const id<MTLTextureBinding> texture = (id<MTLTextureBinding>)binding;
                made.texture_type[at] = texture.textureType;
                made.texture_uint[at] = texture.textureDataType == MTLDataTypeUInt;
            }
        }
    }
    return made;
}

Pipeline make_pipeline(id<MTLDevice> device, unsigned index, const char*& why) API_AVAILABLE(macos(14.0), ios(17.0));
Pipeline make_pipeline(id<MTLDevice> device, unsigned index, const char*& why) {
#if defined(GALAXY_RT_MSL)
    char label[32];
    std::snprintf(label, sizeof(label), "tracer shader %u", index);
    // A black hole's bent rays are compiled as stated. In the fast mode whole SIMD groups of them (cells of 8 by 4 pixels)
    // lost their blue, or their red, about the hole: 169 to 231 cells a picture in Beach Bowl, none as stated. The other
    // programs show no such cells, and the whole tracer compiled so takes 8 to 9 % longer.
    const bool stated = index == static_cast<unsigned>(RtShader::ApplyLens);
    return make_compute(device, kRtShaders[index].data, kRtShaders[index].size, kRtShaders[index].threads, label, why, stated);
#else
    (void)device;
    (void)index;
    why = "this build holds no MSL";
    return {};
#endif
}

#if defined(GALAXY_RT_MSL)
// The water's program of this name in the header (kRtWaterPrograms); null: the build has none of that name.
const RtMslBinding* water_bindings(std::string_view name, std::size_t& count, std::size_t& at) {
    for (std::size_t i = 0; i < sizeof(kRtWaterPrograms) / sizeof(kRtWaterPrograms[0]); ++i) {
        if (name == kRtWaterPrograms[i].name) {
            count = kRtWaterPrograms[i].binding_count;
            at = i;
            return kRtWaterPrograms[i].bindings;
        }
    }
    return nullptr;
}
#endif

// A layout binding's register class in the HLSL (b, t, u, s) and its kind in Metal's tables (buffer, texture, sampler).
char register_class(ProgramBind kind) {
    switch (kind) {
    case ProgramBind::Constants: return 'b';
    case ProgramBind::Texture:
    case ProgramBind::Buffer: return 't';
    case ProgramBind::RwTexture:
    case ProgramBind::RwBuffer: return 'u';
    case ProgramBind::Sampler: return 's';
    }
    return '?';
}
char metal_kind(ProgramBind kind) {
    switch (kind) {
    case ProgramBind::Constants:
    case ProgramBind::Buffer:
    case ProgramBind::RwBuffer: return 'b';
    case ProgramBind::Texture:
    case ProgramBind::RwTexture: return 't';
    case ProgramBind::Sampler: return 's';
    }
    return '?';
}
MTLTextureType texture_type_of(ProgramDim dim) {
    switch (dim) {
    case ProgramDim::Tex2DArray: return MTLTextureType2DArray;
    case ProgramDim::Tex3D: return MTLTextureType3D;
    case ProgramDim::Cube: return MTLTextureTypeCube;
    case ProgramDim::None:
    case ProgramDim::Tex2D: break;
    }
    return MTLTextureType2D;
}
std::uint32_t layers_of(const ProgramImageDesc& desc) {
    return desc.dim == ProgramDim::Cube ? 6u : desc.dim == ProgramDim::Tex2DArray ? desc.layers : 1u;
}

// A page: a placement heap structures are made in at the caller's offsets, or a scratch buffer.
struct Page {
    id<MTLHeap> heap = nil;
    id<MTLBuffer> scratch = nil;
    std::uint64_t bytes = 0u;
};

// Instance options by name (rt_scene.h's kInstance* are Direct3D 12's and Vulkan's bits).
MTLAccelerationStructureInstanceOptions options_of(std::uint32_t flags) {
    MTLAccelerationStructureInstanceOptions options = MTLAccelerationStructureInstanceOptionNone;
    if ((flags & kInstanceNoCull) != 0u) {
        options |= MTLAccelerationStructureInstanceOptionDisableTriangleCulling;
    }
    if ((flags & kInstanceFlip) != 0u) {
        options |= MTLAccelerationStructureInstanceOptionTriangleFrontFacingWindingCounterClockwise;
    }
    if ((flags & kInstanceNotOpaque) != 0u) {
        options |= MTLAccelerationStructureInstanceOptionNonOpaque;
    }
    return options;
}

// The tracer's image formats as Metal's (vk/rt_vk_backend.cpp format_of: the same channels and encodings).
MTLPixelFormat format_of(ImageFormat format) {
    switch (format) {
    case ImageFormat::Rgba8: return MTLPixelFormatRGBA8Unorm;
    case ImageFormat::Rgba16f: return MTLPixelFormatRGBA16Float;
    case ImageFormat::Rg16f: return MTLPixelFormatRG16Float;
    case ImageFormat::R16f: return MTLPixelFormatR16Float;
    case ImageFormat::R8: return MTLPixelFormatR8Unorm;
    case ImageFormat::Rgb10a2: return MTLPixelFormatRGB10A2Unorm;
    case ImageFormat::Rgba32f: return MTLPixelFormatRGBA32Float;
    case ImageFormat::Rgba32ui: return MTLPixelFormatRGBA32Uint;
    case ImageFormat::Rg32ui: return MTLPixelFormatRG32Uint;
    case ImageFormat::R32ui: return MTLPixelFormatR32Uint;
    case ImageFormat::Rg32f: return MTLPixelFormatRG32Float;
    case ImageFormat::R16ui: return MTLPixelFormatR16Uint;
    case ImageFormat::R11g11b10f: return MTLPixelFormatRG11B10Float;
    case ImageFormat::R32f: return MTLPixelFormatR32Float;
    case ImageFormat::Rg8: return MTLPixelFormatRG8Unorm;
    case ImageFormat::Rgba16: return MTLPixelFormatRGBA16Unorm;
    case ImageFormat::Rg16: return MTLPixelFormatRG16Unorm;
    }
    return MTLPixelFormatInvalid;
}

// Holds a Metal object until the GPU has passed the frame that may still name it (mtl::Context::defer), as every Metal
// object of the renderer is let go.
void release_later(id object) {
    if (object != nil) {
        mtl::Context::get().defer([held = object]() { (void)held; });
    }
}

#if defined(GALAXY_RT_MSL)
constexpr unsigned kWaterCount = static_cast<unsigned>(sizeof(kRtWaterPrograms) / sizeof(kRtWaterPrograms[0]));
#else
constexpr unsigned kWaterCount = 0u;
#endif

// The passes' pipelines and the water programs', and who makes them: threads of their own while the frames go on, as Vulkan's
// and Direct3D 12's (RtMaking). Made one after another on the render thread, ray tracing turned on in play stood the picture
// still for 16 s, and the water's programs, made at the warming, for 47 ms in one frame. Numbered for the maker: the passes by
// RtShader, then the water's programs in the header's order.
// A program from outside this build (ProgramCode): its pipeline (nil: refused).
struct CodeProgram {
    ProgramCode code{};
    id<MTLComputePipelineState> state = nil;
};

struct PassSet {
    id<MTLDevice> device = nil;
    // The programs from outside: the start's (g_start_codes), made by the same threads after the water's, then those asked for since; every one's
    // function lies in one library, opened with the first.
    std::array<CodeProgram, kStartCodesMost> codes;
    unsigned code_count = 0u;
    id<MTLLibrary> code_library = nil;
    Pipeline pipelines[kShaderCount];
    std::array<Pipeline, kWaterCount == 0u ? 1u : kWaterCount> water;
    std::array<std::atomic<bool>, kWaterCount == 0u ? 1u : kWaterCount> water_made{};
    std::atomic<bool> leaving{false};  // let go: a water program not begun is left to make_program
    std::chrono::steady_clock::time_point making_since{};
    unsigned making_count = 0u, making_later = 0u;
    RtMaking maker;  // last: its end waits for its threads, which write the rest
    PassSet() = default;
    PassSet(const PassSet&) = delete;
    PassSet& operator=(const PassSet&) = delete;
    ~PassSet() {
        leaving.store(true, std::memory_order_release);
        maker.wait();
        for (Pipeline& pipeline : pipelines) {
            release_later(pipeline.state);
        }
        for (Pipeline& pipeline : water) {
            release_later(pipeline.state);
        }
        for (CodeProgram& program : codes) {
            release_later(program.state);
        }
    }
    void open_code_library(const ProgramCode& code) {
        if (code_library == nil && !code.bytes.empty()) {
            NSError* error = nil;
            // (The bytes are copied: the plug-in's lie at no address the dispatch data may keep.)
            dispatch_data_t data = dispatch_data_create(code.bytes.data(), code.bytes.size(), nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
            code_library = [device newLibraryWithData:data error:&error];
            if (code_library == nil) {
                std::fprintf(stderr, "[rt] metal: the plug-in's library: %s\n", error != nil ? error.localizedDescription.UTF8String : "refused");
            }
        }
    }
    void make_code(unsigned at) {
        CodeProgram& program = codes[at];
        const char* const name = program.code.name;
        if (const std::string_view fault = program_code_fault(program.code); !fault.empty()) {
            std::fprintf(stderr, "[rt] metal: program %s: %.*s\n", name, static_cast<int>(fault.size()), fault.data());
            return;
        }
        @autoreleasepool {
            const auto began = std::chrono::steady_clock::now();
            NSError* error = nil;
            id<MTLFunction> function = [code_library newFunctionWithName:[NSString stringWithUTF8String:program.code.entry]];
            program.state = function != nil ? [device newComputePipelineStateWithFunction:function error:&error] : nil;
            if (program.state == nil || program.code.group_x * program.code.group_y > program.state.maxTotalThreadsPerThreadgroup) {
                program.state = nil;
                std::fprintf(stderr, "[rt] metal: program %s: %s\n", name, error != nil ? error.localizedDescription.UTF8String : "refused");
                return;
            }
            ::galaxy::bench::note_pipeline(name, ::galaxy::bench::PipelineSet::Tracer, began, true);
        }
    }
    // One of the maker's, or a pass at its first dispatch. False: the device refused it, said here.
    bool make(unsigned index) {
        const char* why = nullptr;
        if (@available(macOS 14.0, iOS 17.0, *)) {
            if (index < kShaderCount) {
                pipelines[index] = make_pipeline(device, index, why);
                if (pipelines[index].state != nil) {
                    return true;
                }
                std::fprintf(stderr, "[rt] metal: shader %u: %s\n", index, why != nullptr ? why : "refused");
                return false;
            }
            if (index >= kShaderCount + kWaterCount) {
                make_code(index - kShaderCount - kWaterCount);
                return true;  // (a refused one is told: the tracer runs without the plug-in)
            }
#if defined(GALAXY_RT_MSL)
            const unsigned at = index - kShaderCount;
            if (!leaving.load(std::memory_order_acquire)) {
                water[at] = make_compute(device, kRtWaterPrograms[at].data, kRtWaterPrograms[at].size, kRtWaterPrograms[at].threads,
                                         kRtWaterPrograms[at].name, why);
                water_made[at].store(water[at].state != nil, std::memory_order_release);
            }
            return true;  // (a refused one is make_program's to tell: the tracer runs without the water)
#endif
        }
        return false;
    }
    void begin() {
        std::vector<unsigned> passes;
        const bool reference_drawn = ::galaxy::rt_diagnosing(::galaxy::kRtDiagnoseReference | ::galaxy::kRtDiagnosePaths);
        for (unsigned index = 0; index < kShaderCount; ++index) {
            // The probe is shaders_load's, and Metal has no opacity micromaps: never a pass here (make_every_pass).
            if (index == static_cast<unsigned>(RtShader::Probe) || index == static_cast<unsigned>(RtShader::Omm)) {
                continue;
            }
            if (!rt_shader_made_at_start(static_cast<RtShader>(index), reference_drawn)) {
                ++making_later;
                continue;
            }
            passes.push_back(index);
        }
        for (unsigned at = 0; at < kWaterCount; ++at) {
            passes.push_back(kShaderCount + at);
        }
        code_count = static_cast<unsigned>(std::min<std::size_t>(g_start_codes.size(), kStartCodesMost));
        for (unsigned at = 0; at < code_count; ++at) {
            codes[at].code = g_start_codes[at];
            open_code_library(codes[at].code);
            passes.push_back(kShaderCount + kWaterCount + at);
        }
        making_since = std::chrono::steady_clock::now();
        making_count = static_cast<unsigned>(passes.size());
        maker.begin(std::move(passes), [this](unsigned index) { return make(index); });
    }
};
// The passes of a start turned off while they were being made (Backend::stop): one set, the render thread's. A start on the same
// device takes it up, so nothing is compiled twice; else that start frees it. Metal hands out one device object for a GPU, so
// it outlives a lost device too.
PassSet* g_left = nullptr;

}  // namespace

struct Backend::State {
    id<MTLDevice> device = nil;
    std::vector<Page> pages;
    std::vector<std::uint32_t> free_pages;
    std::vector<id<MTLAccelerationStructure>> structures;  // Structure::handle - 1
    std::vector<std::uint64_t> free_structures;
    std::vector<id<MTLBuffer>> buffers;  // make_buffer's
    // Each of make_buffer's address in the context's space (mtl_context.h register_address): buffer_address gives it,
    // and every address a pass or a build is handed resolves through the context, the renderer's and these alike.
    std::vector<std::uint64_t> buffer_addresses;
    std::vector<std::uint32_t> free_buffers;
    std::vector<std::shared_ptr<mtl::Texture>> images;  // make_image's (the renderer's own kind: image_to_copy/sample)
    // make_heap's: placement heaps, hazards tracked (Metal orders the encoders over the textures placed in them).
    std::vector<id<MTLHeap>> heaps;
    // make_program_image's: their textures, descriptions, and the views the programs' bindings took of them (by type,
    // first mip, mips, first layer, layers), made once.
    struct ProgramImage {
        id<MTLTexture> texture = nil;
        ProgramImageDesc desc{};
        std::uint64_t bytes = 0u;
        std::map<std::array<std::uint32_t, 5>, id<MTLTexture>> views;
    };
    std::vector<ProgramImage> program_images;
    // The water's programs (make_program): each its pipeline, its layout and each binding's index in Metal's tables, by
    // the header's binding table (kRtWaterPrograms).
    struct Program {
        Pipeline pipeline;
        std::vector<ProgramBinding> layout;
        std::vector<std::uint32_t> index;
    };
    std::vector<Program> programs;
    std::vector<std::string> program_refused;  // told once a name
    const char* program_check_told = nullptr;
    id<MTLSamplerState> program_samplers[2]{};  // linear, every mip: clamped, wrapped (ProgramSampler)
    id<MTLSamplerState> nearest = nil;          // clamped: the programs' from outside (ProgramCode), beside program_samplers[0]
    id<MTLSamplerState> wrap = nil;             // the table's s0 (rt_bindings.hlsli): linear, repeating, every mip
    Live live_now{};
    std::unique_ptr<PassSet> set;  // its passes and who makes them; kept past a stop while busy
    bool running = false;          // the start's pipelines all made (poll)
    id<MTLCommandBuffer> commands = nil;
    id<MTLAccelerationStructureCommandEncoder> builds = nil;
    bool builds_refit = false;  // what the last primitive structure work was (Backend::build)
    id<MTLComputeCommandEncoder> passes = nil;
    bool passes_resident = false;  // this compute encoder has made the structures and the texture table resident
    unsigned frame_slot = 0u;
    id<MTLBuffer> sizes[kFramesInFlight]{};  // kSizeSlots 64-bit answers a frame slot, shared memory
    // Each frame slot's instances in Metal's layout, written here from the renderer's (build_scene); the slot's last
    // frame has finished when it comes round, and a buffer outgrown this frame is held until then.
    id<MTLBuffer> instances[kFramesInFlight]{};
    std::uint64_t instances_at[kFramesInFlight]{};
    std::vector<id<MTLBuffer>> outgrown[kFramesInFlight];
    // The counters a frame slot's passes add to (shared memory), and what its last finished frame added.
    id<MTLBuffer> counters[kFramesInFlight]{};
    std::uint32_t counted[kFramesInFlight][kCounterWords]{};
    unsigned counter_words = kCounters;  // kept and zeroed: kCounterWords while the occluder bins count
    // The renderer's texture table this frame (begin's TextureTable: the argument buffer the draws bind at
    // kBufferTextureArray, and what makes its textures resident on a compute encoder).
    id<MTLBuffer> table = nil;
    const std::function<void(void*)>* table_resident = nullptr;
    // What a pass's empty slots read: zeros (a buffer), and 1x1 textures by type and data type.
    id<MTLBuffer> null_buffer = nil;
    id<MTLTexture> null_2d = nil, null_2d_uint = nil, null_3d = nil, null_3d_uint = nil;
    id<MTLTexture> null_array = nil, null_array_uint = nil, null_cube = nil, null_cube_uint = nil;

    // GPU times (time_mark): Apple's GPUs sample their clock at stage boundaries only (MTLCounterSamplingPoint), so every
    // encoder this back end opens while a stretch is open samples it at its start and its end. A stretch runs from the
    // start of the first such encoder after its begin mark to the end of the last before its end mark; the renderer's
    // own work between them counts too, as on the other back ends (the clock is the GPU's). frame() reads the slot's
    // last finished frame into `finished` before its encoders are counted again.
    static constexpr unsigned kEncodersTimed = 512u;  // a frame slot's encoders that can be timed
    id<MTLCounterSampleBuffer> samples = nil;
    struct Times {
        unsigned encoders = 0u;
        int first[kTimedStretches];
        int last[kTimedStretches];
        bool open[kTimedStretches];
        bool ended[kTimedStretches];
        unsigned opened = 0u;  // stretches open now
        Times() { reset(); }
        void reset() {
            encoders = 0u;
            opened = 0u;
            for (unsigned i = 0; i < kTimedStretches; ++i) {
                first[i] = last[i] = -1;
                open[i] = ended[i] = false;
            }
        }
    };
    Times times[kFramesInFlight];
    std::uint64_t finished[kFramesInFlight][kTimedStretches]{};  // ticks a stretch took, the slot's last finished frame
    std::uint64_t tracer_span[kFramesInFlight][2]{};             // and where kTimedTracer began and ended on the clock
    double ms_tick = 0.0;
    MTLTimestamp gpu_base = 0u;  // the GPU's clock against the CPU's steady one: ms_tick
    std::chrono::steady_clock::time_point steady_base{};

    // The sample indices of the next encoder (its start, then its end) while a stretch is open; false: it is not timed.
    bool next_samples(NSUInteger& start, NSUInteger& end) {
        if (samples == nil || commands == nil) {
            return false;
        }
        Times& t = times[frame_slot];
        if (t.opened == 0u || t.encoders >= kEncodersTimed) {
            return false;
        }
        const int encoder = static_cast<int>(t.encoders++);
        for (unsigned i = 0; i < kTimedStretches; ++i) {
            if (t.open[i]) {
                t.first[i] = t.first[i] < 0 ? encoder : t.first[i];
                t.last[i] = encoder;
            }
        }
        start = (NSUInteger{frame_slot} * kEncodersTimed + static_cast<NSUInteger>(encoder)) * 2u;
        end = start + 1u;
        return true;
    }
    // The GPU's ticks in milliseconds, from its clock and the CPU's sampled together at least a fifth of a second apart.
    void calibrate() {
        if (@available(macOS 14.0, iOS 17.0, *)) {
            MTLTimestamp cpu = 0u, gpu = 0u;
            [device sampleTimestamps:&cpu gpuTimestamp:&gpu];
            const auto now = std::chrono::steady_clock::now();
            if (gpu_base == 0u || gpu <= gpu_base) {
                gpu_base = gpu;
                steady_base = now;
                return;
            }
            const double ns = std::chrono::duration<double, std::nano>(now - steady_base).count();
            if (ns < 2.0e8) {
                return;
            }
            ms_tick = ns / static_cast<double>(gpu - gpu_base) / 1.0e6;
            if (ns > 1.0e10) {  // a new base every ten seconds: the ratio follows the clocks
                gpu_base = gpu;
                steady_base = now;
            }
        }
    }

    // One open encoder at a time on the frame's command buffer: builds and passes take turns, each closing the other.
    // Metal orders encoders over the tracked resources they share (heaps and buffers made tracked here), so what a
    // later encoder reads waits for an earlier one's writes.
    id<MTLAccelerationStructureCommandEncoder> encoder() {
        if (builds == nil && commands != nil) {
            close_passes();
            @autoreleasepool {
                NSUInteger start = 0u, end = 0u;
                if (@available(macOS 13.0, iOS 16.0, *)) {
                    if (next_samples(start, end)) {
                        MTLAccelerationStructurePassDescriptor* pass = [MTLAccelerationStructurePassDescriptor accelerationStructurePassDescriptor];
                        pass.sampleBufferAttachments[0].sampleBuffer = samples;
                        pass.sampleBufferAttachments[0].startOfEncoderSampleIndex = start;
                        pass.sampleBufferAttachments[0].endOfEncoderSampleIndex = end;
                        builds = [commands accelerationStructureCommandEncoderWithDescriptor:pass];
                    }
                }
                if (builds == nil) {
                    builds = [commands accelerationStructureCommandEncoder];
                }
            }
        }
        return builds;
    }
    id<MTLComputeCommandEncoder> compute() {
        if (passes == nil && commands != nil) {
            close_builds();
            // Serial: each dispatch sees the writes of the one before (Direct3D 12's and Vulkan's per-pass barriers).
            @autoreleasepool {
                NSUInteger start = 0u, end = 0u;
                if (next_samples(start, end)) {
                    MTLComputePassDescriptor* pass = [MTLComputePassDescriptor computePassDescriptor];
                    pass.dispatchType = MTLDispatchTypeSerial;
                    pass.sampleBufferAttachments[0].sampleBuffer = samples;
                    pass.sampleBufferAttachments[0].startOfEncoderSampleIndex = start;
                    pass.sampleBufferAttachments[0].endOfEncoderSampleIndex = end;
                    passes = [commands computeCommandEncoderWithDescriptor:pass];
                } else {
                    passes = [commands computeCommandEncoderWithDispatchType:MTLDispatchTypeSerial];
                }
            }
            passes_resident = false;
        }
        return passes;
    }
    // A copy's encoder (the open one closed first), timed as the others.
    id<MTLBlitCommandEncoder> blit() {
        close();
        NSUInteger start = 0u, end = 0u;
        if (next_samples(start, end)) {
            MTLBlitPassDescriptor* pass = [MTLBlitPassDescriptor blitPassDescriptor];
            pass.sampleBufferAttachments[0].sampleBuffer = samples;
            pass.sampleBufferAttachments[0].startOfEncoderSampleIndex = start;
            pass.sampleBufferAttachments[0].endOfEncoderSampleIndex = end;
            return [commands blitCommandEncoderWithDescriptor:pass];
        }
        return [commands blitCommandEncoder];
    }
    void close_builds() {
        if (builds != nil) {
            [builds endEncoding];
            builds = nil;
        }
    }
    void close_passes() {
        if (passes != nil) {
            [passes endEncoding];
            passes = nil;
        }
    }
    void close() {
        close_builds();
        close_passes();
    }
    // Encoders left open on a command buffer that may be committed (end() not called): ended only while it is not.
    void retire() {
        if (builds == nil && passes == nil) {
            return;
        }
        if (commands != nil && commands.status < MTLCommandBufferStatusCommitted) {
            close();
        } else {
            std::fprintf(stderr, "[rt] metal: an encoder was left open past its command buffer's commit\n");
            builds = nil;
            passes = nil;
        }
    }
    id<MTLAccelerationStructure> structure_of(const Structure& structure) const {
        return structure.handle != 0u && structure.handle <= structures.size() ? structures[structure.handle - 1u] : nil;
    }
    id<MTLBuffer> scratch_of(const Range& range) const {
        return range.page < pages.size() ? pages[range.page].scratch : nil;
    }
    id<MTLTexture> image_of(std::uint32_t image) const {
        return image < images.size() && images[image] != nullptr ? (__bridge id<MTLTexture>)images[image]->texture : nil;
    }
    // A mesh's buffer and byte: a buffer of the tracer's, or an address of the renderer's (mtl_context.h).
    id<MTLBuffer> buffer_at(std::uint32_t own, gpu::Address at, std::uint64_t& offset) const {
        if (own != kNoBuffer) {
            offset = at;
            return own < buffers.size() ? buffers[own] : nil;
        }
        const mtl::Context::BufferOffset place = mtl::Context::get().resolve(at);
        offset = place.offset;
        return (__bridge id<MTLBuffer>)place.buffer;
    }
    MTLPrimitiveAccelerationStructureDescriptor* primitive_of(const TriangleInput& input, BuildKind kind) const {
        MTLAccelerationStructureTriangleGeometryDescriptor* geometry = [MTLAccelerationStructureTriangleGeometryDescriptor descriptor];
        std::uint64_t offset = 0u;
        geometry.vertexBuffer = buffer_at(input.own_buffer, input.positions, offset);
        geometry.vertexBufferOffset = offset;
        geometry.vertexStride = input.position_stride;  // vertexFormat's default: three floats
        if (input.indices != 0u) {
            geometry.indexBuffer = buffer_at(kNoBuffer, input.indices, offset);
            geometry.indexBufferOffset = offset;
            geometry.indexType = input.index_bytes == 2u ? MTLIndexTypeUInt16 : MTLIndexTypeUInt32;
        }
        geometry.triangleCount = input.triangles();
        geometry.allowDuplicateIntersectionFunctionInvocation = input.once ? NO : YES;
        geometry.opaque = YES;  // as the other back ends: an instance's NonOpaque option makes its hits candidates
        MTLPrimitiveAccelerationStructureDescriptor* descriptor = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        descriptor.geometryDescriptors = @[geometry];
        descriptor.usage = kind == BuildKind::Moving
                               ? (MTLAccelerationStructureUsageRefit | MTLAccelerationStructureUsagePreferFastBuild)
                               : MTLAccelerationStructureUsageNone;
        return descriptor;
    }
    // What a structure of `bytes` takes in a placement heap, as a range of the core's: every size this back end reports
    // (sizes, scene_sizes, compacted_size) is this, so the core's ranges hold the placed structure. A range's offset is a
    // multiple of kRangeAlign; where the heap's alignment is coarser (Apple's GPUs from the M3 on ask 1024 bytes), the
    // range holds the most that rounding its offset up to it can take as well (make_structure places it there).
    std::uint64_t placed(std::uint64_t bytes) const {
        if (bytes == 0u) {
            return 0u;
        }
        if (@available(macOS 14.0, iOS 17.0, *)) {
            const MTLSizeAndAlign need = [device heapAccelerationStructureSizeAndAlignWithSize:bytes];
            if (need.align == 0u || (need.align & (need.align - 1u)) != 0u) {
                return 0u;  // no alignment a range's offset can be rounded to
            }
            return need.size + (need.align > kRangeAlign ? need.align - kRangeAlign : 0u);
        }
        return 0u;
    }
    id<MTLTexture> null_texture(MTLTextureType type, bool uint_data) {
        const MTLTextureType made = type == MTLTextureType3D || type == MTLTextureType2DArray || type == MTLTextureTypeCube
                                        ? type
                                        : MTLTextureType2D;
        id<MTLTexture> __strong& slot = made == MTLTextureType3D        ? (uint_data ? null_3d_uint : null_3d)
                                        : made == MTLTextureType2DArray ? (uint_data ? null_array_uint : null_array)
                                        : made == MTLTextureTypeCube    ? (uint_data ? null_cube_uint : null_cube)
                                                                        : (uint_data ? null_2d_uint : null_2d);
        if (slot == nil) {
            MTLTextureDescriptor* descriptor = [MTLTextureDescriptor new];
            descriptor.textureType = made;
            descriptor.pixelFormat = uint_data ? MTLPixelFormatRGBA32Uint : MTLPixelFormatRGBA16Float;
            descriptor.width = descriptor.height = descriptor.depth = 1u;
            descriptor.arrayLength = 1u;
            // A cube is only ever read (no read-write binding is a cube: rt_backend.h ProgramBinding).
            descriptor.usage = made == MTLTextureTypeCube ? MTLTextureUsageShaderRead : MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            descriptor.storageMode = MTLStorageModePrivate;
            slot = [device newTextureWithDescriptor:descriptor];
        }
        return slot;
    }
    // A view of a program's image, made once: `type` over mips [mip, mip + mips) and layers [layer, layer + layers).
    id<MTLTexture> view_of(ProgramImage& image, MTLTextureType type, std::uint32_t mip, std::uint32_t mips, std::uint32_t layer,
                           std::uint32_t layers) {
        const std::array<std::uint32_t, 5> key{static_cast<std::uint32_t>(type), mip, mips, layer, layers};
        if (const auto found = image.views.find(key); found != image.views.end()) {
            return found->second;
        }
        id<MTLTexture> view = [image.texture newTextureViewWithPixelFormat:image.texture.pixelFormat
                                                               textureType:type
                                                                    levels:NSMakeRange(mip, mips)
                                                                    slices:NSMakeRange(layer, layers)];
        if (view != nil) {
            image.views.emplace(key, view);
        }
        return view;
    }
    // Every slot a pipeline declares and the dispatch left empty reads an object of its kind: zeros (Direct3D 12's null
    // descriptors, Vulkan's partially bound sets).
    void fill_empty(id<MTLComputeCommandEncoder> encoder, const Pipeline& pipeline, std::uint32_t buffers_bound,
                    const std::array<bool, kTextureIndices>& textures_bound, std::uint32_t never_buffer) {
        for (std::uint32_t at = 0; at < 32u; ++at) {
            const std::uint32_t bit = 1u << at;
            if ((pipeline.buffers & bit) != 0u && (buffers_bound & bit) == 0u && at != never_buffer) {
                [encoder setBuffer:null_buffer offset:0u atIndex:at];
            }
        }
        for (std::uint32_t at = 0; at < kTextureIndices; ++at) {
            if (pipeline.textures[at] && !textures_bound[at]) {
                if (id<MTLTexture> empty = null_texture(pipeline.texture_type[at], pipeline.texture_uint[at])) {
                    [encoder setTexture:empty atIndex:at];
                }
            }
        }
    }
};

Backend::Backend() = default;
Backend::~Backend() { stop(); }

bool Backend::start(gpu::Device*, void*) {
    stop();
    if (!rt_start_allowed("metal")) {
        return false;  // the setting is off or the device cannot trace: nothing is made
    }
    id<MTLDevice> device = (__bridge id<MTLDevice>)mtl::Context::get().device();
    const auto refuse = [](const char* why) {
        std::fprintf(stderr, "[rt] metal: %s\n", why);
        return false;
    };
    if (device == nil || !device.supportsRaytracing) {
        return refuse("the device has no ray tracing");
    }
    // Instances that name their structures by resource id (MTLIndirectAccelerationStructureInstanceDescriptor) and the
    // shaders' language (MSL 3.1): macOS 14, iOS 17.
    if (@available(macOS 14.0, iOS 17.0, *)) {
        // The shaders' needs, by capability: SIMD-group reductions (rt_count_sum's simd_sum: the Metal Shading Language
        // has them on macOS from Metal 2.1, on iOS on Apple7 GPUs by the feature set tables), a read-write rgba16f
        // texture (rt_light_boundary: tier 2), and the texture table as an argument buffer of a runtime array (tier 2).
#if !TARGET_OS_OSX
        if (mtl::Context::get().caps().apple_family < 7u) {  // the device's answer (mtl_context.mm caps_of)
            return refuse("the device's GPU family has no SIMD-group reductions");
        }
#endif
        if (device.readWriteTextureSupport != MTLReadWriteTextureTier2) {
            return refuse("the device cannot read and write a texture in one pass (tier 2)");
        }
        if (device.argumentBuffersSupport != MTLArgumentBuffersTier2) {
            return refuse("the device has no tier 2 argument buffers");
        }
        if (!rt_shaders_present()) {
            return refuse("this build holds no tracer shaders as MSL");
        }
        auto state = std::make_unique<State>();
        state->device = device;
        for (unsigned slot = 0; slot < kFramesInFlight; ++slot) {
            state->sizes[slot] = [device newBufferWithLength:kSizeSlots * sizeof(std::uint64_t) options:MTLResourceStorageModeShared];
            state->counters[slot] = [device newBufferWithLength:kCountersBytes options:MTLResourceStorageModeShared];
            if (state->sizes[slot] == nil || state->counters[slot] == nil) {
                return refuse("no memory for the size answers or the counters");
            }
            std::memset(state->sizes[slot].contents, 0, kSizeSlots * sizeof(std::uint64_t));
            std::memset(state->counters[slot].contents, 0, kCountersBytes);
        }
        state->null_buffer = [device newBufferWithLength:kNullBufferBytes options:MTLResourceStorageModeShared];
        if (state->null_buffer == nil) {
            return refuse("no memory for the empty slots' buffer");
        }
        std::memset(state->null_buffer.contents, 0, kNullBufferBytes);
        // The samplers: the table's s0 (linear, repeating) and the programs' two (rt_vk_backend.cpp's immutable ones).
        for (unsigned i = 0; i < 4u; ++i) {
            MTLSamplerDescriptor* sampler = [MTLSamplerDescriptor new];
            sampler.minFilter = sampler.magFilter = i == 3u ? MTLSamplerMinMagFilterNearest : MTLSamplerMinMagFilterLinear;
            sampler.mipFilter = i == 3u ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
            const MTLSamplerAddressMode mode = i == 0u || i == 3u ? MTLSamplerAddressModeClampToEdge : MTLSamplerAddressModeRepeat;
            sampler.sAddressMode = sampler.tAddressMode = sampler.rAddressMode = mode;
            id<MTLSamplerState> made = [device newSamplerStateWithDescriptor:sampler];
            if (made == nil) {
                return refuse("no sampler");
            }
            if (i < 2u) {
                state->program_samplers[i] = made;
            } else if (i == 3u) {
                state->nearest = made;
            } else {
                state->wrap = made;
            }
        }
        // The GPU's clock at the encoders' boundaries (time_mark), where the device samples it there; without it no
        // stretch is timed (timed_ticks 0, ms_per_tick 0, as a device with no timestamps).
        if ([device supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary]) {
            for (id<MTLCounterSet> set in device.counterSets) {
                if (![set.name isEqualToString:MTLCommonCounterSetTimestamp]) {
                    continue;
                }
                MTLCounterSampleBufferDescriptor* descriptor = [MTLCounterSampleBufferDescriptor new];
                descriptor.counterSet = set;
                descriptor.storageMode = MTLStorageModeShared;
                descriptor.sampleCount = NSUInteger{kFramesInFlight} * State::kEncodersTimed * 2u;
                descriptor.label = @"Nebula RT times";
                NSError* error = nil;
                state->samples = [device newCounterSampleBufferWithDescriptor:descriptor error:&error];
                if (state->samples == nil) {
                    std::fprintf(stderr, "[rt] metal: no GPU times: %s\n",
                                 error != nil ? error.localizedDescription.UTF8String : "the sample buffer is refused");
                }
            }
        } else {
            std::fprintf(stderr, "[rt] metal: no GPU times: the device samples no counters at stage boundaries\n");
        }
        state->calibrate();
        if (state->samples != nil) {
            std::fprintf(stderr, "[rt] metal: GPU times at the encoders' boundaries\n");
        }
        // On again while the passes of the start before were being made: the same ones go on.
        if (g_left != nullptr && g_left->device == device && g_left->maker.result() >= 0) {
            state->set.reset(std::exchange(g_left, nullptr));
            state->set->leaving.store(false, std::memory_order_release);
            state->set->maker.take_up();
            std::fprintf(stderr, "[rt] passes: on again while they are being made: the same ones go on\n");
        } else {
            delete std::exchange(g_left, nullptr);
            state->set = std::make_unique<PassSet>();
            state->set->device = device;
            state->set->begin();
        }
        state_ = state.release();
        return true;  // counted when poll finds the pipelines made
    }
    return refuse("ray tracing here needs macOS 14 or iOS 17");
}

void Backend::stop() noexcept {
    if (state_ == nullptr) {
        return;
    }
    State& s = *state_;
    s.retire();
    // What the GPU may still read goes after it has finished with it.
    for (Page& page : s.pages) {
        release_later(page.heap);
        release_later(page.scratch);
    }
    for (id<MTLAccelerationStructure> structure : s.structures) {
        release_later(structure);
    }
    for (id<MTLBuffer> buffer : s.buffers) {
        release_later(buffer);
    }
    for (const std::uint64_t address : s.buffer_addresses) {
        mtl::Context::get().release_address(address);
    }
    for (State::ProgramImage& image : s.program_images) {
        for (auto& view : image.views) {
            release_later(view.second);
        }
        release_later(image.texture);
    }
    for (State::Program& program : s.programs) {
        release_later(program.pipeline.state);
    }
    release_later(s.program_samplers[0]);
    release_later(s.program_samplers[1]);
    release_later(s.wrap);
    release_later(s.nearest);
    release_later(s.samples);
    for (id<MTLHeap> heap : s.heaps) {
        release_later(heap);
    }
    for (unsigned slot = 0; slot < kFramesInFlight; ++slot) {
        release_later(s.instances[slot]);
        release_later(s.counters[slot]);
        release_later(s.sizes[slot]);
        for (id<MTLBuffer> buffer : s.outgrown[slot]) {
            release_later(buffer);
        }
    }
    if (s.running) {
        note_backend_stopped();
    }
    release_later(s.null_buffer);
    release_later(s.null_2d);
    release_later(s.null_2d_uint);
    release_later(s.null_3d);
    release_later(s.null_3d_uint);
    release_later(s.null_array);
    release_later(s.null_array_uint);
    release_later(s.null_cube);
    release_later(s.null_cube_uint);
    // Passes still being made are never waited for: the render thread goes on (a compile cannot be cut short).
    s.set->leaving.store(true, std::memory_order_release);
    s.set->maker.let_go();
    if (s.set->maker.busy()) {
        std::fprintf(stderr, "[rt] passes: off while they are being made: those begun go on behind, the rest are left out\n");
        delete std::exchange(g_left, s.set.release());  // (none was there: each start takes or frees the one left)
    }
    delete state_;  // images: mtl::Texture lets its texture go the same way
    state_ = nullptr;
}

bool Backend::started() const noexcept { return state_ != nullptr; }
bool Backend::failed() const noexcept { return state_ != nullptr && state_->set->maker.result() < 0; }
bool Backend::poll() noexcept {
    if (state_ == nullptr || state_->running) {
        return state_ != nullptr;
    }
    PassSet& set = *state_->set;
    (void)set.maker.resume();  // those left out while ray tracing was off
    if (set.maker.result() <= 0) {
        return false;  // still making, or refused (failed)
    }
    set.maker.wait();
    std::fprintf(stderr, "[rt] passes: %u pipelines made after the start in %.1f ms, %u at their first use\n", set.making_count,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - set.making_since).count(), set.making_later);
    state_->running = true;
    note_backend_started();
    return true;
}
void rt_release_left() noexcept {}  // (g_left outlives a lost device: above)
void Backend::wait() noexcept {
    if (state_ != nullptr) {
        state_->set->maker.wait();
    }
}
// Without a start every pass of the table is missing (the probe is shaders_load's; Metal builds no opacity micromaps: Metal has none.
// A cutout's rays read the cook's micromap states from the mesh's own memory instead, before its alpha map, and skip
// the map wherever the cook decided the micro-triangle: rt_common.hlsli cutout_state, E2E P1-4).
std::uint32_t Backend::make_every_pass() {
    std::uint32_t missing = 0u;
    for (unsigned index = 0; index < kShaderCount; ++index) {
        if (index == static_cast<unsigned>(RtShader::Probe) || index == static_cast<unsigned>(RtShader::Omm)) {
            continue;
        }
        if (state_ == nullptr) {
            ++missing;
            continue;
        }
        state_->set->maker.wait();
        missing += state_->set->pipelines[index].state == nil && !state_->set->make(index) ? 1u : 0u;
    }
    return missing;
}

BuildSizes Backend::sizes(const TriangleInput& input, BuildKind kind) const {
    if (state_ == nullptr) {
        return {};
    }
    // The descriptors made here and in the builds are autoreleased: the render thread has no pool of its own.
    MTLAccelerationStructureSizes sizes{};
    @autoreleasepool {
        sizes = [state_->device accelerationStructureSizesWithDescriptor:state_->primitive_of(input, kind)];
    }
    return {state_->placed(sizes.accelerationStructureSize), sizes.buildScratchBufferSize,
            kind == BuildKind::Moving ? sizes.refitScratchBufferSize : 0u};
}

std::uint32_t Backend::make_page(std::uint64_t bytes, bool scratch) {
    if (state_ == nullptr || bytes == 0u) {
        return ~0u;
    }
    State& s = *state_;
    Page page;
    page.bytes = bytes;
    if (scratch) {
        page.scratch = [s.device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
        if (page.scratch == nil) {
            return ~0u;
        }
    } else {
        MTLHeapDescriptor* descriptor = [MTLHeapDescriptor new];
        descriptor.type = MTLHeapTypePlacement;
        descriptor.storageMode = MTLStorageModePrivate;
        descriptor.hazardTrackingMode = MTLHazardTrackingModeTracked;
        descriptor.size = bytes;
        page.heap = [s.device newHeapWithDescriptor:descriptor];
        if (page.heap == nil) {
            return ~0u;
        }
    }
    if (!s.free_pages.empty()) {
        const std::uint32_t index = s.free_pages.back();
        s.free_pages.pop_back();
        s.pages[index] = page;
        return index;
    }
    s.pages.push_back(page);
    return static_cast<std::uint32_t>(s.pages.size() - 1u);
}

void Backend::free_page(std::uint32_t page) noexcept {
    if (state_ == nullptr || page >= state_->pages.size() || state_->pages[page].bytes == 0u) {
        return;
    }
    release_later(state_->pages[page].heap);
    release_later(state_->pages[page].scratch);
    state_->pages[page] = Page{};
    state_->free_pages.push_back(page);
}

Structure Backend::make_structure(const Range& range, bool) {
    if (state_ == nullptr || range.page >= state_->pages.size() || state_->pages[range.page].heap == nil) {
        return {};
    }
    State& s = *state_;
    if (@available(macOS 14.0, iOS 17.0, *)) {
        // Placed in the caller's range (a size this back end reported, placed(), at a multiple of kRangeAlign): at its
        // first offset the heap's alignment allows, the structure taking the rest of the range.
        const std::uint64_t end = range.offset + range.size;
        const NSUInteger align = [s.device heapAccelerationStructureSizeAndAlignWithSize:range.size].align;
        const std::uint64_t at = align == 0u ? end : (range.offset + align - 1u) / align * align;
        const std::uint64_t size = at < end ? end - at : 0u;
        const MTLSizeAndAlign need = [s.device heapAccelerationStructureSizeAndAlignWithSize:size];
        if (size == 0u || need.align == 0u || at % need.align != 0u || need.size > size) {
            std::fprintf(stderr, "[rt] metal: a structure's range does not hold its placement (%llu bytes at %llu)\n",
                         static_cast<unsigned long long>(range.size), static_cast<unsigned long long>(range.offset));
            return {};
        }
        id<MTLAccelerationStructure> made = [s.pages[range.page].heap newAccelerationStructureWithSize:size offset:at];
        if (made == nil) {
            return {};
        }
        Structure structure;
        structure.range = range;
        const MTLResourceID resource = made.gpuResourceID;  // what an instance names it by (its fields are not public)
        static_assert(sizeof(resource) == sizeof(structure.name));
        std::memcpy(&structure.name, &resource, sizeof(resource));
        if (!s.free_structures.empty()) {
            structure.handle = s.free_structures.back();
            s.free_structures.pop_back();
            s.structures[structure.handle - 1u] = made;
        } else {
            s.structures.push_back(made);
            structure.handle = s.structures.size();
        }
        return structure;
    }
    return {};
}

void Backend::free_structure(Structure& structure) noexcept {
    if (state_ != nullptr && state_->structure_of(structure) != nil) {
        // A top-level structure names it by resource id, which holds no reference: kept until the GPU is past it.
        release_later(state_->structures[structure.handle - 1u]);
        state_->structures[structure.handle - 1u] = nil;
        state_->free_structures.push_back(structure.handle);
    }
    structure = Structure{};
}

void Backend::frame(unsigned frame_slot) noexcept {
    if (state_ == nullptr || frame_slot >= kFramesInFlight) {
        return;
    }
    State& s = *state_;
    s.instances_at[frame_slot] = 0u;
    s.outgrown[frame_slot].clear();  // their frame has finished
    // The slot's last frame has finished: what its passes counted is kept for read_counters, then zeroed for this one.
    std::memcpy(s.counted[frame_slot], s.counters[frame_slot].contents, std::size_t{s.counter_words} * 4u);
    std::memset(s.counters[frame_slot].contents, 0, std::size_t{s.counter_words} * 4u);
    // And what its encoders sampled of the GPU's clock: each ended stretch's ticks, before the slot's encoders count again.
    State::Times& t = s.times[frame_slot];
    for (unsigned i = 0; i < kTimedStretches; ++i) {
        s.finished[frame_slot][i] = 0u;
    }
    s.tracer_span[frame_slot][0] = s.tracer_span[frame_slot][1] = 0u;
    if (s.samples != nil && t.encoders != 0u) {
        @autoreleasepool {
            NSData* data = [s.samples resolveCounterRange:NSMakeRange(NSUInteger{frame_slot} * State::kEncodersTimed * 2u, NSUInteger{t.encoders} * 2u)];
            const auto* stamps = data != nil ? static_cast<const MTLCounterResultTimestamp*>(data.bytes) : nullptr;
            const std::size_t count = data != nil ? data.length / sizeof(MTLCounterResultTimestamp) : 0u;
            std::uint64_t begins[kTimedStretches]{}, ends[kTimedStretches]{};
            for (unsigned i = 0; i < kTimedStretches && stamps != nullptr; ++i) {
                if (!t.ended[i] || t.first[i] < 0 || t.last[i] < t.first[i] || std::size_t(t.last[i]) * 2u + 1u >= count) {
                    continue;
                }
                const std::uint64_t begin = stamps[std::size_t(t.first[i]) * 2u].timestamp;
                const std::uint64_t end = stamps[std::size_t(t.last[i]) * 2u + 1u].timestamp;
                if (begin == MTLCounterErrorValue || end == MTLCounterErrorValue || end <= begin) {
                    continue;  // a sample the GPU did not write: no time rather than a wrong one
                }
                begins[i] = begin;
                ends[i] = end;
                s.finished[frame_slot][i] = end - begin;
                if (i == kTimedTracer) {
                    s.tracer_span[frame_slot][0] = begin;
                    s.tracer_span[frame_slot][1] = end;
                }
            }
            // The passes' stretches overlap where a pass's first encoder starts before the last of the pass before it
            // ends (Apple's GPUs run encoders side by side where nothing orders them): each pass is billed in its
            // encoders' order with no instant counted twice (gpu_pass_times_spans.h), so the passes add up to at most
            // the walk that held them.
            unsigned order[kTimedPasses];
            unsigned timed = 0u;
            std::uint64_t base = ~std::uint64_t{0};
            for (unsigned p = 0; p < kTimedPasses; ++p) {
                if (ends[kTimedPassFirst + p] != 0u) {
                    order[timed++] = p;
                    base = std::min(base, begins[kTimedPassFirst + p]);
                }
            }
            std::sort(order, order + timed, [&t](unsigned a, unsigned b) { return t.first[kTimedPassFirst + a] < t.first[kTimedPassFirst + b]; });
            std::vector<TimedSpan> spans(timed);
            for (unsigned k = 0; k < timed; ++k) {
                const unsigned at = kTimedPassFirst + order[k];
                spans[k] = TimedSpan{static_cast<double>(begins[at] - base), static_cast<double>(ends[at] - base)};
            }
            const std::vector<double> billed = exclusive_spans(spans);
            for (unsigned k = 0; k < timed; ++k) {
                s.finished[frame_slot][kTimedPassFirst + order[k]] = static_cast<std::uint64_t>(std::llround(billed[k]));
            }
        }
    }
    t.reset();
    s.calibrate();
}

void Backend::begin(void* commands, unsigned frame_slot, void* descriptors) noexcept {
    if (state_ == nullptr || frame_slot >= kFramesInFlight) {
        return;
    }
    State& s = *state_;
    s.retire();
    s.commands = (__bridge id<MTLCommandBuffer>)commands;
    s.frame_slot = frame_slot;
    // The renderer's texture table (TextureTable on Metal: `set` its argument buffer, id<MTLBuffer>; `layout` a
    // std::function<void(void*)> that makes the table's textures resident on the id<MTLComputeCommandEncoder> given).
    // Null when only builds follow.
    if (const auto* textures = static_cast<const TextureTable*>(descriptors); textures != nullptr) {
        s.table = (__bridge id<MTLBuffer>)textures->set;
        s.table_resident = static_cast<const std::function<void(void*)>*>(textures->layout);
    } else {
        s.table = nil;
        s.table_resident = nullptr;
    }
}

// The renderer encodes into the command buffer again: the open encoder ends first (one open encoder at a time).
void Backend::end() noexcept {
    if (state_ != nullptr) {
        state_->close();
    }
}

void Backend::build(const TriangleInput& input, BuildKind kind, const Structure& to, const Range& scratch, bool refit) {
    if (state_ == nullptr) {
        return;
    }
    State& s = *state_;
    id<MTLAccelerationStructure> structure = s.structure_of(to);
    // A refit whose scratch size is 0 (sizes) takes none: Metal's refit is given nil then.
    const bool no_scratch = refit && !scratch;
    id<MTLBuffer> memory = no_scratch ? nil : s.scratch_of(scratch);
    if (structure == nil || (memory == nil && !no_scratch)) {
        return;
    }
    // A refit and a build never share an encoder, whose work runs at once: on an Apple M6 a structure came out broken for
    // that picture when both ran together, and every ray pass of it took a hundred times longer (Beach Bowl stood still
    // 9 to 15 s).
    if (s.builds_refit != refit) {
        s.close_builds();
        s.builds_refit = refit;
    }
    id<MTLAccelerationStructureCommandEncoder> encoder = s.encoder();
    if (encoder == nil) {
        return;
    }
    @autoreleasepool {
        MTLPrimitiveAccelerationStructureDescriptor* descriptor = s.primitive_of(input, kind);
        if (descriptor.geometryDescriptors.firstObject == nil) {
            return;
        }
        if (refit) {
            [encoder refitAccelerationStructure:structure descriptor:descriptor destination:structure scratchBuffer:memory
                            scratchBufferOffset:scratch.offset];
        } else {
            [encoder buildAccelerationStructure:structure descriptor:descriptor scratchBuffer:memory
                            scratchBufferOffset:scratch.offset];
        }
    }
}

BuildSizes Backend::scene_sizes(std::uint32_t instances) const {
    if (state_ == nullptr) {
        return {};
    }
    if (@available(macOS 14.0, iOS 17.0, *)) {
        MTLAccelerationStructureSizes sizes{};
        @autoreleasepool {
            MTLInstanceAccelerationStructureDescriptor* descriptor = [MTLInstanceAccelerationStructureDescriptor descriptor];
            descriptor.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect;
            descriptor.instanceCount = instances;
            sizes = [state_->device accelerationStructureSizesWithDescriptor:descriptor];
        }
        return {state_->placed(sizes.accelerationStructureSize), sizes.buildScratchBufferSize, 0u};
    }
    return {};
}

void Backend::build_scene(gpu::Address instances, std::uint32_t count, const Structure& to, const Range& scratch) {
    if (state_ == nullptr || count == 0u) {
        return;
    }
    State& s = *state_;
    id<MTLAccelerationStructure> structure = s.structure_of(to);
    id<MTLBuffer> memory = s.scratch_of(scratch);
    const mtl::Context::BufferOffset place = mtl::Context::get().resolve(instances);
    id<MTLBuffer> from = (__bridge id<MTLBuffer>)place.buffer;
    if (structure == nil || memory == nil || from == nil) {
        return;
    }
    if (@available(macOS 14.0, iOS 17.0, *)) {
        using Metal = MTLIndirectAccelerationStructureInstanceDescriptor;
        static_assert(sizeof(Metal) == instance_bytes(InstanceForm::MetalIndirect));
        const std::uint64_t bytes = std::uint64_t{count} * sizeof(Metal);
        id<MTLBuffer> descriptors = nil;
        std::uint64_t descriptors_at = 0u;
        if (std::find(s.buffers.begin(), s.buffers.end(), from) != s.buffers.end()) {
            // A buffer of the tracer's: the instances pass wrote Metal's descriptors there (instance_form), on the GPU,
            // from the frame's rows; built from where they lie.
            if (place.offset + bytes > from.length) {
                return;
            }
            descriptors = from;
            descriptors_at = place.offset;
        } else {
            // The renderer's instances in an upload ring (rt_scene.h, the layout Direct3D 12 and Vulkan take), read here
            // on the CPU into Metal's: the matrix by columns, the item in userID, the structure by its resource id. A
            // ring without CPU contents gives no scene this frame.
            if (from.contents == nullptr || place.offset + std::uint64_t{count} * sizeof(Instance) > from.length) {
                return;
            }
            const unsigned slot = s.frame_slot;
            const std::uint64_t at = s.instances_at[slot];
            if (s.instances[slot] == nil || at + bytes > s.instances[slot].length) {
                if (s.instances[slot] != nil) {
                    s.outgrown[slot].push_back(s.instances[slot]);
                }
                s.instances[slot] = [s.device newBufferWithLength:std::bit_ceil(at + bytes) options:MTLResourceStorageModeShared];
                if (s.instances[slot] == nil) {
                    return;
                }
            }
            const auto* in = reinterpret_cast<const Instance*>(static_cast<const std::byte*>(from.contents) + place.offset);
            auto* out = reinterpret_cast<Metal*>(static_cast<std::byte*>(s.instances[slot].contents) + at);
            for (std::uint32_t i = 0; i < count; ++i) {
                float columns[4][3];
                for (unsigned column = 0; column < 4u; ++column) {
                    for (unsigned row = 0; row < 3u; ++row) {
                        columns[column][row] = in[i].transform[row][column];
                    }
                }
                static_assert(sizeof(out[i].transformationMatrix) == sizeof(columns));
                std::memcpy(&out[i].transformationMatrix, columns, sizeof(columns));
                out[i].options = options_of(in[i].flags >> 24u);
                out[i].mask = in[i].id_mask >> 24u;
                out[i].intersectionFunctionTableOffset = 0u;  // no intersection functions: inline queries only
                out[i].userID = in[i].id_mask & 0xFFFFFFu;  // the item and its kind (rt_scene.h kItemBits), as InstanceID
                static_assert(sizeof(out[i].accelerationStructureID) == sizeof(in[i].structure));
                std::memcpy(&out[i].accelerationStructureID, &in[i].structure, sizeof(in[i].structure));
            }
            s.instances_at[slot] = at + bytes;
            descriptors = s.instances[slot];
            descriptors_at = at;
        }

        id<MTLAccelerationStructureCommandEncoder> encoder = s.encoder();
        if (encoder == nil) {
            return;
        }
        @autoreleasepool {
            MTLInstanceAccelerationStructureDescriptor* descriptor = [MTLInstanceAccelerationStructureDescriptor descriptor];
            descriptor.instanceDescriptorType = MTLAccelerationStructureInstanceDescriptorTypeIndirect;
            descriptor.instanceDescriptorBuffer = descriptors;
            descriptor.instanceDescriptorBufferOffset = descriptors_at;
            descriptor.instanceDescriptorStride = sizeof(Metal);
            descriptor.instanceCount = count;
            // The bottom-level structures the instances name live in the structure pages' heaps.
            for (const Page& page : s.pages) {
                if (page.heap != nil) {
                    [encoder useHeap:page.heap];
                }
            }
            [encoder buildAccelerationStructure:structure descriptor:descriptor scratchBuffer:memory
                            scratchBufferOffset:scratch.offset];
        }
    }
}

void Backend::barrier() {
    if (state_ != nullptr) {
        state_->close();
    }
}

void Backend::ask_compacted_size(const Structure& structure, std::uint32_t slot) {
    if (state_ == nullptr || slot >= kSizeSlots) {
        return;
    }
    State& s = *state_;
    id<MTLAccelerationStructure> built = s.structure_of(structure);
    id<MTLAccelerationStructureCommandEncoder> encoder = built != nil ? s.encoder() : nil;
    if (encoder == nil) {
        return;
    }
    if (@available(macOS 14.0, iOS 17.0, *)) {
        [encoder writeCompactedAccelerationStructureSize:built
                                                toBuffer:s.sizes[s.frame_slot]
                                                  offset:slot * sizeof(std::uint64_t)
                                            sizeDataType:MTLDataTypeULong];
    }
}

void Backend::end_size_asks() {
    if (state_ != nullptr) {
        state_->close();  // shared memory: the answers are readable once the frame has finished
    }
}

std::uint64_t Backend::compacted_size(std::uint32_t slot, unsigned frame_slot) const {
    if (state_ == nullptr || slot >= kSizeSlots || frame_slot >= kFramesInFlight) {
        return 0u;
    }
    // As the heap places a structure of that size (placed()): the core's range for the copy holds it.
    return state_->placed(static_cast<const std::uint64_t*>(state_->sizes[frame_slot].contents)[slot]);
}

void Backend::compact(const Structure& from, const Structure& to) {
    if (state_ == nullptr) {
        return;
    }
    State& s = *state_;
    id<MTLAccelerationStructure> source = s.structure_of(from);
    id<MTLAccelerationStructure> destination = s.structure_of(to);
    id<MTLAccelerationStructureCommandEncoder> encoder = source != nil && destination != nil ? s.encoder() : nil;
    if (encoder != nil) {
        [encoder copyAndCompactAccelerationStructure:source toAccelerationStructure:destination];
    }
}

std::uint32_t Backend::make_buffer(std::uint64_t bytes, const char* name) {
    if (state_ == nullptr || bytes == 0u) {
        return kNoBuffer;
    }
    State& s = *state_;
    id<MTLBuffer> buffer = [s.device newBufferWithLength:bytes options:MTLResourceStorageModePrivate];
    if (buffer == nil) {
        return kNoBuffer;
    }
    if (name != nullptr) {
        @autoreleasepool {
            buffer.label = [NSString stringWithUTF8String:name];
        }
    }
    const std::uint64_t address = mtl::Context::get().register_address((__bridge mtl::Object)buffer);
    if (address == 0u) {
        return kNoBuffer;
    }
    ++s.live_now.buffers;
    s.live_now.buffer_bytes += buffer.length;
    if (!s.free_buffers.empty()) {
        const std::uint32_t index = s.free_buffers.back();
        s.free_buffers.pop_back();
        s.buffers[index] = buffer;
        s.buffer_addresses[index] = address;
        return index;
    }
    s.buffers.push_back(buffer);
    s.buffer_addresses.push_back(address);
    return static_cast<std::uint32_t>(s.buffers.size() - 1u);
}

// A private buffer as make_buffer makes one, filled by a blit from a shared copy of the bytes recorded on the frame's
// command buffer now (the open encoder closed first: one encoder at a time, and Metal orders the blit's write before
// every later encoder's read of the tracked buffer). The shared copy is let go once the GPU has passed this frame.
std::uint32_t Backend::make_filled_buffer(std::span<const std::uint8_t> bytes, const char* name) {
    if (state_ == nullptr || bytes.empty() || state_->commands == nil) {
        return kNoBuffer;
    }
    State& s = *state_;
    id<MTLBuffer> upload = [s.device newBufferWithBytes:bytes.data() length:bytes.size() options:MTLResourceStorageModeShared];
    if (upload == nil) {
        return kNoBuffer;
    }
    const std::uint32_t buffer = make_buffer(bytes.size(), name);
    if (buffer == kNoBuffer) {
        release_later(upload);
        return kNoBuffer;
    }
    s.close();
    @autoreleasepool {
        id<MTLBlitCommandEncoder> blit = [s.commands blitCommandEncoder];
        [blit copyFromBuffer:upload sourceOffset:0 toBuffer:s.buffers[buffer] destinationOffset:0 size:bytes.size()];
        [blit endEncoding];
    }
    release_later(upload);
    return buffer;
}

void Backend::free_buffer(std::uint32_t buffer) noexcept {
    if (state_ == nullptr || buffer >= state_->buffers.size() || state_->buffers[buffer] == nil) {
        return;
    }
    --state_->live_now.buffers;
    state_->live_now.buffer_bytes -= state_->buffers[buffer].length;
    release_later(state_->buffers[buffer]);
    state_->buffers[buffer] = nil;
    // Nothing records with the address once the buffer is let go; the GPU never reads it (only resolve does).
    mtl::Context::get().release_address(state_->buffer_addresses[buffer]);
    state_->buffer_addresses[buffer] = 0u;
    state_->free_buffers.push_back(buffer);
}

// Metal orders encoders over tracked resources: a buffer a pass wrote is whole for the next build encoder.
void Backend::buffer_for(std::uint32_t, bool) {}
// Its address in the context's space (make_buffer), which this back end's builds and passes resolve.
gpu::Address Backend::buffer_address(std::uint32_t buffer) const noexcept {
    return state_ != nullptr && buffer < state_->buffers.size() && state_->buffers[buffer] != nil ? state_->buffer_addresses[buffer] : 0u;
}
// The instances pass writes Metal's indirect descriptors, which build_scene builds from where they lie.
InstanceForm Backend::instance_form() const noexcept { return InstanceForm::MetalIndirect; }

Backend::Live Backend::live() const noexcept { return state_ != nullptr ? state_->live_now : Live{}; }

std::uint64_t Backend::memory_budget() const noexcept {
    std::uint64_t usage = 0u, budget = 0u;
    return state_ != nullptr && mtl::Context::get().device_memory_budget(usage, budget) ? budget : 0u;
}

std::uint32_t Backend::make_image(ImageFormat format, std::uint32_t width, std::uint32_t height, const char* name,
                                  std::uint32_t depth) {
    if (state_ == nullptr || width == 0u || height == 0u || depth == 0u) {
        return kNoImage;
    }
    State& s = *state_;
    const MTLPixelFormat pixels = format_of(format);
    if (pixels == MTLPixelFormatInvalid) {
        return kNoImage;
    }
    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor new];
    descriptor.textureType = depth > 1u ? MTLTextureType3D : MTLTextureType2D;
    descriptor.pixelFormat = pixels;
    descriptor.width = width;
    descriptor.height = height;
    descriptor.depth = depth;
    descriptor.mipmapLevelCount = 1u;
    descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    if (format == ImageFormat::Rgba16f && depth == 1u) {
        descriptor.usage |= MTLTextureUsageRenderTarget;  // MetalFX's denoised scaler asks it of the picture it writes
    }
    descriptor.storageMode = MTLStorageModePrivate;
    id<MTLTexture> made = [s.device newTextureWithDescriptor:descriptor];  // nil past the device's sizes or memory
    if (made == nil) {
        return kNoImage;
    }
    if (name != nullptr) {
        @autoreleasepool {
            made.label = [NSString stringWithUTF8String:name];
        }
    }
    auto image = std::make_shared<mtl::Texture>();
    image->format = static_cast<mtl::Format>(pixels);
    image->use = mtl::kUseSample | mtl::kUseWrite;
    image->width = width;
    image->height = height;
    image->storage = mtl::Storage::Private;
    image->allocation_bytes = made.allocatedSize;
    image->texture = (__bridge_retained void*)made;
    ++s.live_now.images;
    s.live_now.image_bytes += image->allocation_bytes;
    for (std::uint32_t i = 0; i < s.images.size(); ++i) {
        if (s.images[i] == nullptr) {
            s.images[i] = std::move(image);
            return i;
        }
    }
    s.images.push_back(std::move(image));
    return static_cast<std::uint32_t>(s.images.size() - 1u);
}

void Backend::free_image(std::uint32_t image) noexcept {
    if (state_ == nullptr || image >= state_->images.size() || state_->images[image] == nullptr) {
        return;
    }
    --state_->live_now.images;
    state_->live_now.image_bytes -= state_->images[image]->allocation_bytes;
    state_->images[image].reset();  // mtl::Texture's end: the texture goes once the GPU is past it
}

bool Backend::dispatch(RtShader shader, const PassBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y) {
    if (state_ == nullptr) {
        return false;
    }
    State& s = *state_;
    const auto index = static_cast<unsigned>(shader);
    if (index >= kShaderCount || groups_x == 0u || groups_y == 0u || !s.running) {
        return false;  // (the maker's threads may be writing it)
    }
    if (s.set->pipelines[index].state == nil && (!rt_shader_made_on_first_use(shader) || !s.set->make(index))) {
        return false;
    }
#if defined(GALAXY_RT_MSL)
    const Pipeline& pipeline = s.set->pipelines[index];
    if ((pipeline.buffers & (1u << mtl_index::kBufferTextureArray)) != 0u && s.table == nil) {
        return false;  // a pass that reads the texture table, in a begin that carried none
    }
    id<MTLAccelerationStructure> scene = s.structure_of(binds.scene);
    if ((pipeline.buffers & (1u << mtl_index::kBufferScene)) != 0u && scene == nil) {
        return false;  // nothing to trace: what it would write stays unwritten, as the caller is told
    }
    id<MTLComputeCommandEncoder> encoder = s.compute();
    if (encoder == nil) {
        return false;
    }
    if (!s.passes_resident) {
        // Resources reached only through another (the bottom-level structures through the scene, the textures through
        // the table) are made resident for the encoder: it cannot see through either.
        for (const Page& page : s.pages) {
            if (page.heap != nil) {
                [encoder useHeap:page.heap];
            }
        }
        if (s.table_resident != nullptr && *s.table_resident) {
            (*s.table_resident)((__bridge void*)encoder);
        }
        s.passes_resident = true;
    }
    [encoder setComputePipelineState:pipeline.state];
    std::uint32_t buffers_bound = 0u;
    std::array<bool, kTextureIndices> textures_bound{};
    const auto bind_buffer = [&](id<MTLBuffer> buffer, std::uint64_t offset, std::uint32_t at) {
        if (buffer != nil) {
            [encoder setBuffer:buffer offset:offset atIndex:at];
            buffers_bound |= 1u << at;
        }
    };
    const auto bind_view = [&](const BufferView& view, std::uint32_t at) {
        if (view.at != 0u) {
            const mtl::Context::BufferOffset place = mtl::Context::get().resolve(view.at);
            bind_buffer((__bridge id<MTLBuffer>)place.buffer, place.offset, at);
        }
    };
    const auto bind_texture = [&](id<MTLTexture> texture, std::uint32_t at) {
        if (texture != nil) {
            [encoder setTexture:texture atIndex:at];
            textures_bound[at] = true;
        }
    };
    if (scene != nil) {
        [encoder setAccelerationStructure:scene atBufferIndex:mtl_index::kBufferScene];
        buffers_bound |= 1u << mtl_index::kBufferScene;
    }
    for (std::uint32_t i = 0; i < kPassBuffers; ++i) {
        bind_view(binds.buffers[i], mtl_index::kBufferRenderer + i);
    }
    for (std::uint32_t i = 0; i < kPassTextures; ++i) {
        bind_texture((__bridge id<MTLTexture>)binds.textures[i].texture, mtl_index::kTextureRenderer + i);
    }
    for (std::uint32_t i = 0; i < kPassSea; ++i) {
        bind_texture((__bridge id<MTLTexture>)binds.sea[i].texture, mtl_index::kTextureSea + i);
    }
    for (std::uint32_t i = 0; i < kPassReadsAll; ++i) {
        bind_texture(s.image_of(binds.reads[i]), i < kPassReads ? mtl_index::kTextureRead + i : mtl_index::kTextureMore + i - kPassReads);
    }
    for (std::uint32_t i = 0; i < kPassMeshBuffers; ++i) {
        bind_view(binds.mesh[i], mtl_index::kBufferMesh + i);
    }
    // u7 is the renderer's image where the pass names one (as on Direct3D 12 and Vulkan, it takes writes[7]'s place).
    for (std::uint32_t i = 0; i < kPassWrites; ++i) {
        if (i + 1u < kPassWrites || binds.write_texture.texture == nullptr) {
            bind_texture(s.image_of(binds.writes[i]), mtl_index::kTextureWritten + i);
        }
    }
    if (binds.write_texture.texture != nullptr) {
        bind_texture((__bridge id<MTLTexture>)binds.write_texture.texture, mtl_index::kTextureWritten + kPassWrites - 1u);
    }
    if (binds.counters) {
        bind_buffer(s.counters[s.frame_slot], 0u, mtl_index::kBufferCounters);
    }
    if (binds.write_buffer < s.buffers.size()) {
        bind_buffer(s.buffers[binds.write_buffer], 0u, mtl_index::kBufferWritten);
    }
    // The SHaRC cache (rt_bindings.hlsli t30, t31, u10, u11): buffers of the tracer's, whole. Metal's hazard tracking
    // orders a pass that reads what an earlier pass wrote.
    const std::uint32_t sharc[4] = {binds.sharc_hash_read, binds.sharc_data_read, binds.sharc_hash_write, binds.sharc_data_write};
    const std::uint32_t sharc_at[4] = {mtl_index::kBufferSharcHashRead, mtl_index::kBufferSharcDataRead,
                                       mtl_index::kBufferSharcHashWrite, mtl_index::kBufferSharcDataWrite};
    for (unsigned i = 0; i < 4u; ++i) {
        if (sharc[i] < s.buffers.size()) {
            bind_buffer(s.buffers[sharc[i]], 0u, sharc_at[i]);
        }
    }
    bind_view(binds.constants, mtl_index::kBufferFrame);
    bind_view(binds.pass_constants, mtl_index::kBufferPass);
    if ((pipeline.buffers & (1u << mtl_index::kBufferTextureArray)) != 0u) {
        bind_buffer(s.table, 0u, mtl_index::kBufferTextureArray);
    }
    // s0, the text's one sampler (rt_bindings.hlsli): linear, repeating, every mip.
    if ((pipeline.samplers & 1u) != 0u) {
        [encoder setSamplerState:s.wrap atIndex:0u];
    }
    // The scene is never empty here (above).
    s.fill_empty(encoder, pipeline, buffers_bound, textures_bound, mtl_index::kBufferScene);
    const MTLSize threads = MTLSizeMake(pipeline.threads[0], pipeline.threads[1], pipeline.threads[2]);
    if (binds.groups < s.buffers.size()) {
        [encoder dispatchThreadgroupsWithIndirectBuffer:s.buffers[binds.groups] indirectBufferOffset:binds.groups_at threadsPerThreadgroup:threads];
    } else {
        [encoder dispatchThreadgroups:MTLSizeMake(groups_x, groups_y, 1u) threadsPerThreadgroup:threads];
    }
    return true;
#else
    (void)binds;
    return false;
#endif
}

// Metal's buffers need no view: the pass binds the buffer at `at`'s own byte; offset as Vulkan's (a 256 multiple to
// start from) so the passes' byte arithmetic is the same on every back end.
BufferView Backend::view_of(gpu::Address at, std::uint64_t bytes, std::uint32_t& offset) const {
    const mtl::Context::BufferOffset place = mtl::Context::get().resolve(at);
    offset = static_cast<std::uint32_t>(place.offset % kRangeAlign);
    return {at - offset, bytes + offset};
}

// The renderer copies from it or samples it in its own encoders: the tracer's encoder ends first; Metal's hazard
// tracking orders the copy or the draws after the pass that wrote it.
void* Backend::image_to_copy(std::uint32_t image) {
    if (state_ == nullptr || image >= state_->images.size() || state_->images[image] == nullptr) {
        return nullptr;
    }
    state_->close();
    return state_->images[image].get();
}

void* Backend::image_to_sample(std::uint32_t image) {
    if (state_ == nullptr || image >= state_->images.size() || state_->images[image] == nullptr) {
        return nullptr;
    }
    state_->close();
    return state_->images[image].get();
}

void* Backend::image_to_write(std::uint32_t image) { return image_to_sample(image); }

// Metal binds a renderer's slot by its MTLTexture (dispatch: binds.textures).
TextureView Backend::image_to_read(std::uint32_t image) {
    if (state_ == nullptr || image >= state_->images.size() || state_->images[image] == nullptr) {
        return {};
    }
    state_->close();
    return {state_->images[image]->texture, 0u};
}

// The counters lie in shared memory a frame slot (frame() keeps the slot's last frame's values and zeroes them).
void Backend::end_counters() {}

void Backend::read_counters(unsigned frame_slot, std::uint32_t out[kCounters]) const {
    for (unsigned i = 0; i < kCounters; ++i) {
        out[i] = state_ != nullptr ? state_->counted[frame_slot % kFramesInFlight][i] : 0u;
    }
}

void Backend::count_occluders(bool on) noexcept {
    if (state_ != nullptr) {
        state_->counter_words = on ? kCounterWords : kCounters;
    }
}

void Backend::read_occluders(unsigned frame_slot, std::uint32_t out[2u * kOccluderBins]) const {
    for (unsigned i = 0; i < 2u * kOccluderBins; ++i) {
        out[i] = state_ != nullptr ? state_->counted[frame_slot % kFramesInFlight][kCounters + i] : 0u;
    }
}

// A stretch's marks close the open encoder: it begins with the next encoder this back end opens and ends with the last
// one before its end mark, each sampling the GPU's clock at its boundaries (State::next_samples).
void Backend::time_mark(unsigned stretch, bool end) {
    if (state_ == nullptr || stretch >= kTimedStretches || state_->samples == nil) {
        return;
    }
    State& s = *state_;
    s.close();
    State::Times& t = s.times[s.frame_slot];
    if (!end) {
        if (!t.open[stretch]) {
            ++t.opened;
        }
        t.open[stretch] = true;
        t.ended[stretch] = false;
        t.first[stretch] = t.last[stretch] = -1;
    } else if (t.open[stretch]) {
        t.open[stretch] = false;
        --t.opened;
        t.ended[stretch] = t.first[stretch] >= 0;  // no encoder of its own inside: nothing timed
    }
}

std::uint64_t Backend::timed_ticks(unsigned stretch, unsigned frame_slot) const {
    if (state_ == nullptr || stretch >= kTimedStretches) {
        return 0u;
    }
    std::uint64_t& ticks = state_->finished[frame_slot % kFramesInFlight][stretch];
    const std::uint64_t read = ticks;
    ticks = 0u;  // reading clears it
    return read;
}

double Backend::ms_per_tick() const noexcept { return state_ != nullptr && state_->samples != nil ? state_->ms_tick : 0.0; }

// Metal times by its encoders' samples, not by marks in one stream: no stretch's mark is another's (read_pass_times then
// takes each pass's own time).
std::uint64_t Backend::timed_since(unsigned, unsigned, unsigned) const { return ~std::uint64_t{0}; }

// The tracer's graphics work as its encoders sampled the GPU's clock (kTimedTracer). Metal runs no async queue here
// (begin_async): `async` stays false and the water's programs run in the graphics span.
bool Backend::queue_times(unsigned frame_slot, void*, QueueTimes& out) const {
    out = {};
    if (state_ == nullptr) {
        return false;
    }
    const std::uint64_t* span = state_->tracer_span[frame_slot % kFramesInFlight];
    const double ms_tick = ms_per_tick();
    if (span[1] <= span[0] || ms_tick <= 0.0) {
        return false;
    }
    out.graphics_begin_ms = 0.0;
    out.graphics_end_ms = static_cast<double>(span[1] - span[0]) * ms_tick;
    return true;
}
void Backend::prepare(const PassBinds*, std::size_t, std::span<const ImageUse>) {}
void Backend::change(std::span<const ImageUse>) {}

// Placed images: a placement heap (macOS 10.15, iOS 13), its textures at the frame graph's offsets. Metal tracks the
// hazards of a tracked heap's textures across encoders, so an alias needs only the encoder boundary.
namespace {
MTLTextureDescriptor* image_descriptor(MTLPixelFormat pixels, std::uint32_t width, std::uint32_t height, std::uint32_t depth) {
    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor new];
    descriptor.textureType = depth > 1u ? MTLTextureType3D : MTLTextureType2D;
    descriptor.pixelFormat = pixels;
    descriptor.width = width;
    descriptor.height = height;
    descriptor.depth = depth;
    descriptor.mipmapLevelCount = 1u;
    descriptor.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    descriptor.storageMode = MTLStorageModePrivate;
    descriptor.hazardTrackingMode = MTLHazardTrackingModeTracked;
    return descriptor;
}
}  // namespace

ImageFootprint Backend::image_footprint(ImageFormat format, std::uint32_t width, std::uint32_t height, std::uint32_t depth) const {
    const MTLPixelFormat pixels = format_of(format);
    if (state_ == nullptr || pixels == MTLPixelFormatInvalid || width == 0u || height == 0u || depth == 0u) {
        return {};
    }
    const MTLSizeAndAlign size = [state_->device heapTextureSizeAndAlignWithDescriptor:image_descriptor(pixels, width, height, depth)];
    return {size.size, size.align};
}

bool Backend::heap_ready(std::uint64_t) { return true; }
bool Backend::sizes_ready() const { return true; }

std::uint32_t Backend::make_heap(std::uint64_t bytes, const char* name) {
    if (state_ == nullptr || bytes == 0u) {
        return kNoHeap;
    }
    MTLHeapDescriptor* descriptor = [MTLHeapDescriptor new];
    descriptor.type = MTLHeapTypePlacement;
    descriptor.size = bytes;
    descriptor.storageMode = MTLStorageModePrivate;
    descriptor.hazardTrackingMode = MTLHazardTrackingModeTracked;
    id<MTLHeap> heap = [state_->device newHeapWithDescriptor:descriptor];
    if (heap == nil) {
        return kNoHeap;
    }
    if (name != nullptr) {
        @autoreleasepool {
            heap.label = [NSString stringWithUTF8String:name];
        }
    }
    for (std::uint32_t i = 0; i < state_->heaps.size(); ++i) {
        if (state_->heaps[i] == nil) {
            state_->heaps[i] = heap;
            return i;
        }
    }
    state_->heaps.push_back(heap);
    return static_cast<std::uint32_t>(state_->heaps.size() - 1u);
}

void Backend::free_heap(std::uint32_t heap) noexcept {
    if (state_ == nullptr || heap >= state_->heaps.size() || state_->heaps[heap] == nil) {
        return;
    }
    release_later(state_->heaps[heap]);
    state_->heaps[heap] = nil;
}

std::uint32_t Backend::make_placed_image(std::uint32_t heap, std::uint64_t offset, ImageFormat format, std::uint32_t width,
                                         std::uint32_t height, const char* name, std::uint32_t depth) {
    const MTLPixelFormat pixels = format_of(format);
    if (state_ == nullptr || heap >= state_->heaps.size() || state_->heaps[heap] == nil || pixels == MTLPixelFormatInvalid ||
        width == 0u || height == 0u || depth == 0u) {
        return kNoImage;
    }
    State& s = *state_;
    MTLTextureDescriptor* descriptor = image_descriptor(pixels, width, height, depth);
    const MTLSizeAndAlign size = [s.device heapTextureSizeAndAlignWithDescriptor:descriptor];
    if (size.align == 0u || offset % size.align != 0u || offset + size.size > s.heaps[heap].size) {
        return kNoImage;
    }
    id<MTLTexture> made = [s.heaps[heap] newTextureWithDescriptor:descriptor offset:offset];
    if (made == nil) {
        return kNoImage;
    }
    if (name != nullptr) {
        @autoreleasepool {
            made.label = [NSString stringWithUTF8String:name];
        }
    }
    auto image = std::make_shared<mtl::Texture>();
    image->format = static_cast<mtl::Format>(pixels);
    image->use = mtl::kUseSample | mtl::kUseWrite;
    image->width = width;
    image->height = height;
    image->storage = mtl::Storage::Private;
    image->allocation_bytes = 0u;  // the heap's memory, counted once (Live counts the heap's images, not their bytes)
    image->texture = (__bridge_retained void*)made;
    ++s.live_now.images;
    for (std::uint32_t i = 0; i < s.images.size(); ++i) {
        if (s.images[i] == nullptr) {
            s.images[i] = std::move(image);
            return i;
        }
    }
    s.images.push_back(std::move(image));
    return static_cast<std::uint32_t>(s.images.size() - 1u);
}

// The encoder boundary orders `before`'s last writes ahead of `after`'s first (tracked heap); `after`'s contents begin
// undefined, as every alias's.
void Backend::alias(std::uint32_t) {
    if (state_ != nullptr) {
        state_->close();
    }
}

// The async compute queue: none here (one command buffer a frame; the frame graph's async steps run serial on it).
bool Backend::async_compute() const noexcept { return false; }
void* Backend::begin_async(unsigned, unsigned) { return nullptr; }
std::uint64_t Backend::end_async() { return 0u; }
void Backend::async_follows(void*) {}
void Backend::wait_async(void*, std::uint64_t) {}
void Backend::use_async_queue(void*, std::uint32_t) noexcept {}
void* Backend::async_semaphore(std::uint64_t& value) const noexcept {
    value = 0u;
    return nullptr;
}

// An image filled from the CPU: made as make_image makes one, filled by a blit from a shared copy (one encoder at a
// time: the open one closed first), the copy let go once the GPU has passed this frame.
std::uint32_t Backend::make_filled_image(ImageFormat format, std::uint32_t width, std::uint32_t height,
                                         std::span<const std::uint8_t> texels, const char* name) {
    const std::uint32_t texel = image_texel_bytes(format);
    if (state_ == nullptr || state_->commands == nil || texel == 0u ||
        texels.size() != std::size_t{width} * height * texel) {
        return kNoImage;
    }
    State& s = *state_;
    id<MTLBuffer> upload = [s.device newBufferWithBytes:texels.data() length:texels.size() options:MTLResourceStorageModeShared];
    if (upload == nil) {
        return kNoImage;
    }
    const std::uint32_t image = make_image(format, width, height, name, 1u);
    if (image == kNoImage) {
        release_later(upload);
        return kNoImage;
    }
    @autoreleasepool {
        id<MTLBlitCommandEncoder> blit = s.blit();
        [blit copyFromBuffer:upload sourceOffset:0 sourceBytesPerRow:std::size_t{width} * texel sourceBytesPerImage:texels.size()
                  sourceSize:MTLSizeMake(width, height, 1) toTexture:(__bridge id<MTLTexture>)s.images[image]->texture
            destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
    }
    release_later(upload);
    return image;
}

// Programs of their own layout: the water's (shaders.tsv's water_* rows, kRtWaterPrograms in the header). Each binding
// of the layout is found in the program's binding table by its register (class, number, space), which names its kind
// and index in Metal's tables (translate_rt_shaders_msl.py place_water); a binding the MSL does not declare there, or
// declares as another kind or count, refuses the program. The pipeline is the start's (PassSet), or made now if it has none.
std::uint32_t Backend::make_program(std::string_view name, std::span<const ProgramBinding> layout) {
    if (state_ == nullptr) {
        return kNoProgram;
    }
    State& s = *state_;
    const std::string named(name);
    if (std::find(s.program_refused.begin(), s.program_refused.end(), named) != s.program_refused.end()) {
        return kNoProgram;
    }
    const auto refuse = [&](std::string_view why) {
        std::fprintf(stderr, "[rt] metal: program %s: %.*s\n", named.c_str(), static_cast<int>(why.size()), why.data());
        s.program_refused.push_back(named);
        return kNoProgram;
    };
#if defined(GALAXY_RT_MSL)
    std::size_t count = 0u, at = 0u;
    const RtMslBinding* places = water_bindings(name, count, at);
    if (places == nullptr) {
        return refuse("not in this build");
    }
    if (const std::string_view fault = program_layout_fault(layout); !fault.empty()) {
        return refuse(fault);
    }
    State::Program program;
    program.layout.assign(layout.begin(), layout.end());
    for (const ProgramBinding& b : layout) {
        const RtMslBinding* place = nullptr;
        for (std::size_t i = 0; i < count; ++i) {
            if (places[i].reg_class == register_class(b.kind) && places[i].reg == b.reg && places[i].space == b.space) {
                place = &places[i];
            }
        }
        if (place == nullptr) {
            return refuse("a binding of its layout is not declared by its MSL");
        }
        if (place->metal_kind != metal_kind(b.kind)) {
            return refuse("a binding of its layout is of another kind in its MSL");
        }
        if (std::max(place->count, 1u) != b.count) {
            return refuse("a binding of its layout has another count in its MSL");
        }
        program.index.push_back(place->index);
    }
    const char* why = nullptr;
    if (s.set->water_made[at].load(std::memory_order_acquire)) {
        program.pipeline = s.set->water[at];  // the start's threads made it
    } else if (@available(macOS 14.0, iOS 17.0, *)) {
        program.pipeline = make_compute(s.device, kRtWaterPrograms[at].data, kRtWaterPrograms[at].size, kRtWaterPrograms[at].threads,
                                        kRtWaterPrograms[at].name, why);
    }
    if (program.pipeline.state == nil) {
        return refuse(why != nullptr ? why : "the pipeline is refused");
    }
    s.programs.push_back(std::move(program));
    return static_cast<std::uint32_t>(s.programs.size() - 1u);
#else
    (void)layout;
    return refuse("this build holds no MSL");
#endif
}

std::uint32_t Backend::make_program_image(const ProgramImageDesc& desc, const char* name) {
    const MTLPixelFormat pixels = format_of(desc.format);
    if (state_ == nullptr || pixels == MTLPixelFormatInvalid || !program_image_fault(desc).empty()) {
        return kNoImage;
    }
    MTLTextureDescriptor* d = [MTLTextureDescriptor new];
    d.textureType = desc.dim == ProgramDim::Tex3D        ? MTLTextureType3D
                    : desc.dim == ProgramDim::Tex2DArray ? MTLTextureType2DArray
                    : desc.dim == ProgramDim::Cube       ? MTLTextureTypeCube
                                                         : MTLTextureType2D;
    d.pixelFormat = pixels;
    d.width = desc.width;
    d.height = desc.height;
    d.depth = desc.dim == ProgramDim::Tex3D ? desc.depth : 1u;
    d.arrayLength = desc.dim == ProgramDim::Tex2DArray ? desc.layers : 1u;
    d.mipmapLevelCount = desc.mips;
    d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    d.storageMode = MTLStorageModePrivate;
    id<MTLTexture> made = [state_->device newTextureWithDescriptor:d];
    if (made == nil) {
        return kNoImage;
    }
    if (name != nullptr) {
        @autoreleasepool {
            made.label = [NSString stringWithUTF8String:name];
        }
    }
    State::ProgramImage image{made, desc, made.allocatedSize};
    for (std::uint32_t i = 0; i < state_->program_images.size(); ++i) {
        if (state_->program_images[i].texture == nil) {
            state_->program_images[i] = image;
            return i;
        }
    }
    state_->program_images.push_back(image);
    return static_cast<std::uint32_t>(state_->program_images.size() - 1u);
}

std::uint32_t Backend::make_filled_program_image(const ProgramImageDesc& desc, std::span<const std::uint8_t> texels, const char* name) {
    if (state_ == nullptr || state_->commands == nil || texels.size() != program_image_bytes(desc)) {
        return kNoImage;
    }
    State& s = *state_;
    id<MTLBuffer> upload = [s.device newBufferWithBytes:texels.data() length:texels.size() options:MTLResourceStorageModeShared];
    if (upload == nil) {
        return kNoImage;
    }
    const std::uint32_t image = make_program_image(desc, name);
    if (image == kNoImage) {
        release_later(upload);
        return kNoImage;
    }
    const std::size_t row = std::size_t{desc.width} * image_texel_bytes(desc.format);
    const std::size_t slice = row * desc.height;
    const std::uint32_t layers = desc.dim == ProgramDim::Tex3D ? 1u : layers_of(desc);  // a cube's six
    @autoreleasepool {
        id<MTLBlitCommandEncoder> blit = s.blit();
        for (std::uint32_t layer = 0; layer < layers; ++layer) {
            const std::uint32_t depth = desc.dim == ProgramDim::Tex3D ? desc.depth : 1u;
            [blit copyFromBuffer:upload sourceOffset:slice * layer sourceBytesPerRow:row sourceBytesPerImage:slice
                      sourceSize:MTLSizeMake(desc.width, desc.height, depth) toTexture:s.program_images[image].texture
                destinationSlice:layer destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
        }
        [blit endEncoding];
    }
    release_later(upload);
    return image;
}

void Backend::free_program_image(std::uint32_t image) noexcept {
    if (state_ == nullptr || image >= state_->program_images.size() || state_->program_images[image].texture == nil) {
        return;
    }
    for (auto& view : state_->program_images[image].views) {
        release_later(view.second);
    }
    release_later(state_->program_images[image].texture);
    state_->program_images[image] = State::ProgramImage{};
}

// A program's dispatch into the frame's serial compute encoder: each dispatch sees what the one before wrote (Metal
// tracks the program images and the tracer's buffers, made tracked), so no barrier is recorded between programs.
bool Backend::dispatch_program(std::uint32_t index, const ProgramBinds& binds, std::uint32_t groups_x, std::uint32_t groups_y,
                               std::uint32_t groups_z) {
    if (state_ == nullptr) {
        return false;
    }
    State& s = *state_;
    if (index >= s.programs.size() || groups_x == 0u || groups_y == 0u || groups_z == 0u || s.commands == nil) {
        return false;
    }
    State::Program& program = s.programs[index];
    const std::vector<ProgramBinding>& layout = program.layout;
    const ProgramCheck check = program_check(
        layout, binds, &s,
        [](const void* context, std::uint32_t handle) -> const ProgramImageDesc* {
            const State& st = *static_cast<const State*>(context);
            return handle < st.program_images.size() && st.program_images[handle].texture != nil ? &st.program_images[handle].desc : nullptr;
        },
        [](const void* context, std::uint32_t handle) {
            const State& st = *static_cast<const State*>(context);
            return handle < st.buffers.size() && st.buffers[handle] != nil;
        });
    if (!check.ok) {
        if (check.why != s.program_check_told) {
            s.program_check_told = check.why;
            std::fprintf(stderr, "[rt] metal: a program's dispatch was refused at binding %u: %s\n", check.binding,
                         check.why != nullptr ? check.why : "?");
        }
        return false;
    }
    // Every view first: a view the device refuses records nothing.
    struct Bound {
        id<MTLBuffer> buffer = nil;
        NSUInteger offset = 0u;
        std::array<id<MTLTexture>, kProgramMipsMost> textures{};
        std::uint32_t count = 0u;
        id<MTLSamplerState> sampler = nil;
    };
    std::array<Bound, kProgramBindingsMost> bound{};
    std::uint32_t constants = 0u;
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const ProgramBinding& b = layout[i];
        const ProgramRef& r = binds.refs[i];
        Bound& to = bound[i];
        switch (b.kind) {
        case ProgramBind::Sampler: to.sampler = s.program_samplers[b.sampler == ProgramSampler::Wrap ? 1u : 0u]; break;
        case ProgramBind::Constants: {
            const BufferView view = constants < binds.constants.size() ? binds.constants[constants] : BufferView{};
            ++constants;
            if (view.at != 0u) {
                const mtl::Context::BufferOffset place = mtl::Context::get().resolve(view.at);
                to.buffer = (__bridge id<MTLBuffer>)place.buffer;
                to.offset = place.offset;
            }
            break;
        }
        case ProgramBind::Buffer:
        case ProgramBind::RwBuffer:
            if (r.kind == ProgramRef::Kind::Buffer) {
                to.buffer = s.buffers[r.handle];
            }
            break;
        case ProgramBind::Texture:
            if (r.kind == ProgramRef::Kind::View) {
                to.textures[0] = (__bridge id<MTLTexture>)r.view.texture;
                to.count = 1u;
            } else if (r.kind == ProgramRef::Kind::Image) {
                State::ProgramImage& image = s.program_images[r.handle];
                to.textures[0] = s.view_of(image, texture_type_of(b.dim), r.mip, check.read_end[i] - r.mip, 0u, layers_of(image.desc));
                if (to.textures[0] == nil) {
                    return false;
                }
                to.count = 1u;
            }
            break;
        case ProgramBind::RwTexture:
            if (r.kind == ProgramRef::Kind::View) {
                to.textures[0] = (__bridge id<MTLTexture>)r.view.texture;  // the renderer's, whole at mip 0
                to.count = 1u;
            } else if (r.kind == ProgramRef::Kind::Image) {
                State::ProgramImage& image = s.program_images[r.handle];
                id<MTLTexture> last = nil;
                for (std::uint32_t k = 0; k < b.count; ++k) {
                    const std::uint32_t mip = r.mip + k;
                    id<MTLTexture> view = last;  // an array element past the image's mips repeats its last (never written)
                    if (mip < image.desc.mips) {
                        view = r.layer != ProgramRef::kAllLayers
                                   ? s.view_of(image, MTLTextureType2D, mip, 1u, r.layer, 1u)
                                   : s.view_of(image, texture_type_of(b.dim), mip, 1u, 0u, layers_of(image.desc));
                    }
                    if (view == nil) {
                        return false;
                    }
                    to.textures[k] = view;
                    last = view;
                }
                to.count = b.count;
            }
            break;
        }
    }
    id<MTLComputeCommandEncoder> encoder = s.compute();
    if (encoder == nil) {
        return false;
    }
    const Pipeline& pipeline = program.pipeline;
    [encoder setComputePipelineState:pipeline.state];
    std::uint32_t buffers_bound = 0u;
    std::array<bool, kTextureIndices> textures_bound{};
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const Bound& from = bound[i];
        const std::uint32_t at = program.index[i];
        if (from.sampler != nil) {
            [encoder setSamplerState:from.sampler atIndex:at];
        }
        if (from.buffer != nil) {
            [encoder setBuffer:from.buffer offset:from.offset atIndex:at];
            buffers_bound |= 1u << at;
        }
        for (std::uint32_t k = 0; k < from.count && at + k < kTextureIndices; ++k) {
            [encoder setTexture:from.textures[k] atIndex:at + k];
            textures_bound[at + k] = true;
        }
    }
    s.fill_empty(encoder, pipeline, buffers_bound, textures_bound, ~0u);
    [encoder dispatchThreadgroups:MTLSizeMake(groups_x, groups_y, groups_z)
            threadsPerThreadgroup:MTLSizeMake(pipeline.threads[0], pipeline.threads[1], pipeline.threads[2])];
    return true;
}

std::uint32_t Backend::make_program_bytecode(const ProgramCode& code) {
    if (state_ == nullptr || !state_->running || code.name == nullptr) {
        return kNoProgram;  // (the start's threads may be making it)
    }
    PassSet& set = *state_->set;
    const std::string_view name = code.name;
    unsigned at = 0u;
    while (at < set.code_count && name != set.codes[at].code.name) {
        ++at;
    }
    if (at == set.code_count) {
        if (at == kStartCodesMost) {
            return kNoProgram;
        }
        set.codes[at].code = code;
        ++set.code_count;
        set.open_code_library(code);
        set.make_code(at);
        g_rt_pipelines_made.fetch_add(1u, std::memory_order_release);
    }
    return set.codes[at].state != nil ? at : kNoProgram;
}

bool Backend::dispatch_bytecode(std::uint32_t program, std::span<const std::uint32_t> images, const BufferView& constants, std::uint32_t groups_x,
                                std::uint32_t groups_y) {
    if (state_ == nullptr) {
        return false;
    }
    State& s = *state_;
    if (!s.running || program >= s.set->code_count || groups_x == 0u || groups_y == 0u || constants.at == 0u) {
        return false;
    }
    const CodeProgram& of = s.set->codes[program];
    const ProgramCode& code = of.code;
    if (of.state == nil || images.size() != std::size_t{code.reads} + code.writes ||
        std::any_of(images.begin(), images.end(), [&s](std::uint32_t image) { return s.image_of(image) == nil; })) {
        return false;
    }
    id<MTLComputeCommandEncoder> encoder = s.compute();
    if (encoder == nil) {
        return false;
    }
    [encoder setComputePipelineState:of.state];
    for (std::size_t i = 0; i < images.size(); ++i) {
        const std::uint32_t at = static_cast<std::uint32_t>(i);
        [encoder setTexture:s.image_of(images[i]) atIndex:at < code.reads ? code.read_at + at : code.write_at + at - code.reads];
    }
    const mtl::Context::BufferOffset place = mtl::Context::get().resolve(constants.at);
    [encoder setBuffer:(__bridge id<MTLBuffer>)place.buffer offset:place.offset atIndex:code.constants_at];
    [encoder setSamplerState:s.nearest atIndex:code.sampler_at];
    [encoder setSamplerState:s.program_samplers[0] atIndex:code.sampler_at + 1u];
    [encoder dispatchThreadgroups:MTLSizeMake(groups_x, groups_y, 1u) threadsPerThreadgroup:MTLSizeMake(code.group_x, code.group_y, 1u)];
    return true;
}

// Metal orders what reads a tracked resource after the encoder that wrote it: the programs' writes reach the tracer's
// passes, its builds and the renderer's draws without a barrier (an encoder boundary comes first: image_to_read,
// program_image_to_read and end close the programs' encoder).
void Backend::program_reads(std::span<const std::uint32_t>, std::span<const std::uint32_t>) {}

TextureView Backend::program_image_to_read(std::uint32_t image) {
    if (state_ == nullptr || image >= state_->program_images.size() || state_->program_images[image].texture == nil) {
        return {};
    }
    state_->close();
    return {(__bridge void*)state_->program_images[image].texture, 0u};
}

std::uint32_t Backend::program_images_live(std::uint64_t& bytes) const noexcept {
    bytes = 0u;
    std::uint32_t count = 0u;
    if (state_ != nullptr) {
        for (const State::ProgramImage& image : state_->program_images) {
            if (image.texture != nil) {
                ++count;
                bytes += image.bytes;
            }
        }
    }
    return count;
}

#else  // without NEBULA_METAL_RAY_TRACING, or as C++: nothing starts

Backend::Backend() = default;
Backend::~Backend() = default;

bool Backend::start(gpu::Device*, void*) {
    std::fprintf(stderr, "[rt] metal: this build has no Metal ray tracing\n");
    return false;
}
void Backend::stop() noexcept {}
bool Backend::started() const noexcept { return false; }
bool Backend::failed() const noexcept { return false; }
bool Backend::poll() noexcept { return false; }
void rt_release_left() noexcept {}
void Backend::wait() noexcept {}
// Not started: every pass of the table is missing (the probe is shaders_load's; no opacity micromaps here).
std::uint32_t Backend::make_every_pass() {
    return static_cast<std::uint32_t>(RtShader::Count) - 2u;
}
BuildSizes Backend::sizes(const TriangleInput&, BuildKind) const { return {}; }
std::uint32_t Backend::make_page(std::uint64_t, bool) { return ~0u; }
void Backend::free_page(std::uint32_t) noexcept {}
Structure Backend::make_structure(const Range&, bool) { return {}; }
void Backend::free_structure(Structure&) noexcept {}
void Backend::frame(unsigned) noexcept {}
void Backend::begin(void*, unsigned, void*) noexcept {}
void Backend::end() noexcept {}
void Backend::build(const TriangleInput&, BuildKind, const Structure&, const Range&, bool) {}
BuildSizes Backend::scene_sizes(std::uint32_t) const { return {}; }
void Backend::build_scene(gpu::Address, std::uint32_t, const Structure&, const Range&) {}
void Backend::barrier() {}
void Backend::ask_compacted_size(const Structure&, std::uint32_t) {}
void Backend::end_size_asks() {}
std::uint64_t Backend::compacted_size(std::uint32_t, unsigned) const { return 0u; }
void Backend::compact(const Structure&, const Structure&) {}
std::uint32_t Backend::make_buffer(std::uint64_t, const char*) { return kNoBuffer; }
std::uint32_t Backend::make_filled_buffer(std::span<const std::uint8_t>, const char*) { return kNoBuffer; }
void Backend::free_buffer(std::uint32_t) noexcept {}
void Backend::buffer_for(std::uint32_t, bool) {}
gpu::Address Backend::buffer_address(std::uint32_t) const noexcept { return 0u; }
InstanceForm Backend::instance_form() const noexcept { return InstanceForm::MetalIndirect; }
Backend::Live Backend::live() const noexcept { return {}; }
std::uint64_t Backend::memory_budget() const noexcept { return 0u; }
std::uint32_t Backend::make_image(ImageFormat, std::uint32_t, std::uint32_t, const char*, std::uint32_t) { return kNoImage; }
void Backend::free_image(std::uint32_t) noexcept {}
bool Backend::dispatch(RtShader, const PassBinds&, std::uint32_t, std::uint32_t) { return false; }
BufferView Backend::view_of(gpu::Address, std::uint64_t, std::uint32_t& offset) const {
    offset = 0u;
    return {};
}
void* Backend::image_to_copy(std::uint32_t) { return nullptr; }
void* Backend::image_to_sample(std::uint32_t) { return nullptr; }
void* Backend::image_to_write(std::uint32_t) { return nullptr; }
TextureView Backend::image_to_read(std::uint32_t) { return {}; }
void Backend::end_counters() {}
void Backend::read_counters(unsigned, std::uint32_t out[kCounters]) const {
    for (unsigned i = 0; i < kCounters; ++i) {
        out[i] = 0u;
    }
}
void Backend::count_occluders(bool) noexcept {}
void Backend::read_occluders(unsigned, std::uint32_t out[2u * kOccluderBins]) const {
    for (unsigned i = 0; i < 2u * kOccluderBins; ++i) {
        out[i] = 0u;
    }
}
void Backend::time_mark(unsigned, bool) {}
std::uint64_t Backend::timed_ticks(unsigned, unsigned) const { return 0u; }
std::uint64_t Backend::timed_since(unsigned, unsigned, unsigned) const { return ~std::uint64_t{0}; }
double Backend::ms_per_tick() const noexcept { return 0.0; }
// Metal times no stretch and runs no async queue (begin_async): no queues' spans.
bool Backend::queue_times(unsigned, void*, QueueTimes& out) const {
    out = {};
    return false;
}
void Backend::prepare(const PassBinds*, std::size_t, std::span<const ImageUse>) {}
void Backend::change(std::span<const ImageUse>) {}

ImageFootprint Backend::image_footprint(ImageFormat, std::uint32_t, std::uint32_t, std::uint32_t) const { return {}; }
bool Backend::heap_ready(std::uint64_t) { return true; }
bool Backend::sizes_ready() const { return true; }
std::uint32_t Backend::make_heap(std::uint64_t, const char*) { return kNoHeap; }
void Backend::free_heap(std::uint32_t) noexcept {}
std::uint32_t Backend::make_placed_image(std::uint32_t, std::uint64_t, ImageFormat, std::uint32_t, std::uint32_t, const char*, std::uint32_t) {
    return kNoImage;
}
void Backend::alias(std::uint32_t) {}
bool Backend::async_compute() const noexcept { return false; }
void* Backend::begin_async(unsigned, unsigned) { return nullptr; }
std::uint64_t Backend::end_async() { return 0u; }
void Backend::async_follows(void*) {}
void Backend::wait_async(void*, std::uint64_t) {}
void Backend::use_async_queue(void*, std::uint32_t) noexcept {}
void* Backend::async_semaphore(std::uint64_t& value) const noexcept {
    value = 0u;
    return nullptr;
}
std::uint32_t Backend::make_filled_image(ImageFormat, std::uint32_t, std::uint32_t, std::span<const std::uint8_t>, const char*) { return kNoImage; }
std::uint32_t Backend::make_program(std::string_view, std::span<const ProgramBinding>) { return kNoProgram; }
std::uint32_t Backend::make_program_image(const ProgramImageDesc&, const char*) { return kNoImage; }
std::uint32_t Backend::make_filled_program_image(const ProgramImageDesc&, std::span<const std::uint8_t>, const char*) { return kNoImage; }
void Backend::free_program_image(std::uint32_t) noexcept {}
bool Backend::dispatch_program(std::uint32_t, const ProgramBinds&, std::uint32_t, std::uint32_t, std::uint32_t) { return false; }
std::uint32_t Backend::make_program_bytecode(const ProgramCode&) { return kNoProgram; }
bool Backend::dispatch_bytecode(std::uint32_t, std::span<const std::uint32_t>, const BufferView&, std::uint32_t, std::uint32_t) { return false; }
void Backend::program_reads(std::span<const std::uint32_t>, std::span<const std::uint32_t>) {}
TextureView Backend::program_image_to_read(std::uint32_t) { return {}; }
std::uint32_t Backend::program_images_live(std::uint64_t& bytes) const noexcept {
    bytes = 0u;
    return 0u;
}

#endif

// The driver takes the tracer's shaders: the probe's pipeline is made from this build's MSL and let go. Logged.
bool shaders_load(gpu::Device*) {
#if defined(GALAXY_RT_METAL) && defined(GALAXY_RT_MSL)
    id<MTLDevice> device = (__bridge id<MTLDevice>)mtl::Context::get().device();
    if (device == nil) {
        return false;
    }
    if (@available(macOS 14.0, iOS 17.0, *)) {
        const char* why = nullptr;
        const Pipeline probe = make_pipeline(device, static_cast<unsigned>(RtShader::Probe), why);
        std::fprintf(stderr, probe.state != nil ? "[rt] shaders: loaded (metal, %zu bytes)\n" : "[rt] shaders: refused (metal, %zu bytes)\n",
                     kRtShaders[static_cast<unsigned>(RtShader::Probe)].size);
        return probe.state != nil;
    }
    return false;
#else
    std::fprintf(stderr, "[rt] shaders: none in this build\n");
    return false;
#endif
}

// The Metal denoiser hook (rt_denoiser.h, tier 3): Metal 4's neural denoiser and upscaler, macOS 26 and later and only
// on a device whose descriptor says it takes it (the device's answer, mtl_context.mm caps_of: asked by name at run time,
// so a build made with an older SDK still links). On an earlier macOS, on an Intel Mac and on any device the descriptor
// refuses, the answer is false and the built-in denoiser runs before the plain temporal scaler.
bool metalfx_denoised_scaler_available() noexcept {
#if defined(GALAXY_RT_METAL)
    return mtl::Context::get().ready() && mtl::Context::get().caps().metalfx_denoised;
#else
    return false;
#endif
}

// Opacity micromaps (5.3 G-2): none on this back end (no Metal call for them is known here), so cutouts are asked at
// each hit, as on a device without them elsewhere.
bool Backend::micromaps() const noexcept { return false; }
BuildSizes Backend::micromap_sizes(const MicromapInput&) const { return {}; }
Structure Backend::make_micromap(const Range&) { return {}; }
void Backend::free_micromap(Structure& micromap) noexcept { micromap = Structure{}; }
void Backend::build_micromap(const MicromapInput&, const Structure&, const Range&) {}

}  // namespace rt
}  // namespace galaxy::render
