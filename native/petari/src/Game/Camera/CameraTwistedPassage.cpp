#include "Game/Camera/CameraTwistedPassage.hpp"
#include "Game/System/CameraFrame.hpp"
#include "Game/Camera/CameraParamChunk.hpp"
#include "Game/Camera/CameraDirector.hpp"
#include "Game/Camera/CameraLocalUtil.hpp"
#include "Game/Camera/CameraRailHolder.hpp"
#include "Game/Camera/CameraTargetObj.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/System/LumaCore.hpp"

namespace {
    const f32 sUpVecBlend = 0.97f;
};  // namespace

CameraTwistedPassage::CameraTwistedPassage(const char* pName) : Camera(pName), mRailRider(), mDistMin(500.0f), mDistMax(1300.0f), mIsReversed() {
    lumacore::setClass(this, lumacore::kClassId< CameraTwistedPassage >);
}

void CameraTwistedPassage::reset() {
    CameraLocalUtil::setPos(this, CameraLocalUtil::getPos(mCameraMan));
    CameraLocalUtil::setWatchPos(this, CameraLocalUtil::getWatchPos(mCameraMan));
    CameraLocalUtil::setUpVecAndWatchUpVec(this, -CameraLocalUtil::getTarget(this)->getGravityVector());

    if (mRailRider != nullptr) {
        initStartPos();
    }
}

CameraTargetObj* CameraTwistedPassage::calc() {
    if (mRailRider == nullptr) {
        return nullptr;
    }

    CameraTargetObj* target = CameraLocalUtil::getTarget(this);
    Vec3f watchPos;
    CameraLocalUtil::makeWatchPoint(&watchPos, this, target, 0.1f / 15.0f);
    CameraLocalUtil::setWatchPos(this, watchPos);

    f32 nearCoord = calcNearestCoord(target->getPosition());
    f32 coord = mRailRider->mCoord;

    if (mIsReversed) {
        if (coord - nearCoord < mDistMin) {
            coord = nearCoord + mDistMin;
        } else if (coord - nearCoord > mDistMax) {
            coord = nearCoord + mDistMax;
        }
    } else {
        if (nearCoord - coord < mDistMin) {
            coord = nearCoord - mDistMin;
        } else if (nearCoord - coord > mDistMax) {
            coord = nearCoord - mDistMax;
        }
    }

    if (mRailRider->isLoop()) {
        while (coord >= mRailRider->getTotalLength()) {
            coord -= mRailRider->getTotalLength();
        }

        while (coord < 0.0f) {
            coord += mRailRider->getTotalLength();
        }
    } else {
        coord = MR::clamp(coord, 0.0f, mRailRider->getTotalLength());
    }

    f32 speed = coord - mRailRider->mCoord;

    if (speed >= 0.0f) {
        mRailRider->setSpeed(speed);
        mRailRider->move();
    } else {
        mRailRider->reverse();
        mRailRider->setSpeed(-speed);
        mRailRider->move();
        mRailRider->reverse();
    }

    CameraLocalUtil::setPos(this, mRailRider->mCurPos);
    Vec3f up = CameraLocalUtil::getUpVec(this) * ::sUpVecBlend - target->getGravityVector() * (1.0f - ::sUpVecBlend);
    CameraLocalUtil::setUpVecAndWatchUpVec(this, up);

    return target;
}

void CameraTwistedPassage::setParam(s32 zoneId, s32 railId, f32 distMin, f32 distMax) {
    mRailRider = MR::getCameraDirector()->mRailHolder->getRider(zoneId, railId);
    mDistMin = distMin;
    mDistMax = distMax;
}

void CameraTwistedPassage::setParamFromChunk(const CameraParamChunk* pChunk) {
    setParam(pChunk->getZoneID(), pChunk->mGeneralParam->mNum1, pChunk->mGeneralParam->mAxis.x, pChunk->mGeneralParam->mAxis.y);
}

void CameraTwistedPassage::initStartPos() {
    mRailRider->moveToNearestPos(CameraLocalUtil::getTarget(this)->getPosition());
    if (mRailRider->mCoord < mRailRider->calcNearestPos(CameraLocalUtil::getPos(this))) {
        mIsReversed = true;
    } else {
        mIsReversed = false;
    }
}

// The chord behind the rail's nearest point, then the one ahead, each only where the point projects within it (A1.6:
// the console tested each with || where it meant &&, so every coordinate passed the first test, the chord ahead was never
// tried and a projection far past the chord's end moved the camera along the rail by that much).
f32 CameraTwistedPassage::calcNearestCoord(const Vec3f& rPos) const {
    return NebulaCameraFrame::nearestRailCoord(mRailRider->calcNearestPos(rPos), 110.0f,
                                               [&](f32 coordA, f32 coordB) { return calcNearestCoordBetweenTwoRailCoord(coordA, coordB, rPos); });
}

f32 CameraTwistedPassage::calcNearestCoordBetweenTwoRailCoord(f32 coordA, f32 coordB, const Vec3f& rPos) const {
    Vec3f posA;
    mRailRider->calcPosAtCoord(&posA, coordA);
    Vec3f posB;
    mRailRider->calcPosAtCoord(&posB, coordB);

    Vec3f diff = posB - posA;
    f32 dist = diff.length();
    MR::normalizeOrZero(&diff);
    f32 dot = diff.dot(rPos - posA);
    return coordA + (coordB - coordA) * (dot / dist);
}
