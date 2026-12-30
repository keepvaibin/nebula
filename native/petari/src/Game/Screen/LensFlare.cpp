#include "Game/System/LumaDisplay.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include <nebula_module.h>
#include "Game/Util/MotionSignal.hpp"
#include "Game/Screen/LensFlare.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/MapObj/BrightObj.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/Util/AreaObjUtil.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/TriggerChecker.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"
#include "Game/System/LumaViewport.hpp"
#include <nebula_math.h>
#include "Game/System/LumaModLog.hpp"
#include <nebula_format.h>

namespace {
    NEW_NERVE(LensFlareModelNrvKill, LensFlareModel, Kill);
    NEW_NERVE(LensFlareModelNrvHide, LensFlareModel, Hide);
    NEW_NERVE(LensFlareModelNrvShow, LensFlareModel, Show);
    NEW_NERVE(LensFlareModelNrvFadeIn, LensFlareModel, FadeIn);
    NEW_NERVE(LensFlareModelNrvFadeOut, LensFlareModel, FadeOut);
};  // namespace

namespace {
    LensFlareDirector* getLensFlareDirector() {
        return MR::getSceneObj< LensFlareDirector >(SceneObj_LensFlareDirector);
    }

    // The most the sight's share moves in a frame: the models' own fade step (LensFlareModel::mFadeStep).
    const f32 cSightStep = 0.05f;

    // The frame the sight pass was last drawn in (Frame::number) and the target it wrote. Draw state alone: the step
    // reads none of it, and a frame that follows no sight pass starts its share from nothing.
    struct SightDrawn {
        u32 mFrame;
        u32 mTarget;
        bool mDrawn;
    };
    SightDrawn sSight = {0u, 0u, false};
    SightDrawn sViewSight[4] = {};  // each view's, beside the screen's own
    u32 sFlareSaid = 0u;  // views that have drawn a flare, a bit each

    // The place and strength of the flare for a bright object `center` from the middle of a picture whose corner is
    // `radius` screen lines from it.
    struct FlarePlace {
        Vec3f mPosition;
        Vec3f mRotation;
        f32 mStrength;
        f32 mRingFrame;
    };

    void placeFlare(FlarePlace* pOut, const Vec2f& rCenter, f32 radius) {
        const Vec2f position(rCenter);
        pOut->mPosition.set< f32 >(position.x, -position.y, 0.0f);
        // The place is from the centre already (getNowCenter); the picture's offset scales it by the two fields of view,
        // and the ring's turn is read from the place alone, the same on every screen. Its strength is the picture's.
        Vec2f direction(-position.x, -position.y);
        const f32 scale = MR::tanDegree(MR::getFovy() * 0.5f) / MR::tanDegree(MR::getRenderFovy() * 0.5f);
        const Vec2f offset(direction.x * scale, direction.y * scale);
        const f32 distanceRate = offset.length() / radius;

        pOut->mRotation.set< f32 >(0.0f, 0.0f, 0.0f);
        if (!MR::isNearZero(direction)) {
            MR::normalize(&direction);
            pOut->mRotation.z = MR::calcRotateY(direction.x, direction.y);
        }
        pOut->mRingFrame = distanceRate > 1.0f ? 1.0f : distanceRate;
        pOut->mStrength = MR::clamp(1.0f - distanceRate, 0.0f, 1.0f);
    }

    bool isModelShown(const LensFlareModel* pModel) {
        return !MR::isDead(pModel) && !MR::isHiddenModel(pModel);
    }
};  // namespace

LensFlareModel::LensFlareModel(const char* pName, const char* pArcName)
    : LiveActor(pName), mFlareStrength(), mFadeLevel(), mFadeStep(), mAreaChecker(new TriggerChecker()), mVisibleChecker(new TriggerChecker()) {
    lumacore::setClass(this, lumacore::kClassId< LensFlareModel >);
    initModelManagerWithAnm(pArcName, nullptr, false);

    MR::connectToScene3DModelFor2D(this);

    MR::invalidateClipping(this);

    initNerve(GET_NERVE_ANON(LensFlareModelNrvKill));

    kill();
}

