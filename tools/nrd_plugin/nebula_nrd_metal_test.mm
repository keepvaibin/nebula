// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// nebula_nrd_metal_test LIBRARY: the plug-in's Metal library on this Mac's graphics processor. Every program becomes a
// pipeline, and a few frames of a flat, noisily lit wall run through both denoisers; run it with MTL_DEBUG_LAYER=1, which
// stops at a picture bound in a way its format cannot be used. The light must come out steadier than it went in.
#include "galaxy/render/rt/rt_nrd_abi.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <tuple>
#include <vector>

namespace {

constexpr std::uint32_t kWidth = 640u, kHeight = 360u;

template <typename Function>
Function find(void* library, const char* name) {
    return reinterpret_cast<Function>(dlsym(library, name));
}

MTLPixelFormat format_of(std::uint32_t format) {
    switch (format) {
    case NEBULA_NRD_FORMAT_R8_UNORM: return MTLPixelFormatR8Unorm;
    case NEBULA_NRD_FORMAT_RG8_UNORM: return MTLPixelFormatRG8Unorm;
    case NEBULA_NRD_FORMAT_RGBA8_UNORM: return MTLPixelFormatRGBA8Unorm;
    case NEBULA_NRD_FORMAT_R16_UINT: return MTLPixelFormatR16Uint;
    case NEBULA_NRD_FORMAT_R16_SFLOAT: return MTLPixelFormatR16Float;
    case NEBULA_NRD_FORMAT_RGBA16_SFLOAT: return MTLPixelFormatRGBA16Float;
    case NEBULA_NRD_FORMAT_R32_UINT: return MTLPixelFormatR32Uint;
    case NEBULA_NRD_FORMAT_R32_SFLOAT: return MTLPixelFormatR32Float;
    case NEBULA_NRD_FORMAT_R10G10B10A2_UNORM: return MTLPixelFormatRGB10A2Unorm;
    default: return MTLPixelFormatInvalid;
    }
}

id<MTLTexture> picture(id<MTLDevice> device, MTLPixelFormat format, std::uint32_t divide, bool ours) {
    MTLTextureDescriptor* wanted = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format
                                                                                      width:(kWidth + divide - 1u) / divide
                                                                                     height:(kHeight + divide - 1u) / divide
                                                                                  mipmapped:NO];
    wanted.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    wanted.storageMode = ours ? MTLStorageModeShared : MTLStorageModePrivate;
    return [device newTextureWithDescriptor:wanted];
}

template <typename Pixel, typename Fill>
void fill(id<MTLTexture> texture, Fill&& value) {
    std::vector<Pixel> pixels(kWidth * kHeight);
    for (std::uint32_t i = 0u; i < pixels.size(); ++i) {
        pixels[i] = value(i);
    }
    [texture replaceRegion:MTLRegionMake2D(0, 0, kWidth, kHeight) mipmapLevel:0 withBytes:pixels.data() bytesPerRow:kWidth * sizeof(Pixel)];
}

struct Half4 {
    __fp16 v[4];
};
struct Half2 {
    __fp16 v[2];
};

std::uint32_t random_of(std::uint32_t& state) {
    state = state * 747796405u + 2891336453u;
    const std::uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}

