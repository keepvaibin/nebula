#include "Game/Screen/GalaxyCometScreenFilter.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"

GalaxyCometScreenFilter::GalaxyCometScreenFilter() : LayoutActor("コメット用画面塗り潰し", true), mCometId(-1) {
    lumacore::setClass(this, lumacore::kClassId< GalaxyCometScreenFilter >);
    MR::connectToScene(this, MR::MovementType_Layout, MR::CalcAnimType_Layout, MR::DrawBufferType_None, MR::DrawType_CometScreenFilter);
    initLayoutManager("CometScreenFilter", 1);
    appear();
}

void GalaxyCometScreenFilter::setCometType(const char* pCometName) {
    mCometId = MR::getCometNameIdFromString(pCometName);
    MR::setCometAnimFromId(this, mCometId, 0);
}

// The original look lays the comet's colour over the finished picture in eight bits; the enhanced and traced pictures
// grade their linear light toward it instead (ScreenLens.hpp), where a highlight stays one.
void GalaxyCometScreenFilter::draw() const {
    if (!ScreenLens::cometOverlay(NebulaHost::option(NEBULA_OPTION_LOOK), GameLightSignal::pictureTakes())) {
        if (MR::isExecuteDrawLayout(this)) {
            ScreenLens::comet(ScreenLens::record(), mCometId);
        }
        return;
    }
    LayoutActor::draw();
}
