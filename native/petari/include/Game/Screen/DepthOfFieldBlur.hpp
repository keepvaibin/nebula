#pragma once

#include "Game/Screen/ImageEffectBase.hpp"
#include "Game/Render/TypedDraw.hpp"

class GameTexture;

class DepthOfFieldBlur : public ImageEffectBase {
public:
    /// @brief Creates a new `DepthOfFieldBlur`.
    /// @param pName A pointer to the null-terminated name of the object.
    DepthOfFieldBlur(const char* pName);

    /// @brief Draws the `DepthOfFieldBlur` to the screen.
    virtual void draw() const override;

    void createBlurTexture() const;
    void drawFinal() const;

    GameTexture* mFrameKey;       // the frame, in the blur source's pass
    GameTexture* mFrameDepthKey;  // its depth at full precision (Frame::copyDepth)
    GameTexture* mQuarterTexture;  // quarter-size frame; the blur result
    GameTexture* mQuarter;  // the blur's source
    GameTexture* mBlurScratch;
    f32 mIntensity;
    s32 mBlurMaxDist;
    s32 mBlurMinDist;
};