// Mean and relative spread of the picture's green, over its middle.
void spread(id<MTLTexture> texture, double& mean, double& deviation) {
    std::vector<Half4> pixels(kWidth * kHeight);
    [texture getBytes:pixels.data() bytesPerRow:kWidth * sizeof(Half4) fromRegion:MTLRegionMake2D(0, 0, kWidth, kHeight) mipmapLevel:0];
    double sum = 0.0, squares = 0.0, count = 0.0;
    for (std::uint32_t y = 60u; y < kHeight - 60u; ++y) {
        for (std::uint32_t x = 60u; x < kWidth - 60u; ++x) {
            const double v = pixels[y * kWidth + x].v[0];
            sum += v;
            squares += v * v;
            count += 1.0;
        }
    }
    mean = sum / count;
    deviation = std::sqrt(std::max(0.0, squares / count - mean * mean)) / std::max(mean, 1e-9);
}

}  // namespace

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc != 2) {
            return 2;
        }
        void* library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (library == nullptr || device == nil) {
            std::printf("WRONG: %s\n", library == nullptr ? dlerror() : "no Metal device");
            return 1;
        }
        const void* bytes = nullptr;
        std::uint64_t size = 0u;
        find<NebulaNrdGetMetalLibraryFn>(library, "nebula_nrd_get_metal_library")(&bytes, &size);
        NSError* error = nil;
        dispatch_data_t data = dispatch_data_create(bytes, size, nullptr, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        id<MTLLibrary> programs = [device newLibraryWithData:data error:&error];
        if (programs == nil) {
            std::printf("WRONG: the Metal library: %s\n", error.localizedDescription.UTF8String);
            return 1;
        }
        int wrong = 0;
        for (const std::uint32_t mode : {0u, NEBULA_NRD_PERFORMANCE_MODE}) {
            NebulaNrdInstance* nrd = nullptr;
            if (find<NebulaNrdCreateFn>(library, "nebula_nrd_create")(kWidth, kHeight, mode, &nrd) != NEBULA_NRD_OK) {
                std::printf("WRONG: no instance\n");
                return 1;
            }
            NebulaNrdDesc desc = {};
            desc.struct_size = sizeof desc;
            find<NebulaNrdGetDescFn>(library, "nebula_nrd_get_desc")(nrd, &desc);
            std::vector<id<MTLComputePipelineState>> pipelines;
            for (std::uint32_t i = 0u; i < desc.pipeline_count; ++i) {
                id<MTLFunction> function = [programs newFunctionWithName:@(desc.pipelines[i].metal_function)];
                id<MTLComputePipelineState> made = function == nil ? nil : [device newComputePipelineStateWithFunction:function error:&error];
                if (made == nil) {
                    std::printf("WRONG: %s: %s\n", desc.pipelines[i].name, function == nil ? "no function" : error.localizedDescription.UTF8String);
                    return 1;
                }
                pipelines.push_back(made);
            }
            std::vector<id<MTLTexture>> permanent, transient;
            for (std::uint32_t i = 0u; i < desc.permanent_count; ++i) {
                permanent.push_back(picture(device, format_of(desc.permanent[i].format), desc.permanent[i].downsample, false));
            }
            for (std::uint32_t i = 0u; i < desc.transient_count; ++i) {
                transient.push_back(picture(device, format_of(desc.transient[i].format), desc.transient[i].downsample, false));
            }
            std::vector<id<MTLTexture>> named(NEBULA_NRD_TRANSIENT + 1u);
            named[NEBULA_NRD_IN_MOTION] = picture(device, MTLPixelFormatRG16Float, 1u, true);
            named[NEBULA_NRD_IN_NORMAL_ROUGHNESS] = picture(device, MTLPixelFormatRGB10A2Unorm, 1u, true);
            named[NEBULA_NRD_IN_VIEW_Z] = picture(device, MTLPixelFormatR32Float, 1u, true);
            named[NEBULA_NRD_IN_DIFFUSE_CONFIDENCE] = named[NEBULA_NRD_IN_SPECULAR_CONFIDENCE] = picture(device, MTLPixelFormatR8Unorm, 1u, true);
            named[NEBULA_NRD_IN_DIFFUSE] = picture(device, MTLPixelFormatRGBA16Float, 1u, true);
            named[NEBULA_NRD_IN_SPECULAR] = picture(device, MTLPixelFormatRGBA16Float, 1u, true);
            named[NEBULA_NRD_IN_PENUMBRA] = picture(device, MTLPixelFormatR16Float, 1u, true);
            named[NEBULA_NRD_IN_TRANSLUCENCY] = picture(device, MTLPixelFormatRGBA8Unorm, 1u, true);
            named[NEBULA_NRD_OUT_DIFFUSE] = picture(device, MTLPixelFormatRGBA16Float, 1u, true);
            named[NEBULA_NRD_OUT_SPECULAR] = picture(device, MTLPixelFormatRGBA16Float, 1u, true);
            named[NEBULA_NRD_OUT_SHADOW] = picture(device, MTLPixelFormatRGBA8Unorm, 1u, true);
            named[NEBULA_NRD_OUT_VALIDATION] = picture(device, MTLPixelFormatRGBA8Unorm, 1u, true);
            fill<Half2>(named[NEBULA_NRD_IN_MOTION], [](std::uint32_t) { return Half2{}; });
            // The wall faces the eye, roughness 0.5: x and y in the middle, and the third part from its middle on up, since the
            // sign of the normal's z is there with the roughness.
            fill<std::uint32_t>(named[NEBULA_NRD_IN_NORMAL_ROUGHNESS], [](std::uint32_t) { return 512u | 512u << 10u | 768u << 20u; });
            fill<float>(named[NEBULA_NRD_IN_VIEW_Z], [](std::uint32_t) { return -1000.0f; });
            fill<std::uint8_t>(named[NEBULA_NRD_IN_DIFFUSE_CONFIDENCE], [](std::uint32_t) { return std::uint8_t{255u}; });
            fill<__fp16>(named[NEBULA_NRD_IN_PENUMBRA], [](std::uint32_t) { return static_cast<__fp16>(20.0f); });
            fill<std::uint32_t>(named[NEBULA_NRD_IN_TRANSLUCENCY], [](std::uint32_t) { return 0xffffffffu; });

            MTLSamplerDescriptor* wanted = [MTLSamplerDescriptor new];
            id<MTLSamplerState> nearest = [device newSamplerStateWithDescriptor:wanted];
            wanted.minFilter = wanted.magFilter = MTLSamplerMinMagFilterLinear;
            id<MTLSamplerState> linear = [device newSamplerStateWithDescriptor:wanted];
            id<MTLCommandQueue> queue = [device newCommandQueue];

            NebulaNrdReblurSettings light = {};
            light.struct_size = sizeof light;
            light.hit_distance[0] = 300.0f;
            light.hit_distance[1] = 0.1f;
            light.hit_distance[2] = 20.0f;
            light.max_frames = light.max_stabilized_frames = 30u;
            light.max_fast_frames = 6u;
            light.history_fix_frames = 3u;
            light.diffuse_prepass_radius = 30.0f;
            light.specular_prepass_radius = 50.0f;
            light.min_blur_radius = 1.0f;
            light.max_blur_radius = 30.0f;
            light.anti_firefly = 1u;
            light.min_material_diffuse = light.min_material_specular = 4.0f;
            find<NebulaNrdSetReblurFn>(library, "nebula_nrd_set_reblur")(nrd, &light);
            NebulaNrdSigmaSettings sun = {};
            sun.struct_size = sizeof sun;
            sun.to_light[2] = 1.0f;
            sun.max_stabilized_frames = 5u;
            find<NebulaNrdSetSigmaFn>(library, "nebula_nrd_set_sigma")(nrd, &sun);

            std::uint32_t seed = 1u;
            for (std::uint32_t frame = 0u; frame < 24u; ++frame) {
                for (const std::uint32_t signal : {NEBULA_NRD_IN_DIFFUSE, NEBULA_NRD_IN_SPECULAR}) {
                    fill<Half4>(named[signal], [&](std::uint32_t) {  // luminance alone (Y of YCoCg): one ray in four is lit
                        const float lit = (random_of(seed) & 3u) == 0u ? 2.0f : 0.0f;
                        return Half4{{static_cast<__fp16>(lit), 0.0f, 0.0f, 0.5f}};
                    });
                }
                NebulaNrdCommonSettings common = {};
                common.struct_size = sizeof common;
                common.view_to_clip[0] = 1.3f;
                common.view_to_clip[5] = 1.3f * static_cast<float>(kWidth) / static_cast<float>(kHeight);
                common.view_to_clip[11] = -1.0f;
                common.view_to_clip[14] = 10.0f;
                common.world_to_view[0] = common.world_to_view[5] = common.world_to_view[10] = common.world_to_view[15] = 1.0f;
                std::memcpy(common.view_to_clip_before, common.view_to_clip, sizeof common.view_to_clip);
                std::memcpy(common.world_to_view_before, common.world_to_view, sizeof common.world_to_view);
                common.motion_scale[0] = 1.0f / static_cast<float>(kWidth);
                common.motion_scale[1] = 1.0f / static_cast<float>(kHeight);
                common.size[0] = common.used[0] = common.used_before[0] = kWidth;
                common.size[1] = common.used[1] = common.used_before[1] = kHeight;
                common.milliseconds = 16.7f;
                common.range = 50000.0f;
                common.frame = frame;
                common.restart = frame == 0u ? 2u : 0u;
                common.has_confidence = 1u;
                common.validation = 1u;
                if (find<NebulaNrdSetCommonFn>(library, "nebula_nrd_set_common")(nrd, &common) != NEBULA_NRD_OK) {
                    std::printf("WRONG: the frame's settings\n");
                    return 1;
                }
                const NebulaNrdDispatch* list = nullptr;
                std::uint32_t count = 0u;
                find<NebulaNrdGetDispatchesFn>(library, "nebula_nrd_get_dispatches")(nrd, NEBULA_NRD_LIGHT | NEBULA_NRD_SUN, &list, &count);
                id<MTLCommandBuffer> commands = [queue commandBuffer];
                for (std::uint32_t i = 0u; i < count; ++i) {
                    const NebulaNrdDispatch& d = list[i];
                    const NebulaNrdPipeline& p = desc.pipelines[d.pipeline];
                    id<MTLComputeCommandEncoder> encoder = [commands computeCommandEncoder];
                    [encoder setComputePipelineState:pipelines[d.pipeline]];
                    [encoder setBytes:d.constants length:d.constants_size atIndex:desc.metal_constants_buffer];
                    [encoder setSamplerState:nearest atIndex:desc.metal_sampler];
                    [encoder setSamplerState:linear atIndex:desc.metal_sampler + 1u];
                    for (std::uint32_t r = 0u; r < d.picture_count; ++r) {
                        const NebulaNrdBinding& b = d.pictures[r];
                        id<MTLTexture> texture = b.picture == NEBULA_NRD_PERMANENT   ? permanent[b.index]
                                                 : b.picture == NEBULA_NRD_TRANSIENT ? transient[b.index]
                                                                                     : named[b.picture];
                        [encoder setTexture:texture
                                    atIndex:r < p.reads ? desc.metal_read_texture + r : desc.metal_write_texture + r - p.reads];
                    }
                    [encoder dispatchThreadgroups:MTLSizeMake(d.groups_x, d.groups_y, 1) threadsPerThreadgroup:MTLSizeMake(p.group_x, p.group_y, 1)];
                    [encoder endEncoding];
                }
                [commands commit];
                [commands waitUntilCompleted];
                if (commands.status != MTLCommandBufferStatusCompleted) {
                    std::printf("WRONG: frame %u: %s\n", frame, commands.error.localizedDescription.UTF8String);
                    return 1;
                }
            }
            for (const auto& [in, out, name] : {std::tuple{NEBULA_NRD_IN_DIFFUSE, NEBULA_NRD_OUT_DIFFUSE, "diffuse"},
                                                std::tuple{NEBULA_NRD_IN_SPECULAR, NEBULA_NRD_OUT_SPECULAR, "specular"}}) {
                double mean_in = 0.0, noise_in = 0.0, mean_out = 0.0, noise_out = 0.0;
                spread(named[in], mean_in, noise_in);
                spread(named[out], mean_out, noise_out);
                const bool right = std::abs(mean_out / mean_in - 1.0) < 0.05 && noise_out < noise_in / 20.0;
                std::printf("%s%s, %s: mean %.3f -> %.3f, spread %.2f -> %.3f\n", right ? "" : "WRONG: ", mode == 0u ? "quality" : "performance",
                            name, mean_in, mean_out, noise_in, noise_out);
                wrong += right ? 0 : 1;
            }
            find<NebulaNrdDestroyFn>(library, "nebula_nrd_destroy")(nrd);
        }
        return wrong == 0 ? 0 : 1;
    }
}
