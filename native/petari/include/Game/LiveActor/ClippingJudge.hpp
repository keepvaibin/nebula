#pragma once

#include "Game/NameObj/NameObj.hpp"
#include <nebula_geometry.hpp>

/// @brief The camera's viewing volume per far clip level, remade each frame. Level 0 ends at the camera's far Z; the
/// others at fixed distances (setClippingFar50m and its kin pick them). Beside it the reference volumes the rules ask
/// "is it seen" of (G5): with the switch on (NEBULA_OPTION_RUN_ALL) the camera's place and direction with the size of
/// ReferenceVolume, the same on every screen; with it off the picture's own, as before.
class ClippingJudge : public NameObj {
public:
    static const s32 cFarClipLevelNum = 8;

    ClippingJudge(const char*);

    virtual void movement() override;

    bool isJudgedToClipFrustum(const Vec3f& rPos, f32 radius) const;
    bool isJudgedToClipFrustum(const Vec3f& rPos, f32 radius, s32 farClipLevel) const;
    // Unseen: the ball is outside the reference volume of the level (the rules' "seen", G5).
    bool isJudgedUnseen(const Vec3f& rPos, f32 radius, s32 farClipLevel) const;

    bool isRunAll() const {
        return mRunAll;
    }
    // The steps judged: a per-actor answer made in a step is kept for that step.
    u32 getStep() const {
        return mStep;
    }

private:
    void calcViewingVolumes(f32 farZ);

    Hex3f mFrustums[cFarClipLevelNum];
    Hex3f mSeenFrustums[cFarClipLevelNum];  // made only with the switch on
    bool mRunAll;
    u32 mStep;
};

namespace MR {
    ClippingJudge* getClippingJudge();
};  // namespace MR
