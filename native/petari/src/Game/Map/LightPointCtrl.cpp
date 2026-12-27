#include "Game/Map/LightPointCtrl.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Map/LightFunction.hpp"
#include "Game/Util/ActorMovementUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Util/LiveActorUtil.hpp"

namespace {
    const s32 sDefaultBlendTime = NebulaFrameClock::stepsOfMilliseconds(500);
    const f32 sDefaultDistRef = 15.0f;
    const u32 sFirstFadeRoom = 8;
};  // namespace

PointLightFade::PointLightFade() {
    reset();
}

void PointLightFade::reset() {
    mKey = nullptr;
    mAsked = false;
    mAskedDistance = 0.0f;
    mOn = false;
    mWasOn = false;
    mStep = -1;
    mBlendTime = ::sDefaultBlendTime;
    clear(&mCurrent);
    clear(&mTarget);
    clear(&mPrevious);
}

void PointLightFade::clear(PointLightInfo* pInfo) {
    Vec pos;
    pos.x = 0.0f;
    pos.y = 0.0f;
    pos.z = 0.0f;
    pInfo->mPos = pos;

    NebulaColor8 color;
    color.r = 0;
    color.g = 0;
    color.b = 0;
    color.a = 255;
    pInfo->mColor = color;

    pInfo->mRefBrightness = 0.001f;
    pInfo->mRefDistance = ::sDefaultDistRef;
    pInfo->mDistAttnFn = LIGHT_FALLOFF_STEEP;
    pInfo->mAxis[0] = pInfo->mAxis[1] = pInfo->mAxis[2] = 0.0f;
    pInfo->mCone = 0.0f;
    mBlendTime = ::sDefaultBlendTime;
}

// A choice is made when no blend is in progress: lit if the owner asked since the last. A change starts a blend from the
// light before to the one asked (or to dark); while it lasts the requests wait.
void PointLightFade::update() {
    if (mStep == -1) {
        mOn = mAsked;
        if (mWasOn != mOn) {
            mStep = 0;
        }
    }

    if (!mOn && mWasOn) {
        clear(&mTarget);
    }
    if (!mOn && mStep == -1) {
        clear(&mCurrent);
    } else if (mStep == -1) {
        mCurrent = mTarget;
    } else {
        // A blend of no time is at its target at once (0 / 0 would load a NaN light for a frame).
        f32 t = mBlendTime > 0 ? MR::getEaseInOutValue(static_cast< f32 >(mStep) / mBlendTime, 0.0f, 1.0f, 1.0f) : 1.0f;
        blend(t);
        if (mStep < mBlendTime) {
            mStep++;
        } else {
            mStep = -1;
        }
    }

    if (mStep == -1) {
        mWasOn = mOn;
        mPrevious = mTarget;
        mAsked = false;
    }
}

void PointLightFade::blend(f32 t) {
    if (!mOn) {
        mCurrent.mPos = mPrevious.mPos;
    } else if (!mWasOn) {
        mCurrent.mPos = mTarget.mPos;
    } else {
        MR::blendVec(&mCurrent.mPos, mPrevious.mPos, mTarget.mPos, t);
    }

    f32 start = !mWasOn ? 0.95f : mPrevious.mRefBrightness;
    f32 end = !mOn ? 0.95f : mTarget.mRefBrightness;
    mCurrent.mRefBrightness = MR::getLinerValue(t, start, end, 1.0f);
    MR::blendColor(&mCurrent.mColor, mPrevious.mColor, mTarget.mColor, t);
    mCurrent.mRefDistance = MR::getLinerValue(t, mPrevious.mRefDistance, mTarget.mRefDistance, 1.0f);
    // A cone does not blend: a light going out keeps the one it had.
    if (mOn) {
        for (u32 i = 0; i < 3; i++) {
            mCurrent.mAxis[i] = mTarget.mAxis[i];
        }
        mCurrent.mCone = mTarget.mCone;
    }
}

