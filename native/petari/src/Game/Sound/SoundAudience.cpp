#include "Game/Sound/SoundAudience.hpp"
#include "Game/Sound/Sound.hpp"
#include "Game/Sound/SoundParams.hpp"
#include "Game/Sound/StdSoundInfo.hpp"
#include "Game/Util/MathUtil.hpp"

namespace {
    // Eases a value toward its target by a fifth once they are 0.2 or more apart.
    f32 ease(f32 target, f32 current) {
        if (target > current) {
            if (target - current >= 0.2f) {
                return current + (target - current) / 5.0f;
            }
        } else {
            if (current - target >= 0.2f) {
                return target + (current - target) / 5.0f;
            }
        }
        return target;
    }

    // The game's units in a metre (Mario stands 160 tall).
    const f32 cUnitsPerMeter = 100.0f;
    // How far short of the sound a way to it ends: what it comes from is solid itself.
    const f32 cSourceRadius = 150.0f;
    // The pitches a sound's movement can give it: two octaves either way.
    const f32 cLeastPitch = 0.25f;
    const f32 cMostPitch = 4.0f;

    // A component under 0.002 from zero becomes 0.002 with its sign.
    f32 awayFromZero(f32 value) {
        if (value > -0.002f && value < 0.002f) {
            return value < 0.0f ? -0.002f : 0.002f;
        }
        return value;
    }
}  // namespace

void SoundListener::resetMtx(const Mtx pMtx) {
    mMtx.set(pMtx);
    Pos3f lookAt;
    lookAt.setPositionFromLookAt(mMtx);
    lookAt.getTrans(mPos);
    mPrevPos.set(mPos);
    mVelocity.zero();
}

void SoundListener::setMtx(const MtxPtr pMtx) {
    mPrevPos.set(mPos);
    mMtx.set(pMtx);
    Pos3f lookAt;
    lookAt.setPositionFromLookAt(mMtx);
    lookAt.getTrans(mPos);
    mVelocity.sub(mPos, mPrevPos);
}

void SoundListener::convertAbsToRel(const Vec3f& rPos, SoundDopplerRelPos* pRel) const {
    Vec3f diff;
    diff.sub(rPos, mPos);
    diff.x = awayFromZero(diff.x);
    diff.y = awayFromZero(diff.y);
    diff.z = awayFromZero(diff.z);

    NebulaMtxMultVecSR(mMtx, diff, pRel->mPos);
    pRel->mDir.set(diff);
    pRel->mDist = pRel->mDir.normalize();
}

SoundAudience::SoundAudience() : mFarCamera(false), mBlocked(nullptr), mRaysLeft(cRaysPerFrame), mListenerCount(0) {
    updateSetting();
}

void SoundAudience::setListenerCount(s32 count) {
    Pos3f mtx;
    mtx.identity();
    for (s32 i = 0; i < count; i++) {
        mListeners.at(i).resetMtx(mtx);
    }
    mListenerCount = count;
}

void SoundAudience::updateSetting() {
    mFrontDolbyRate = (mSetting.mMinDolby - mSetting.mCenterDolby) / mSetting.mFrontDolbyZ;
    mBehindDolbyRate = (mSetting.mMaxDolby - mSetting.mCenterDolby) / mSetting.mBehindDolbyZ;
    mVolumeRate = (mSetting.mMinVolume - 1.0f) / (mSetting.mFarDistance - mSetting.mNearDistance);
    mPriorityRate = mSetting.mPriorityDownRange / (mSetting.mFarDistance - mSetting.mNearDistance);
    mFxMixRate = (mSetting.mMaxFxMix - mSetting.mMinFxMix) / (mSetting.mFarDistance - mSetting.mNearDistance);
}

bool SoundAudience::startAudible(SoundAudible* pAudible, const Vec3f& rPos, SoundID soundID) const {
    if (mListenerCount == 0) {
        return false;
    }

    pAudible->start(rPos, StdSoundInfo::getInstance()->getAudibleSwitches(soundID), mListenerCount);
    for (s32 i = 0; i < mListenerCount; i++) {
        mListeners.begin()[i].convertAbsToRel(pAudible->getPos(), &pAudible->getChannel(i).mRelPos);
    }
    return true;
}

