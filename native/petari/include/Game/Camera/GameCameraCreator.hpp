#pragma once

#include <NebulaGpu.h>
#include <nebula_math.h>
#include "Game/Util/BitArray.hpp"

class CameraParamChunkHolder;

class GameCameraCreator {
public:
    GameCameraCreator(CameraParamChunkHolder*);

    void initCameraCodeCollection(const char*, s32);
    void registerCameraCode(u32);
    void termCameraCodeCollection();
    void scanStartPos();
    void scanArea();

    CameraParamChunkHolder* mChunkHolder;
    const char* mName;
    s32 mZoneId;
    // The codes the zone's collision names, each made into a group chunk at the collection's end; grows.
    MR::BitArray mCodes;
};
