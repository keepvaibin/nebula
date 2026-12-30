#include "Game/System/LumaDisplay.hpp"
#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/LiveActor/ClippingDirector.hpp"
#include "Game/LiveActor/ReferenceVolume.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaViewport.hpp"
#include <luma_viewport.h>
#include <nebula_view_policy.h>
#include <math.h>

namespace {
    // Level 0's entry is unused: it ends at the camera's far Z.
    const f32 sFarClipDistance[ClippingJudge::cFarClipLevelNum] = {
        0.0f, 60000.0f, 50000.0f, 40000.0f, 30000.0f, 20000.0f, 10000.0f, 5000.0f,
    };
    // Objects closer than this in front of the camera do not run (the console's); the second while in first-person view.
    // Whether they are drawn is the draw volume's, by the camera's own near plane (nebula_view_policy.h).
    const f32 cNearClip = nebula_view::cRunNearClip;
    const f32 cNearClipSubjective = nebula_view::cRunNearClipSubjective;

    // svc.viewport: each open view's volumes beside the game camera's own, so nothing only a view can see is left out. A
    // view's sides are no narrower than the reference volume's and then a margin wider: a rig's camera moves on after
    // the step is judged. Not fields of the class, whose layout mods read.
    const f32 cViewMargin = 1.15f;
    u32 sViewCount;
    // Not a field either: the step's DRAW DISTANCE.
    bool sConsoleDistance;
    // svc.viewport's views and svc.display's cameras.
    const u32 cViewsMost = LUMA_VIEWPORTS_MOST + LUMA_DISPLAYS_MOST;
    Hex3f sViewRun[cViewsMost][ClippingJudge::cFarClipLevelNum];
    Hex3f sViewDraw[cViewsMost];
    PictureVolume sViewPicture[cViewsMost];

    bool viewRuns(const Vec3f& rPos, f32 radius, s32 level) {
        for (u32 i = 0; i < sViewCount; i++) {
            if (sViewRun[i][level].mayIntersectBall3(rPos, radius)) {
                return true;
            }
        }
        return false;
    }

    // A view's volumes per far level from the camera's matrix and the near rectangle's half `width` and `height` at
    // `nearClip`: every level shares the four side planes and the near plane; only the far plane differs.
    void buildVolumes(Hex3f* pVolumes, const Pos3f& rCameraMtx, f32 nearClip, f32 width, f32 height, f32 farZ) {
        Vec3f front;
        rCameraMtx.getZDir(front);
        Vec3f position;
        Vec3f bottomRight(width, -height, nearClip);
        Vec3f topRight(width, height, nearClip);
        Vec3f topLeft(-width, height, nearClip);
        Vec3f bottomLeft(-width, -height, nearClip);
        rCameraMtx.getTrans(position);
        rCameraMtx.mult(topRight, topRight);
        rCameraMtx.mult(topLeft, topLeft);
        rCameraMtx.mult(bottomLeft, bottomLeft);
        rCameraMtx.mult(bottomRight, bottomRight);

        Hex3f& rCamera = pVolumes[0];
        rCamera.mPlanes[3].set(position, topLeft, topRight);
        rCamera.mPlanes[1].set(position, topRight, bottomRight);
        rCamera.mPlanes[2].set(position, bottomRight, bottomLeft);
        rCamera.mPlanes[0].set(position, bottomLeft, topLeft);

        Vec3f planePosition;
        planePosition.scaleAdd(nearClip, front, position);
        rCamera.mPlanes[4].set(front, planePosition);

        Vec3f back;
        back.negate(front);
        for (s32 level = 0; level < ClippingJudge::cFarClipLevelNum; level++) {
            Hex3f& rVolume = pVolumes[level];
            if (level != 0) {
                for (s32 plane = 0; plane < 5; plane++) {
                    rVolume.mPlanes[plane] = rCamera.mPlanes[plane];
                }
            }

            planePosition.scaleAdd(level == 0 ? farZ : ::sFarClipDistance[level], front, position);
            rVolume.mPlanes[5].set(back, planePosition);
        }
    }
};  // namespace

ClippingJudge::ClippingJudge(const char* pName)
    : NameObj(pName), mFrustums(), mDrawFrustum(), mDrawNearClip(1.0f), mRunAll(false), mStep(0), mPicture(), mPictureBefore() {
    lumacore::setClass(this, lumacore::kClassId< ClippingJudge >);
    // Once a scene: the switch holds for the scene's length.
    mRunAll = NebulaHost::option(NEBULA_OPTION_RUN_ALL) != 0;
    ::sConsoleDistance = NebulaHost::option(NEBULA_OPTION_CONSOLE_DISTANCE) != 0;
}

bool ClippingJudge::isConsoleDistance() {
    return ::sConsoleDistance;
}

