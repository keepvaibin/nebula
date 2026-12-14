#include "Game/LiveActor/MirrorActor.hpp"
#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/LiveActor/MirrorCamera.hpp"
#include <nebula_view_policy.h>
#include "Game/LiveActor/ModelManager.hpp"
#include "Game/NameObj/NameObjExecuteHolder.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include <nebula_geometry.hpp>
#include "Game/System/LumaCore.hpp"

MirrorActor::MirrorActor(LiveActor* pActor, const char* pName, const char* pArcName) : LiveActor(pName), mHost(pActor), mIsDisconnected() {
    lumacore::setClass(this, lumacore::kClassId< MirrorActor >);
    initModelManagerWithAnm(pArcName, nullptr, false);
}

void MirrorActor::init(const TableIter& /*rIter*/) {
    MR::connectToSceneMirrorMapObj(this);
    MR::copyJointAnimation(this, mHost);
    MR::syncMaterialAnimation(this, mHost);
    MR::invalidateClipping(this);

    Box3f box;
    MR::calcModelBoundingBox(&box, mHost);

    Vec3f center;
    center.lerp(box.f, box.i, 0.5f);
    mRadius = 0.5f * (box.f - box.i).length();
    mCenter = center;

    makeActorAppeared();
}

// The reflection is judged by what the mirror shows, never by the main camera's view of its host: the host's image
// (mirrored through the mirror's plane) in the draw volume. A host behind the camera, or past the screen's side, still
// shows in the ice when its image is in view; one clipped from running is held still there as it is in the scene.
bool MirrorActor::isSeenInMirror() const {
    if (!MR::isExistMirrorCamera()) {
        return !MR::isClipped(mHost);
    }
    const MirrorCamera* pCamera = MR::getMirrorCamera();
    const Vec3f center = getHostCenterPos();
    const float point[3] = {center.x, center.y, center.z};
    const float normal[3] = {pCamera->mMirrorNormal.x, pCamera->mMirrorNormal.y, pCamera->mMirrorNormal.z};
    float image[3];
    nebula_view::mirrorPoint(point, normal, -pCamera->mMirrorNormal.dot(pCamera->mMirrorPos), image);
    return !MR::getClippingJudge()->isJudgedToClipDraw(Vec3f(image[0], image[1], image[2]), mRadius);
}

void MirrorActor::movement() {
    if (MR::isDead(this) || MR::isDead(mHost) || !isSeenInMirror() || MR::isHiddenModel(mHost) || isHostInTheOtherSideOfMirror()) {
        if (!mIsDisconnected) {
            mIsDisconnected = true;

            if (!MR::isHiddenModel(this)) {
                MR::disconnectToDrawTemporarily(this);
            }
        }
    } else {
        if (mIsDisconnected) {
            mIsDisconnected = false;

            if (!MR::isHiddenModel(this)) {
                MR::connectToDrawTemporarily(this);
            }
        }

        LiveActor::movement();
    }
}

void MirrorActor::calcAnim() {
    MR::copyJointAnimation(this, mHost);
    MR::updateMaterial(this);
}

void MirrorActor::calcViewAndEntry() {
    mModelManager->calcView();
}

bool MirrorActor::isHostInTheOtherSideOfMirror() const {
    return MR::isExistMirrorCamera() && MR::getDistanceToMirror(getHostCenterPos()) < 0.0f;
}

Vec3f MirrorActor::getHostCenterPos() const {
    return mCenter + mHost->mPosition;
}
