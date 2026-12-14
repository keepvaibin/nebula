#include "Game/Screen/WipeRing.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Render/Clip.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/WipeHole.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const s32 sAnimFrame = 60;
    static const char* sOutAnimName = "Out";
    static const char* sInAnimName = "In";

    f32 ringCanvasScale() {
        const auto& display = MR::getDisplay();
        return __builtin_fmaxf(1.0f, __builtin_fmaxf(display.layout_width / NebulaFrameClock::cLayoutWidth,
                                                   display.vertical_fit));
    }
};  // namespace

namespace {
    NEW_NERVE(WipeRingNrvClose, WipeRing, Close);
    NEW_NERVE(WipeRingNrvWipeIn, WipeRing, WipeIn);
    NEW_NERVE(WipeRingNrvOpen, WipeRing, Open);
    NEW_NERVE(WipeRingNrvWipeOut, WipeRing, WipeOut);
};  // namespace

WipeRing::WipeRing(bool isCenterOnPlayer, const char* pName)
    : WipeLayoutBase(pName), mCenterPos(0.0f, 0.0f), mAnimFrame(::sAnimFrame), mWipeOutFrame(), mWipeInFrame(), mIsCenterOnPlayer(isCenterOnPlayer) {
    lumacore::setClass(this, lumacore::kClassId< WipeRing >);
}

void WipeRing::init(const TableIter& /*rIter*/) {
    initLayoutManager("WipeRing", 1);
    MR::createAndAddPaneCtrl(this, "Ring", 1);
    MR::setFollowPos(&mCenterPos, this, "Ring");
    initNerve(GET_NERVE_ANON(WipeRingNrvOpen));
    kill();
}

void WipeRing::exeClose() {
    updatePlayerPos();
}

void WipeRing::calcAnim() {
    // The mask scales about its followed centre (moving that centre would detach it from Mario): its own screen scale,
    // which its children do not inherit.
    if (Ui::Pane* pRing = mLayoutManager->findPaneByName("Ring")) {
        pRing->mScreenScale = ringCanvasScale();
    }
    LayoutActor::calcAnim();
}

namespace {
    void drawRect(const SiteMaterial& rMaterial, const WipeHole::Rect& rRect) {
        TypedDraw site = TypedDraw::eyeSpace(rMaterial, ::cIdentityMtx);
        Mtx place;
        ScreenQuads::place(place, nullptr, rRect.mLeft, rRect.mBottom, rRect.mRight, rRect.mTop);
        ScreenQuads::drawPCT(site, 0x000000FFu, false, place);
    }
}  // namespace