void ClippingJudge::movement() {
    mStep++;
    ::sConsoleDistance = NebulaHost::option(NEBULA_OPTION_CONSOLE_DISTANCE) != 0;
    calcViewingVolumes(MR::getFarZ());
}

bool ClippingJudge::isJudgedToClipFrustum(const Vec3f& rPos, f32 radius) const {
    return !mFrustums[0].mayIntersectBall3(rPos, radius) && !::viewRuns(rPos, radius, 0);
}

bool ClippingJudge::isJudgedToClipFrustum(const Vec3f& rPos, f32 radius, s32 farClipLevel) const {
    return !mFrustums[farClipLevel].mayIntersectBall3(rPos, radius) && !::viewRuns(rPos, radius, farClipLevel);
}

bool ClippingJudge::isJudgedUnseen(const Vec3f& rPos, f32 radius, s32 farClipLevel) const {
    return !mFrustums[farClipLevel].mayIntersectBall3(rPos, radius) && !::viewRuns(rPos, radius, farClipLevel);
}

bool ClippingJudge::isJudgedToClipDraw(const Vec3f& rPos, f32 radius) const {
    for (u32 i = 0; i < sViewCount; i++) {
        if (sViewDraw[i].mayIntersectBall3(rPos, radius)) {
            return false;
        }
    }
    return !mDrawFrustum.mayIntersectBall3(rPos, radius);
}

bool ClippingJudge::isOutOfPicture(const Vec3f& rPos, f32 radius) const {
    for (u32 i = 0; i < sViewCount; i++) {
        if (!sViewPicture[i].isOutside(rPos, radius)) {
            return false;
        }
    }
    return mPicture.isOutside(rPos, radius) && mPictureBefore.isOutside(rPos, radius);
}

// The run volumes: the camera's matrix and its own field of view with the reference volume's size, never the window's
// aspect (the picture widens the view only below 4:3, which the reference's height holds).
void ClippingJudge::calcViewingVolumes(f32 farZ) {
    f32 nearClip = ::cNearClip;
    if (MR::isSubjectiveCameraOnForObjClipping()) {
        nearClip = ::cNearClipSubjective;
    }
    if (!(nearClip > 1.0f)) {
        nearClip = 1.0f;
    }

    Pos3f cameraMtx;
    cameraMtx.setPositionFromLookAt(MR::getCameraViewMtx());
    f32 across = 0.0f;
    f32 up = 0.0f;
    ReferenceVolume::tangents(MR::getFovy(), &across, &up);
    ::buildVolumes(mFrustums, cameraMtx, nearClip, nearClip * across, nearClip * up, farZ);
    // The draw volume: the same sides and far Z, the camera's own near plane.
    mDrawNearClip = nebula_view::drawNearClip(MR::getNearZ());
    Hex3f drawLevels[cFarClipLevelNum];
    ::buildVolumes(drawLevels, cameraMtx, mDrawNearClip, mDrawNearClip * across, mDrawNearClip * up, farZ);
    mDrawFrustum = drawLevels[0];
    // The picture on this window; a scene's first step has none before it.
    mPictureBefore = mPicture;
    ReferenceVolume::pictureTangents(MR::getFovy(), MR::getAspect(), &across, &up);
    mPicture.make(cameraMtx, across, up, mDrawNearClip, farZ);
    if (mStep == 1) {
        mPictureBefore = mPicture;
    }
    sViewCount = 0;
    if (luma::viewport::on() || luma::display::cameras()) {
        luma::viewport::ClipView views[LUMA_VIEWPORTS_MOST + LUMA_DISPLAYS_MOST];
        u32 count = luma::viewport::clipViews(views, LUMA_VIEWPORTS_MOST);
        count += luma::display::clipViews(views + count, LUMA_DISPLAYS_MOST);  // svc.display's cameras
        for (u32 i = 0; i < count; i++) {
            const f32 half = tanf(views[i].fovY * (3.14159265358979f / 360.0f));
            ReferenceVolume::tangents(views[i].fovY, &across, &up);
            across = (half * views[i].aspect > across ? half * views[i].aspect : across) * ::cViewMargin;
            up = (half > up ? half : up) * ::cViewMargin;
            Pos3f viewMtx;
            viewMtx.setPositionFromLookAt(views[i].view);
            ::buildVolumes(sViewRun[i], viewMtx, nearClip, nearClip * across, nearClip * up, farZ);
            ::buildVolumes(drawLevels, viewMtx, mDrawNearClip, mDrawNearClip * across, mDrawNearClip * up, farZ);
            sViewDraw[i] = drawLevels[0];
            sViewPicture[i].make(viewMtx, across, up, mDrawNearClip, farZ);
        }
        sViewCount = count;
    }
}

namespace MR {
    ClippingJudge* getClippingJudge() {
        return getClippingDirector()->mJudge;
    }
};  // namespace MR
