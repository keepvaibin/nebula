// The corner displays' place on any picture (HudFrame.hpp), the layouts' fit rules (LayoutFitRules.hpp), the ring wipe's
// rectangles (WipeHole.hpp) and the player's choices as the host packs them (PlayOptions.hpp).
#include "Game/Screen/HudFrame.hpp"
#include "Game/Screen/LayoutFitRules.hpp"
#include "Game/Screen/NebulaPadBattery.hpp"
#include "Game/Screen/WipeHole.hpp"
#include "Game/System/PlayOptions.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>

namespace {
    int failures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            ++failures;
            std::fprintf(stderr, "FAIL: %s\n", pWhat);
        }
    }
    bool near(f32 a, f32 b, f32 within = 0.01f) {
        return std::fabs(a - b) <= within;
    }
    bool is(const HudFrame::Edges& e, f32 left, f32 right, f32 top, f32 bottom) {
        return near(e.mLeft, left) && near(e.mRight, right) && near(e.mTop, top) && near(e.mBottom, bottom);
    }

    const f32 cWide = 456.0f * 32.0f / 9.0f;  // a 32:9 canvas

    void edges() {
        HudFrame::Wish wish;
        expect(is(HudFrame::edges(wish, HudFrame::cAuthoredWidth, 456.0f), 0.0f, 0.0f, 0.0f, 0.0f), "at 16:9 nothing moves");
        const f32 out = (cWide - HudFrame::cAuthoredWidth) * 0.5f;
        expect(is(HudFrame::edges(wish, cWide, 456.0f), out, out, 0.0f, 0.0f), "MATCH follows the picture's edges");
        wish.mShape = NEBULA_HUD_16_9;
        expect(is(HudFrame::edges(wish, cWide, 456.0f), 0.0f, 0.0f, 0.0f, 0.0f), "16:9 keeps them where a 16:9 picture has them");
        wish.mShape = NEBULA_HUD_21_9;
        const f32 at_21 = (456.0f * 21.0f / 9.0f - HudFrame::cAuthoredWidth) * 0.5f;
        expect(is(HudFrame::edges(wish, cWide, 456.0f), at_21, at_21, 0.0f, 0.0f), "21:9");
        expect(is(HudFrame::edges(wish, HudFrame::cAuthoredWidth, 456.0f), 0.0f, 0.0f, 0.0f, 0.0f), "a shape wider than the picture is the picture");
        // Each side's inset is its own: a notch on the left, a home bar below, a camera in the right corner, a bar above.
        wish = {};
        wish.mSafeLeft = 0.05f;
        wish.mSafeRight = 0.01f;
        wish.mSafeTop = 0.03f;
        wish.mSafeBottom = 0.04f;
        expect(is(HudFrame::edges(wish, 1000.0f, 456.0f), 94.667f - 50.0f, 94.667f - 10.0f, -13.68f, -18.24f), "all four safe insets");
        wish.mMargin = 0.1f;
        expect(is(HudFrame::edges(wish, 1000.0f, 456.0f), 94.667f - 95.6f, 94.667f - 55.6f, -59.28f, -63.84f), "the margin is added to each");
        // The wider of the safe area and the player's bars, not both.
        wish = {};
        wish.mShape = NEBULA_HUD_16_9;
        wish.mSafeLeft = 0.05f;
        expect(is(HudFrame::edges(wish, 1000.0f, 456.0f), 0.0f, 0.0f, 0.0f, 0.0f), "a notch outside the 16:9 part moves nothing");
        // Nothing leaves the picture's middle fifth however much is asked.
        wish.mSafeLeft = 0.45f;
        wish.mMargin = 5.0f;
        expect(near(HudFrame::edges(wish, 1000.0f, 456.0f).mLeft, 94.667f - 400.0f) && near(HudFrame::edges(wish, 1000.0f, 456.0f).mTop, -182.4f),
               "an inset has an end");
        // Taller pictures: the canvas gains height.
        expect(is(HudFrame::edges({}, HudFrame::cAuthoredWidth, 608.0f), 0.0f, 0.0f, 76.0f, 76.0f), "4:3 moves up and down");
    }

    void shifts() {
        expect(HudFrame::shiftInside(10.0f, 50.0f, 0.0f, 100.0f) == 0.0f, "inside: no shift");
        expect(near(HudFrame::shiftInside(80.0f, 120.0f, 0.0f, 100.0f), -20.0f) && near(HudFrame::shiftInside(-30.0f, 5.0f, 0.0f, 100.0f), 30.0f),
               "past an end: back to it");
        expect(near(HudFrame::shiftInside(0.0f, 300.0f, 0.0f, 100.0f), -100.0f), "longer than the room: its middle");
    }

    void rules() {
        using namespace LayoutFit;
        bool koopa = false;
        u32 hud = 0;
        const u32 count = sizeof(cFitRules) / sizeof(cFitRules[0]);
        for (u32 i = 0; i < count; i++) {
            const FitRule& rule = cFitRules[i];
            if (std::strcmp(rule.mLayout, "WipeKoopa") == 0 && std::strcmp(rule.mPane, "WinKoopa") == 0) {
                koopa = rule.mFit == FitCover;
            }
            if (rule.mFit & FitHud) {
                hud++;
                expect((rule.mFit & (FitLeft | FitRight | FitTop | FitBottom)) != 0, "a corner display has an edge");
            }
            for (u32 j = 0; j < i; j++) {
                expect(std::strcmp(rule.mLayout, cFitRules[j].mLayout) != 0 || std::strcmp(rule.mPane, cFitRules[j].mPane) != 0, "one rule a pane");
            }
            // CoinCounter and StarPieceCounter follow these panes, so a rule there moves the counter twice: at a 10% margin
            // the Star Bits stood on the coins.
            expect(std::strncmp(rule.mPane, "Position", 8) != 0 && std::strncmp(rule.mPane, "TPosition", 9) != 0, "the pane a counter follows has no rule");
            expect(!((rule.mFit & FitLeft) && (rule.mFit & FitRight)) && !((rule.mFit & FitTop) && (rule.mFit & FitBottom)), "one side each way");
        }
        expect(koopa, "Bowser's wipe covers the canvas at every picture shape");
        expect(hud >= 17, "the corner displays take the player's size");
        // LumaKit's corners stand beside the game's own displays: one with other edges leaves them on a wide picture or a
        // safe area (a mod's counter stood on the star count).
        const char* const kitPanes[] = {"CTL", "CTR", "CBL", "CBR"};
        const char* const ownLayouts[] = {"StarCounter", "HitPointMeter", "PlayerLeft", "CoinCounter"};
        const char* const ownPanes[] = {"StarCounter", "MoveMeter", "PlayerLeft", "CoinCounter"};
        for (u32 c = 0; c < 4; c++) {
            u32 kit = 0;
            u32 own = 1;
            for (const FitRule& rule : cFitRules) {
                if (std::strcmp(rule.mLayout, "LumaKitHud") == 0 && std::strcmp(rule.mPane, kitPanes[c]) == 0) {
                    kit = rule.mFit;
                }
                if (std::strcmp(rule.mLayout, ownLayouts[c]) == 0 && std::strcmp(rule.mPane, ownPanes[c]) == 0) {
                    own = rule.mFit;
                }
            }
            expect(kit == own, "LumaKit's corner goes where the game's display beside it goes");
        }
    }

    bool inside(const WipeHole::Rect& r, f32 x, f32 y) {
        return x >= r.mLeft && x <= r.mRight && y >= r.mBottom && y <= r.mTop;
    }

    void hole() {
        const f32 w = 540.0f, h = 228.0f;
        bool covered = true;
        bool clear = true;
        for (const f32 radius : {0.0f, 0.4f, 60.0f, 227.0f, 900.0f}) {
            for (const f32 cx : {0.0f, -500.0f, 700.0f}) {
                const f32 cy = cx * 0.3f;
                const WipeHole::Shape s = WipeHole::shape(cx, cy, radius, w, h);
                for (f32 y = -h + 0.5f; y < h; y += 3.0f) {
                    for (f32 x = -w + 0.5f; x < w; x += 3.0f) {
                        const f32 d = std::hypot(x - cx, y - cy);
                        bool black = false;
                        for (const WipeHole::Rect& rSide : s.mBlack) {
                            black |= inside(rSide, x, y);
                        }
                        // The square's own pixels say what lies outside the circle.
                        const bool ring = s.mHole && inside(s.mSquare, x, y) && d > radius;
                        covered &= !(d > radius) || black || ring;
                        clear &= !(d < radius) || !black;
                    }
                }
            }
        }
        expect(covered, "everything outside the circle is black");
        expect(clear, "nothing inside it is");
        expect(near(WipeHole::radius(30.625f, 128.0f), 14.625f * 0.5f * 127.0f) && WipeHole::radius(16.0f, 128.0f) == 0.0f && WipeHole::radius(10.0f, 1.0f) == 0.0f,
               "the hole's size as the layout's mask had it, closed at the border");
    }

    WipeHole::Rect halfWay(const WipeHole::Rect& a, const WipeHole::Rect& b) {
        return {(a.mLeft + b.mLeft) * 0.5f, (a.mBottom + b.mBottom) * 0.5f, (a.mRight + b.mRight) * 0.5f, (a.mTop + b.mTop) * 0.5f};
    }

    // The picture between two steps of the wipe, each piece half way from its place in the one to its place in the other:
    // the circle of the radius between them, black all about it, at every size and off the canvas's middle too.
    void between() {
        const f32 w = 405.0f, h = 228.0f;
        bool covered = true;
        bool clear = true;
        bool drawn = true;
        for (const f32 cx : {0.0f, -150.0f, 380.0f, 700.0f}) {
            const f32 cy = cx * 0.4f;
            for (f32 radius = 900.0f; radius > 0.0f; radius -= 12.0f) {
                const WipeHole::Shape a = WipeHole::shape(cx, cy, radius, w, h);
                const WipeHole::Shape b = WipeHole::shape(cx, cy, radius - 12.0f, w, h);
                // The last step closes: the square is drawn in only one of the two, so nothing of the picture shows between
                // them but what the sides leave: no more than the last circle's own square.
                const f32 middle = b.mHole ? radius - 6.0f : 0.0f;
                const WipeHole::Rect square = b.mHole ? halfWay(a.mSquare, b.mSquare) : a.mSquare;
                for (u32 i = 0; i < 4; i++) {
                    drawn &= a.mBlack[i].mRight > a.mBlack[i].mLeft && a.mBlack[i].mTop > a.mBlack[i].mBottom;
                }
                for (f32 y = -h + 0.5f; y < h; y += 9.0f) {
                    for (f32 x = -w + 0.5f; x < w; x += 9.0f) {
                        const f32 d = std::hypot(x - cx, y - cy);
                        bool black = false;
                        for (u32 i = 0; i < 4; i++) {
                            black |= inside(halfWay(a.mBlack[i], b.mBlack[i]), x, y);
                        }
                        covered &= !(d > middle) || black || inside(square, x, y);
                        clear &= !(d < middle) || !black;
                    }
                }
            }
        }
        expect(drawn, "each side is a piece of every step, with a size");
        expect(covered, "between two steps everything outside the circle is black");
        expect(clear, "between two steps nothing inside it is");
    }

    void options() {
        PlayOptions o;
        PlayOptionsOf::hud(&o, NEBULA_HUD_21_9 | 7u << 8 | 130u << 16);
        expect(o.mHudShape == NEBULA_HUD_21_9 && near(o.mHudMargin, 0.07f, 1e-5f) && near(o.mHudScale, 1.3f, 1e-5f), "the HUD's word");
        PlayOptionsOf::hud(&o, 0u);
        expect(o.mHudShape == NEBULA_HUD_MATCH && o.mHudMargin == 0.0f && o.mHudScale == 1.0f, "a host without it");
        PlayOptionsOf::hud(&o, 9u | 99u << 8 | 900u << 16);
        expect(o.mHudShape == NEBULA_HUD_MATCH && near(o.mHudMargin, 0.15f, 1e-5f) && near(o.mHudScale, 1.6f, 1e-5f), "past its ends");
        PlayOptionsOf::safe(&o, 30u | 50u << 16, 40u | 10u << 16);
        expect(near(o.mSafeTop, 0.03f, 1e-5f) && near(o.mSafeLeft, 0.05f, 1e-5f) && near(o.mSafeBottom, 0.04f, 1e-5f) && near(o.mSafeRight, 0.01f, 1e-5f),
               "the four insets");
        PlayOptionsOf::battery(&o, 0u);
        expect(o.mBattery == -1, "no battery sign");
        PlayOptionsOf::battery(&o, 21u | 0x100u);
        expect(o.mBattery == 20 && o.mCharging, "20 percent, charging");
        PlayOptionsOf::dialogue(&o, 150u | 60u << 16);
        expect(near(o.mDialogueScale, 1.5f, 1e-5f) && near(o.mDialogueBacking, 0.6f, 1e-5f), "the dialogue's word");
        PlayOptionsOf::shake(&o, 0u);
        expect(o.mScreenShake == 0.0f, "no shake");
        PlayOptionsOf::aids(&o, NEBULA_AID_GIVEN | NEBULA_AID_HOLD_TO_SPIN | NEBULA_AID_CLEAR_POINTER);
        expect(o.mHoldToSpin && o.mClearPointer && !o.mEarlySpin && !o.mToggleCrouch && !o.mSpeakerNames && !o.mCometBadges &&
                   !o.mReduceMotion && !o.mHighContrast,
               "the aids by their bits");
        PlayOptionsOf::aids(&o, NEBULA_AID_GIVEN | NEBULA_AID_REDUCE_MOTION);
        expect(o.mReduceMotion && !o.mClearPointer && !o.mHoldToSpin && !o.mHighContrast, "reduced motion by its own bit");
        PlayOptionsOf::aids(&o, NEBULA_AID_GIVEN | NEBULA_AID_HIGH_CONTRAST);
        expect(o.mHighContrast && !o.mReduceMotion && !o.mClearPointer && !o.mNoCutsceneLetterbox, "high contrast by its own bit");
        PlayOptionsOf::aids(&o, NEBULA_AID_GIVEN | NEBULA_AID_NO_CUTSCENE_LETTERBOX);
        expect(o.mNoCutsceneLetterbox && !o.mHighContrast && !o.mReduceMotion && !o.mAssistMode, "cutscene letterbox off by its own bit");
        PlayOptionsOf::aids(&o, NEBULA_AID_GIVEN | NEBULA_AID_ASSIST_MODE);
        expect(o.mAssistMode && !o.mNoCutsceneLetterbox && !o.mHighContrast, "assist mode by its own bit");
    }

    // The controller battery's sign: nothing without a battery, its middle and size where they are asked for, the charge
    // as long as it says and never too short to see, and a low one in another colour.
    void battery() {
        using namespace NebulaPadBattery;
        Piece out[cMostPieces];
        expect(pieces(out, -1, false, 100.0f, 10.0f, 1.0f) == 0, "no battery, no sign");
        const auto fill = [&out](s32 percent, f32 scale) {
            const u32 n = pieces(out, percent, false, 100.0f, 10.0f, scale);
            return n != 0 ? out[n - 1] : Piece{};
        };
        const Piece whole = fill(100, 1.0f), half = fill(50, 1.0f), none = fill(0, 1.0f), past = fill(140, 1.0f), large = fill(50, 2.0f);
        expect(near((half.mRight - half.mLeft) * 2.0f, whole.mRight - whole.mLeft, 1e-4f), "half a charge is half as long");
        expect(none.mRight - none.mLeft >= 1.5f, "an empty battery still shows");
        expect(near(past.mRight, whole.mRight, 1e-4f), "a charge past 100 stays in the case");
        expect(near(large.mRight - large.mLeft, (half.mRight - half.mLeft) * 2.0f, 1e-4f), "the sign grows with the HUD");
        expect(whole.mColor == cFull && fill(20, 1.0f).mColor == cLow && fill(21, 1.0f).mColor == cFull && fill(10, 1.0f).mColor == cEmpty,
               "20 percent and 10 have their colours");
        const u32 charging = pieces(out, 60, true, 100.0f, 10.0f, 1.0f);
        expect(charging <= cMostPieces && out[charging - 4].mColor == cCharging, "charging is said in colour and by the bolt");
        for (u32 i = 0; i < charging; i++) {
            expect(out[i].mRight > out[i].mLeft && out[i].mBottom > out[i].mTop && out[i].mTop >= 9.0f && out[i].mLeft >= 84.0f, "each piece is in the sign");
        }
    }
}  // namespace

int main() {
    edges();
    shifts();
    rules();
    hole();
    between();
    options();
    battery();
    if (failures == 0) {
        std::puts("hud frame: all passed");
    }
    return failures == 0 ? 0 : 1;
}
