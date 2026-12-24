// SPDX-License-Identifier: GPL-3.0-only
// The picture's shape on every display (DisplayShape.hpp, LayoutAspect::canvasFor, Ui::edgeOffset, Ui::cinemaBar), at
// 4:3, 3:2, 16:10, 16:9, 21:9 and 32:9, and at 5:4, an iPad's 4:3 and a phone held upright: the layouts' canvas covers the
// picture exactly and holds the whole 16:9 composition; a pane that follows an edge is flush with it; the cinema bars
// stay on the picture's edges and still meet at its centre; a 3D place is under the same canvas point on every shape
// (the 3D view and the 2D grow the same way); a pointer's pixel comes back to the pixel through the game's units and
// lands where the layouts' projection draws; a pane's effect keeps its place and size; and the file select's bars and
// buttons follow the edges the owner's 16:10 laptop showed them leaving.
#include "Game/Screen/LayoutAspect.hpp"
#include "Game/Screen/LayoutFitRules.hpp"
#include "Game/System/DisplayShape.hpp"
#include "Game/Ui/Anchor.hpp"

#include <fstream>
#include <iterator>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pShape, const char* pWhat) {
        if (!ok) {
            printf("FAILED at %s: %s\n", pShape, pWhat);
            sFailures++;
        }
    }

    bool near(double a, double b, double within) {
        return fabs(a - b) <= within;
    }

    struct Shape {
        const char* mName;
        u32 mWidth;
        u32 mHeight;
        s32 mScreenUnits;  // the game's screen width: 832 at 16:9, in proportion to the shape, even
    };

    const Shape cShapes[] = {
        {"4:3 (2048x1536)", 2048, 1536, 624},  {"3:2 (2160x1440)", 2160, 1440, 702},   {"16:10 (2560x1600)", 2560, 1600, 748},
        {"16:9 (3840x2160)", 3840, 2160, 832}, {"21:9 (3440x1440)", 3440, 1440, 1118}, {"32:9 (3840x1080)", 3840, 1080, 1664},
        {"5:4 (1280x1024)", 1280, 1024, 586},  {"iPad (2732x2048)", 2732, 2048, 624},  {"9:21 (1080x2520)", 1080, 2520, 200},
        {"1:1 (1080x1080)", 1080, 1080, 468},  {"48:9 (5760x1080)", 5760, 1080, 2496}, {"21:9 phone (2520x1080)", 2520, 1080, 1092},
    };

    const double cDesignWidth = 608.0 * 4.0 / 3.0;  // 16:9's canvas in square units
    const double cDesignHeight = 456.0;
    const double cPi = 3.14159265358979;

    // The shape's own numbers: the screen units, and a canvas that is the picture's shape and holds 16:9's.
    void testCanvas(const Shape& rShape) {
        const NebulaDisplay display = DisplayShape::forClient(rShape.mWidth, rShape.mHeight);
        const double aspect = static_cast< double >(rShape.mWidth) / rShape.mHeight;
        expect(display.wide == 1, rShape.mName, "a client's shape is taken");
        expect(display.screen_width == rShape.mScreenUnits, rShape.mName, "the screen is 832 units at 16:9 and in proportion to the shape");
        // A screen unit as wide on every picture: the units across over the lines down are the shape's, to the rounding
        // of an even number of units (at most one unit; 5:4's 585 is a tie).
        expect(near(display.screen_width / 456.0, aspect * 832.0 / (456.0 * 16.0 / 9.0), 1.001 / 456.0), rShape.mName,
               "a screen unit is as wide on every shape");
        const double width = DisplayShape::canvasWidth(display);
        const double height = DisplayShape::canvasHeight(display);
        expect(near(width / height, aspect, 1e-5 * aspect), rShape.mName, "the layouts' canvas is the picture's shape: no strip, nothing cut");
        expect(width >= cDesignWidth - 1e-3 && height >= cDesignHeight - 1e-3, rShape.mName, "the canvas holds the whole 16:9 composition");
        expect(near(fmin(width / cDesignWidth, height / cDesignHeight), 1.0, 1e-5), rShape.mName,
               "the composition fills the picture's width or its height, never smaller");
    }

    // A pane that follows an edge is flush with it, with the player's HUD at the picture's edges, no margin, no safe area.
    void testEdges(const Shape& rShape) {
        const NebulaDisplay display = DisplayShape::forClient(rShape.mWidth, rShape.mHeight);
        const HudFrame::Wish wish;
        const Ui::Canvas canvas = LayoutAspect::canvasFor(display, wish);
        const double halfWidth = DisplayShape::canvasWidth(display) * 0.5;
        const double halfHeight = DisplayShape::canvasHeight(display) * 0.5;
        expect(near(canvas.mWidth * 4.0 / 3.0, halfWidth * 2.0, 1e-3) && near(canvas.mHeight, halfHeight * 2.0, 1e-3), rShape.mName,
               "the layouts are placed on the projected canvas");
        f32 x = 0.0f;
        f32 y = 0.0f;
        // A bar authored against the 16:9 canvas's top (y 228, square units, up) and its bottom, left and right sides.
        Ui::edgeOffset(Ui::AnchorTop, canvas, &x, &y);
        expect(near(228.0 + y, halfHeight, 1e-3) && x == 0.0f, rShape.mName, "a top bar is flush with the picture's top: no gap above it");
        Ui::edgeOffset(Ui::AnchorBottom, canvas, &x, &y);
        expect(near(-228.0 + y, -halfHeight, 1e-3) && x == 0.0f, rShape.mName, "a bottom button is flush with the picture's bottom");
        Ui::edgeOffset(Ui::AnchorLeft | Ui::AnchorTop, canvas, &x, &y);
        expect(near(-cDesignWidth * 0.5 + x, -halfWidth, 1e-3) && near(228.0 + y, halfHeight, 1e-3), rShape.mName,
               "a top-left display sits in the picture's corner");
        Ui::edgeOffset(Ui::AnchorRight | Ui::AnchorBottom, canvas, &x, &y);
        expect(near(cDesignWidth * 0.5 + x, halfWidth, 1e-3) && near(-228.0 + y, -halfHeight, 1e-3), rShape.mName,
               "a bottom-right display sits in the picture's corner");
        // With a margin and a cutout: the corner's button moves in, the bar along the top stays on the edge.
        HudFrame::Wish moved;
        moved.mMargin = 0.05f;
        moved.mSafeLeft = 0.04f;
        moved.mSafeTop = 0.03f;
        const Ui::Canvas inner = LayoutAspect::canvasFor(display, moved);
        Ui::edgeOffset(Ui::AnchorTop, inner, &x, &y);
        expect(near(228.0 + y, halfHeight, 1e-3) && x == 0.0f, rShape.mName, "a bar along the top stays on the edge whatever the corners keep clear of");
        Ui::edgeOffset(Ui::AnchorBottom, inner, &x, &y);
        expect(near(-228.0 + y, -halfHeight, 1e-3) && x == 0.0f, rShape.mName, "and one along the bottom");
        Ui::edgeOffset(Ui::AnchorLeft | Ui::AnchorTop, inner, &x, &y);
        expect(-cDesignWidth * 0.5 + x > -halfWidth + 1.0 && 228.0 + y < halfHeight - 1.0, rShape.mName, "a corner's button moves in for them");
        Ui::edgeOffset(Ui::AnchorTop | Ui::AnchorHud, inner, &x, &y);
        expect(228.0 + y < halfHeight - 1.0, rShape.mName, "and so does a display of the HUD at the middle of the top");
        Ui::edgeOffset(0u, canvas, &x, &y);
        expect(x == 0.0f && y == 0.0f, rShape.mName, "a centred menu stays at the centre");
        // A full-screen backing's draw size is the canvas (AnchorFill on a wide canvas).
        expect(canvas.mWide && near(canvas.mWidth, display.layout_width, 1e-4) && near(canvas.mHeight, halfHeight * 2.0, 1e-3), rShape.mName,
               "a backing covers the canvas");

        // The cinema bars: at rest 60 units against the picture's edge; closed, they meet at its centre as at 16:9.
        const Ui::CinemaBar upper = Ui::cinemaBar(canvas, 60.0f, true);
        const Ui::CinemaBar lower = Ui::cinemaBar(canvas, 60.0f, false);
        expect(near(228.0 + upper.mShift, halfHeight, 1e-3) && near(-228.0 + lower.mShift, -halfHeight, 1e-3), rShape.mName,
               "the cinema bars are on the picture's top and bottom edges: no strip outside them");
        expect(near(upper.mDrawHeight, 60.0, 1e-4) && near(lower.mDrawHeight, 60.0, 1e-4), rShape.mName, "a resting cinema bar keeps its height");
        const Ui::CinemaBar upperShut = Ui::cinemaBar(canvas, 250.0f, true);
        const Ui::CinemaBar lowerShut = Ui::cinemaBar(canvas, 250.0f, false);
        const double upperFoot = 228.0 + upperShut.mShift - upperShut.mDrawHeight;
        const double lowerHead = -228.0 + lowerShut.mShift + lowerShut.mDrawHeight;
        expect(near(upperFoot, -22.0, 1e-3) && near(lowerHead, 22.0, 1e-3), rShape.mName, "closed cinema bars meet at the picture's centre");
    }

    // Where a 3D place is drawn, on the canvas: the camera's field of view, the drawn one for the shape, and the aspect.
    void canvasOfView(const NebulaDisplay& rDisplay, double tanAcross, double tanUp, f32 fovy, double* pX, double* pY) {
        const double drawnHalf = tan(DisplayShape::drawnFovy(fovy, rDisplay) * (cPi / 360.0));
        const double ndcX = tanAcross / (drawnHalf * rDisplay.content_aspect);
        const double ndcY = tanUp / drawnHalf;
        *pX = ndcX * DisplayShape::canvasWidth(rDisplay) * 0.5;
        *pY = ndcY * DisplayShape::canvasHeight(rDisplay) * 0.5;
    }

    // A 3D place inside the 16:9 picture is under the same canvas point on every shape: a file's card over its file, a
    // balloon over its speaker, the star over a scenario. Through the projection, and through the game's screen units
    // (MR::calcScreenPosition, then MR::convertScreenPosToLayoutPos), as the game places them.
    void testView(const Shape& rShape) {
        const NebulaDisplay display = DisplayShape::forClient(rShape.mWidth, rShape.mHeight);
        const NebulaDisplay design = DisplayShape::design();
        const double aspect = display.content_aspect;
        // Past about 25.9:9 the view keeps its width (100 degrees at the camera's 45): the 3D is larger than at 16:9 about the
        // picture's centre, by this much and no more, and the screen's units follow it.
        const double widestKept = tan(50.0 * cPi / 180.0) / tan(22.5 * cPi / 180.0);
        const double larger = aspect > widestKept ? aspect / widestKept : 1.0;
        u32 off = 0;
        u32 offScreen = 0;
        for (f32 fovy = 20.0f; fovy <= 80.0f; fovy += 15.0f) {
            const double half = tan(fovy * (cPi / 360.0));
            for (int i = -4; i <= 4; i++) {
                for (int j = -4; j <= 4; j++) {
                    const double tanAcross = (i / 4.5) * half * 16.0 / 9.0;
                    const double tanUp = (j / 4.5) * half;
                    double x16 = 0.0;
                    double y16 = 0.0;
                    double x = 0.0;
                    double y = 0.0;
                    canvasOfView(design, tanAcross, tanUp, fovy, &x16, &y16);
                    canvasOfView(display, tanAcross, tanUp, fovy, &x, &y);
                    off += !(near(x, x16 * larger, 2e-2) && near(y, y16 * larger, 2e-2));
                    // The same place by the screen's units, as calcScreenPosition gives it: the projection's NDC over the
                    // screen_width x 456 screen, then onto the canvas.
                    const double drawnHalf = tan(DisplayShape::drawnFovy(fovy, display) * (cPi / 360.0));
                    const f32 screenX = static_cast< f32 >((tanAcross / (drawnHalf * aspect) + 1.0) * 0.5 * display.screen_width);
                    const f32 screenY = static_cast< f32 >((1.0 - tanUp / drawnHalf) * 0.5 * 456.0);
                    f32 cx = 0.0f;
                    f32 cy = 0.0f;
                    DisplayShape::screenToCanvas(display, screenX, screenY, &cx, &cy);
                    offScreen += !(near(cx, x16 * larger, 4e-2) && near(cy, y16 * larger, 4e-2));
                }
            }
        }
        expect(off == 0, rShape.mName, "a 3D place is under the same canvas point as at 16:9 (the view and the canvas grow alike)");
        expect(offScreen == 0, rShape.mName, "through the game's screen units too");
        // The drawn view: 16:9's width kept on a narrower shape, its height kept on a wider one.
        const f32 fovy = 45.0f;
        const double cameraHalf = tan(fovy * (cPi / 360.0));
        const double drawnHalf = tan(DisplayShape::drawnFovy(fovy, display) * (cPi / 360.0));
        if (aspect < 16.0 / 9.0) {
            expect(near(drawnHalf * aspect, cameraHalf * 16.0 / 9.0, 1e-5), rShape.mName, "narrower than 16:9 the view keeps 16:9's width");
        } else if (aspect <= widestKept) {
            expect(near(drawnHalf, cameraHalf, 1e-6), rShape.mName, "from 16:9 to about 25.9:9 the view keeps its height");
        } else {
            expect(near(drawnHalf * aspect, cameraHalf * widestKept, 1e-5), rShape.mName, "wider still the view keeps that shape's width");
        }
    }

    // A pointer at a client pixel: the host gives it as a share of the picture, the game takes it in screen units and
    // onto the canvas; it comes back to the same pixel, and it is where the layouts' projection (setupDrawForLayout, the
    // canvas about the picture's centre) draws that canvas point, so a pane's hit box is its drawn box to the pixel.
    void testPointer(const Shape& rShape) {
        const NebulaDisplay display = DisplayShape::forClient(rShape.mWidth, rShape.mHeight);
        const double width = DisplayShape::canvasWidth(display);
        const double height = DisplayShape::canvasHeight(display);
        u32 notBack = 0;
        u32 notDrawn = 0;
        for (u32 py = 0; py <= rShape.mHeight; py += rShape.mHeight / 16) {
            for (u32 px = 0; px <= rShape.mWidth; px += rShape.mWidth / 16) {
                const f32 screenX = static_cast< f32 >(px) / rShape.mWidth * display.screen_width;
                const f32 screenY = static_cast< f32 >(py) / rShape.mHeight * 456.0f;
                f32 cx = 0.0f;
                f32 cy = 0.0f;
                DisplayShape::screenToCanvas(display, screenX, screenY, &cx, &cy);
                f32 sx = 0.0f;
                f32 sy = 0.0f;
                DisplayShape::canvasToScreen(display, cx, cy, &sx, &sy);
                const double backX = sx / display.screen_width * rShape.mWidth;
                const double backY = sy / 456.0 * rShape.mHeight;
                notBack += !(near(backX, px, 1e-2) && near(backY, py, 1e-2));
                // Where the layouts' projection draws the canvas point, in pixels.
                const double drawnX = (cx / width + 0.5) * rShape.mWidth;
                const double drawnY = (0.5 - cy / height) * rShape.mHeight;
                notDrawn += !(near(drawnX, px, 1e-2) && near(drawnY, py, 1e-2));
            }
        }
        expect(notBack == 0, rShape.mName, "a pointer's pixel comes back to the pixel");
        expect(notDrawn == 0, rShape.mName, "a pointer is on the canvas point drawn under it: hit boxes match to the pixel");
    }

    // A pane's effect (LayoutManager::copyPaneMtxRef into ParticleDrawExecutor::draw2D's space) is drawn on its pane, and
    // as large against it as at 16:9.
    void testEffects(const Shape& rShape) {
        const NebulaDisplay display = DisplayShape::forClient(rShape.mWidth, rShape.mHeight);
        const NebulaDisplay design = DisplayShape::design();
        const double width = DisplayShape::canvasWidth(display);
        const double height = DisplayShape::canvasHeight(display);
        u32 off = 0;
        for (int i = -5; i <= 5; i++) {
            for (int j = -5; j <= 5; j++) {
                const double cx = i / 5.0 * width * 0.5;
                const double cy = j / 5.0 * height * 0.5;
                const double ex = cx * DisplayShape::effectUnitsAcross(display);
                const double ey = cy;
                off += !(near(ex / DisplayShape::effectHalfWidth(display), cx / (width * 0.5), 1e-5) &&
                         near(ey / DisplayShape::effectHalfHeight(display), cy / (height * 0.5), 1e-5));
            }
        }
        expect(off == 0, rShape.mName, "a pane's effect is drawn on its pane");
        // An effect unit's share of a canvas unit, across and down: 16:9's on every shape (across, to the rounding of the
        // screen's even number of units).
        const double acrossHere = DisplayShape::effectHalfWidth(display) / (width * 0.5);
        const double acrossDesign = DisplayShape::effectHalfWidth(design) / (DisplayShape::canvasWidth(design) * 0.5);
        const double downHere = DisplayShape::effectHalfHeight(display) / (height * 0.5);
        const double downDesign = DisplayShape::effectHalfHeight(design) / (DisplayShape::canvasHeight(design) * 0.5);
        expect(near(acrossHere, acrossDesign, 1.1 / display.screen_width) && near(downHere, downDesign, 1e-6), rShape.mName,
               "a pane's effect is as large against its pane as at 16:9");
    }

    u32 fitOf(const char* pLayout, const char* pPane) {
        for (const LayoutFit::FitRule& rRule : LayoutFit::cFitRules) {
            if (strcmp(rRule.mLayout, pLayout) == 0 && strcmp(rRule.mPane, pPane) == 0) {
                return rRule.mFit;
            }
        }
        return 0u;
    }

    // The file select's top bar (Copy, Icon, Erase) and its file's card follow the top edge, Back and Play This File the
    // bottom corners, the second player's button the right side; the Quit and Settings buttons the top corners.
    void testFileSelect() {
        const char* const pAt = "the file select";
        expect(fitOf("FileSelect", "CopyButton") == Ui::AnchorTop, pAt, "Copy follows the top edge");
        expect(fitOf("FileSelect", "MiiButton") == Ui::AnchorTop, pAt, "Icon follows the top edge");
        expect(fitOf("FileSelect", "DeleteButton") == Ui::AnchorTop, pAt, "Erase follows the top edge");
        expect(fitOf("FileInfo", "FileInfo") == Ui::AnchorTop, pAt, "the file's card follows the top edge");
        expect(fitOf("FileSelect", "StartButton") == (Ui::AnchorRight | Ui::AnchorBottom), pAt, "Play This File is in the bottom-right corner");
        expect(fitOf("BackButton", "Back") == (Ui::AnchorLeft | Ui::AnchorBottom), pAt, "Back is in the bottom-left corner");
        expect(fitOf("FileSelect", "P2ManualButton") == Ui::AnchorRight, pAt, "the second player's button follows the right side");
        expect(fitOf("NebulaQuitButton", "StartButton") == (Ui::AnchorLeft | Ui::AnchorTop), pAt, "Quit is in the top-left corner");
        expect(fitOf("NebulaSettingsButton", "StartButton") == (Ui::AnchorRight | Ui::AnchorTop), pAt, "Settings is in the top-right corner");
        // The guide line under the files is authored low: on a canvas taller than 16:9 a top anchor would lift it onto them.
        expect(fitOf("PointerGuidance", "NPointerGuide") == Ui::AnchorBottom, pAt, "the guide line under the files follows the bottom edge");
        expect(fitOf("PointerGuidance", "Guide1") == Ui::AnchorTop, pAt, "the pointer frame's line follows the top edge");
    }

    // A system message's backing covers the canvas at every shape (no 16:9 band with the picture's edges beside it).
    void testSystemBackings() {
        const char* const pAt = "the system messages";
        const u32 fill = Ui::AnchorWidth | Ui::AnchorHeight;
        expect(fitOf("ErrorMessageWindow", "BG") == fill, pAt, "the controller-lost message's backing fills the picture");
        expect(fitOf("SysInfoWindow", "BG") == fill, pAt, "the system window's backing fills the picture");
        expect(fitOf("SysInfoWindowMini", "BG") == fill, pAt, "the small system window's backing fills the picture");
        expect(fitOf("PauseMenu", "BG") == fill, pAt, "the pause menu's backing fills the picture");
        expect(fitOf("RetryButton", "BG") == fill, pAt, "the retry question's backing fills the picture");
    }

    std::string source(const char* pPath) {
        std::ifstream in(std::string(NATIVE_GAME_SRC) + "/" + pPath, std::ios::binary);
        return std::string(std::istreambuf_iterator< char >(in), std::istreambuf_iterator< char >());
    }

    bool holds(const char* pPath, const char* pLine) {
        return source(pPath).find(pLine) != std::string::npos;
    }

    // The game draws with these numbers: each place that projects, places or reads the picture's shape calls them.
    void testGameUsesThem() {
        const char* const pAt = "the game's code";
        expect(holds("System/NebulaFrameClock.cpp", "sDisplay = DisplayShape::forClient(extent >> 16, extent & 0xFFFF);"), pAt,
               "the frame clock takes the client's shape from DisplayShape::forClient");
        expect(holds("Camera/CameraContext.cpp", "return DisplayShape::drawnFovy(mFovy, MR::getDisplay());"), pAt,
               "the 3D view is drawn with DisplayShape::drawnFovy");
        expect(holds("Util/ScreenUtil.cpp", "return DisplayShape::canvasWidth(getDisplay());") &&
                   holds("Util/ScreenUtil.cpp", "return DisplayShape::canvasHeight(getDisplay());"),
               pAt, "the canvas's size is DisplayShape's");
        expect(holds("Screen/LayoutCoreUtil.cpp", "DisplayShape::screenToCanvas(MR::getDisplay(), rScreenPos.x, rScreenPos.y, &pLayoutPos->x, &pLayoutPos->y);") &&
                   holds("Screen/LayoutCoreUtil.cpp",
                         "DisplayShape::canvasToScreen(MR::getDisplay(), rLayoutPos.x, rLayoutPos.y, &pScreenPos->x, &pScreenPos->y);"),
               pAt, "screen and canvas positions convert by DisplayShape");
        expect(holds("Screen/LayoutAspect.cpp", "return LayoutAspect::canvasFor(MR::getDisplay(), getWish());"), pAt,
               "the layouts are placed on LayoutAspect::canvasFor's canvas");
        expect(holds("Ui/Layout.cpp", "edgeOffset(rAnchor.mFit, rCanvas, &x, &y);") &&
                   holds("Ui/Layout.cpp", "const CinemaBar bar = cinemaBar(rCanvas, pPane->mSize.height, (rAnchor.mFit & AnchorCinemaUpper) != 0);"),
               pAt, "anchored panes and cinema bars move by Ui::edgeOffset and Ui::cinemaBar");
        expect(holds("Effect/ParticleDrawExecutor.cpp", "const f32 width = DisplayShape::effectHalfWidth(MR::getDisplay());") &&
                   holds("Effect/ParticleDrawExecutor.cpp", "const f32 height = DisplayShape::effectHalfHeight(MR::getDisplay());") &&
                   holds("Screen/LayoutManager.cpp", "pMtxRef[0][3] *= DisplayShape::effectUnitsAcross(MR::getDisplay());"),
               pAt, "pane effects are placed and drawn in DisplayShape's effect space");
        expect(holds("Screen/ScenarioSelectLayout.cpp", "mCameraContext->getRenderFovy()"), pAt,
               "the scenario select places its stars with the drawn view");
    }

    // Before the host reports a shape, and for no client: 16:9, nothing moved.
    void testDesign() {
        const char* const pAt = "16:9 before a shape";
        const NebulaDisplay displays[] = {DisplayShape::design(), DisplayShape::forClient(0, 0), DisplayShape::forClient(1920, 1)};
        for (const NebulaDisplay& rDisplay : displays) {
            expect(rDisplay.wide == 0 && rDisplay.screen_width == 832 && rDisplay.layout_width == 608.0f && rDisplay.vertical_fit == 1.0f, pAt,
                   "the design's 16:9 numbers");
            const Ui::Canvas canvas = LayoutAspect::canvasFor(rDisplay, HudFrame::Wish());
            expect(!canvas.mWide && canvas.mVerticalDelta == 0.0f && canvas.mHorizontalDelta == 0.0f && canvas.mEdges.mTop == 0.0f &&
                       canvas.mEdges.mLeft == 0.0f,
                   pAt, "the authored canvas, nothing moved");
            expect(DisplayShape::drawnFovy(45.0f, rDisplay) == 45.0f, pAt, "the camera's own field of view");
        }
    }
}  // namespace

int main() {
    for (const Shape& rShape : cShapes) {
        testCanvas(rShape);
        testEdges(rShape);
        testView(rShape);
        testPointer(rShape);
        testEffects(rShape);
    }
    testFileSelect();
    testSystemBackings();
    testDesign();
    testGameUsesThem();
    if (sFailures != 0) {
        printf("display shape: %d failed\n", sFailures);
        return 1;
    }
    printf("display shape: %u shapes; the canvas covers each, edges flush, the 3D and the 2D agree, pointers to the pixel, "
           "effects on their panes\n",
           static_cast< u32 >(sizeof(cShapes) / sizeof(cShapes[0])));
    return 0;
}
