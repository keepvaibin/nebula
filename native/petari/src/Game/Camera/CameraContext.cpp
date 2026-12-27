#include "Game/Camera/CameraContext.hpp"
#include "Game/System/DisplayShape.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SystemUtil.hpp"

#include <cmath>
#include "Game/System/LumaCore.hpp"

f32 CameraContext::sViewAspect = 0.0f;
bool CameraContext::sViewDraws = false;
f32 CameraContext::sViewShiftX = 0.0f;
f32 CameraContext::sViewShiftY = 0.0f;

CameraContext::CameraContext() : NameObj("カメラコンテキスト") {
    lumacore::setClass(this, lumacore::kClassId< CameraContext >);
    initParams();
}

void CameraContext::initParams() {
    mView.setPositionFromLookAt(Vec3f(0.0f, 0.0f, 3000.0f), Vec3f(0.0f, 1.0f, 0.0f), Vec3f(0.0f, 0.0f, 0.0f));

    mViewInv.set(mView);
    mViewInv.invert(mViewInv);

    mFovy = 45.0f;
    mNearZ = 100.0f;
    mFarZ = 800000.0f;

    mShakeOffset.zero();

    updateProjectionMtx();
}

const Pos3f& CameraContext::getViewMtx() const {
    return mView;
}

const Pos3f& CameraContext::getInvViewMtx() const {
    return mViewInv;
}

f32 CameraContext::getAspect() const {
    if (sViewAspect > 0.0f) {
        return sViewAspect;
    }
    return MR::getScreenAspect();
}

// The vertical field of view the picture is drawn with (DisplayShape::drawnFovy): the camera's from 16:9 on (the view
// widens); on a narrower picture widened by the display's vertical fit, so the view keeps 16:9's width and grows taller by the
// same number the layouts' canvas does, and a 3D place and the 2D over it agree on every shape. What projects as the picture does (particles, clipping, blur, the pointer) uses it; the cameras' own framing keeps mFovy.
f32 CameraContext::getRenderFovy() const {
    if (sViewAspect > 0.0f) {
        return mFovy;
    }
    return DisplayShape::drawnFovy(mFovy, MR::getDisplay());
}

void CameraContext::setViewMtx(const Pos3f& rMtx) {
    mView.set(rMtx);
    mViewInv.invert(rMtx);
}

void CameraContext::setNearZ(f32 near) {
    mNearZ = near;
    updateProjectionMtx();
}

void CameraContext::setFovy(f32 fovy) {
    mFovy = fovy;
    updateProjectionMtx();
}

void CameraContext::setShakeOffset(f32 x, f32 y) {
    mShakeOffset.set(x, y);
    updateProjectionMtx();
}

void CameraContext::updateProjectionMtx() {
    mProjection.makePerspective(getRenderFovy(), getAspect(), mNearZ, mFarZ);

    Proj3f trans;
    trans.makeTrans(mShakeOffset.x + sViewShiftX, mShakeOffset.y + sViewShiftY);

    mProjection.concat(trans, mProjection);
}
