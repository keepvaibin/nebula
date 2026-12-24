#pragma once

#include "Game/Screen/HudFrame.hpp"
#include "Game/Ui/UiTypes.hpp"

namespace Ui {
    class Pane;

    // How an anchored pane follows a canvas other than the authored 608x456 (Layout::SetAnchors). Offsets move the
    // pane's branch on screen; scales and extends change the pane's own screen matrix (its children keep the
    // unscaled one); sizes give the pane a draw size (its authored or animated size stays as it is).
    enum AnchorFit {
        AnchorLeft = 1 << 0,  // the branch moves with the left edge
        AnchorRight = 1 << 1,
        AnchorTop = 1 << 2,
        AnchorBottom = 1 << 3,
        AnchorWidth = 1 << 4,         // the picture scales to the canvas width
        AnchorHeight = 1 << 5,        // the picture scales to the canvas height
        AnchorCover = 1 << 6,         // artwork scales uniformly until it covers the canvas
        AnchorFrame = 1 << 7,         // a window's draw size grows so its border keeps its distance from the edge
        AnchorExtendUp = 1 << 8,      // a bar grows upward to the canvas top
        AnchorExtendDown = 1 << 9,    // a bar grows downward to the canvas bottom
        AnchorSlide = 1 << 10,        // slides further in proportion; mWidth = its 16:9 off-screen x
        AnchorFlipSlide = 1 << 11,    // the pane's animated vertical slide runs the other way, at every canvas
        AnchorFill = 1 << 12,         // a full-screen backing: its draw size is the canvas (wide canvas only)
        AnchorCinemaUpper = 1 << 13,  // a cinema bar at the canvas top (wide canvas only)
        AnchorCinemaLower = 1 << 14,  // a cinema bar at the canvas bottom (wide canvas only)
        AnchorHud = 1 << 15,          // a corner display: the player's size, about the edges it follows
    };

    struct Anchor {
        Pane* mpPane;
        u32 mFit;
        f32 mWidth;   // AnchorSlide: the off-screen x; AnchorFrame: the authored window width
        f32 mHeight;  // AnchorFrame: the authored window height
    };

    // The canvas a layout is placed on this pass.
    struct Canvas {
        f32 mWidth;
        f32 mHeight;
        f32 mHorizontalDelta;  // how much further each side edge lies than at the authored width
        f32 mVerticalDelta;
        f32 mScaleX;  // mWidth over the authored width
        f32 mScaleY;
        bool mWide;  // a 16:9 picture on a wide display: the backings and cinema bars follow it
        HudFrame::Edges mEdges;  // where AnchorLeft, Right, Top and Bottom go
    };

    // How far an anchored pane's branch moves for the edges it follows (square units, y up): a corner's button or display
    // (AnchorLeft, AnchorRight, AnchorHud) out to the edges HudFrame::edges gives. A menu's bar along the top or the bottom
    // (the file select's Copy, Icon and Erase) is drawn against the picture's own edge and stays on it, whatever a corner
    // keeps clear of and whatever margin the player gives the HUD: moved in with those, a strip of sky showed above it.
    inline void edgeOffset(u32 fit, const Canvas& rCanvas, f32* pX, f32* pY) {
        const HudFrame::Edges& rEdges = rCanvas.mEdges;
        const bool corner = (fit & (AnchorLeft | AnchorRight | AnchorHud)) != 0;
        *pX = (fit & AnchorLeft) ? -rEdges.mLeft : (fit & AnchorRight) ? rEdges.mRight : 0.0f;
        *pY = (fit & AnchorTop)      ? (corner ? rEdges.mTop : rCanvas.mVerticalDelta)
              : (fit & AnchorBottom) ? -(corner ? rEdges.mBottom : rCanvas.mVerticalDelta)
                                     : 0.0f;
    }

    // A cinema bar (AnchorCinemaUpper, AnchorCinemaLower) of authored or animated height `height` on a canvas taller than
    // 456: its draw height and how far its branch moves, so its outer edge stays on the canvas's. Wait, Appear and End
    // author a 60-unit bar; Close and Open animate it to 250 to meet at the centre, so a closing bar also gains its share
    // of the extra half height.
    struct CinemaBar {
        f32 mDrawHeight;
        f32 mShift;
    };

    inline CinemaBar cinemaBar(const Canvas& rCanvas, f32 height, bool upper) {
        CinemaBar bar = {height, 0.0f};
        if (rCanvas.mVerticalDelta == 0.0f || !(height > 0.0f)) {
            return bar;
        }
        f32 closing = (height - 60.0f) / 190.0f;
        closing = closing < 0.0f ? 0.0f : closing > 1.0f ? 1.0f : closing;
        bar.mDrawHeight = height + closing * rCanvas.mVerticalDelta;
        bar.mShift = upper ? rCanvas.mVerticalDelta : -rCanvas.mVerticalDelta;
        return bar;
    }
}  // namespace Ui
