#pragma once

// LumaCore's `xr` service (docs/modding/reference/services/xr.md; native/include/luma_xr.h): the session, and what the
// split screen asks of it for its two eyes. The harness fact xr.haptic.
//
// The runtime itself is the host's (galaxy/render/xr_bridge.h): the game asks it for the newest located head, eyes and
// hands, and its frames carry each eye's picture to the renderer.

#include <luma_service_provider.h>
#include <nebula_geometry.hpp>

class GameTexture;

namespace luma {
    namespace xr {
        // An eye as the split screen draws it: its view (world to eye), the symmetric field of view and shape that span
        // its own, and the off-centre shift in clip space.
        struct Lens {
            Pos3f view;
            f32 fovY;
            f32 aspect;
            f32 shiftX;
            f32 shiftY;
        };
        bool running();
        // Once a frame, before anything is drawn: the runtime's newest frame, and the panel moved with the head; false: the
        // session is gone (its views closed).
        bool step();
        // The located frame the eyes are drawn from now (0: none): the renderer submits each picture with that frame's
        // poses.
        u32 serial();
        // The eye's lens over the game camera's view matrix.
        void lens(u32 eye, const Pos3f& rGameView, Lens* pOut);
        // What the eye's clipping counts: a symmetric field of view and shape that hold its whole picture.
        void clipLens(u32 eye, const Pos3f& rGameView, Lens* pOut);
        // The 2D's panel as the eye sees it, over the frame: the frame times `pThrough`, plus `pAdd` (the 2D over black).
        void panel(u32 eye, const GameTexture* pAdd, const GameTexture* pThrough);
        // The comfort vignette over the eye just drawn (nothing at strength 0).
        void vignette();
        // NebulaArena::destroy, as the views'.
        void released(const void* pStart, const void* pEnd);
        const LumaServiceProvider* provider();
    }  // namespace xr
}  // namespace luma