u32 SoundAudience::calcPriority(SoundAudible* pAudible) const {
    const s32 count = pAudible->getChannelCount();
    const SoundAudibleSwitches& rSwitches = pAudible->getAudibleSwitches();
    if ((rSwitches.mFlags & SoundAudibleSwitches::DISTANCE_PRIORITY) == 0) {
        for (s32 i = 0; i < count; i++) {
            mListeners.begin()[i].convertAbsToRel(pAudible->getPos(), &pAudible->getChannel(i).mRelPos);
        }

        return 0;
    }

    u32 priority = -1;
    for (s32 i = 0; i < count; i++) {
        SoundDopplerChannel& rChannel = pAudible->getChannel(i);
        mListeners.begin()[i].convertAbsToRel(pAudible->getPos(), &rChannel.mRelPos);
        const bool farDrops = (rSwitches.mFlags & SoundAudibleSwitches::FAR_DROPS) != 0;
        const u32 deltaPriority = calcDeltaPriority_(rChannel.mRelPos.getDist(), farDrops, rSwitches.mFarScale);
        if (deltaPriority < priority) {
            priority = deltaPriority;
        }
    }

    return priority;
}

void SoundAudience::mixChannelOut(const SoundParams& rParams, SoundAudible* pAudible, s32 channel) const {
    SoundDopplerChannel* pChannel = &pAudible->getChannel(channel);
    const SoundAudibleSwitches& rSwitches = pAudible->getAudibleSwitches();
    SoundParams params;

    if (rSwitches.mFlags & SoundAudibleSwitches::VOLUME) {
        params.mVolume = calcVolume_(pChannel->mRelPos.getDist(), rSwitches.mFarScale);
        const f32 vol = !pAudible->mIsResetting ? ease(params.mVolume, pAudible->mVolume) : params.mVolume;
        pAudible->mVolume = vol;
        params.mVolume = vol;
    } else {
        params.mVolume = 1.0f;
    }

    if (rSwitches.mFlags & SoundAudibleSwitches::DOLBY) {
        params.mDolby = calcDolby_(pChannel->mRelPos.getPos());
        const f32 dolby = !pAudible->mIsResetting ? ease(params.mDolby, pAudible->mDolby) : params.mDolby;
        pAudible->mDolby = dolby;
        params.mDolby = dolby;
    } else {
        params.mDolby = 0.1f;
    }

    if (rSwitches.mFlags & SoundAudibleSwitches::PAN) {
        if (mListenerCount > 2) {
            params.mPan = (channel & 1) != 0 ? 1.0f : 0.0f;
        } else {
            params.mPan = calcPan_(pChannel->mRelPos.getDist(), pChannel->mRelPos.getPos());
        }
        const f32 pan = !pAudible->mIsResetting ? ease(params.mPan, pAudible->mPan) : params.mPan;
        pAudible->mPan = pan;
        params.mPan = pan;
    } else {
        params.mPan = 0.5f;
    }

    // One listener: where the sound is from it, for the sounds that follow their place at all.
    if (mListenerCount == 1 && (rSwitches.mFlags & (SoundAudibleSwitches::PAN | SoundAudibleSwitches::DOLBY)) != 0) {
        const Vec3f& rRel = pChannel->mRelPos.getPos();
        params.mPlace.mSet = 1;
        params.mPlace.mRight = rRel.x / cUnitsPerMeter;
        params.mPlace.mUp = rRel.y / cUnitsPerMeter;
        params.mPlace.mBehind = rRel.z / cUnitsPerMeter;
        params.mPlace.mOcclusion = calcOcclusion_(pAudible, mListeners.begin()[channel]);
    }

    params.mPitch = calcPitch(pChannel, pAudible, mListeners.begin()[channel]);
    params.mFxMix = calcFxMix(pChannel, pAudible);

    pAudible->setOuterParams(rParams, params, channel);
    pAudible->mIsResetting = false;
}

u32 SoundAudience::calcDeltaPriority_(f32 dist, bool excludeFar, f32 farScale) const {
    f32 farDist = mSetting.mFarDistance * farScale;

    if (mFarCamera) {
        farDist *= 3.0f;
    }

    if (dist > farDist) {
        if (excludeFar) {
            return 0xFFFFFFFF;
        }

        return mSetting.mPriorityDownRange;
    }

    if (dist < mSetting.mNearDistance) {
        return 0;
    }

    f32 priorityRate = farScale == 1.0f ? mPriorityRate : mSetting.mPriorityDownRange / (farDist - mSetting.mNearDistance);
    return priorityRate * (dist - mSetting.mNearDistance);
}

