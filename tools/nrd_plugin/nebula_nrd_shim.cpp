// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The denoiser plug-in: rt_nrd_abi.h's functions over NVIDIA's Real-Time Denoisers, which CMakeLists.txt fetches and
// links in. NOTICE's additional permission covers this file joined with them. The denoiser is built without shaders of its
// own; its pipelines get theirs from nrd_programs.py's table, where the light's exist for both of its modes.
#include "galaxy/render/rt/rt_nrd_abi.h"
#include "nebula_nrd_programs.h"

#include <NRD.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

struct NebulaNrdInstance {
    nrd::Instance* nrd = nullptr;
    std::uint16_t width = 0u, height = 0u;
    std::uint32_t flags = 0u;
    std::uint32_t set = 0u;  // which settings were given: kCommon, NEBULA_NRD_LIGHT, NEBULA_NRD_SUN
    std::vector<NebulaNrdPipeline> pipelines;
    std::vector<std::uint32_t> pipeline_of;  // the denoiser's pipeline to ours; kNone: one that never runs
    std::vector<NebulaNrdPoolPicture> permanent, transient;
    std::vector<NebulaNrdBinding> pictures;
    std::vector<NebulaNrdDispatch> dispatches;
};

namespace {

constexpr std::uint32_t kCommon = 1u << 31u;
constexpr std::uint32_t kNone = 0xffffffffu;
constexpr std::uint32_t kLargest = 16384u;
#if defined(__APPLE__)
constexpr bool kMetal = true;
#else
constexpr bool kMetal = false;
#endif

std::uint32_t format_of(nrd::Format format) {
    switch (format) {
    case nrd::Format::R8_UNORM: return NEBULA_NRD_FORMAT_R8_UNORM;
    case nrd::Format::R8_UINT: return NEBULA_NRD_FORMAT_R8_UINT;
    case nrd::Format::RG8_UNORM: return NEBULA_NRD_FORMAT_RG8_UNORM;
    case nrd::Format::RG8_UINT: return NEBULA_NRD_FORMAT_RG8_UINT;
    case nrd::Format::RGBA8_UNORM: return NEBULA_NRD_FORMAT_RGBA8_UNORM;
    case nrd::Format::RGBA8_UINT: return NEBULA_NRD_FORMAT_RGBA8_UINT;
    case nrd::Format::R16_UNORM: return NEBULA_NRD_FORMAT_R16_UNORM;
    case nrd::Format::R16_UINT: return NEBULA_NRD_FORMAT_R16_UINT;
    case nrd::Format::R16_SFLOAT: return NEBULA_NRD_FORMAT_R16_SFLOAT;
    case nrd::Format::RG16_UNORM: return NEBULA_NRD_FORMAT_RG16_UNORM;
    case nrd::Format::RG16_UINT: return NEBULA_NRD_FORMAT_RG16_UINT;
    case nrd::Format::RG16_SFLOAT: return NEBULA_NRD_FORMAT_RG16_SFLOAT;
    case nrd::Format::RGBA16_UNORM: return NEBULA_NRD_FORMAT_RGBA16_UNORM;
    case nrd::Format::RGBA16_UINT: return NEBULA_NRD_FORMAT_RGBA16_UINT;
    case nrd::Format::RGBA16_SFLOAT: return NEBULA_NRD_FORMAT_RGBA16_SFLOAT;
    case nrd::Format::R32_UINT: return NEBULA_NRD_FORMAT_R32_UINT;
    case nrd::Format::R32_SFLOAT: return NEBULA_NRD_FORMAT_R32_SFLOAT;
    case nrd::Format::RG32_UINT: return NEBULA_NRD_FORMAT_RG32_UINT;
    case nrd::Format::RG32_SFLOAT: return NEBULA_NRD_FORMAT_RG32_SFLOAT;
    case nrd::Format::RGBA32_UINT: return NEBULA_NRD_FORMAT_RGBA32_UINT;
    case nrd::Format::RGBA32_SFLOAT: return NEBULA_NRD_FORMAT_RGBA32_SFLOAT;
    case nrd::Format::R10_G10_B10_A2_UNORM: return NEBULA_NRD_FORMAT_R10G10B10A2_UNORM;
    case nrd::Format::R10_G10_B10_A2_UINT: return NEBULA_NRD_FORMAT_R10G10B10A2_UINT;
    case nrd::Format::R11_G11_B10_UFLOAT: return NEBULA_NRD_FORMAT_R11G11B10_SFLOAT;
    default: return NEBULA_NRD_FORMAT_UNKNOWN;
    }
}

std::uint32_t picture_of(nrd::ResourceType type) {
    switch (type) {
    case nrd::ResourceType::IN_MV: return NEBULA_NRD_IN_MOTION;
    case nrd::ResourceType::IN_NORMAL_ROUGHNESS: return NEBULA_NRD_IN_NORMAL_ROUGHNESS;
    case nrd::ResourceType::IN_VIEWZ: return NEBULA_NRD_IN_VIEW_Z;
    case nrd::ResourceType::IN_DIFF_CONFIDENCE: return NEBULA_NRD_IN_DIFFUSE_CONFIDENCE;
    case nrd::ResourceType::IN_SPEC_CONFIDENCE: return NEBULA_NRD_IN_SPECULAR_CONFIDENCE;
    case nrd::ResourceType::IN_DIFF_RADIANCE_HITDIST: return NEBULA_NRD_IN_DIFFUSE;
    case nrd::ResourceType::IN_SPEC_RADIANCE_HITDIST: return NEBULA_NRD_IN_SPECULAR;
    case nrd::ResourceType::IN_PENUMBRA: return NEBULA_NRD_IN_PENUMBRA;
    case nrd::ResourceType::IN_TRANSLUCENCY: return NEBULA_NRD_IN_TRANSLUCENCY;
    case nrd::ResourceType::OUT_DIFF_RADIANCE_HITDIST: return NEBULA_NRD_OUT_DIFFUSE;
    case nrd::ResourceType::OUT_SPEC_RADIANCE_HITDIST: return NEBULA_NRD_OUT_SPECULAR;
    case nrd::ResourceType::OUT_SHADOW_TRANSLUCENCY: return NEBULA_NRD_OUT_SHADOW;
    case nrd::ResourceType::OUT_VALIDATION: return NEBULA_NRD_OUT_VALIDATION;
    case nrd::ResourceType::PERMANENT_POOL: return NEBULA_NRD_PERMANENT;
    case nrd::ResourceType::TRANSIENT_POOL: return NEBULA_NRD_TRANSIENT;
    default: return NEBULA_NRD_PICTURE_UNKNOWN;
    }
}

std::int32_t result_of(nrd::Result result) {
    switch (result) {
    case nrd::Result::SUCCESS: return NEBULA_NRD_OK;
    case nrd::Result::UNSUPPORTED: return NEBULA_NRD_UNSUPPORTED;
    case nrd::Result::INVALID_ARGUMENT: return NEBULA_NRD_BAD_ARGUMENT;
    default: return NEBULA_NRD_FAILED;
    }
}

const NebulaNrdProgram* program_of(const char* source, bool fast) {
    const bool of_the_light = std::strncmp(source, "REBLUR_", 7u) == 0;
    for (unsigned i = 0u; i < kNebulaNrdProgramCount; ++i) {
        const NebulaNrdProgram& program = kNebulaNrdPrograms[i];
        if (std::strcmp(program.source, source) == 0 && program.fast == ((of_the_light && fast) ? 1u : 0u)) {
            return &program;
        }
    }
    return nullptr;
}

// The denoiser lists a pipeline for every pass it could run; several share one program, and the split screen's never run.
bool read_pipelines(NebulaNrdInstance& instance, const nrd::InstanceDesc& desc) {
    for (std::uint32_t i = 0u; i < desc.pipelinesNum; ++i) {
        const nrd::PipelineDesc& theirs = desc.pipelines[i];
        if (std::strstr(theirs.shaderIdentifier, "SplitScreen") != nullptr) {
            instance.pipeline_of.push_back(kNone);
            continue;
        }
        const NebulaNrdProgram* program = program_of(theirs.shaderIdentifier, (instance.flags & NEBULA_NRD_PERFORMANCE_MODE) != 0u);
        if (program == nullptr) {
            return false;
        }
        std::uint32_t reads = 0u, writes = 0u;
        for (std::uint32_t r = 0u; r < theirs.resourceRangesNum; ++r) {
            const nrd::ResourceRangeDesc& range = theirs.resourceRanges[r];
            (range.descriptorType == nrd::DescriptorType::TEXTURE ? reads : writes) += range.descriptorsNum;
        }
        if (reads != program->reads || writes != program->writes) {
            return false;
        }
        std::uint32_t at = 0u;
        while (at < instance.pipelines.size() && instance.pipelines[at].name != program->name) {
            ++at;
        }
        if (at == instance.pipelines.size()) {
            NebulaNrdPipeline ours = {};
            ours.name = program->name;
            ours.dxil = {program->dxil.bytes, program->dxil.size};
            ours.spirv = {program->spirv.bytes, program->spirv.size};
            ours.metal_function = kMetal ? program->name : nullptr;
            ours.reads = reads;
            ours.writes = writes;
            ours.has_constants = theirs.hasConstantData ? 1u : 0u;
            ours.group_x = program->group_x;
            ours.group_y = program->group_y;
            instance.pipelines.push_back(ours);
        }
        instance.pipeline_of.push_back(at);
    }
    return true;
}

template <typename Settings>
bool given(const NebulaNrdInstance* instance, const Settings* settings) {
    return instance != nullptr && settings != nullptr && settings->struct_size == sizeof(Settings);
}

void take(float& theirs, float ours) {
    if (ours != 0.0f) {
        theirs = ours;
    }
}

}  // namespace