LightPointCtrl::LightPointCtrl() : mFades(), mLoaded(), mFadeCount(1), mFadeRoom(::sFirstFadeRoom) {
    mFades = new PointLightFade[mFadeRoom];
    mLoaded = new const Frame::LightRecord*[mFadeRoom];
    // No light: no colour (each term 0), the falloff's constant 1 (no division by 0).
    NebulaLight none = {};
    LightValues::attn(&none, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    Frame::setLightRecord(&mFreeRecord, none, false);
    recordLoaded();
}

void LightPointCtrl::loadPointLight() {
    Frame::usePointLights(mLoaded, mFadeCount);
}

// Each slot's record from its light now, and the records a load takes: made where the slots change (a step's update,
// a new request's slot), on the game thread; a load in a draw writes nothing (G3.6, FRAME-MODEL 2.17).
void LightPointCtrl::recordLoaded() {
    for (u32 i = 0; i < mFadeCount; i++) {
        PointLightFade& rFade = mFades[i];
        if (i == 0 || rFade.mKey != nullptr) {
            LightFunction::recordPointLight(&rFade.mRecord, rFade.mCurrent);
            mLoaded[i] = &rFade.mRecord;
        } else {
            mLoaded[i] = &mFreeRecord;
        }
    }
}

void LightPointCtrl::update() {
    for (u32 i = 0; i < mFadeCount; i++) {
        PointLightFade& rFade = mFades[i];
        if (rFade.mKey == nullptr) {
            continue;
        }
        rFade.update();
        // Dark and unasked with no blend: as before any request, the slot free.
        if (!rFade.mOn && !rFade.mWasOn && rFade.mStep == -1) {
            rFade.reset();
        }
    }
    while (mFadeCount > 1 && mFades[mFadeCount - 1].mKey == nullptr) {
        mFadeCount--;
    }
    recordLoaded();
}

void LightPointCtrl::requestPointLight(const LiveActor* pActor, Vec3f pos, Color8 color, f32 intensity, s32 duration) {
    // Every request, chosen or not, is a light of the ray-tracing record (its body: the actor's binder sphere).
    GameLightSignal::pointRequest(pActor, pos, color, intensity,
                                  pActor != nullptr && pActor->getBinder() != nullptr ? MR::getBinderRadius(pActor) : 0.0f);
    requestPointLightBy(pActor, MR::calcDistanceToPlayer(pActor), pos, color, intensity, duration);
}

void LightPointCtrl::requestPointLightBy(const void* pKey, f32 distance, Vec3f pos, Color8 color, f32 intensity, s32 duration,
                                         const f32* pAxis, f32 cone) {
    if (pKey == nullptr) {
        return;  // no owner: nothing to fade out when it stops asking
    }
    PointLightFade* pFade = find(pKey);
    if (pFade == nullptr) {
        // The first free slot, or a new one.
        for (u32 i = 0; i < mFadeCount && pFade == nullptr; i++) {
            pFade = mFades[i].mKey == nullptr ? &mFades[i] : nullptr;
        }
        if (pFade == nullptr) {
            if (mFadeCount == mFadeRoom) {
                PointLightFade* pFades = new PointLightFade[mFadeRoom * 2];
                for (u32 i = 0; i < mFadeCount; i++) {
                    pFades[i] = mFades[i];
                }
                delete[] mFades;
                delete[] mLoaded;
                mFades = pFades;
                mFadeRoom *= 2;
                mLoaded = new const Frame::LightRecord*[mFadeRoom];
            }
            pFade = &mFades[mFadeCount++];
        }
        pFade->mKey = pKey;
        recordLoaded();  // a new slot: its record, and the slots a load takes
    }
    if (pFade->mStep == -1 && (!pFade->mAsked || distance < pFade->mAskedDistance)) {
        pFade->mAsked = true;
        pFade->mAskedDistance = distance;
        pFade->mTarget.mPos = pos;
        pFade->mTarget.mColor = color.mRGBA;
        pFade->mTarget.mRefBrightness = MR::clamp(intensity, 0.95f, 0.999999f);
        pFade->mTarget.mRefDistance = ::sDefaultDistRef;
        pFade->mTarget.mDistAttnFn = LIGHT_FALLOFF_STEEP;
        for (u32 i = 0; i < 3; i++) {
            pFade->mTarget.mAxis[i] = pAxis != nullptr ? pAxis[i] : 0.0f;
        }
        pFade->mTarget.mCone = pAxis != nullptr ? cone : 0.0f;
        pFade->mBlendTime = duration >= 0 ? duration : ::sDefaultBlendTime;
    }
}

bool LightPointCtrl::isLit(const void* pKey) const {
    const PointLightFade* pFade = find(pKey);
    return pFade != nullptr && pFade->mOn;
}

PointLightFade* LightPointCtrl::find(const void* pKey) const {
    for (u32 i = 0; i < mFadeCount; i++) {
        if (mFades[i].mKey == pKey) {
            return &mFades[i];
        }
    }
    return nullptr;
}
