#include "Game/Map/CollisionCode.hpp"
#include "Game/Map/HitInfo.hpp"
#include "Game/Util/Table.hpp"

const CollisionCodes CollisionCode::cNoCodes = {0, 0, 0, 0, static_cast< u32 >(-1)};

namespace {
    // A code column of rTable: its index (-1 when the table has none) and whether its cells are names.
    struct CodeColumn {
        s32 mIndex;
        bool mIsName;
    };

    CodeColumn findCodeColumn(const Table& rTable, const char* pName) {
        const s32 index = rTable.searchItemInfo(pName);
        return {index, index >= 0 && rTable.mData->columns()[index].mKind == TableKind_Text};
    }

    // Row `row`'s code in the column: a name through pCodeTable (0 for a name it does not know), else the number.
    u32 readCode(const Table& rTable, s32 row, const CodeColumn& rColumn, const CodeTable* pCodeTable) {
        if (rColumn.mIndex < 0) {
            return 0;
        }
        if (rColumn.mIsName) {
            const char* pCode = nullptr;
            rTable.getValueFast(row, rColumn.mIndex, &pCode);
            const u32 code = pCodeTable->mIndex.find(pCode);
            return code == MR::NameIndex::cNoValue ? 0 : code;
        }
        u32 code = 0;
        return rTable.getValueFast(row, rColumn.mIndex, &code) ? code : 0;
    }
}  // namespace

CollisionCode::CollisionCode() : mFloorTable(), mWallTable(), mSoundTable(), mCameraTable() {
    createFloorTable();
    createWallTable();
    createSoundTable();
    createCameraTable();
}

CodeTable::CodeTable(u32 numMax) : mIndex(numMax) {
}

void CodeTable::add(const char* pName, u32 code) {
    mIndex.add(pName, code);
}

void CollisionCode::createFloorTable() {
    mFloorTable = new CodeTable(CollisionFloorCode_End);
    mFloorTable->add("Normal", CollisionFloorCode_Normal);
    mFloorTable->add("Death", CollisionFloorCode_Death);
    mFloorTable->add("Slip", CollisionFloorCode_Slip);
    mFloorTable->add("NoSlip", CollisionFloorCode_NoSlip);
    mFloorTable->add("DamageNormal", CollisionFloorCode_DamageNormal);
    mFloorTable->add("Ice", CollisionFloorCode_Ice);
    mFloorTable->add("JumpLow", CollisionFloorCode_JumpLow);
    mFloorTable->add("JumpMiddle", CollisionFloorCode_JumpMiddle);
    mFloorTable->add("JumpHigh", CollisionFloorCode_JumpHigh);
    mFloorTable->add("Slider", CollisionFloorCode_Slider);
    mFloorTable->add("DamageFire", CollisionFloorCode_DamageFire);
    mFloorTable->add("JumpNormal", CollisionFloorCode_JumpNormal);
    mFloorTable->add("FireDance", CollisionFloorCode_FireDance);
    mFloorTable->add("Sand", CollisionFloorCode_Sand);
    mFloorTable->add("Glass", CollisionFloorCode_Glass);
    mFloorTable->add("DamageElectric", CollisionFloorCode_DamageElectric);
    mFloorTable->add("PullBack", CollisionFloorCode_PullBack);
    mFloorTable->add("Sink", CollisionFloorCode_Sink);
    mFloorTable->add("SinkPoison", CollisionFloorCode_SinkPoison);
    mFloorTable->add("Slide", CollisionFloorCode_Slide);
    mFloorTable->add("WaterBottomH", CollisionFloorCode_WaterBottomH);
    mFloorTable->add("WaterBottomM", CollisionFloorCode_WaterBottomM);
    mFloorTable->add("WaterBottomL", CollisionFloorCode_WaterBottomL);
    mFloorTable->add("Wet", CollisionFloorCode_Wet);
    mFloorTable->add("Needle", CollisionFloorCode_Needle);
    mFloorTable->add("SinkDeath", CollisionFloorCode_SinkDeath);
    mFloorTable->add("Snow", CollisionFloorCode_Snow);
    mFloorTable->add("RailMove", CollisionFloorCode_RailMove);
    mFloorTable->add("AreaMove", CollisionFloorCode_AreaMove);
    mFloorTable->add("Press", CollisionFloorCode_Press);
    mFloorTable->add("NoStampSand", CollisionFloorCode_NoStampSand);
    mFloorTable->add("SinkDeathMud", CollisionFloorCode_SinkDeathMud);
    mFloorTable->add("Brake", CollisionFloorCode_Brake);
    mFloorTable->add("GlassIce", CollisionFloorCode_GlassIce);
    mFloorTable->add("JumpParasol", CollisionFloorCode_JumpParasol);
}

