#pragma once

// LumaCore's `display` service (docs/modding/reference/services/display.md; native/include/luma_display.h): a mod's windows
// and second screens. Each display's picture is a frame list of its own, written after the step's own (GameSystem::drawFrame).
// The host's side is galaxy/render/display_outputs.h. Before a mod's first call nothing here runs beyond the test of a flag.
// The harness fact display.

#include "Game/System/LumaViewport.hpp"

#include <luma_display.h>
#include <luma_service_provider.h>

class LayoutActor;

namespace luma {
    namespace display {
        // GameSystem::update, after the services' frame start and before ui::frame: the host's events since the last step
        // (screens, the displays' own, their pointers), each given to the mod that asked for it.
        void frame();
        // GameSystem::drawFrame, after the step's list went to the renderer: each display that is due draws its picture.
        void draw();
        // The output whose picture is being drawn (0 to LUMA_DISPLAYS_MOST - 1); -1 in the main screen's drawing.
        s32 current();
        // The main screen leaves the game's HUD out: a display that shows has it alone (set_game_hud HERE).
        bool hudElsewhere();
        // A display with a 3-D camera is open.
        bool cameras();
        // The displays' cameras as they stand this step, for the clipping and the view groups (viewport::clipViews' rules),
        // at most `room`; their count.
        u32 clipViews(viewport::ClipView* pOut, u32 room);
        // The pointer of display `output` for the mod screens it was given (svc.ui): the mouse when it is over the
        // display, else the first finger, in the display's 2-D units; *pPressed: its primary button or a finger went
        // down this step. False: neither is over it.
        bool uiPointer(u32 output, f32* pX, f32* pY, bool* pPressed);
        // While a layout is worked out or pointed at for display `output`: MR::getDisplay() and current() are that
        // display's from shapeBegin to shapeEnd.
        void shapeBegin(u32 output);
        void shapeEnd();
        // Drawing a display: the shares of its canvas a cutout takes at each side, into the four; else nothing written.
        void safeShares(f32* pLeft, f32* pTop, f32* pRight, f32* pBottom);
        // NebulaArena::destroy: rigs on an actor in [pStart, pEnd) keep their last camera.
        void released(const void* pStart, const void* pEnd);
        // The service's provider, registered by luma::services::provideOwn.
        const LumaServiceProvider* provider();
    }  // namespace display
}  // namespace luma
