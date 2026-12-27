#pragma once

// LumaCore's `draw.post` service (docs/modding/reference/services/draw.md; native/include/luma_draw_post.h): the mods'
// full-screen pixel programs over the frame, as NEBULA_PASS_POST passes the host draws. The harness fact
// draw.post.<stage>.

#include <luma_service_provider.h>
#include <nebula_types.h>

namespace luma {
    namespace draw {
        namespace post {
            // A stage's passes (LumaDrawPostStage): WORLD from GameScene::draw3D after Frame::sceneEnd, FRAME from
            // GameScene::draw2D after the hud.after point. One load while no slot is set there.
            void stage(u32 stage);
            // The built-in fog pass's host program (draw.light set_fog), built at the first ask; 0: none can be built.
            u32 fogProgram();
            // The service's provider, registered by luma::services::provideOwn.
            const LumaServiceProvider* provider();
        }  // namespace post
    }  // namespace draw
}  // namespace luma
