#pragma once

#include "Game/System/DisplayShape.hpp"
#include "Game/Ui/Anchor.hpp"

class LayoutManager;

// Layouts on a picture wider or narrower than 16:9 (MR::getDisplay): full-screen backings cover the wider canvas, HUD
// panes follow the canvas edges, and the cinema bars stay at the screen edges. The rules become the layout's anchors
// (Game/Ui/Anchor.hpp), which its matrix pass applies.
namespace LayoutAspect {
    // Before the layout's matrix pass: its anchors (resolved by name the first time) and this pass's canvas.
    void prepare(LayoutManager* pManager);
    // The height of the canvas the layouts are drawn on (456 at 16:9 and wider, taller on a narrower picture): the
    // screen's height in layout units.
    f32 getCanvasHeight();

    // The canvas setupDrawForLayout projects for `rDisplay`, in the layouts' authored units (608 x 456 at 16:9; across
    // the picture's width and down its height on every shape, DisplayShape), with the edges `rWish` leaves the corner
    // displays (HudFrame::edges).
    inline Ui::Canvas canvasFor(const NebulaDisplay& rDisplay, const HudFrame::Wish& rWish) {
        Ui::Canvas canvas = {DisplayShape::cAuthoredWidth, DisplayShape::cAuthoredHeight, 0.0f, 0.0f, 1.0f, 1.0f, false, {}};
        if (rDisplay.wide) {
            canvas.mWide = true;
            canvas.mWidth = rDisplay.layout_width;
            canvas.mHeight = DisplayShape::canvasHeight(rDisplay);
            canvas.mHorizontalDelta = (canvas.mWidth - DisplayShape::cAuthoredWidth) * 0.5f;
            canvas.mVerticalDelta = (canvas.mHeight - DisplayShape::cAuthoredHeight) * 0.5f;
        }
        canvas.mScaleX = canvas.mWidth / DisplayShape::cAuthoredWidth;
        canvas.mScaleY = canvas.mHeight / DisplayShape::cAuthoredHeight;
        canvas.mEdges = HudFrame::edges(rWish, canvas.mWidth * DisplayShape::cAuthoredToSquare, canvas.mHeight);
        return canvas;
    }
};  // namespace LayoutAspect
