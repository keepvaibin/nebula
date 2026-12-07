#pragma once

#include <nebula_geometry.hpp>
#include <NebulaGpu.h>
#include <nebula_math.h>
#include "Game/Render/FrameList.hpp"
#include "Game/Util/NameIndex.hpp"

struct LightInfo {
    NebulaColor8 mColor;
    Vec mPos;
    bool mIsFollowCamera;
};

struct LightInfoCoin {
    LightInfo base;
    NebulaColor8 mSpecularColor;
    f32 mShininess;
    // The light records made from the values above when they are set (LightFunction::recordLightInfoCoin): the base
    // light, the shine.
    mutable Frame::LightRecord mRecords[2];
};

struct ActorLightInfo {
    LightInfo mInfo0;
    LightInfo mInfo1;
    u8 mAlpha2;
    NebulaColor8 mColor;
    // The light records made from the values above when they are set (LightFunction::recordActorLightInfo): lights 0
    // and 1, the alpha light. A copy of the values takes their records with them.
    mutable Frame::LightRecord mRecords[3];
};

struct AreaLightInfo {
    const char* mAreaLightName;
    s32 mInterpolate;
    ActorLightInfo mPlayerLight;
    ActorLightInfo mStrongLight;
    ActorLightInfo mWeakLight;
    ActorLightInfo mPlanetLight;
};

class LightDataHolder {
public:
    LightDataHolder();

    void initLightData();

    AreaLightInfo* findAreaLight(const char*) const;
    const char* getDefaultAreaLightName() const;
    s32 getDefaultStepInterpolate() const;

    inline AreaLightInfo* getLightInfo(s32 idx) const {
        return &mLights[idx];
    }

    s32 mLightCount;
    AreaLightInfo* mLights;
    LightInfoCoin mCoinLight;
    MR::NameIndex mIndex;  // area light name -> index in mLights, the first of a name
};
