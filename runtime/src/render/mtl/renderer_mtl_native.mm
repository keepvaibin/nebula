// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// RendererMtl's draw.native (luma_draw_native.h): a mod's own Metal commands at a draw point, as
// RendererVk::record_native_call does it on Vulkan.
#include "renderer_mtl_internal.h"

#import <objc/message.h>
#import <objc/runtime.h>

#include <algorithm>
#include <utility>

namespace galaxy::render {

using namespace mtl_detail;

// `call` with the device, the host's queue, the frame's command buffer (no encoder open on it) and the scene target
// (with its depth at the scene's points). The function makes encoders of its own on the command buffer, loading what
// is there and storing what it draws, and commits nothing.
void RendererMtl::record_native_call(const NebulaCall& call, LumaDrawNativeFrame& frame, bool scene_point) {
    if (call.fn == nullptr || !live_->color) {
        return;
    }
    const GpuPassScope pass_scope{*this, GpuPass::FramePass};
    // The scene pass's encoder ends here: Metal allows one encoder on a command buffer at a time, and the pass stores
    // what it drew (the colour of a multisampled scene resolving into the single-sample target as it ends).
    end_scene_pass("native_call");
    const bool msaa = live_->samples > 1u && live_->ms_color;
    if (msaa && std::exchange(live_->samples_dead, false)) {
        note_samples_loaded("native_call");  // the call may read them
    }
    const gpu::TextureRef& target = msaa ? live_->ms_color : live_->color;
    const gpu::TextureRef& depth = msaa ? live_->ms_depth : live_->depth;
    const bool with_depth = scene_point && depth;
    frame.backend = LUMA_DRAW_NATIVE_METAL;
    frame.width = live_map_->width;
    frame.height = live_map_->height;
    frame.samples = std::max(live_->samples, 1u);
    frame.metal.device = (__bridge void*)metal_device();
    frame.metal.queue = (__bridge void*)queue();
    frame.metal.command_buffer = (__bridge void*)commands_of(commands_);
    frame.metal.target = (__bridge void*)texture_of(target);
    // The mod has no Objective-C runtime of its own (a mod's library may need nothing from the system).
    frame.metal.objc_msg_send = reinterpret_cast<void*>(&objc_msgSend);
    frame.metal.sel_register_name = reinterpret_cast<void*>(&sel_registerName);
    frame.metal.objc_get_class = reinterpret_cast<void*>(&objc_getClass);
    frame.metal.target_format = static_cast<std::uint32_t>(texture_of(target).pixelFormat);
    if (with_depth) {
        frame.metal.depth = (__bridge void*)texture_of(depth);
        frame.metal.depth_format = static_cast<std::uint32_t>(texture_of(depth).pixelFormat);
    }
    // The host's projection is Direct3D's clip space, which is Metal's: nothing is turned over (RenderCore::walk_native).
    @autoreleasepool {
        call.fn(call.user, &frame);
    }
    reset_draw_bindings();
    if (msaa) {
        // What the function drew into the samples reaches the single-sample colour when a scene pass ends (its
        // resolve): the pass opens now, so whatever takes the picture next ends it.
        live_->depth_dirty = live_->depth_dirty || with_depth;
        begin_scene_pass(nullptr, "native_call");
    }
    bind_scene();
}

}  // namespace galaxy::render
