#pragma once

#include <math.h>
#include <nebula_game_api.h>
#include <nebula_types.h>
#include <nebula_view_policy.h>

// The picture's shape as the game draws it, from the output's client size (NebulaFrameClock latches it each frame): one
// rule for the 3D view, the game's screen units and the layouts' canvas (nebula_view_policy.h). On a picture wider than
// 16:9 the view and the canvas widen; on a narrower one both keep 16:9's width and grow taller by the vertical fit, so a
// 2D display over a 3D place (a file's card over its file, a balloon over its speaker) stays where it is at 16:9, and the
// canvas covers the picture exactly on every shape: no strip, nothing cut. Pure arithmetic, so the game and
// native/tests/display_shape_tests.cpp hold the same numbers.
namespace DisplayShape {
    // The layouts' authored canvas: 608 x 456 authored units; an authored unit across is 4/3 of a square one
    // (Ui::cAuthoredToSquare), so 16:9's canvas is 810.67 x 456 square units.
    const f32 cAuthoredWidth = 608.0f;
    const f32 cAuthoredHeight = 456.0f;
    const f32 cAuthoredToSquare = 4.0f / 3.0f;
    // The game's screen: 832 units across at 16:9, 456 lines down on every shape.
    const s32 cDesignScreenWidth = 832;
    const f32 cScreenLines = 456.0f;

    // 16:9, nothing widened: before the host reports a shape, and for a client of one pixel or none.
    inline NebulaDisplay design() {
        NebulaDisplay display = {0, 16.0f / 9.0f, cDesignScreenWidth, cAuthoredWidth, 1.0f};
        return display;
    }

    // The shape for a client of `width` x `height` pixels, held to NEBULA_DISPLAY_NARROWEST_ASPECT ..
    // NEBULA_DISPLAY_WIDEST_ASPECT (the presentation fits the rest).
    inline NebulaDisplay forClient(u32 width, u32 height) {
        NebulaDisplay display = design();
        if (width <= 1 || height <= 1) {
            return display;
        }
        const f64 aspect = fmin(fmax(static_cast< f64 >(width) / height, NEBULA_DISPLAY_NARROWEST_ASPECT), NEBULA_DISPLAY_WIDEST_ASPECT);
        display.wide = 1;
        display.content_aspect = static_cast< f32 >(aspect);
        display.screen_width = static_cast< s32 >(nebula_view::screenWidthUnits(aspect));
        display.layout_width = static_cast< f32 >(cAuthoredWidth * fmax(1.0, aspect / nebula_view::cDesignAspect));
        display.vertical_fit = static_cast< f32 >(nebula_view::verticalFit(aspect));
        return display;
    }

    // The canvas setupDrawForLayout projects, in square units: across the picture's width and down its height.
    inline f32 canvasWidth(const NebulaDisplay& rDisplay) {
        return rDisplay.layout_width * cAuthoredToSquare;
    }

    inline f32 canvasHeight(const NebulaDisplay& rDisplay) {
        return cAuthoredHeight * rDisplay.vertical_fit;
    }

    // A screen position (the game's units from the top left, y down) on the canvas (square units about its centre, y up).
    inline void screenToCanvas(const NebulaDisplay& rDisplay, f32 screenX, f32 screenY, f32* pX, f32* pY) {
        const f32 width = canvasWidth(rDisplay);
        *pX = screenX * width / static_cast< f32 >(rDisplay.screen_width) - width * 0.5f;
        *pY = -(screenY - cScreenLines * 0.5f) * rDisplay.vertical_fit;
    }

    inline void canvasToScreen(const NebulaDisplay& rDisplay, f32 canvasX, f32 canvasY, f32* pX, f32* pY) {
        const f32 screen = static_cast< f32 >(rDisplay.screen_width);
        *pX = canvasX * screen / canvasWidth(rDisplay) + screen * 0.5f;
        *pY = cScreenLines * 0.5f - canvasY / rDisplay.vertical_fit;
    }

    // The vertical field of view the picture is drawn with (nebula_view::viewFit): the camera's own; widened on a picture
    // narrower than 16:9 so the view keeps 16:9's width and grows taller as the canvas does; narrowed past about 25.9:9 so
    // the view keeps that shape's width.
    inline f32 drawnFovy(f32 fovyDegrees, const NebulaDisplay& rDisplay) {
        const f64 fit = nebula_view::viewFit(rDisplay.content_aspect);
        if (fit == 1.0) {
            return fovyDegrees;
        }
        const f64 halfTan = tan(fovyDegrees * (3.14159265358979 / 360.0)) * fit;
        return static_cast< f32 >(atan(halfTan) * (360.0 / 3.14159265358979));
    }

    // The pane effects' space (ParticleDrawExecutor::draw2D): the screen's units grown by the vertical fit, its half
    // extents; and how many of its units across one square unit of the canvas is (LayoutManager::copyPaneMtxRef), so an
    // effect keeps its pane's place and size on every shape.
    inline f32 effectHalfWidth(const NebulaDisplay& rDisplay) {
        return static_cast< f32 >(rDisplay.screen_width) * rDisplay.vertical_fit * 0.5f;
    }

    inline f32 effectHalfHeight(const NebulaDisplay& rDisplay) {
        return cScreenLines * rDisplay.vertical_fit * 0.5f;
    }

    inline f32 effectUnitsAcross(const NebulaDisplay& rDisplay) {
        return effectHalfWidth(rDisplay) / (canvasWidth(rDisplay) * 0.5f);
    }
}  // namespace DisplayShape
