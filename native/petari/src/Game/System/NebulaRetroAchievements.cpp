#include "Game/System/NebulaRetroAchievements.hpp"
#include <nebula_module.h>

#include "Game/System/GameDataFunction.hpp"
#include "Game/System/GameDataGalaxyStorage.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameDataPlayerStatus.hpp"
#include "Game/System/GameEventFlagChecker.hpp"
#include "Game/System/GameEventFlagStorage.hpp"
#include "Game/System/GameEventValueChecker.hpp"
#include "Game/System/GameSequenceFunction.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/BitArray.hpp"
#include "Game/Util/SceneUtil.hpp"
#include <cstring>

namespace {
    NebulaRetroState sState;
    const GameDataHolder* sHolder = nullptr;
    u32 sGeneration = 1;
    bool sSceneStarted = true;

    void copyName(char* pDst, u32 size, const char* pSrc) {
        u32 i = 0;
        for (; pSrc != nullptr && pSrc[i] != 0 && i + 1 < size; i++) {
            pDst[i] = pSrc[i];
        }
        pDst[i] = 0;
    }

    void readSave(const GameDataHolder* pHolder) {
        sState.mario = pHolder->isDataMario() ? 1 : 0;
        sState.lives = static_cast< u16 >(pHolder->getPlayerLeft());
        sState.star_bits = static_cast< u32 >(pHolder->getStockedStarPieceNum());
        sState.story_progress = static_cast< u8 >(pHolder->mPlayerStatus->mStoryProgress);
        sState.stage_star_bits = GameSequenceFunction::getClearedStarPieceNum();
        sState.stage_coins = GameSequenceFunction::getClearedCoinNum();

        GameDataAllGalaxyStorage* pGalaxies = pHolder->mAllGalaxyStorage;
        u32 num = static_cast< u32 >(pGalaxies->getGalaxyNum());
        if (num > NEBULA_RETRO_GALAXIES) {
            num = NEBULA_RETRO_GALAXIES;
        }
        sState.galaxy_count = num;
        for (u32 i = 0; i < num; i++) {
            const GameDataSomeGalaxyStorage* pStorage = pGalaxies->getGalaxyStorage(static_cast< int >(i));
            NebulaRetroGalaxy& rGalaxy = sState.galaxies[i];
            copyName(rGalaxy.name, sizeof(rGalaxy.name), pStorage->mGalaxyName);
            rGalaxy.star_num = pStorage->mPowerStarNum;
            rGalaxy.stars_owned = pStorage->mSlots > 0 ? pStorage->mPowerStarOwnedFlags[0] : 0;
            rGalaxy.visited = pStorage->mSlots > 0 ? pStorage->mAlreadyVisitedFlags[0] : 0;
            for (s32 mission = 0; mission < 8; mission++) {
                rGalaxy.max_coins[mission] = pStorage->getMaxCoinNum(mission);
            }
        }

        const MR::BitArray* pFlags = pHolder->mEventFlagChecker->mFlagStorage->mFlagBitArray;
        u32 bits = static_cast< u32 >(pFlags->size());
        if (bits > NEBULA_RETRO_FLAG_BYTES * 8) {
            bits = NEBULA_RETRO_FLAG_BYTES * 8;
        }
        sState.flag_bits = bits;
        memset(sState.flags, 0, sizeof(sState.flags));
        for (u32 bit = 0; bit < bits; bit++) {
            if (pFlags->isOn(static_cast< int >(bit))) {
                sState.flags[bit / 8] |= static_cast< u8 >(1 << (bit & 7));
            }
        }

        const GameEventValueChecker* pValues = pHolder->mEventValueChecker;
        u32 values = static_cast< u32 >(pValues->mNumValues);
        if (values > NEBULA_RETRO_VALUES) {
            values = NEBULA_RETRO_VALUES;
        }
        sState.value_count = values;
        for (u32 i = 0; i < values; i++) {
            sState.values[i] = pValues->mValues[i];
        }
    }
};  // namespace

namespace NebulaRetroAchievements {
    void sceneStart() {
        sSceneStarted = true;
    }

    void update() {
        if (!NebulaHost::retroWanted()) {
            return;
        }
        memset(&sState, 0, sizeof(sState));
        const bool fileSelect = MR::isEqualStageName("FileSelect");
        const GameDataHolder* pHolder = fileSelect ? nullptr : GameDataFunction::getCurrentGameDataHolder();
        if (pHolder != sHolder) {
            // Another file, or the title between two: the rules start over.
            sHolder = pHolder;
            sGeneration++;
        }
        sState.file_generation = sGeneration;
        // A scene's first step is not a stage in play yet.
        sState.in_play = pHolder != nullptr && !sSceneStarted ? 1 : 0;
        sSceneStarted = false;
        if (sState.in_play != 0) {
            copyName(sState.scene, sizeof(sState.scene), "Game");
            copyName(sState.stage, sizeof(sState.stage), MR::getCurrentStageName());
            sState.scenario = MR::getCurrentScenarioNo();
            sState.selected_scenario = MR::getCurrentSelectedScenarioNo();
            readSave(pHolder);
        }
        NebulaHost::retroFrame(&sState);
    }

    bool takeUnlocked(char* pTitle, u32 capacity) {
        return NebulaHost::retroWanted() && NebulaHost::retroUnlocked(pTitle, capacity);
    }
};  // namespace NebulaRetroAchievements
