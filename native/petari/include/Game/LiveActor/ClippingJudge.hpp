#pragma once

#include "Game/LiveActor/PictureVolume.hpp"
#include "Game/NameObj/NameObj.hpp"
#include <nebula_geometry.hpp>

/// @brief The run volume per far clip level, remade each step: the camera's place and direction with the size of
/// ReferenceVolume (as wide as the widest picture offered and as tall as the tallest), the same on every screen, so what
/// runs and what every rule judges seen never follows the window's shape (P-191 (b), P-243). Level 0 ends at the
/// camera's far Z; the others at fixed distances (setClippingFar50m and its kin pick them). Its near clip is the console's
/// (nebula_view_policy.h cRunNearClip). Whether a clipped actor is still drawn is judged by the draw volume apart: the
/// same sides and far Z with the camera's own near plane (MR::getNearZ), so what stands nearer than the run volume's
/// near clip is drawn while it is held still, never cut away (simulation clipping split from render visibility). What is
/// drawn is culled by each picture's own view in the renderer. With G5's test switch on (NEBULA_OPTION_RUN_ALL) no
/// holder clips an actor by it and every actor runs; the volume then answers only "seen".
class ClippingJudge : public NameObj {
public:
    static const s32 cFarClipLevelNum = 8;

    ClippingJudge(const char*);

    virtual void movement() override;

    bool isJudgedToClipFrustum(const Vec3f& rPos, f32 radius) const;
    bool isJudgedToClipFrustum(const Vec3f& rPos, f32 radius, s32 farClipLevel) const;
    // Unseen: the ball is outside the volume of the level (the rules' "seen", G5): the run volume, one test.
    bool isJudgedUnseen(const Vec3f& rPos, f32 radius, s32 farClipLevel) const;
    // Outside the draw volume (the camera's near plane, level 0's far Z): a clipped actor is not drawn.
    bool isJudgedToClipDraw(const Vec3f& rPos, f32 radius) const;
    // No part of the ball is on the player's own screen, in this step and in the one before (the pictures between two steps
    // are drawn from cameras between theirs): for a rule that waits to change a thing unseen.
    bool isOutOfPicture(const Vec3f& rPos, f32 radius) const;
    // The draw volume's near clip this step (nebula_view_policy.h drawNearClip of MR::getNearZ).
    f32 getDrawNearClip() const {
        return mDrawNearClip;
    }

    // The DRAW DISTANCE setting's Original (NEBULA_OPTION_CONSOLE_DISTANCE), as read this step: nothing past an actor's
    // distance is drawn. Read once a step for all actors.
    static bool isConsoleDistance();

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
    Hex3f mDrawFrustum;
    f32 mDrawNearClip;
    bool mRunAll;
    u32 mStep;
    PictureVolume mPicture;
    PictureVolume mPictureBefore;  // the step before's
};

namespace MR {
    ClippingJudge* getClippingJudge();
};  // namespace MR
