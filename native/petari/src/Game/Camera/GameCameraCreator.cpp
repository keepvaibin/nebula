#include "Game/Camera/GameCameraCreator.hpp"
#include "Game/AreaObj/CubeCamera.hpp"
#include "Game/Camera/CameraDirector.hpp"
#include "Game/Camera/CameraParamChunkHolder.hpp"
#include "Game/Camera/CameraParamChunkID.hpp"
#include "Game/Util/AreaObjUtil.hpp"
#include "Game/Util/PlacementId.hpp"
#include "Game/Util/SceneUtil.hpp"
#include <cstring>

GameCameraCreator::GameCameraCreator(CameraParamChunkHolder* pChunkHolder) : mCodes(0x100) {
    mChunkHolder = pChunkHolder;
    mName = nullptr;
    mZoneId = -1;
}

void GameCameraCreator::initCameraCodeCollection(const char* pName, s32 zoneId) {
    mName = pName;
    mZoneId = zoneId;
}

void GameCameraCreator::registerCameraCode(u32 code) {
    // -1: none; an id past what an int holds is no camera a table can name.
    if (code > 0x7FFFFFFFu) {
        return;
    }

    mCodes.set(static_cast< int >(code), true);
}

void GameCameraCreator::termCameraCodeCollection() {
    for (s32 i = 0; i < mCodes.size(); i++) {
        if (mCodes.isOn(i)) {
            mCodes.set(i, false);

            CameraParamChunkID_Tmp chunk = CameraParamChunkID_Tmp();
            chunk.createGroupID(mZoneId, mName, i, 0);

            mChunkHolder->createChunk(chunk, nullptr);
        }
    }

    mName = nullptr;
    mZoneId = -1;
}

void GameCameraCreator::scanStartPos() {
    for (s32 idx = 0; idx < MR::getStartPosNum(); idx++) {
        PlacementId info(-1, -1);

        MR::getStartCameraIdInfoFromStartDataIndex(&info, idx);

        CameraParamChunkID_Tmp chunk = CameraParamChunkID_Tmp();
        chunk.createStartID(info.mZoneID, info.mId);

        mChunkHolder->createChunk(chunk, nullptr);
    }
}

void GameCameraCreator::scanArea() {
    CubeCameraMgr* mgr;
    CubeCameraArea* area;

    mgr = static_cast< CubeCameraMgr* >(MR::getAreaObjManager("CubeCamera"));
    mgr->initAfterLoad();

    for (s32 idx = 0; idx < mgr->getNumAreaObj(); idx++) {
        area = static_cast< CubeCameraArea* >(mgr->getAreaObj(idx));
        if (area->isValidCameraID()) {
            CameraParamChunkID_Tmp chunk = CameraParamChunkID_Tmp();
            s32 zone = area->getZoneID();
            chunk.createCubeID(zone, area->getCameraID());

            mChunkHolder->createChunk(chunk, nullptr);
        }
    }
}