f32 SoundAudience::calcVolume_(f32 dist, f32 farScale) const {
    f32 farDist = mSetting.mFarDistance * farScale;

    if (mFarCamera) {
        farDist *= 3.0f;
    }

    if (dist > farDist) {
        return mSetting.mMinVolume;
    }

    if (dist < mSetting.mNearDistance) {
        return 1.0f;
    }

    f32 volumeRate = farScale == 1.0f ? mVolumeRate : (mSetting.mMinVolume - 1.0f) / (farDist - mSetting.mNearDistance);
    return MR::clamp(volumeRate * (dist - mSetting.mNearDistance) + 1.0f, 0.0f, 1.0f);
}

f32 SoundAudience::calcDolby_(const Vec3f& rPos) const {
    f32 z = rPos.z;
    if (z > mSetting.mBehindDolbyZ) {
        return mSetting.mMaxDolby;
    }

    if (z < mSetting.mFrontDolbyZ) {
        return mSetting.mMinDolby;
    }

    if (z < 0.0f) {
        return mSetting.mCenterDolby + mFrontDolbyRate * z;
    } else {
        return mSetting.mCenterDolby + mBehindDolbyRate * z;
    }
}

f32 SoundAudience::calcPan_(f32 dist, const Vec3f& rPos) const {
    f32 panRate = dist <= MR::epsilon() ? 0.0f : rPos.x / dist;

    return panRate * mSetting.mPanAmplitude + 0.5f;
}

f32 SoundAudience::calcPitch(SoundDopplerChannel* pChannel, const SoundAudible* pAudible, const SoundListener& rListener) const {
    const f32 doppler = pAudible->getAudibleSwitches().mDopplerPower;
    if (doppler == 0.0f) {
        return 1.0f;
    }

    f32 vel1 = doppler * pChannel->getDir().dot(rListener.getVelocity());
    f32 vel2 = doppler * pChannel->getDir().dot(pAudible->getVelocity());
    f32 pitch = (mSetting.mSonicSpeed + vel1) / (mSetting.mSonicSpeed + vel2);

    // A pitch further from the last than one frame may take it goes that far, and the rest in the frames after: it arrives,
    // whatever it left from. At the speed of sound and past it there is no pitch; it then falls as far as a frame takes it.
    const f32 last = pChannel->mPitch > 0.0f ? pChannel->mPitch : 1.0f;
    const f32 range = mSetting.mPitchDeltaRatioRange;
    if (!(pitch > 0.0f)) {
        pitch = 0.0f;
    }
    pChannel->mPitch = MR::clamp(MR::clamp(pitch, last / range, last * range), cLeastPitch, cMostPitch);
    return pChannel->mPitch;
}

f32 SoundAudience::calcOcclusion_(SoundAudible* pAudible, const SoundListener& rListener) const {
    if (mBlocked == nullptr) {
        return 0.0f;
    }
    if (pAudible->mOcclusionWait > 0) {
        pAudible->mOcclusionWait--;
    } else if (mRaysLeft > 0) {
        mRaysLeft--;
        pAudible->mOcclusionWait = cRayFrames;
        Vec3f way;
        way.sub(pAudible->getPos(), rListener.getPos());
        const f32 length = way.length();
        bool blocked = false;
        if (length > 2.0f * cSourceRadius) {
            way.scale((length - cSourceRadius) / length);
            Vec3f end;
            end.add(rListener.getPos(), way);
            blocked = mBlocked(rListener.getPos(), end);
        }
        pAudible->mOcclusionTarget = blocked ? 1.0f : 0.0f;
        // A sound that starts behind something is hidden from its first frame.
        if (pAudible->mIsResetting) {
            pAudible->mOcclusion = pAudible->mOcclusionTarget;
        }
    }
    // About a quarter of a second from clear to hidden.
    const f32 step = 1.0f / 15.0f;
    pAudible->mOcclusion += MR::clamp(pAudible->mOcclusionTarget - pAudible->mOcclusion, -step, step);
    return pAudible->mOcclusion;
}

f32 SoundAudience::calcFxMix(const SoundDopplerChannel* pChannel, const SoundAudible* pAudible) const {
    if ((pAudible->getAudibleSwitches().mFlags & SoundAudibleSwitches::FX_MIX) == 0) {
        return 0.0f;
    }

    const f32 dist = pChannel->mRelPos.getDist();
    if (dist > mSetting.mFarDistance) {
        return mSetting.mMaxFxMix;
    }

    if (dist < mSetting.mNearDistance) {
        return mSetting.mMinFxMix;
    }

    return mSetting.mMinFxMix + mFxMixRate * (dist - mSetting.mNearDistance);
}
