#include "Game/Screen/LayoutAspect.hpp"
#include "Game/Screen/LayoutFitRules.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include <cstring>
#include <nebula_game_api.h>
#include <Game/Ui/Layout.hpp>
#include <Game/Ui/Pane.hpp>
#include <Game/Ui/PaneUnits.hpp>

namespace {
    using namespace Ui;

    using namespace LayoutFit;

    bool isNamed(const Pane* pPane, const char* pName) {
        return MR::isEqualString(pPane->mName, pName);
    }

    void add(LayoutManager* pManager, Pane* pPane, u32 fit, f32 width, f32 height) {
        if (pPane == nullptr) {
            return;
        }
        Anchor anchor;
        anchor.mpPane = pPane;
        anchor.mFit = fit;
        anchor.mWidth = width;
        anchor.mHeight = height;
        pManager->mAnchors.push_back(anchor);
    }

    // In the order they apply: the cinema bars, the backings, then the layout's rules in table order (an offset
    // moves the screen matrices the later ones read).
    void resolve(LayoutManager* pManager) {
        pManager->mAnchors.clear();
        pManager->mAnchorsResolved = true;
        Pane* pRoot = pManager->mLayout->mpRootPane;
        if (pRoot == nullptr) {
            return;
        }
        // The owning layout and exact names identify each backing: generic Base and PicBG panes elsewhere stay.
        if (isNamed(pRoot, "RootPane")) {
            bool title = false;
            for (Pane* pChild : pRoot->GetChildList()) {
                title |= isNamed(pChild, "SMGTitleLogo");
            }
            for (Pane* pPane : pRoot->GetChildList()) {
                if (isNamed(pPane, "CinemaFrame")) {
                    for (Pane* pBar : pPane->GetChildList()) {
                        if (isNamed(pBar, "FrameU")) {
                            add(pManager, pBar, AnchorCinemaUpper, 0.0f, 0.0f);
                        } else if (isNamed(pBar, "FrameD")) {
                            add(pManager, pBar, AnchorCinemaLower, 0.0f, 0.0f);
                        }
                    }
                }
            }
            for (Pane* pPane : pRoot->GetChildList()) {
                if (title && isNamed(pPane, "PicFlash")) {
                    add(pManager, pPane, AnchorFill, 0.0f, 0.0f);
                } else if (isNamed(pPane, "PrologueDemo")) {
                    for (Pane* pBacking : pPane->GetChildList()) {
                        if (isNamed(pBacking, "Base") || isNamed(pBacking, "Fade")) {
                            add(pManager, pBacking, AnchorFill, 0.0f, 0.0f);
                        }
                    }
                }
            }
        }
        for (u32 i = 0; pManager->mLayoutName != nullptr && i < sizeof(cFitRules) / sizeof(cFitRules[0]); i++) {
            const FitRule& rRule = cFitRules[i];
            if (MR::isEqualString(rRule.mLayout, pManager->mLayoutName)) {
                add(pManager, pRoot->FindPaneByName(rRule.mPane, true), rRule.mFit, rRule.mWidth, rRule.mHeight);
            }
        }
        if (pManager->mAnchors.size() != 0) {
            pManager->mLayout->SetAnchors(pManager->mAnchors.begin(), static_cast< u32 >(pManager->mAnchors.size()));
        }
    }

    // The edges the player's choices and the display's safe area leave the corner displays.
    HudFrame::Edges getEdges(f32 width, f32 height) {
        const PlayOptions& rOptions = PlayOptionsOf::now();
        HudFrame::Wish wish;
        wish.mShape = rOptions.mHudShape;
        wish.mMargin = rOptions.mHudMargin;
        wish.mScale = rOptions.mHudScale;
        wish.mSafeLeft = rOptions.mSafeLeft;
        wish.mSafeTop = rOptions.mSafeTop;
        wish.mSafeRight = rOptions.mSafeRight;
        wish.mSafeBottom = rOptions.mSafeBottom;
        return HudFrame::edges(wish, width, height);
    }

    // The canvas setupDrawForLayout projects, in the layouts' authored units: 608x456 at 16:9.
    Canvas getCanvas() {
        Canvas canvas = {NebulaFrameClock::cLayoutWidth, NebulaFrameClock::cScreenHeight, 0.0f, 0.0f, 1.0f, 1.0f, false, {}};
        if (MR::getDisplay().wide) {
            canvas.mWide = true;
            canvas.mWidth = MR::getDisplay().layout_width;
            canvas.mHeight = NebulaFrameClock::cScreenHeight * MR::getDisplay().vertical_fit;
            canvas.mHorizontalDelta = (canvas.mWidth - NebulaFrameClock::cLayoutWidth) * 0.5f;
            canvas.mVerticalDelta = (canvas.mHeight - NebulaFrameClock::cScreenHeight) * 0.5f;
        }
        canvas.mScaleX = canvas.mWidth / NebulaFrameClock::cLayoutWidth;
        canvas.mScaleY = canvas.mHeight / NebulaFrameClock::cScreenHeight;
        canvas.mEdges = getEdges(canvas.mWidth * Ui::cAuthoredToSquare, canvas.mHeight);
        return canvas;
    }
};  // namespace

namespace LayoutAspect {
    void prepare(LayoutManager* pManager) {
        if (!pManager->mAnchorsResolved) {
            resolve(pManager);
        }
        if (pManager->mAnchors.size() != 0) {
            pManager->mLayout->SetCanvas(getCanvas());
        }
    }

    f32 getCanvasHeight() {
        return getCanvas().mHeight;
    }
};  // namespace LayoutAspect