extern "C" {

uint32_t NEBULA_NRD_CALL nebula_nrd_abi_version(void) { return NEBULA_NRD_ABI_VERSION; }

int32_t NEBULA_NRD_CALL nebula_nrd_create(uint32_t width, uint32_t height, uint32_t flags, NebulaNrdInstance** out) try {
    if (out == nullptr) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    *out = nullptr;
    if (width == 0u || height == 0u || width > kLargest || height > kLargest ||
        (flags & ~(NEBULA_NRD_PERFORMANCE_MODE | NEBULA_NRD_CHECKERBOARD)) != 0u) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    const nrd::LibraryDesc& library = *nrd::GetLibraryDesc();
    if (library.normalEncoding != nrd::NormalEncoding::R10_G10_B10_A2_UNORM ||
        library.roughnessEncoding != nrd::RoughnessEncoding::LINEAR) {
        return NEBULA_NRD_UNSUPPORTED;
    }
    const nrd::DenoiserDesc denoisers[] = {{NEBULA_NRD_LIGHT, nrd::Denoiser::REBLUR_DIFFUSE_SPECULAR},
                                           {NEBULA_NRD_SUN, nrd::Denoiser::SIGMA_SHADOW_TRANSLUCENCY}};
    nrd::InstanceCreationDesc wanted = {};
    wanted.denoisers = denoisers;
    wanted.denoisersNum = 2u;

    NebulaNrdInstance* instance = new NebulaNrdInstance;
    try {
        instance->width = static_cast<std::uint16_t>(width);
        instance->height = static_cast<std::uint16_t>(height);
        instance->flags = flags;
        const nrd::Result made = nrd::CreateInstance(wanted, instance->nrd);
        if (made != nrd::Result::SUCCESS) {
            nebula_nrd_destroy(instance);
            return result_of(made);
        }
        const nrd::InstanceDesc& desc = *nrd::GetInstanceDesc(*instance->nrd);
        if (!read_pipelines(*instance, desc)) {
            nebula_nrd_destroy(instance);
            return NEBULA_NRD_FAILED;
        }
        for (std::uint32_t i = 0u; i < desc.permanentPoolSize; ++i) {
            instance->permanent.push_back({format_of(desc.permanentPool[i].format), desc.permanentPool[i].downsampleFactor});
        }
        for (std::uint32_t i = 0u; i < desc.transientPoolSize; ++i) {
            instance->transient.push_back({format_of(desc.transientPool[i].format), desc.transientPool[i].downsampleFactor});
        }
    } catch (...) {
        nebula_nrd_destroy(instance);
        throw;
    }
    *out = instance;
    return NEBULA_NRD_OK;
} catch (...) {
    return NEBULA_NRD_FAILED;
}

void NEBULA_NRD_CALL nebula_nrd_destroy(NebulaNrdInstance* instance) {
    if (instance != nullptr) {
        if (instance->nrd != nullptr) {
            nrd::DestroyInstance(*instance->nrd);
        }
        delete instance;
    }
}

int32_t NEBULA_NRD_CALL nebula_nrd_get_desc(const NebulaNrdInstance* instance, NebulaNrdDesc* out) {
    if (!given(instance, out)) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    const nrd::InstanceDesc& desc = *nrd::GetInstanceDesc(*instance->nrd);
    const nrd::SPIRVBindingOffsets& offsets = nrd::GetLibraryDesc()->spirvBindingOffsets;
    out->entry_point = desc.shaderEntryPoint;
    out->pipelines = instance->pipelines.data();
    out->pipeline_count = static_cast<std::uint32_t>(instance->pipelines.size());
    out->permanent = instance->permanent.data();
    out->permanent_count = static_cast<std::uint32_t>(instance->permanent.size());
    out->transient = instance->transient.data();
    out->transient_count = static_cast<std::uint32_t>(instance->transient.size());
    out->constants_max = desc.constantBufferMaxDataSize;
    out->constants_register = desc.constantBufferRegisterIndex;
    out->sampler_register = desc.samplersBaseRegisterIndex;
    out->read_register = desc.resourcesBaseRegisterIndex;
    out->write_register = desc.resourcesBaseRegisterIndex;
    out->constants_sampler_space = desc.constantBufferAndSamplersSpaceIndex;
    out->picture_space = desc.resourcesSpaceIndex;
    out->spirv_sampler_offset = offsets.samplerOffset;
    out->spirv_read_offset = offsets.textureOffset;
    out->spirv_constants_offset = offsets.constantBufferOffset;
    out->spirv_write_offset = offsets.storageTextureAndBufferOffset;
    // SPIRV-Cross keeps the Vulkan binding numbers for Metal's three tables.
    out->metal_constants_buffer = offsets.constantBufferOffset + desc.constantBufferRegisterIndex;
    out->metal_read_texture = offsets.textureOffset + desc.resourcesBaseRegisterIndex;
    out->metal_write_texture = offsets.storageTextureAndBufferOffset + desc.resourcesBaseRegisterIndex;
    out->metal_sampler = offsets.samplerOffset + desc.samplersBaseRegisterIndex;
    return NEBULA_NRD_OK;
}

int32_t NEBULA_NRD_CALL nebula_nrd_set_common(NebulaNrdInstance* instance, const NebulaNrdCommonSettings* settings) {
    if (!given(instance, settings) || settings->restart > 2u || settings->size[0] != instance->width ||
        settings->size[1] != instance->height || settings->used[0] > settings->size[0] || settings->used[1] > settings->size[1] ||
        settings->used_before[0] > settings->size[0] || settings->used_before[1] > settings->size[1]) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    nrd::CommonSettings theirs;
    std::memcpy(theirs.viewToClipMatrix, settings->view_to_clip, sizeof theirs.viewToClipMatrix);
    std::memcpy(theirs.viewToClipMatrixPrev, settings->view_to_clip_before, sizeof theirs.viewToClipMatrixPrev);
    std::memcpy(theirs.worldToViewMatrix, settings->world_to_view, sizeof theirs.worldToViewMatrix);
    std::memcpy(theirs.worldToViewMatrixPrev, settings->world_to_view_before, sizeof theirs.worldToViewMatrixPrev);
    std::memcpy(theirs.motionVectorScale, settings->motion_scale, sizeof theirs.motionVectorScale);
    std::memcpy(theirs.cameraJitter, settings->jitter, sizeof theirs.cameraJitter);
    std::memcpy(theirs.cameraJitterPrev, settings->jitter_before, sizeof theirs.cameraJitterPrev);
    for (int i = 0; i < 2; ++i) {
        theirs.resourceSize[i] = theirs.resourceSizePrev[i] = static_cast<std::uint16_t>(settings->size[i]);
        theirs.rectSize[i] = static_cast<std::uint16_t>(settings->used[i]);
        theirs.rectSizePrev[i] = static_cast<std::uint16_t>(settings->used_before[i]);
    }
    theirs.timeDeltaBetweenFrames = settings->milliseconds;
    theirs.denoisingRange = settings->range;
    take(theirs.disocclusionThreshold, settings->disocclusion);
    theirs.frameIndex = settings->frame;
    theirs.accumulationMode = settings->restart == 0u   ? nrd::AccumulationMode::CONTINUE
                              : settings->restart == 1u ? nrd::AccumulationMode::RESTART
                                                        : nrd::AccumulationMode::CLEAR_AND_RESTART;
    theirs.isHistoryConfidenceAvailable = settings->has_confidence != 0u;
    theirs.enableValidation = settings->validation != 0u;
    const std::int32_t result = result_of(nrd::SetCommonSettings(*instance->nrd, theirs));
    instance->set = result == NEBULA_NRD_OK ? instance->set | kCommon : instance->set & ~kCommon;
    return result;
}

int32_t NEBULA_NRD_CALL nebula_nrd_set_reblur(NebulaNrdInstance* instance, const NebulaNrdReblurSettings* settings) {
    if (!given(instance, settings) || settings->checkerboard > 2u || settings->reconstruct > 2u ||
        (settings->checkerboard != 0u && (instance->flags & NEBULA_NRD_CHECKERBOARD) == 0u) || !(settings->hit_distance[0] > 0.0f) ||
        !(settings->hit_distance[1] > 0.0f) || !(settings->hit_distance[2] >= 1.0f)) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    nrd::ReblurSettings theirs;
    theirs.hitDistanceParameters.A = settings->hit_distance[0];
    theirs.hitDistanceParameters.B = settings->hit_distance[1];
    theirs.hitDistanceParameters.C = settings->hit_distance[2];
    theirs.maxAccumulatedFrameNum = settings->max_frames;
    theirs.maxFastAccumulatedFrameNum = settings->max_fast_frames;
    theirs.maxStabilizedFrameNum = settings->max_stabilized_frames;
    theirs.historyFixFrameNum = settings->history_fix_frames;
    theirs.diffusePrepassBlurRadius = settings->diffuse_prepass_radius;
    theirs.specularPrepassBlurRadius = settings->specular_prepass_radius;
    theirs.minBlurRadius = settings->min_blur_radius;
    theirs.maxBlurRadius = settings->max_blur_radius;
    take(theirs.antilagSettings.luminanceSigmaScale, settings->antilag_sigma);
    take(theirs.antilagSettings.luminanceSensitivity, settings->antilag_sensitivity);
    take(theirs.lobeAngleFraction, settings->lobe_angle_fraction);
    take(theirs.roughnessFraction, settings->roughness_fraction);
    take(theirs.planeDistanceSensitivity, settings->plane_distance);
    take(theirs.fireflySuppressorMinRelativeScale, settings->firefly_scale);
    theirs.enableAntiFirefly = settings->anti_firefly != 0u;
    theirs.checkerboardMode = static_cast<nrd::CheckerboardMode>(settings->checkerboard);
    theirs.hitDistanceReconstructionMode = static_cast<nrd::HitDistanceReconstructionMode>(settings->reconstruct);
    theirs.minMaterialForDiffuse = settings->min_material_diffuse;
    theirs.minMaterialForSpecular = settings->min_material_specular;
    const std::int32_t result = result_of(nrd::SetDenoiserSettings(*instance->nrd, NEBULA_NRD_LIGHT, &theirs));
    if (result == NEBULA_NRD_OK) {
        instance->set |= NEBULA_NRD_LIGHT;
    }
    return result;
}

int32_t NEBULA_NRD_CALL nebula_nrd_set_sigma(NebulaNrdInstance* instance, const NebulaNrdSigmaSettings* settings) {
    if (!given(instance, settings)) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    nrd::SigmaSettings theirs;
    std::memcpy(theirs.lightDirection, settings->to_light, sizeof theirs.lightDirection);
    take(theirs.planeDistanceSensitivity, settings->plane_distance);
    theirs.maxStabilizedFrameNum = settings->max_stabilized_frames;
    const std::int32_t result = result_of(nrd::SetDenoiserSettings(*instance->nrd, NEBULA_NRD_SUN, &theirs));
    if (result == NEBULA_NRD_OK) {
        instance->set |= NEBULA_NRD_SUN;
    }
    return result;
}

int32_t NEBULA_NRD_CALL nebula_nrd_get_dispatches(NebulaNrdInstance* instance, uint32_t denoisers, const NebulaNrdDispatch** out,
                                                  uint32_t* out_count) try {
    if (instance == nullptr || out == nullptr || out_count == nullptr) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    *out = nullptr;
    *out_count = 0u;
    if (denoisers == 0u || (denoisers & ~(NEBULA_NRD_LIGHT | NEBULA_NRD_SUN)) != 0u || (instance->set & kCommon) == 0u ||
        (instance->set & denoisers) != denoisers) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    nrd::Identifier identifiers[2];
    std::uint32_t count = 0u;
    for (const nrd::Identifier one : {NEBULA_NRD_LIGHT, NEBULA_NRD_SUN}) {
        if ((denoisers & one) != 0u) {
            identifiers[count++] = one;
        }
    }
    const nrd::DispatchDesc* theirs = nullptr;
    std::uint32_t their_count = 0u;
    const nrd::Result result = nrd::GetComputeDispatches(*instance->nrd, identifiers, count, theirs, their_count);
    if (result != nrd::Result::SUCCESS) {
        return result_of(result);
    }
    std::size_t pictures = 0u;
    for (std::uint32_t i = 0u; i < their_count; ++i) {
        pictures += theirs[i].resourcesNum;
    }
    instance->pictures.clear();
    instance->pictures.reserve(pictures);  // the dispatches point into it
    instance->dispatches.clear();
    instance->dispatches.reserve(their_count);
    for (std::uint32_t i = 0u; i < their_count; ++i) {
        const nrd::DispatchDesc& pass = theirs[i];
        NebulaNrdDispatch ours = {};
        ours.name = pass.name;
        ours.pipeline = instance->pipeline_of[pass.pipelineIndex];
        ours.pictures = instance->pictures.data() + instance->pictures.size();
        ours.picture_count = pass.resourcesNum;
        for (std::uint32_t r = 0u; r < pass.resourcesNum; ++r) {
            instance->pictures.push_back({picture_of(pass.resources[r].type), pass.resources[r].indexInPool});
            if (instance->pictures.back().picture == NEBULA_NRD_PICTURE_UNKNOWN) {
                return NEBULA_NRD_FAILED;
            }
        }
        ours.constants = pass.constantBufferData;
        ours.constants_size = pass.constantBufferDataSize;
        ours.same_constants = pass.constantBufferDataMatchesPreviousDispatch ? 1u : 0u;
        ours.groups_x = pass.gridWidth;
        ours.groups_y = pass.gridHeight;
        if (ours.pipeline == kNone || (ours.constants == nullptr && ours.constants_size != 0u)) {
            return NEBULA_NRD_FAILED;
        }
        instance->dispatches.push_back(ours);
    }
    *out = instance->dispatches.data();
    *out_count = their_count;
    return NEBULA_NRD_OK;
} catch (...) {
    return NEBULA_NRD_FAILED;
}

int32_t NEBULA_NRD_CALL nebula_nrd_get_metal_library(const void** bytes, uint64_t* size) {
    if (bytes == nullptr || size == nullptr) {
        return NEBULA_NRD_BAD_ARGUMENT;
    }
    *bytes = kNebulaNrdMetalLibrary;
    *size = kNebulaNrdMetalLibrarySize;
    return kNebulaNrdMetalLibrary != nullptr ? NEBULA_NRD_OK : NEBULA_NRD_UNSUPPORTED;
}

}  // extern "C"
