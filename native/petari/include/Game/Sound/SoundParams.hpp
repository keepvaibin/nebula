#pragma once

#include <nebula_types.h>

// Where a sound is from the listener: in metres to the right, up and behind, and how much of what is between them hides it
// (0 nothing, 1 all). Words only: a player's link compares whole SoundParams (PlayerLink::setMgrSound).
struct SoundPlace {
    u32 mSet = 0;
    f32 mRight = 0.0f;
    f32 mUp = 0.0f;
    f32 mBehind = 0.0f;
    f32 mOcclusion = 0.0f;
};

// A sound's mix values as the game sets them and the sequencer combines them.
struct SoundParams {
    f32 mVolume = 1.0f;
    f32 mFxMix = 0.0f;
    f32 mPitch = 1.0f;
    f32 mPan = 0.5f;
    f32 mDolby = 0.0f;
    SoundPlace mPlace;

    void init() {
        mVolume = 1.0f;
        mPitch = 1.0f;
        mFxMix = 0.0f;
        mPan = 0.5f;
        mDolby = 0.0f;
        mPlace = SoundPlace();
    }

    // A place does not add up: b's, when it has one.
    void combine(const SoundParams& a, const SoundParams& b) {
        mVolume = a.mVolume * b.mVolume;
        mPitch = a.mPitch * b.mPitch;
        mFxMix = a.mFxMix + b.mFxMix;
        mPan = a.mPan + b.mPan - 0.5f;
        mDolby = a.mDolby + b.mDolby;
        mPlace = b.mPlace.mSet != 0 ? b.mPlace : a.mPlace;
    }
};
