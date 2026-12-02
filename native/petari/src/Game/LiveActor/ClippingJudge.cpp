#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/LiveActor/ClippingDirector.hpp"
#include "Game/LiveActor/ReferenceVolume.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    // Level 0's entry is unused: it ends at the camera's far Z.
    const f32 sFarClipDistance[ClippingJudge::cFarClipLevelNum] = {
        0.0f, 60000.0f, 50000.0f, 40000.0f, 30000.0f, 20000.0f, 10000.0f, 5000.0f,
    };
    // Objects closer than this in front of the camera are not drawn or run; the second while in first-person view.
    const f32 cNearClip = 500.0f;
    const f32 cNearClipSubjective = 100.0f;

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

ClippingJudge::ClippingJudge(const char* pName) : NameObj(pName), mFrustums(), mSeenFrustums(), mRunAll(false), mStep(0) {
    lumacore::setClass(this, lumacore::kClassId< ClippingJudge >);
    // Once a scene: the switch holds for the scene's length.
    mRunAll = NebulaHost::option(NEBULA_OPTION_RUN_ALL) != 0;
}

void ClippingJudge::movement() {
    mStep++;
    calcViewingVolumes(MR::getFarZ());
}

bool ClippingJudge::isJudgedToClipFrustum(const Vec3f& rPos, f32 radius) const {
    return !mFrustums[0].mayIntersectBall3(rPos, radius);
}

bool ClippingJudge::isJudgedToClipFrustum(const Vec3f& rPos, f32 radius, s32 farClipLevel) const {
    return !mFrustums[farClipLevel].mayIntersectBall3(rPos, radius);
}

bool ClippingJudge::isJudgedUnseen(const Vec3f& rPos, f32 radius, s32 farClipLevel) const {
    return !(mRunAll ? mSeenFrustums : mFrustums)[farClipLevel].mayIntersectBall3(rPos, radius);
}

// The picture's volumes and, with the switch on, the reference volumes the rules' "seen" asks.
void ClippingJudge::calcViewingVolumes(f32 farZ) {
    f32 nearClip = ::cNearClip;
    if (MR::isSubjectiveCameraOnForObjClipping()) {
        nearClip = ::cNearClipSubjective;
    }
    if (!(nearClip > 1.0f)) {
        nearClip = 1.0f;
    }

    f32 aspect = MR::getAspect();
    f32 fovy = MR::getRenderFovy();
    Pos3f cameraMtx;
    cameraMtx.setPositionFromLookAt(MR::getCameraViewMtx());
    f32 height = nearClip * static_cast< f32 >(tan(fovy * (FloatUtil::PI() / 360.0f)));
    f32 width = aspect * height;
    ::buildVolumes(mFrustums, cameraMtx, nearClip, width, height, farZ);

    if (mRunAll) {
        // The camera's own field of view (the picture widens it only below 4:3, which the reference's size holds).
        f32 across = 0.0f;
        f32 up = 0.0f;
        ReferenceVolume::tangents(MR::getFovy(), &across, &up);
        ::buildVolumes(mSeenFrustums, cameraMtx, nearClip, nearClip * across, nearClip * up, farZ);
    }
}

namespace MR {
    ClippingJudge* getClippingJudge() {
        return getClippingDirector()->mJudge;
    }
};  // namespace MR
