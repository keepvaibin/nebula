#include "Game/LiveActor/MirrorCamera.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Render/ModelData.hpp"
#include <nebula_geometry.hpp>
#include "Game/Camera/CameraContext.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaViewport.hpp"
#include "Game/Render/ObliqueClip.hpp"

MirrorCamera::MirrorCamera(const char* pName) : NameObj(pName), mMirrorPos(0.0f, 0.0f, 0.0f), mMirrorNormal(0.0f, 1.0f, 0.0f), mPlaneD() {
    lumacore::setClass(this, lumacore::kClassId< MirrorCamera >);
    mViewMtx.identity();
    mModelTexMtx.identity();
}

void MirrorCamera::init(const TableIter& /*rIter*/) {
    MR::connectToScene(this, MR::MovementType_MirrorCamera, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_None);
}

void MirrorCamera::setMirrorMapInfo(const Vec3f& rNormal, const Vec3f& rPosition) {
    mMirrorNormal.set(rNormal);
    mMirrorPos.set(rPosition);
    mPlaneD = -NebulaVecDotProduct(mMirrorNormal, mMirrorPos);
}

void MirrorCamera::setMirrorMapInfo(ModelData* pModelData) {
    Vec3f position;
    Vec3f normal;
    const f32* pPositions = pModelData->getFirstPosition();
    position.set< f32 >(pPositions[0], pPositions[1], pPositions[2]);
    const f32* pNormals = pModelData->getFirstNormal();
    normal.set< f32 >(pNormals[0], pNormals[1], pNormals[2]);

    setMirrorMapInfo(normal, position);
}

void MirrorCamera::updateViewMtx() {
    Pos3f cameraInv;
    cameraInv.set(MR::getCameraInvViewMtx());
    Vec3f y;
    Vec3f z;
    Vec3f trans;
    cameraInv.getYDir(y);
    cameraInv.getZDir(z);
    cameraInv.getTrans(trans);
    y -= mMirrorNormal * (mMirrorNormal.dot(y) * 2.0f);
    z -= mMirrorNormal * (mMirrorNormal.dot(z) * 2.0f);
    Vec3f x = y.cross(z);
    trans -= mMirrorNormal * ((mMirrorNormal.dot(trans) + mPlaneD) * 2.0f);
    mViewMtx.setTR(x, y, z, trans);
    mViewMtx.invert(mViewMtx);
}

void MirrorCamera::updateModelTexMtx() {
    Proj3f mtx = MR::getCameraProjectionMtx();
    mtx[2][0] = 0.0f;
    mtx[2][1] = 0.0f;
    mtx[2][2] = -1.0f;
    mtx[2][3] = 0.0f;
    mtx[3][0] = 0.0f;
    mtx[3][1] = 0.0f;
    mtx[3][2] = 0.0f;
    mtx[3][3] = 1.0f;
    if (luma::viewport::lensShifted()) {
        // The mirrored picture is drawn with its shift across turned about (GameScene::drawMirror): its camera's x is.
        mtx[0][2] += 2.0f * CameraContext::sViewShiftX;
    }
    MR::multMtx(mModelTexMtx.mMtx, mViewMtx.mMtx, mtx);
}

void MirrorCamera::calcClipPlaneEye(f32 pPlane[4]) const {
    Pos3f eyeToWorld;
    eyeToWorld.invert(mViewMtx);
    const f32 world[4] = {mMirrorNormal.x, mMirrorNormal.y, mMirrorNormal.z, mPlaneD + cMirrorClipSlack};
    ObliqueClip::planeToEye(eyeToWorld.mMtx, world, pPlane);
}

f32 MirrorCamera::getDistance(const Vec3f& rPosition) const {
    return mMirrorNormal.dot(rPosition) - mMirrorNormal.dot(mMirrorPos);
}

namespace MR {
    MirrorCamera* getMirrorCamera() {
        return MR::getSceneObj< MirrorCamera >(SceneObj_MirrorCamera);
    }

    f32 getDistanceToMirror(const Vec3f& rVec) {
        return getMirrorCamera()->getDistance(rVec);
    }
};  // namespace MR

void MirrorCamera::movement() {
    if (MR::isPlayerInAreaObj("MirrorArea")) {
        updateViewMtx();
        updateModelTexMtx();
    }
}
