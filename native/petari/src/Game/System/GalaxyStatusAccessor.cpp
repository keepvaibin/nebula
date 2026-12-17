#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/GameDataConst.hpp"
#include "Game/System/GameDataFunction.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/StringUtil.hpp"

const ScenarioData* GalaxyStatusAccessor::data() const {
    if (mScenarioData == nullptr) {
        NEBULA_PANIC("a galaxy with no scenario file was asked about (the last name looked up and not found: %s)",
                     ScenarioDataParser::getMissingName());
    }
    return mScenarioData;
}

GalaxyStatusAccessor::GalaxyStatusAccessor(const ScenarioData* pScenarioData) : mScenarioData(pScenarioData) {
}

const char* GalaxyStatusAccessor::getName() const {
    return data()->mGalaxyName;
}

s32 GalaxyStatusAccessor::getScenarioNum() const {
    return data()->getScenarioNum();
}

s32 GalaxyStatusAccessor::getScenarioNoMax() const {
    return data()->getScenarioNoMax();
}

s32 GalaxyStatusAccessor::getPowerStarNum() const {
    return data()->getPowerStarNum();
}

s32 GalaxyStatusAccessor::getZoneNum() const {
    return data()->getZoneNum();
}

s32 GalaxyStatusAccessor::getZoneId(const char* pZone) const {
    return data()->getZoneId(pZone);
}

const char* GalaxyStatusAccessor::getZoneName(int zoneId) const {
    return data()->getZoneName(zoneId);
}

const char* GalaxyStatusAccessor::getCometName(s32 scenarioNo) const {
    const char* pCometName = nullptr;

    if (data()->getValueString("Comet", scenarioNo, &pCometName)) {
        return pCometName;
    } else {
        return nullptr;
    }
}

bool GalaxyStatusAccessor::isValidNormalComet(s32 scenarioNo) const {
    return isExistAnyComet() && scenarioNo == getNormalCometScenarioNo();
}

bool GalaxyStatusAccessor::isCometStar(s32 scenarioNo) const {
    return (isExistAnyComet() && scenarioNo == getNormalCometScenarioNo()) || isValidCoin100(scenarioNo);
}

bool GalaxyStatusAccessor::isExistGrandStar() const {
    for (s32 i = 1; i <= data()->getPowerStarNum(); i++) {
        if (GameDataConst::isGrandStar(data()->mGalaxyName, i)) {
            return true;
        }
    }

    return false;
}

bool GalaxyStatusAccessor::isExistAnyComet() const {
    const char* pIsComet;

    for (s32 i = 1; i <= data()->getScenarioNum(); i++) {
        const char* pComet = nullptr;

        if (data()->getValueString("Comet", i, &pComet)) {
            pIsComet = pComet;
        } else {
            pIsComet = nullptr;
        }

        if (pIsComet) {
            return true;
        }
    }

    return false;
}

s32 GalaxyStatusAccessor::getNormalCometScenarioNo() const {
    const char* pNormal;

    for (s32 i = 1; i <= data()->getScenarioNum(); i++) {
        const char* pIsNormal = nullptr;

        if (data()->getValueString("Comet", i, &pIsNormal)) {
            pNormal = pIsNormal;
        } else {
            pNormal = nullptr;
        }

        if (pNormal && !isValidCoin100(i)) {
            return i;
        }
    }

    return -1;
}

s32 GalaxyStatusAccessor::getCoin100CometScenarioNo() const {
    const char* pPurpleComet;

    for (s32 i = 1; i <= data()->getScenarioNum(); i++) {
        const char* pCometName = nullptr;

        if (data()->getValueString("Comet", i, &pCometName)) {
            pPurpleComet = pCometName;
        } else {
            pPurpleComet = nullptr;
        }

        if (pPurpleComet && isValidCoin100(i)) {
            return i;
        }
    }

    return -1;
}

bool GalaxyStatusAccessor::canOpen() const {
    if (data()->getPowerStarNum() == 0) {
        return true;
    }

    return GameDataFunction::canOnGameEventFlag(data()->mGalaxyName);
}

bool GalaxyStatusAccessor::isOpened() const {
    if (data()->getPowerStarNum() == 0) {
        return true;
    }

    return GameDataFunction::isOnGameEventFlag(data()->mGalaxyName);
}

bool GalaxyStatusAccessor::hasPowerStar(s32 scenarioNo) const {
    if (data()->getPowerStarNum() == 0) {
        return false;
    }

    return GameDataFunction::hasPowerStar(data()->mGalaxyName, scenarioNo);
}

bool GalaxyStatusAccessor::isCompleted() const {
    if (data()->getPowerStarNum() == 0) {
        return false;
    }

    return getPowerStarNumOwned() == data()->getPowerStarNum();
}

s32 GalaxyStatusAccessor::getPowerStarNumOwned() const {
    if (data()->getPowerStarNum() == 0) {
        return 0;
    }

    return GameDataFunction::getPowerStarNumOwned(data()->mGalaxyName);
}

namespace MR {
    GalaxyStatusAccessor makeGalaxyStatusAccessor(const char* pGalaxyName) {
        return ScenarioDataFunction::getScenarioDataParser()->makeAccessor(pGalaxyName);
    }

    GalaxyStatusAccessor makeCurrentGalaxyStatusAccessor() {
        return ScenarioDataFunction::getScenarioDataParser()->makeAccessor(MR::getCurrentStageName());
    }
};  // namespace MR

s32 GalaxyStatusAccessor::getNormalScenarioNum() const {
    const char* pCometName;
    s32 scenarioNum = 0;

    for (s32 i = 0; i < data()->getScenarioNum(); i++) {
        const char* pScenarioComet = nullptr;

        if (data()->getValueString("Comet", i + 1, &pScenarioComet)) {
            pCometName = pScenarioComet;
        } else {
            pCometName = nullptr;
        }

        if (!pCometName) {
            scenarioNum++;
        }
    }

    return scenarioNum;
}

const char* GalaxyStatusAccessor::getAppearPowerStarObjName(s32 scenarioNo) const {
    const char* pObjName;
    bool hasObjName = data()->getValueString("AppearPowerStarObj", scenarioNo, &pObjName);

    if (isValidCoin100(scenarioNo)) {
        return "１００枚コイン";
    }

    if (hasObjName) {
        return pObjName;
    }

    return nullptr;
}

u32 GalaxyStatusAccessor::getActivePowerStarId(s32 scenarioNo) const {
    u32 powerStarId;

    if (data()->getValueU32("PowerStarId", scenarioNo, &powerStarId)) {
        return powerStarId;
    } else {
        return 0;
    }
}

bool GalaxyStatusAccessor::isValidCoin100(s32 scenarioNo) const {
    const char* pPurpleComet;
    const char* pCometName = nullptr;

    if (data()->getValueString("Comet", scenarioNo, &pCometName)) {
        pPurpleComet = pCometName;
    } else {
        pPurpleComet = nullptr;
    }

    return (pPurpleComet && (MR::isEqualString(pPurpleComet, "Purple") || MR::isEqualString(pPurpleComet, "Black")));
}

bool GalaxyStatusAccessor::isHiddenStar(s32 scenarioNo) const {
    bool isHidden = false;

    data()->getValueBool("IsHidden", scenarioNo, &isHidden);

    return isHidden;
}
