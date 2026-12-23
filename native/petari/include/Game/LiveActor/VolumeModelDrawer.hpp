#pragma once

#include "Game/NameObj/NameObj.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Screen/ScreenLens.hpp"
#include <NebulaGpu.h>
#include <nebula_math.h>

class VolumeModelDrawer : public NameObj {
public:
    VolumeModelDrawer(const char*, const char*, MtxPtr);

    virtual void draw() const override;


    MtxPtr mMtx;
    ModelData* mModelData;
    Color8 mColor;
    // Its shape as a beam (ScreenLens::measureBeam over its model's vertices, once): what the enhanced and traced
    // pictures light in place of its stencil volumes.
    ScreenLens::BeamShape mBeam;
    bool mBeamKnown;
    // It marks how far its owner's pull reaches, through walls: every picture shows the marks, none makes it a lamp's beam.
    bool mReach;
};

class VolumeModelDrawInit : public NameObj {
public:
    VolumeModelDrawInit();
};
