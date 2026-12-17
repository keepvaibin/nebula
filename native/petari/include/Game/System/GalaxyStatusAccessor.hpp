#pragma once

#include <NebulaGpu.h>
#include <nebula_math.h>

class ScenarioData;

class GalaxyStatusAccessor {
public:
    GalaxyStatusAccessor() : mScenarioData() {
    }
    GalaxyStatusAccessor(const ScenarioData*);

    const char* getName() const;
    s32 getScenarioNum() const;
    s32 getScenarioNoMax() const;
    s32 getPowerStarNum() const;
    s32 getZoneNum() const;
    s32 getZoneId(const char*) const;
    const char* getZoneName(int) const;
    const char* getCometName(s32) const;
    bool isValidNormalComet(s32) const;
    bool isCometStar(s32) const;
    bool isExistGrandStar() const;
    bool isExistAnyComet() const;
    s32 getNormalCometScenarioNo() const;
    s32 getCoin100CometScenarioNo() const;
    bool canOpen() const;
    bool isOpened() const;
    bool hasPowerStar(s32) const;
    bool isCompleted() const;
    s32 getPowerStarNumOwned() const;
    s32 getNormalScenarioNum() const;
    const char* getAppearPowerStarObjName(s32) const;
    u32 getActivePowerStarId(s32) const;
    bool isValidCoin100(s32) const;
    bool isHiddenStar(s32) const;

    const ScenarioData* mScenarioData;

private:
    // The galaxy's scenario file; stops with a message when the name had none (a mod's stage that is not there).
    const ScenarioData* data() const;
};

namespace MR {
    GalaxyStatusAccessor makeGalaxyStatusAccessor(const char*);
    GalaxyStatusAccessor makeCurrentGalaxyStatusAccessor();
};  // namespace MR
