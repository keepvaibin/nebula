#include "Game/Screen/GalaxyMapTicoIcon.hpp"
#include "Game/System/GameDataFunction.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include <cstdio>
#include "Game/System/LumaCore.hpp"

GalaxyMapTicoIcon::GalaxyMapTicoIcon(int exclamationGalaxyIndex, const char* pGalaxyName, LayoutActor* pHost, const char* pPaneName)
    : LayoutActor(pGalaxyName, true), mExclamationGalaxyIndex(exclamationGalaxyIndex), mGalaxyName(pGalaxyName), mHost(pHost), mPaneName(nullptr),
      mMode(0) {
    lumacore::setClass(this, lumacore::kClassId< GalaxyMapTicoIcon >);
    u32 paneNameLen = strlen(pPaneName) + 1;

    mPaneName = new char[paneNameLen];

    nebula_snprintf(mPaneName, paneNameLen, "%s", pPaneName);
}

void GalaxyMapTicoIcon::init(const TableIter&) {
    initLayoutManager("MapTicoIcon", 3);
    MR::startAnim(this, "Appear", 0);
}

void GalaxyMapTicoIcon::appear() {
    LayoutActor::appear();
    MR::startAnim(this, "Wait", 0);
    syncStatus();
}

void GalaxyMapTicoIcon::syncStatus() {
    const s32 needed = MR::getStarPieceNumMaxGivingToTicoGalaxy(mExclamationGalaxyIndex);
    // A galaxy that needs none (a mod's) has them all.
    f32 starPieceRate =
        needed > 0 ? static_cast< f32 >(MR::getStarPieceNumGivingToTicoGalaxy(mExclamationGalaxyIndex)) / needed : 1.0f;

    if (!MR::isAppearGalaxy(mGalaxyName) || 1.0f <= starPieceRate) {
        MR::hideLayout(this);
    } else {
        MR::startAnim(this, "TicoMeter", 2);
        MR::setAnimFrameAndStop(this, starPieceRate * MR::getAnimFrameMax(this, 2), 2);

        if (isModeDiscoverAndIsAppear()) {
            MR::startAnim(this, "SelectIn", 0);
            MR::setAnimFrameAndStopAtEnd(this, 0);
            MR::startAnim(this, "Blink", 1);
        } else {
            MR::startAnim(this, "Wait", 0);
            MR::startAnim(this, "Blink", 1);
            MR::setAnimFrameAndStop(this, 0.0f, 1);
        }
    }
}

void GalaxyMapTicoIcon::setModeNormal() {
    mMode = 0;

    syncStatus();
}

void GalaxyMapTicoIcon::setModeDiscover() {
    mMode = 1;

    syncStatus();
}

void GalaxyMapTicoIcon::control() {
    if (MR::isHiddenLayout(this)) {
        return;
    }

    MR::setLayoutPosAtPaneTrans(this, mHost, mPaneName);
    MR::setLayoutScaleAtPaneScale(this, mHost, mPaneName);
}

bool GalaxyMapTicoIcon::isModeDiscoverAndIsAppear() const {
    if (mMode == 0) {
        return false;
    }

    return GameDataFunction::isOnJustAppearGalaxy(mGalaxyName);
}
