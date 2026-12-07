#pragma once

#include "Game/NameObj/NameObj.hpp"
#include <nebula_geometry.hpp>

/// @brief The run volume per far clip level, remade each step: the camera's place and direction with the size of
/// ReferenceVolume (as wide as the widest picture offered and as tall as the tallest), the same on every screen, so what
/// runs and what every rule judges seen never follows the window's shape (P-191 (b), P-243). Level 0 ends at the
/// camera's far Z; the others at fixed distances (setClippingFar50m and its kin pick them). What is drawn is culled by
/// each picture's own view in the renderer. With G5's test switch on (NEBULA_OPTION_RUN_ALL) no holder clips an actor
/// by it and every actor runs; the volume then answers only "seen".
class ClippingJudge : public NameObj {
public:
    static const s32 cFarClipLevelNum = 8;

    ClippingJudge(const char*);

    virtual void movement() override;

    bool isJudgedToClipFrustum(const Vec3f& rPos, f32 radius) const;
    bool isJudgedToClipFrustum(const Vec3f& rPos, f32 radius, s32 farClipLevel) const;
    // Unseen: the ball is outside the volume of the level (the rules' "seen", G5): the run volume, one test.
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
    bool mRunAll;
    u32 mStep;
};

namespace MR {
    ClippingJudge* getClippingJudge();
};  // namespace MR
