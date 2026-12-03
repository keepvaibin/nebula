#pragma once

#include "Game/Screen/ImageEffectBase.hpp"

class BloomEffect : public ImageEffectBase {
public:
    BloomEffect(const char* pName);

    virtual ~BloomEffect() override {
    }

    void preDraw() const;
    void postDraw() const;
    u8 getIntensity1Default() const;
    u8 getIntensity2Default() const;
    bool isForEachModel() const;
    void initDraw() const;

    // As eased (ImageEffectState): the intensity and threshold in the authored 8-bit units, the tap weights 0-1.
    f32 mBloomIntensity;
    f32 mIntensity1;
    f32 mIntensity2;
    f32 mThreshold;
};
