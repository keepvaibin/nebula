#pragma once

#include <nebula_geometry.hpp>

class PointerInfo {
public:
    PointerInfo();

    Vec2f mPos;
    bool mInScreen;
    f32 mViewDistZ;
};

class StarPointerController {
public:
    StarPointerController();

    bool isOutScreenLong() const;
    void initAndSetPort(s32);
    // isQueried: the scene is asked for the point under the pointer this step (StarPointerDirector::update).
    void movement(bool isQueried);
    void updateWorldPos(bool isQueried);
    void storePastPointingData();
    void calcPastPointingPosOnScreen(Vec2f*, s32) const;
    void updatePointerInfo();
    void updateAdditionalInfo();

    void forcePointerOut();

    f32 calcViewDistanceZ(const Vec3f&, MtxPtr);

    bool isInScreen() const {
        return mPastInfo.mInScreen;
    }

    f32 getViewDistZ() const {
        return mPastInfo.mViewDistZ;
    }

    s32 mPadChannel;
    PointerInfo mPastInfo;
    PointerInfo mInfo;
    Vec2f mScreenPos;  // the screen position before this step's
    s32 mOutScreenTime;
    Vec2f mNextPastPosition;  // the pointer's last point on the screen, when mNextPastPointNum is 1
    s32 mNextPastPointNum;    // 0 or 1: the input keeps one (InputPointer::getEnablePastCount, P-208)
    f32 mScreenDist;
    // The pointer's speed and velocity for the game's rules, a step's move in the rules' space (StarPointerSpace.hpp):
    // the same whatever the screen's shape.
    f32 mScreenSpeed;
    Vec2f mScreenVel;
    // The same step's move in screen units, for geometry against other screen positions.
    Vec2f mScreenDelta;
    // The position now and the one before, in the rules' space.
    Vec2f mRulePos;
    Vec2f mPastRulePos;
    Vec3f mWorldVel;
    Vec3f mWorldPos;
};