void LensFlareModel::update(bool param1, bool param2) {
    mAreaChecker->update(param1);

    if (mAreaChecker->getOnTrigger()) {
        notifyInArea();
    } else if (mAreaChecker->getOffTrigger()) {
        setNerve(GET_NERVE_ANON(LensFlareModelNrvFadeOut));
    }

    mVisibleChecker->update(param2 && param1);

    if (mVisibleChecker->getOnTrigger()) {
        if (isNerve(GET_NERVE_ANON(LensFlareModelNrvHide))) {
            setNerve(GET_NERVE_ANON(LensFlareModelNrvShow));
        }
    } else if (mVisibleChecker->getOffTrigger() && (isNerve(GET_NERVE_ANON(LensFlareModelNrvShow)) || isNerve(GET_NERVE_ANON(LensFlareModelNrvFadeIn)))) {
        setNerve(GET_NERVE_ANON(LensFlareModelNrvHide));
    }
}

void LensFlareModel::exeKill() {
    if (MR::isFirstStep(this)) {
        MR::hideModel(this);
        kill();
    }
}

void LensFlareModel::exeHide() {
    if (MR::isFirstStep(this)) {
        MR::hideModel(this);
        mFadeLevel = 0.0f;
    }
}

void LensFlareModel::exeShow() {
    if (MR::isFirstStep(this)) {
        MR::showModel(this);
        mFadeLevel = 1.0f;
    }
}

void LensFlareModel::exeFadeIn() {
    if (MR::isFirstStep(this)) {
        MR::showModel(this);
    }

    mFadeLevel += mFadeStep;

    if (mFadeLevel >= 1.0f) {
        mFadeLevel = 1.0f;
        setNerve(GET_NERVE_ANON(LensFlareModelNrvShow));
    }
}

void LensFlareModel::exeFadeOut() {
    mFadeLevel -= mFadeStep;

    if (mFadeLevel <= 0.0f) {
        mFadeLevel = 0.0f;
        setNerve(GET_NERVE_ANON(LensFlareModelNrvKill));
    }
}

void LensFlareModel::appear() {
    LiveActor::appear();
    appearAnim();
}

void LensFlareModel::control() {
    controlAnim();
}

// The step keeps the flare's place from the screen's centre at the camera's own field of view, the same on every screen
// (BrightObjBase::getNowCenter); the picture's place is made here, at its own width and field of view.
void LensFlareModel::calcAndSetBaseMtx() {
    const f32 scale = MR::tanDegree(MR::getFovy() * 0.5f) / MR::tanDegree(MR::getRenderFovy() * 0.5f);
    const f32 lines = static_cast< f32 >(static_cast< s32 >(NebulaFrameClock::cScreenLines));
    Pos3f mtx;
    MR::makeMtxTR(mtx, 0.5f * MR::getScreenWidth() + scale * mPosition.x, -0.5f * lines + scale * mPosition.y, mPosition.z, mRotation.x,
                  mRotation.y, mRotation.z);
    MR::setBaseTRMtx(this, mtx);
}

