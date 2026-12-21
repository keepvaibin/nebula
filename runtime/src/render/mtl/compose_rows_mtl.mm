// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// The compose pass on Metal (mtl/compose_rows_mtl.h), as vk/compose_rows_vk.cpp's.
#import <Metal/Metal.h>

#include "galaxy/render/mtl/compose_rows_mtl.h"

#include "galaxy/render/mtl/utility_msl.h"

#include <iostream>

namespace galaxy::render::mtl {

// compose_rows.hlsl's registers (vk/utility_spirv_sources.h kComposeBindings): u0, the ring, at buffer 0; the constants
// pushed, at kUtilityPushBuffer.
bool ComposeRows::initialize() {
    shutdown();
    @autoreleasepool {
        const Object compiled = renderer_function(utility_msl(UtilityShader::ComposeRowsCs));
        NSError* error = nil;
        id<MTLDevice> const device = (__bridge id<MTLDevice>)Context::get().device();
        id<MTLComputePipelineState> const pipeline =
            compiled != nullptr ? [device newComputePipelineStateWithFunction:(__bridge id<MTLFunction>)compiled error:&error]
                                : nil;
        release(compiled);
        if (pipeline == nil) {
            std::cerr << "[compose] Metal pipeline failed\n";
            return false;
        }
        pipeline_ = (__bridge_retained void*)pipeline;
    }
    return true;
}

void ComposeRows::shutdown() noexcept {
    release(pipeline_);
    pipeline_ = nullptr;
}

void ComposeRows::record(Object commands, Object ring, const compose::Constants& constants) {
    if (!ready() || commands == nullptr || ring == nullptr || constants.job_count == 0u) {
        return;
    }
    @autoreleasepool {
        id<MTLComputeCommandEncoder> const compute = [(__bridge id<MTLCommandBuffer>)commands computeCommandEncoder];
        compute.label = @"compose rows";
        [compute setComputePipelineState:(__bridge id<MTLComputePipelineState>)pipeline_];
        [compute setBuffer:(__bridge id<MTLBuffer>)ring offset:0 atIndex:0];
        [compute setBytes:&constants length:sizeof(constants) atIndex:kUtilityPushBuffer];
        const NSUInteger groups = (constants.job_count + compose::kGroupThreads - 1u) / compose::kGroupThreads;
        [compute dispatchThreadgroups:MTLSizeMake(groups, 1, 1) threadsPerThreadgroup:MTLSizeMake(compose::kGroupThreads, 1, 1)];
        [compute endEncoding];
    }
}

}  // namespace galaxy::render::mtl
