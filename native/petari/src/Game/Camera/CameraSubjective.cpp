#include "Game/Camera/CameraSubjective.hpp"
#include "Game/Camera/CameraLocalUtil.hpp"
#include "Game/Camera/CameraTargetObj.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/System/CameraFrame.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const f32 sDistance = 200.0f;
    const f32 sHeight = 120.0f;
};  // namespace

CameraSubjective::CameraSubjective(const char* pName) : Camera(pName), mAngleVel(0.0f, 0.0f), mAngle(0.0f, 0.0f) {
    lumacore::setClass(this, lumacore::kClassId< CameraSubjective >);
    mMtx.identity();
}

void CameraSubjective::reset() {
    mAngle.zero();

    CameraLocalUtil::setPos(this, CameraLocalUtil::getTarget(this)->getPosition() + CameraLocalUtil::getTarget(this)->getUpVec() * ::sHeight);

    mMtx.setXDir(CameraLocalUtil::getTarget(this)->getSideVec());
    mMtx.setYDir(CameraLocalUtil::getTarget(this)->getUpVec());
    mMtx.setZDir(CameraLocalUtil::getTarget(this)->getFrontVec());
    mMtx.setTrans(Vec3f(0.0f, 0.0f, 0.0f));

    mAngleVel.zero();
}

CameraTargetObj* CameraSubjective::calc() {
    // A1.6: the host's stick (its deadzone taken once), a symmetric turn and a pitch of +-85 degrees (NebulaCameraFrame).
    f32 angle[2] = {mAngle.x, mAngle.y};
    f32 rate[2] = {mAngleVel.x, mAngleVel.y};
    NebulaCameraFrame::lookStep(MR::getMoveStickX(PLAYER_1), MR::getMoveStickY(PLAYER_1), angle, rate);
    mAngle.set(angle[0], angle[1]);
    mAngleVel.set(rate[0], rate[1]);

    Pos3f rotX;
    rotX.makeRotate(Vec3f(1.0f, 0.0f, 0.0f), mAngle.x * MR::pi() / 180.0f);
    Pos3f rotY;
    rotY.makeRotate(Vec3f(0.0f, 1.0f, 0.0f), mAngle.y * MR::pi() / 180.0f);

    Pos3f rot;
    rot.concat(mMtx, rotY);
    rot.concat(rotX);

    Vec3f front;
    rot.getZDir(front);
    front.scale(-::sDistance);
    Vec3f up;
    rot.getYDir(up);

    CameraLocalUtil::setWatchPos(this, CameraLocalUtil::getPos(this) - front);
    CameraLocalUtil::setUpVec(this, up);
    CameraLocalUtil::setWatchUpVec(this, CameraLocalUtil::getTarget(this)->getUpVec());

    return CameraLocalUtil::getTarget(this);
}
