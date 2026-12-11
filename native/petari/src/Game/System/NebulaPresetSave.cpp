#include "Game/System/NebulaPresetSave.hpp"

#include "Game/System/ConfigDataHolder.hpp"
#include "Game/System/ConfigDataMii.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameEventFlag.hpp"
#include "Game/System/GameEventFlagChecker.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/SaveFileId.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/System/StoryEvent.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/Table.hpp"
#include "Game/System/NebulaHost.hpp"
#include <nebula_module.h>

namespace {
    // The Grand Finale: its star is the 121st, the one a finished game opens; the preset leaves it to be played.
    const char* const cFinaleGalaxy = "PeachCastleFinalGalaxy";

    // A galaxy of the game's own (its scenario file is the game's, whatever a mod adds or replaces): a mod's galaxy is
    // left as a new file would have it.
    bool isGameGalaxy(const char* pName) {
        if (pName == nullptr || pName[0] == '\0') {
            return false;
        }
        MR::FormattedName scenarioFile;
        MR::makeScenarioArchiveFileName(scenarioFile, pName);
        return GameAssets::findGame(scenarioFile.c_str()) >= 0;
    }

    // Each of the game's galaxies' stars, as the game holds them (MODQA-067): a galaxy's stars are 1 to its count
    // (ScenarioData::getPowerStarNum: its rows with a PowerStarId), the number a star's get gives setPowerStar, and the
    // count the file screens read (GameDataSomeGalaxyStorage::getPowerStarNumOwned). The rows' PowerStarId values are
    // no star's number: given as one, several stars fell on one flag and those past the galaxy's flags were lost (63
    // stars held, 48 read). Each row with a PowerStarId is visited. The stars held, as the game counts them.
    s32 giveStars(GameDataHolder* pHolder) {
        const ScenarioDataParser* const pParser = ScenarioDataFunction::getScenarioDataParser();
        if (pParser == nullptr) {
            return 0;
        }
        for (s32 i = 0; i < pParser->getScenarioDataNum(); i++) {
            const ScenarioData* const pData = pParser->getScenarioData(i);
            if (pData == nullptr || MR::isEqualString(pData->mGalaxyName, cFinaleGalaxy) || !isGameGalaxy(pData->mGalaxyName)) {
                continue;
            }
            for (s32 star = 1; star <= pData->getPowerStarNum(); star++) {
                pHolder->setPowerStar(pData->mGalaxyName, star, true);
            }
            for (s32 scenarioNo = 1; scenarioNo <= pData->mScenarioData->getNumEntries(); scenarioNo++) {
                u32 powerStarId = 0;
                pData->getValueU32("PowerStarId", scenarioNo, &powerStarId);
                if (powerStarId != 0) {
                    pHolder->onGalaxyScenarioFlagAlreadyVisited(pData->mGalaxyName, scenarioNo);
                }
            }
        }
        return pHolder->calcCurrentPowerStarNum();
    }

    // The story at its last event: every event's progress passed.
    void finishStory(GameDataHolder* pHolder) {
        const StoryEventTable& rEvents = pHolder->getStoryEvents();
        StoryEvent last = static_cast< StoryEvent >(0);
        for (u32 event = 1; event < StoryEvent_Num; event++) {
            if (rEvents.getProgress(static_cast< StoryEvent >(event)) > rEvents.getProgress(last)) {
                last = static_cast< StoryEvent >(event);
            }
        }
        pHolder->followStoryEvent(last);
    }

    // Each of the game's galaxy-opening hungry Lumas fed its price (as TicoGalaxy feeds it: its slot past the 8 of the
    // Lumas in the levels).
    void feedLumas(GameDataHolder* pHolder) {
        for (s32 i = 0; i < GameEventFlagTable::getTableSize(); i++) {
            const GameEventFlag* const pFlag = GameEventFlagTable::getFlag(i);
            if (pFlag == nullptr || pFlag->mType != GameEventFlag::Type_StarPiece || !isGameGalaxy(pFlag->mGalaxyName)) {
                continue;
            }
            const GameEventFlagAccessor accessor(pFlag);
            pHolder->addStarPieceGivingToTicoSeed(pFlag->mStarPieceIndex + 8, accessor.getNeedStarPieceNum());
        }
    }

    // Every saved row the game would set by now, set as the game sets it (tryOn: only when its condition holds), again
    // until none more comes on, since a row may need another. A galaxy row of a mod's galaxy is left.
    void setRows(GameDataHolder* pHolder) {
        GameEventFlagChecker* const pChecker = pHolder->mEventFlagChecker;
        const s32 size = GameEventFlagTable::getTableSize();
        for (s32 pass = 0; pass <= size; pass++) {
            bool more = false;
            for (s32 i = 0; i < size; i++) {
                const GameEventFlag* const pFlag = GameEventFlagTable::getFlag(i);
                if (pFlag == nullptr || (pFlag->mSaveFlag & 0x1) != 0) {
                    continue;
                }
                if (pFlag->mType == GameEventFlag::Type_Galaxy && !isGameGalaxy(pFlag->mName)) {
                    continue;
                }
                if (!pChecker->isOn(pFlag->mName) && pChecker->tryOn(pFlag->mName)) {
                    more = true;
                }
            }
            if (!more) {
                return;
            }
        }
    }
}  // namespace

namespace NebulaPresetSave {
    bool isAsked() {
        return NebulaHost::option(NEBULA_OPTION_DEV_PRESET_SAVE) == 1u;
    }

    s32 fillComplete(UserFile* pFile, u8* pScratch, u32 room) {
        // A blank file 1 (as a new file is made), then filled.
        pFile->resetAllData();
        const u32 game = pFile->makeGameDataBinary(pScratch, room);
        pFile->loadFromGameDataBinary({SaveFileId::Kind_Mario, 1}, pScratch, game);
        const u32 config = pFile->makeConfigDataBinary(pScratch, room);
        pFile->loadFromConfigDataBinary({SaveFileId::Kind_Config, 1}, pScratch, config);

        GameDataHolder* const pHolder = pFile->mGameDataHolder;
        const s32 stars = giveStars(pHolder);
        finishStory(pHolder);
        feedLumas(pHolder);
        setRows(pHolder);

        pFile->mConfigDataHolder->onCompleteEndingMario();
        pFile->setCreated();
        const u32 icon = ConfigDataMii::IconId_Mario;
        pFile->setMiiOrIconId(nullptr, &icon);
        pFile->setLastLoadedMario(true);
        pFile->updateLastModified();
        return stars;
    }

    bool start(SaveDataHandler* pHandler) {
        if (!isAsked()) {
            return false;
        }
        // Made once, on the preset's first start: the file object stays (its holders in the permanent arena); the
        // scratch is a blank file's room, found as SaveDataHandler finds it.
        UserFile* const pFile = new (Arenas::permanent(), 0) UserFile();
        u32 room = 0x100000;
        u8* pScratch = nullptr;
        for (; room <= 0x4000000; room *= 2) {
            pScratch = new u8[room];
            if (pFile->makeGameDataBinary(pScratch, room) != 0) {
                break;
            }
            delete[] pScratch;
            pScratch = nullptr;
        }
        if (pScratch == nullptr) {
            nebula_log("save: Dev Mode's 120-star preset: no room to make its file; it starts new\n");
            return false;
        }
        const s32 stars = fillComplete(pFile, pScratch, room);
        delete[] pScratch;
        pHandler->storeUserFile(pFile);
        nebula_log("save: Dev Mode's 120-star preset: file 1 made a finished game with %d Power Stars\n", stars);
        return true;
    }
}  // namespace NebulaPresetSave