// The enhanced and traced pictures flare from the sun by the depth (hdr_core.hlsli): the models are not entered into the
// list, and their strength as shown is the flare's share.
void LensFlareModel::calcViewAndEntry() {
    if (!ScreenLens::lensFlareCopies(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        if (!MR::isDead(this) && !MR::isHiddenModel(this)) {
            ScreenLens::flare(ScreenLens::record(), mFlareStrength * mFadeLevel);
        }
        return;
    }
    LiveActor::calcViewAndEntry();
}

void LensFlareModel::notifyInArea() {
    if (MR::isDead(this)) {
        appear();
    }

    if (mVisibleChecker->getLevel() > 0.0f) {
        setNerve(GET_NERVE_ANON(LensFlareModelNrvFadeIn));
    } else {
        setNerve(GET_NERVE_ANON(LensFlareModelNrvHide));
    }
}

LensFlareRing::LensFlareRing() : LensFlareModel("レンズフレアリング", "LensFlare"), mRingFrame() {
    lumacore::setClass(this, lumacore::kClassId< LensFlareRing >);
    mScale.x = 0.135f;
    mScale.y = 0.135f;
    mScale.z = 0.135f;
    mFadeStep = 0.05f;
}

void LensFlareRing::appearAnim() {
    MR::startBckWithInterpole(this, "LensFlare", 0);
}

void LensFlareRing::controlAnim() {
    MR::startBrk(this, "LensFlare");
    MR::setBrkRate(this, 0.0f);
    MR::setBrkFrame(this, (1.0f - mFlareStrength * mFadeLevel) * MR::getBrkCtrl(this)->getEnd());

    if (MR::isBckStopped(this)) {
        MR::startBckWithInterpole(this, "LensFlare", 0);
    }

    f32 frame = mRingFrame * MR::getBckCtrl(this)->getEnd();
    MR::setBckFrameAndStop(this, frame);
}

LensFlareGlow::LensFlareGlow() : LensFlareModel("グレア（円形）", "GlareGlow") {
    lumacore::setClass(this, lumacore::kClassId< LensFlareGlow >);
    mFadeStep = 0.05f;
}

void LensFlareGlow::appearAnim() {
    MR::startBtk(this, "GlareGlow");
}

void LensFlareGlow::controlAnim() {
    MR::startBrk(this, "GlareGlow");
    MR::setBrkRate(this, 0.0f);
    MR::setBrkFrame(this, (1.0f - mFlareStrength * mFadeLevel) * MR::getBrkCtrl(this)->getEnd());
}

LensFlareLine::LensFlareLine() : LensFlareModel("グレア（ライン）", "GlareLine") {
    lumacore::setClass(this, lumacore::kClassId< LensFlareLine >);
    mFadeStep = 0.05f;
}

void LensFlareLine::appearAnim() {
}

void LensFlareLine::controlAnim() {
    MR::startBrk(this, "GlareLine");
    MR::setBrkRate(this, 0.0f);
    MR::setBrkFrame(this, (1.0f - mFlareStrength * mFadeLevel) * MR::getBrkCtrl(this)->getEnd());
}

LensFlareDirector::LensFlareDirector()
    : NameObj("レンズフレア管理"), mRing(), mGlow(), mLine(), mBrightObjCount(), mSightObj(-1), mNowCenter(0.0f, 0.0f), mSightTargets(), mDepthKey(),
      mWithoutKey(), mWithKey(), mViewSightTargets(), mViewSightObj() {
    lumacore::setClass(this, lumacore::kClassId< LensFlareDirector >);
}

LensFlareDirector::~LensFlareDirector() {
}

void LensFlareDirector::init(const TableIter& /*rIter*/) {
    mRing = new LensFlareRing();
    mGlow = new LensFlareGlow();
    mLine = new LensFlareLine();
    mSightTargets[0] = GameTexture::createPixelTarget(1, 1);
    mSightTargets[1] = GameTexture::createPixelTarget(1, 1);
    mDepthKey = ImageEffectLocalUtil::createFrameKey();
    mWithoutKey = ImageEffectLocalUtil::createFrameKey();
    mWithKey = ImageEffectLocalUtil::createFrameKey();

    MR::connectToSceneMapObjMovement(this);
}

void LensFlareDirector::movement() {
    s32 area = checkArea();
    controlFlare(area, checkBrightObj(area != 0));
}

void LensFlareDirector::pauseOff() {
    MR::requestMovementOn(this);
    MR::requestMovementOn(mRing);
    MR::requestMovementOn(mGlow);
    MR::requestMovementOn(mLine);
}

s32 LensFlareDirector::checkArea() {
    s32 area = 0;
    AreaObj* pAreaObj = MR::getAreaObj("LensFlareArea", *MR::getPlayerPos());

    if (pAreaObj != nullptr) {
        area = MR::getAreaObjArg(pAreaObj, 0);

        if (area == -1) {
            area = 0xFFFF;
        }
    }

    return area;
}

// The first object that gives light with a sample on the screen, from the step's camera alone: whether something stands
// in front of it is the sight's, in the picture.
bool LensFlareDirector::checkBrightObj(bool inArea) {
    if (!inArea) {
        return false;
    }

    for (u32 i = 0; i < mBrightObjCount; i++) {
        BrightObjBase* pObj = mBrightObjArray[i];
        // Seen in the run volume (the same on every screen); the picture's sight pass shows only what its own picture holds.
        const bool seen = pObj->countSeenSamples() != 0;
        if (pObj->isShining() && seen) {
            mSightObj = static_cast< s32 >(i);
            pObj->getNowCenter(&mNowCenter);
            return true;
        }
    }

    return false;
}

void LensFlareDirector::controlFlare(s32 area, bool hasBrightObj) {
    mRing->update(area >> 1 & 1, hasBrightObj);
    mGlow->update(area >> 2 & 1, hasBrightObj);
    mLine->update(area >> 3 & 1, hasBrightObj);

    if (!hasBrightObj || area == 0) {
        return;
    }

    const Vec2f screenCenter(MR::getScreenWidth() / 2.0f, static_cast< s32 >(NebulaFrameClock::cScreenLines) / 2.0f);
    FlarePlace place;
    ::placeFlare(&place, mNowCenter, screenCenter.length());

    mRing->mPosition.set(place.mPosition);
    mGlow->mPosition.set(place.mPosition);
    mLine->mPosition.set(place.mPosition);
    mRing->mRotation.set(place.mRotation);
    mRing->mRingFrame = place.mRingFrame;
    mRing->mFlareStrength = place.mStrength;
    mGlow->mFlareStrength = place.mStrength;
    mLine->mFlareStrength = place.mStrength;
}

bool LensFlareDirector::isFlareShown() const {
    return ::isModelShown(mRing) || ::isModelShown(mGlow) || ::isModelShown(mLine);
}

// The share of the object's samples nothing drawn stands in front of, read from the scene's depth into the sight target
// of this frame and eased from the other's (flare_sight.hlsl).
void LensFlareDirector::drawSight() const {
    if (mSightObj < 0 || !isFlareShown() || !ScreenLens::lensFlareCopies(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        return;
    }
    drawSightInto(mSightTargets, 0xFFFFFFFFu);
}

// The sight pass of the screen's flare (slot none) or of a view's, under the camera set now.
void LensFlareDirector::drawSightInto(GameTexture* const* pTargets, u32 slot) const {
    SightDrawn& rSight = slot < cViews ? sViewSight[slot] : sSight;
    const s32 obj = slot < cViews ? mViewSightObj[slot] : mSightObj;
    const u32 frame = Frame::number();
    // A display that draws every second step eases from the picture before as well.
    const bool hasLast = rSight.mDrawn && frame - rSight.mFrame <= (slot >= 4u && slot < cViews ? 2u : 1u) && frame != rSight.mFrame;
    const u32 target = hasLast ? 1u - rSight.mTarget : 0u;

    BrightSample samples[BrightObjBase::cSampleCount];
    const BrightObjBase* pObj = mBrightObjArray[obj];
    if (pObj->isShining()) {
        pObj->calcSamples(samples);
    } else {
        for (u32 i = 0; i < BrightObjBase::cSampleCount; i++) {
            samples[i].mOnScreen = false;
        }
    }

    ImageEffectLocalUtil::setupDrawTexture();
    GameTexture* pTarget = pTargets[target];
    Frame::targetBeginPixelsOverFrame(pTarget->image(), 1, 1, 0, nullptr, NEBULA_TARGET_RGBA, mDepthKey->image());
    SiteMaterial material;
    material.init(NEBULA_SHADER_FLARE_SIGHT, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
    material.setTexture(0, mDepthKey);
    if (hasLast) {
        material.setTexture(1, pTargets[rSight.mTarget]);
    }
    material.constants[0] = hasLast ? 1.0f : 0.0f;
    material.constants[1] = ::cSightStep;
    for (u32 i = 0; i < BrightObjBase::cSampleCount; i++) {
        material.constants[4 + i * 4] = samples[i].mFrameX;
        material.constants[5 + i * 4] = samples[i].mFrameY;
        material.constants[6 + i * 4] = samples[i].mDepth;
        material.constants[7 + i * 4] = samples[i].mOnScreen ? 1.0f : 0.0f;
    }
    material.mState.alpha_write = 0;
    ImageEffectLocalUtil::drawQuad(material);
    Frame::targetEnd(pTarget->image(), NEBULA_TARGET_RED);
    MR::loadProjectionMtx();
    MR::loadViewMtx();

    rSight.mFrame = frame;
    rSight.mTarget = target;
    rSight.mDrawn = true;
}

// The frame before the flare's models are drawn.
bool LensFlareDirector::beginFlareDraw() const {
    if (!isFlareShown() || !ScreenLens::lensFlareCopies(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        return false;
    }

    mWithoutKey->copyFrame();
    return true;
}

// The frame with the models and without them, mixed by this frame's share (flare_blend.hlsl); none without a sight pass.
void LensFlareDirector::endFlareDraw() const {
    mWithKey->copyFrame();
    const bool hasSight = sSight.mDrawn && sSight.mFrame == Frame::number();

    ImageEffectLocalUtil::setupDrawTexture();
    SiteMaterial material;
    material.init(NEBULA_SHADER_FLARE_BLEND, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
    material.setTexture(0, mWithoutKey);
    material.setTexture(1, mWithKey);
    if (hasSight) {
        material.setTexture(2, mSightTargets[sSight.mTarget]);
    }
    material.constants[0] = hasSight ? 1.0f : 0.0f;
    ImageEffectLocalUtil::drawQuad(material);
    MR::drawInitFor2DModel();
}

// The flare's parts the player's place asks for, as movement() reads them.
s32 LensFlareDirector::areaBits() {
    return checkArea();
}

void LensFlareDirector::drawViewSight(u32 slot) {
    mViewSightObj[slot] = -1;
    if (areaBits() == 0 || !ScreenLens::lensFlareCopies(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        return;
    }
    // checkBrightObj's choice, from this view's camera.
    for (u32 i = 0; i < mBrightObjCount; i++) {
        if (mBrightObjArray[i]->isShining() && mBrightObjArray[i]->countSeenSamples() != 0) {
            mViewSightObj[slot] = static_cast< s32 >(i);
            break;
        }
    }
    if (mViewSightObj[slot] < 0) {
        return;
    }
    for (u32 i = 0; i < 2; i++) {
        if (mViewSightTargets[slot][i] == nullptr) {
            mViewSightTargets[slot][i] = GameTexture::createPixelTarget(1, 1);
        }
    }
    drawSightInto(mViewSightTargets[slot], slot);
}

void LensFlareDirector::drawViewFlare(u32 slot, f32 aspect) {
    const s32 area = areaBits();
    const s32 obj = mViewSightObj[slot];
    if (area == 0 || obj < 0 || sViewSight[slot].mFrame != Frame::number()) {
        return;
    }
    Vec2f center;
    mBrightObjArray[obj]->getNowCenter(&center);
    const f32 lines = static_cast< f32 >(static_cast< s32 >(NebulaFrameClock::cScreenLines));
    const Vec2f corner(lines * aspect * 0.5f, lines * 0.5f);
    FlarePlace place;
    ::placeFlare(&place, center, corner.length());

    // The models as this view has them, then as the step had them.
    LensFlareModel* const models[3] = {mRing, mGlow, mLine};
    struct Kept {
        Vec3f mPosition;
        Vec3f mRotation;
        f32 mStrength;
        f32 mFade;
        f32 mRingFrame;
        bool mHidden;
        bool mDrawn;
    } kept[3];
    const f32 ringFrame = mRing->mRingFrame;
    for (u32 i = 0; i < 3; i++) {
        LensFlareModel* const pModel = models[i];
        Kept& rKept = kept[i];
        rKept.mDrawn = (area >> (i + 1) & 1) != 0 && !MR::isDead(pModel);
        if (!rKept.mDrawn) {
            continue;
        }
        rKept.mPosition.set(pModel->mPosition);
        rKept.mRotation.set(pModel->mRotation);
        rKept.mStrength = pModel->mFlareStrength;
        rKept.mFade = pModel->mFadeLevel;
        rKept.mHidden = MR::isHiddenModel(pModel);
        pModel->mPosition.set(place.mPosition);
        if (pModel == mRing) {
            pModel->mRotation.set(place.mRotation);
            mRing->mRingFrame = place.mRingFrame;
        }
        pModel->mFlareStrength = place.mStrength;
        pModel->mFadeLevel = 1.0f;  // how much shows is the view's sight's
        if (rKept.mHidden) {
            MR::showModel(pModel);
        }
    }

    // The 2D list's projection, squeezed across as the view's picture will be when it is placed: a circle stays one.
    const f32 squeeze = MR::getScreenAspect() / aspect;
    const f32 middle = MR::getScreenWidth() * 0.5f;
    MR::drawInitFor2DModel();
    for (u32 i = 0; i < 3; i++) {
        if (kept[i].mDrawn) {
            models[i]->controlAnim();
            models[i]->calcAnim();
            models[i]->calcViewAndEntry();
        }
    }
    Mtx44 projection;
    NebulaMtxOrtho(projection, 0.0f, -MR::getScreenHeight(), middle - middle / squeeze, middle + middle / squeeze, -1000.0f, 1000.0f);
    MR::useOrthographic(projection);
    mWithoutKey->copyFrame();
    CategoryList::drawOpa(MR::DrawBufferType_Model3DFor2D);
    CategoryList::drawXlu(MR::DrawBufferType_Model3DFor2D);
    // endFlareDraw with this view's sight.
    const SightDrawn last = sSight;
    GameTexture* const lastTargets[2] = {mSightTargets[0], mSightTargets[1]};
    sSight = sViewSight[slot];
    mSightTargets[0] = mViewSightTargets[slot][0];
    mSightTargets[1] = mViewSightTargets[slot][1];
    endFlareDraw();
    sSight = last;
    mSightTargets[0] = lastTargets[0];
    mSightTargets[1] = lastTargets[1];

    for (u32 i = 0; i < 3; i++) {
        LensFlareModel* const pModel = models[i];
        const Kept& rKept = kept[i];
        if (!rKept.mDrawn) {
            continue;
        }
        pModel->mPosition.set(rKept.mPosition);
        pModel->mRotation.set(rKept.mRotation);
        pModel->mFlareStrength = rKept.mStrength;
        pModel->mFadeLevel = rKept.mFade;
        if (rKept.mHidden) {
            MR::hideModel(pModel);
        }
    }
    mRing->mRingFrame = ringFrame;
    // The tests' word that a view drew its flare: once for each view.
    if (luma::modlog::facts() && (sFlareSaid & (1u << slot)) == 0u) {
        sFlareSaid |= 1u << slot;
        char number[16];
        nebula_snprintf(number, sizeof(number), "%u", slot);
        luma::modlog::fact("viewport.flare", number);
    }
}

namespace MR {
    void addBrightObj(BrightObjBase* pBrightObj) {
        if (!MR::isExistSceneObj(SceneObj_LensFlareDirector)) {
            MR::createSceneObj(SceneObj_LensFlareDirector);
        }

        LensFlareDirector* pDirector = ::getLensFlareDirector();
        if (pDirector->mBrightObjCount == static_cast< u32 >(pDirector->mBrightObjArray.size())) {
            pDirector->mBrightObjArray.grow();
        }

        pDirector->mBrightObjArray[pDirector->mBrightObjCount++] = pBrightObj;
    }

    void drawLensFlareSight() {
        if (MR::isExistSceneObj(SceneObj_LensFlareDirector)) {
            const s32 display = luma::display::current();
            const s32 slot = display >= 0 ? 4 + display : luma::viewport::currentSlot();
            if (slot >= 0) {
                ::getLensFlareDirector()->drawViewSight(static_cast< u32 >(slot));
            } else {
                ::getLensFlareDirector()->drawSight();
            }
        }
    }

    void drawViewLensFlare(u32 slot, f32 aspect) {
        if (MR::isExistSceneObj(SceneObj_LensFlareDirector)) {
            ::getLensFlareDirector()->drawViewFlare(slot, aspect);
        }
    }

    bool beginLensFlareDraw() {
        return MR::isExistSceneObj(SceneObj_LensFlareDirector) && ::getLensFlareDirector()->beginFlareDraw();
    }

    void endLensFlareDraw() {
        ::getLensFlareDirector()->endFlareDraw();
    }

};  // namespace MR

