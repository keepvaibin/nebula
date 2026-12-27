#pragma once

#include "Game/NameObj/NameObj.hpp"

// A camera jump's steps (F6): MR::overlayWithPreviousScreen and the director's forced interpolation-free changes. The
// console hid them under a captured frame held over the screen for the request's step and `frames` more, the world frozen
// under the HUD. Each of those steps is a camera cut instead (MotionSignal::cameraCut): the renderer blends nothing across
// a snap made in any of them, and the world keeps moving. Only the step before the camera's own cut and that cut's
// step have no picture: the one before them stays (CutHold.hpp).
class CameraCover : public NameObj {
public:
    CameraCover(const char*);

    virtual void movement() override;

    void cover(u32 frames);

    // The cut steps still to state, this one included.
    u32 mCutStepsLeft;
    bool mIsCoverRequested;
    u32 mCoverFrames;
};