// The hole is a circle the pixels work out (j2d_picture.hlsl), as round and as sharp at any picture size and shape; the
// layout's mask has 128 texels to a quarter. The layout still says where it is and how large.
void WipeRing::draw() const {
    if (!MR::isExecuteDrawLayout(this) || mLayoutManager->mIsScreenHidden) {
        return;
    }
    const Ui::Pane* const pRing = mLayoutManager->findPaneByName("Ring");
    if (pRing == nullptr) {
        LayoutActor::draw();
        return;
    }
    MotionSignal::drawObject(mDrawSlot, mMotionEpoch);
    MR::setupDrawForLayout();

    const Mtx34f& rPlace = pRing->mGlbMtx;
    const f32 radius = WipeHole::radius(pRing->GetDrawSize().width, rPlace.mMtx[0][0]);
    const WipeHole::Shape shape = WipeHole::shape(rPlace.mMtx[0][3], rPlace.mMtx[1][3], radius, MR::getLayoutCanvasWidth() * 0.5f,
                                                  MR::getLayoutCanvasHeight() * 0.5f);

    SiteMaterial material;
    material.init(NEBULA_SHADER_J2D_PICTURE, SiteMaterial::BLEND_ALPHA, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
    material.setColor(12, 255, 255, 255, 255);
    // Positive: the circle of radius 1 is clear in a square this many radii each way. Negative: the colour alone.
    material.constants[18] = -1.0f;
    for (u32 i = 0; i < shape.mBlackCount; i++) {
        drawRect(material, shape.mBlack[i]);
    }
    if (shape.mHole) {
        material.constants[18] = WipeHole::cReach;
        drawRect(material, shape.mSquare);
    }
}

void WipeRing::exeWipeIn() {
    updatePlayerPos();

    if (MR::isFirstStep(this)) {
        MR::getAnimCtrl(this, 0)->setRate(0.0f);
    }
    const f32 radiusRate = __builtin_fminf(calcRadius() / calcMaxRadius(), 1.0f);
    mWipeInFrame = radiusRate * MR::getAnimCtrl(this, 0)->getEnd();

    const f32 angle = (1.0f + static_cast< f32 >(getNerveStep()) / mAnimFrame) * FloatUtil::PI();
    f32 f = MR::sin(0.5f * angle);

    MR::getAnimCtrl(this, 0)->setFrame(mWipeInFrame * (1.0f - f));

    if (MR::isStep(this, mAnimFrame)) {
        setNerve(GET_NERVE_ANON(WipeRingNrvOpen));
    }
}

void WipeRing::exeOpen() {
    updatePlayerPos();

    if (MR::isFirstStep(this)) {
        kill();
    }
}

void WipeRing::exeWipeOut() {
    updatePlayerPos();

    if (MR::isFirstStep(this)) {
        MR::getAnimCtrl(this, 0)->setRate(0.0f);
    }
    const f32 invRadiusRate = 1.0f - __builtin_fminf(calcRadius() / calcMaxRadius(), 1.0f);
    mWipeOutFrame = invRadiusRate * MR::getAnimCtrl(this, 0)->getEnd();

    const f32 angle = (static_cast< f32 >(getNerveStep()) / mAnimFrame) * FloatUtil::PI();
    f32 f = MR::sin(0.5f * angle);

    MR::getAnimCtrl(this, 0)->setFrame(mWipeOutFrame * (1.0f - f) + f * MR::getAnimCtrl(this, 0)->getEnd());

    if (MR::isStep(this, mAnimFrame)) {
        setNerve(GET_NERVE_ANON(WipeRingNrvClose));
    }
}

void WipeRing::wipe(s32 frame) {
    if (frame < 1) {
        mAnimFrame = 90;
    } else {
        mAnimFrame = frame;
    }

    if (isNerve(GET_NERVE_ANON(WipeRingNrvClose))) {
        setNerve(GET_NERVE_ANON(WipeRingNrvWipeIn));
        startAnim(::sInAnimName);
    } else if (isNerve(GET_NERVE_ANON(WipeRingNrvWipeIn))) {
        setNerve(GET_NERVE_ANON(WipeRingNrvWipeOut));
        startAnim(::sOutAnimName);
    } else if (isNerve(GET_NERVE_ANON(WipeRingNrvOpen))) {
        if (MR::isDead(this)) {
            appear();
        }

        setNerve(GET_NERVE_ANON(WipeRingNrvWipeOut));
        startAnim(::sOutAnimName);
    } else if (isNerve(GET_NERVE_ANON(WipeRingNrvWipeOut))) {
        setNerve(GET_NERVE_ANON(WipeRingNrvWipeIn));
        startAnim(::sInAnimName);
    }
}

void WipeRing::forceClose() {
    if (MR::isDead(this)) {
        appear();
    }

    MR::startAnim(this, ::sInAnimName, 0);
    MR::setAnimFrameAndStop(this, 0.0f, 0);
    setNerve(GET_NERVE_ANON(WipeRingNrvClose));
}

void WipeRing::forceOpen() {
    kill();
    setNerve(GET_NERVE_ANON(WipeRingNrvOpen));
}

bool WipeRing::isOpen() const {
    return isNerve(GET_NERVE_ANON(WipeRingNrvOpen));
}

bool WipeRing::isClose() const {
    return isNerve(GET_NERVE_ANON(WipeRingNrvClose));
}

bool WipeRing::isWipeIn() const {
    return isNerve(GET_NERVE_ANON(WipeRingNrvWipeIn));
}

bool WipeRing::isWipeOut() const {
    return isNerve(GET_NERVE_ANON(WipeRingNrvWipeOut));
}

void WipeRing::setCenterPos(const Vec3f& rPos) {
    if (MR::calcScreenPosition(&mCenterPos, rPos)) {
        return;
    }

    mCenterPos.set(MR::getScreenWidth() * 0.5f, MR::getScreenHeight() * 0.5f);
}

void WipeRing::startAnim(const char* pAnimName) {
    MR::startAnim(this, pAnimName, 0);
    MR::getAnimCtrl(this, 0)->setRate(static_cast< f32 >(MR::getAnimCtrl(this, 0)->getEnd()) / mAnimFrame);
}

namespace {
    bool canCenterOnMario() {
        if (MR::isEqualStageName("IceVolcanoGalaxy") && MR::getCurrentScenarioNo() == 1) {
            Vec3f position(15060.0f, -11800.0f, 1260.0f);
            if (MR::getPlayerPos()->distance(position) < 600.0f) {
                return false;
            }
        }

        return !MR::isStageSuddenDeathDodoryu();
    }
};  // namespace

bool WipeRing::getMarioCenterPos(Vec3f* pCenterPos) {
    if (MR::isExistMario() && ::canCenterOnMario()) {
        pCenterPos->set(static_cast< const Vec& >(*MR::getPlayerCenterPos()));

        return true;
    }

    pCenterPos->zero();
    return false;
}

f32 WipeRing::calcRadius() const {
    // Measure in the ring's circular coordinate system, including the taller layout canvas.
    // Screen positions themselves always use the game's logical 456-line height.
    const f32 width = MR::getScreenWidth(), height = MR::getScreenHeight();
    // In the square layout canvas's units.
    const f32 x = __builtin_fmaxf(__builtin_fabsf(mCenterPos.x), __builtin_fabsf(width - mCenterPos.x)) *
                  MR::getLayoutCanvasWidth() / width;
    const f32 y = __builtin_fmaxf(__builtin_fabsf(mCenterPos.y), __builtin_fabsf(height - mCenterPos.y)) *
                  MR::getDisplay().vertical_fit;
    return NebulaSqrt(x * x + y * y) / ringCanvasScale();
}

f32 WipeRing::calcMaxRadius() const {
    return NebulaSqrt(900160.0f);
}

void WipeRing::updatePlayerPos() {
    if (!mIsCenterOnPlayer) {
        return;
    }

    Vec3f marioCenterPos;

    if (!getMarioCenterPos(&marioCenterPos) && !MR::isFirstStep(this)) {
        return;
    }

    if (MR::calcScreenPosition(&mCenterPos, marioCenterPos)) {
        return;
    }

    mCenterPos.set(MR::getScreenWidth() * 0.5f, MR::getScreenHeight() * 0.5f);
}
