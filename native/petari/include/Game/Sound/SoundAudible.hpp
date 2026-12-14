#pragma once

#include "Game/Sound/SoundData.hpp"
#include "Game/Sound/SoundDoppler.hpp"
#include "Game/Util/Array.hpp"
#include <nebula_geometry.hpp>

// A positional sound's place and, per listener, where the sound is from that listener and the values mixed for it.
// Part of its Sound; the channel room grows only past one listener.
class SoundAudible {
public:
    void start(const Vec3f& rPos, const SoundAudibleSwitches& rSwitches, s32 channelCount) {
        mAudibleSwitches = rSwitches;
        mAbsPos.init(&mPos, rPos, nullptr);
        mChannelCount = channelCount;
        for (s32 i = 0; i < channelCount; i++) {
            SoundDopplerChannel& rChannel = mChannels.at(i);
            rChannel.mParams.init();
            rChannel.mPitch = 1.0f;
        }
        mVolume = 1.0f;
        mPan = 0.5f;
        mDolby = 0.0f;
        mOcclusion = 0.0f;
        mOcclusionTarget = 0.0f;
        mOcclusionWait = 0;
        mIsResetting = true;
    }

    void calc() {
        mAbsPos.calc(mPos);
    }

    s32 getChannelCount() const {
        return mChannelCount;
    }

    SoundDopplerChannel& getChannel(s32 index) {
        return mChannels.begin()[index];
    }

    const SoundParams& getOuterParams(s32 index) const {
        return mChannels.begin()[index].mParams;
    }

    void setOuterParams(const SoundParams& rOutParams, const SoundParams& rInParams, s32 index) {
        getChannel(index).mParams.combine(rOutParams, rInParams);
    }

    const Vec3f& getPos() const {
        return mPos;
    }

    void setPos(const Vec3f& rPos) {
        mPos.set(rPos);
    }

    const SoundAudibleSwitches& getAudibleSwitches() const {
        return mAudibleSwitches;
    }

    const Vec3f& getVelocity() const {
        return mAbsPos.getVelocity();
    }

    Vec3f mPos;
    SoundAudibleSwitches mAudibleSwitches;
    SoundDopplerAbsPos mAbsPos;
    MR::GrowTable< SoundDopplerChannel, 1 > mChannels;
    s32 mChannelCount;
    f32 mVolume;
    f32 mPan;
    f32 mDolby;
    // How hidden the sound is now, what it goes to, and the frames until the way to it is tried again.
    f32 mOcclusion;
    f32 mOcclusionTarget;
    s32 mOcclusionWait;
    bool mIsResetting;
};
