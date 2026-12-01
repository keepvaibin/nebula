#pragma once

#include "Game/Util/NameIndex.hpp"

class CodeTable;
class Table;
class TableIter;
class Triangle;

// One attribute row of a collision's table (its .pa): the codes the game reads of a prism, made at load
// (CollisionCode::readCodes) and read by the prism's attribute (KCollisionServer::getCodes).
struct CollisionCodes {
    u32 mFloor;     // CollisionFloorCode
    u32 mWall;      // CollisionWallCode
    u32 mSound;     // CollisionSoundCode
    u32 mCamera;    // CollisionCameraCode
    u32 mCameraId;  // the row's camera_id; -1 for none (the column's all-ones value)
};

enum CollisionFloorCode {
    CollisionFloorCode_Normal,
    CollisionFloorCode_Death,
    CollisionFloorCode_Slip,
    CollisionFloorCode_NoSlip,
    CollisionFloorCode_DamageNormal,
    CollisionFloorCode_Ice,
    CollisionFloorCode_JumpLow,
    CollisionFloorCode_JumpMiddle,
    CollisionFloorCode_JumpHigh,
    CollisionFloorCode_Slider,
    CollisionFloorCode_DamageFire,
    CollisionFloorCode_JumpNormal,
    CollisionFloorCode_FireDance,
    CollisionFloorCode_Sand,
    CollisionFloorCode_Glass,
    CollisionFloorCode_DamageElectric,
    CollisionFloorCode_PullBack,
    CollisionFloorCode_Sink,
    CollisionFloorCode_SinkPoison,
    CollisionFloorCode_Slide,
    CollisionFloorCode_WaterBottomH,
    CollisionFloorCode_WaterBottomM,
    CollisionFloorCode_WaterBottomL,
    CollisionFloorCode_Wet,
    CollisionFloorCode_Needle,
    CollisionFloorCode_SinkDeath,
    CollisionFloorCode_Snow,
    CollisionFloorCode_RailMove,
    CollisionFloorCode_AreaMove,
    CollisionFloorCode_Press,
    CollisionFloorCode_NoStampSand,
    CollisionFloorCode_SinkDeathMud,
    CollisionFloorCode_Brake,
    CollisionFloorCode_GlassIce,
    CollisionFloorCode_JumpParasol,

    CollisionFloorCode_End,
};

enum CollisionWallCode {
    CollisionWallCode_Normal,
    CollisionWallCode_NotWallJump,
    CollisionWallCode_NotWallSlip,
    CollisionWallCode_NotGrab,
    CollisionWallCode_GhostThroughCode,
    CollisionWallCode_NotSideStep,
    CollisionWallCode_Rebound,
    CollisionWallCode_Fur,
    CollisionWallCode_NoAction,

    CollisionWallCode_End,
};

enum CollisionSoundCode {
    CollisionSoundCode_Null,
    CollisionSoundCode_Soil,
    CollisionSoundCode_Lawn,
    CollisionSoundCode_Stone,
    CollisionSoundCode_Marble,
    CollisionSoundCode_WoodThick,
    CollisionSoundCode_WoodThin,
    CollisionSoundCode_Metal,
    CollisionSoundCode_Snow,
    CollisionSoundCode_Ice,
    CollisionSoundCode_Shallow,
    CollisionSoundCode_Sand,
    CollisionSoundCode_Beach,
    CollisionSoundCode_Carpet,
    CollisionSoundCode_Mud,
    CollisionSoundCode_Honey,

    CollisionSoundCode_End,
};

enum CollisionCameraCode {
    CollisionCameraCode_NoThrough,
    CollisionCameraCode_Through,

    CollisionCameraCode_End,
};

class CollisionCode {
public:
    CollisionCode();

    // Every row of `rTable` as its codes into pCodes (the table's rows long), each column found once; a row with no
    // such column has the code 0 (the camera id -1).
    void readCodes(const Table& rTable, CollisionCodes* pCodes) const;
    // The codes of a prism with no attribute row (or none of a triangle with no prism).
    static const CollisionCodes cNoCodes;

    u32 getCameraID(const Triangle& rTriangle);
    void createFloorTable();
    void createWallTable();
    void createSoundTable();
    void createCameraTable();
    u32 getFloorCode(const Triangle& rTriangle) const;
    u32 getWallCode(const Triangle& rTriangle) const;
    u32 getSoundCode(const Triangle& rTriangle) const;
    u32 getCameraCode(const Triangle& rTriangle) const;

    CodeTable* mFloorTable;
    CodeTable* mWallTable;
    CodeTable* mSoundTable;
    CodeTable* mCameraTable;
};

class CodeTable {
public:
    CodeTable(u32 numMax);

    void add(const char* pName, u32 code);

    MR::NameIndex mIndex;  // a code's name to the code
};