void CollisionCode::createWallTable() {
    mWallTable = new CodeTable(CollisionWallCode_End);
    mWallTable->add("Normal", CollisionWallCode_Normal);
    mWallTable->add("NotWallJump", CollisionWallCode_NotWallJump);
    mWallTable->add("NotWallSlip", CollisionWallCode_NotWallSlip);
    mWallTable->add("NotGrab", CollisionWallCode_NotGrab);
    mWallTable->add("GhostThroughCode", CollisionWallCode_GhostThroughCode);
    mWallTable->add("NotSideStep", CollisionWallCode_NotSideStep);
    mWallTable->add("Rebound", CollisionWallCode_Rebound);
    mWallTable->add("Fur", CollisionWallCode_Fur);
    mWallTable->add("NoAction", CollisionWallCode_NoAction);
}

void CollisionCode::createSoundTable() {
    mSoundTable = new CodeTable(CollisionSoundCode_End);
    mSoundTable->add("null", CollisionSoundCode_Null);
    mSoundTable->add("Soil", CollisionSoundCode_Soil);
    mSoundTable->add("Lawn", CollisionSoundCode_Lawn);
    mSoundTable->add("Stone", CollisionSoundCode_Stone);
    mSoundTable->add("Marble", CollisionSoundCode_Marble);
    mSoundTable->add("WoodThick", CollisionSoundCode_WoodThick);
    mSoundTable->add("WoodThin", CollisionSoundCode_WoodThin);
    mSoundTable->add("Metal", CollisionSoundCode_Metal);
    mSoundTable->add("Snow", CollisionSoundCode_Snow);
    mSoundTable->add("Ice", CollisionSoundCode_Ice);
    mSoundTable->add("Shallow", CollisionSoundCode_Shallow);
    mSoundTable->add("Sand", CollisionSoundCode_Sand);
    mSoundTable->add("Beach", CollisionSoundCode_Beach);
    mSoundTable->add("Carpet", CollisionSoundCode_Carpet);
    mSoundTable->add("Mud", CollisionSoundCode_Mud);
    mSoundTable->add("Honey", CollisionSoundCode_Honey);
}

void CollisionCode::createCameraTable() {
    mCameraTable = new CodeTable(CollisionCameraCode_End);
    mCameraTable->add("NoThrough", CollisionCameraCode_NoThrough);
    mCameraTable->add("Through", CollisionCameraCode_Through);
}

u32 CollisionCode::getCameraID(const Triangle& rTriangle) {
    return rTriangle.getCodes().mCameraId;
}

void CollisionCode::readCodes(const Table& rTable, CollisionCodes* pCodes) const {
    const CodeColumn floor = findCodeColumn(rTable, "Floor_code");
    const CodeColumn wall = findCodeColumn(rTable, "Wall_code");
    const CodeColumn sound = findCodeColumn(rTable, "Sound_code");
    const CodeColumn camera = findCodeColumn(rTable, "Camera_through");
    const s32 cameraId = rTable.searchItemInfo("camera_id");
    for (s32 row = 0; row < rTable.getNumEntries(); row++) {
        CollisionCodes& rCodes = pCodes[row];
        rCodes.mFloor = readCode(rTable, row, floor, mFloorTable);
        rCodes.mWall = readCode(rTable, row, wall, mWallTable);
        rCodes.mSound = readCode(rTable, row, sound, mSoundTable);
        rCodes.mCamera = readCode(rTable, row, camera, mCameraTable);
        rCodes.mCameraId = static_cast< u32 >(-1);
        // The column's all-ones value is none, at the width the data gives it (0xFF in the game's byte column; P-192:
        // ids stopped below 255 wherever they were read).
        if (cameraId >= 0 && rTable.getValueFast(row, cameraId, &rCodes.mCameraId) &&
            rCodes.mCameraId == rTable.mData->columns()[cameraId].mMask) {
            rCodes.mCameraId = static_cast< u32 >(-1);
        }
    }
}

u32 CollisionCode::getFloorCode(const Triangle& rTriangle) const {
    return rTriangle.getCodes().mFloor;
}

u32 CollisionCode::getWallCode(const Triangle& rTriangle) const {
    return rTriangle.getCodes().mWall;
}

u32 CollisionCode::getSoundCode(const Triangle& rTriangle) const {
    return rTriangle.getCodes().mSound;
}

u32 CollisionCode::getCameraCode(const Triangle& rTriangle) const {
    return rTriangle.getCodes().mCamera;
}

