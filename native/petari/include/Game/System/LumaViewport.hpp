#pragma once

// LumaCore's `viewport` service (docs/modding/reference/services/viewport.md; native/include/luma_viewport.h): split-screen.
// The views' cameras and rects, the drawing of the scene once for each, and what the rest of the game asks about them.
// The harness fact viewport.

#include <luma_service_provider.h>
#include <nebula_geometry.hpp>

namespace luma {
    namespace viewport {
        // Views open (0: the game draws as it always does). One load.
        bool on();
        // A view with a lens shift is being drawn (never a headset's eye): what reads the projection's shape alone adds
        // CameraContext::sViewShiftX and Y.
        bool lensShifted();
        // The view being drawn, by its place among them (0 to 3); -1 outside a view's drawing.
        s32 currentSlot();
        // svc.xr's two eyes, drawn as two views side by side (LumaXr). False: views are open.
        bool openStereo(const LumaMod* pMod);
        void closeStereo();
        bool stereo();
        // With eyes, around the frame's drawing (GameSystem::draw). frameBegin takes the runtime's newest frame and marks
        // where the 2D starts; the scene's eyes mark it again (render). Everything drawn after that, the HUD, menus, maps,
        // loading screens and movies, is the panel: frameEnd draws it over white and over black, so that what it lets
        // through is known at every pixel, puts it before each eye's picture and sends the two to the headset; then both
        // side by side on the screen.
        void frameBegin();
        void frameEnd();
        // GameScene::draw3D with views open: the scene drawn by pDraw (mirror, sceneBegin to the world's post programs) once
        // for each view under its camera, then the views placed into their rects. Everything of the camera put back after.
        void render(void (*pDraw)(const void* pScene), const void* pScene);
        // A view as the clipping and the view groups count it: its eye's view matrix, its field of view in degrees, its
        // shape and the place its player stands (the rig's actor; else the eye).
        struct ClipView {
            Pos3f view;
            f32 fovY;
            f32 aspect;
            Vec3f place;
        };
        // The views' cameras as they stand this step (at most LUMA_VIEWPORTS_MOST of pOut's); their count.
        u32 clipViews(ClipView* pOut, u32 room);
        // The window the game's HUD draws in, in parts of the screen (set_hud); false: the whole screen.
        bool hudWindow(f32* pX, f32* pY, f32* pW, f32* pH);
        // NebulaArena::destroy: views on an actor in [pStart, pEnd) keep their last camera; the views' own pictures made
        // there are made again.
        void released(const void* pStart, const void* pEnd);
        const LumaServiceProvider* provider();
    }  // namespace viewport
}  // namespace luma
