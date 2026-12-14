#pragma once

// LumaCore's `draw.native` service (docs/modding/reference/services/draw.md; native/include/luma_draw_native.h): the mods'
// own GPU commands at the draw points, as NEBULA_PASS_NATIVE passes whose functions the host calls on its render thread.
// The shapes they give the tracer are NEBULA_ITEM_TRACED items. The harness facts draw.native.<point> and
// draw.native.traced.<shape>.

#include <luma_service_provider.h>

namespace luma {
    namespace draw {
        namespace native {
            // luma::draw::point, first: each function set at `point` becomes a pass, and at WORLD_BEFORE the shapes for the
            // tracer are added. One load while none is set (two at WORLD_BEFORE).
            void point(u32 point);
            // The service's provider, registered by luma::services::provideOwn.
            const LumaServiceProvider* provider();
        }  // namespace native
    }  // namespace draw
}  // namespace luma
