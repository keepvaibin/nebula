#include "Game/System/GameEventFlagChecker.hpp"
#include "Game/System/GameDataConst.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameEventFlagStorage.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/Util/SingletonHolder.hpp"

GameEventFlagChecker::GameEventFlagChecker(GameDataHolder* pHolder) : mDataHolder(pHolder), mFlagStorage(), mStoryEventProgress() {
    SingletonHolder< GameEventFlagTableInstance >::init();

    mFlagStorage = new GameEventFlagStorage();

    const s32 flagNum = GameEventFlagTable::getTableSize();
    mStoryEventProgress = new u32[flagNum];
    for (s32 i = 0; i < flagNum; i++) {
        const GameEventFlag* pFlag = GameEventFlagTable::getFlag(i);
        mStoryEventProgress[i] =
            pFlag->mType == GameEventFlag::Type_StoryEvent ? pHolder->getStoryEvents().findProgress(pFlag->mStoryEventName) : 0;
    }
}

// A flag the table lacks (a mod's comet or galaxy name) can't be on and is never set.
bool GameEventFlagChecker::canOn(const char* pFlagName) const {
    const GameEventFlag* pFlag = GameEventFlagTable::findFlag(pFlagName);
    if (pFlag == nullptr) {
        return false;
    }

    switch (pFlag->mType) {
    case GameEventFlag::Type_None:
        return true;
    case GameEventFlag::Type_StarNum:
        return mDataHolder->calcCurrentPowerStarNum() >= pFlag->mStarNum;
    case GameEventFlag::Type_GalaxyOpenStar: {
        s32 currentPowerStarNum = mDataHolder->calcCurrentPowerStarNum();
        s32 powerStarOpenNum = GameDataConst::getPowerStarNumToOpenGalaxy(pFlag->mGalaxyName);

        return powerStarOpenNum <= currentPowerStarNum;
    }
    case GameEventFlag::Type_SpecialStar:
        return mDataHolder->hasPowerStar(pFlag->mGalaxyName, pFlag->mStarID);
    case GameEventFlag::Type_EventFlag: {
        const char* pRequirement1 = pFlag->mRequirement1;
        const char* pRequirement2 = pFlag->mRequirement2;
        bool isOnRequirement1 = pRequirement1 != nullptr ? isOn(pRequirement1) : true;
        bool isOnRequirement2 = pRequirement2 != nullptr ? isOn(pRequirement2) : true;

        return isOnRequirement1 && isOnRequirement2;
    }
    case GameEventFlag::Type_StoryEvent:
        return mDataHolder->isPassedStoryProgress(mStoryEventProgress[GameEventFlagTable::getIndex(pFlag)]);
    case GameEventFlag::Type_Galaxy:
        return isOnGalaxy(pFlagName);
    case GameEventFlag::Type_Comet:
        return isOnComet(pFlag);
    case GameEventFlag::Type_StoryEventSync:
        return isOn(pFlag->mEventFlagName);
    case GameEventFlag::Type_StarPiece: {
        GameEventFlagAccessor accessor1 = GameEventFlagAccessor(pFlag);
        s32 needStarPieceNum = accessor1.getNeedStarPieceNum();

        return mDataHolder->getStarPieceNumGivingToTicoSeed(pFlag->mStarPieceIndex + 8) >= needStarPieceNum;
    }
    case GameEventFlag::Type_EventValueIsZero: {
        GameEventFlagAccessor accessor = GameEventFlagAccessor(pFlag);

        if (!isOn(accessor.getRequirement())) {
            return false;
        }

        return static_cast< u16 >(mDataHolder->getGameEventValue(accessor.getEventValueName())) == 0;
    }
    case GameEventFlag::Type_CompleteMarioAndLuigi:
        return mDataHolder->isCompleteMarioAndLuigi();
    default:
        return false;
    }
}
bool GameEventFlagChecker::isOn(const char* pFlagName) const {
    const GameEventFlag* pFlag = GameEventFlagTable::findFlag(pFlagName);
    if (pFlag == nullptr) {
        return false;
    }

    if ((pFlag->mSaveFlag & 0x1) != 0) {
        return canOn(pFlagName);
    }

    switch (pFlag->mType) {
    case GameEventFlag::Type_None:
    case GameEventFlag::Type_StarNum:
    case GameEventFlag::Type_GalaxyOpenStar:
    case GameEventFlag::Type_SpecialStar:
    case GameEventFlag::Type_EventFlag:
    case GameEventFlag::Type_StoryEvent:
    case GameEventFlag::Type_Galaxy:
    case GameEventFlag::Type_EventValueIsZero:
        return mFlagStorage->isOn(pFlag);
    case GameEventFlag::Type_Comet:
    case GameEventFlag::Type_StarPiece:
    case GameEventFlag::Type_CompleteMarioAndLuigi:
    case GameEventFlag::Type_StoryEventSync:
    default:
        return false;
    }
}

bool GameEventFlagChecker::tryOn(const char* pFlagName) {
    if (!canOn(pFlagName)) {
        return false;
    }

    const GameEventFlag* pFlag = GameEventFlagTable::findFlag(pFlagName);

    if ((pFlag->mSaveFlag & 0x1) != 0) {
        return false;
    }

    switch (pFlag->mType) {
    case GameEventFlag::Type_SpecialStar:
    case GameEventFlag::Type_StoryEvent:
    case GameEventFlag::Type_Comet:
    case GameEventFlag::Type_StarPiece:
    case GameEventFlag::Type_CompleteMarioAndLuigi:
    case GameEventFlag::Type_StoryEventSync:
        return false;
    case GameEventFlag::Type_None:
    case GameEventFlag::Type_StarNum:
    case GameEventFlag::Type_GalaxyOpenStar:
    case GameEventFlag::Type_EventFlag:
    case GameEventFlag::Type_Galaxy:
    case GameEventFlag::Type_EventValueIsZero:
    default:
        mFlagStorage->set(pFlag, true);
        return true;
    }
}

void GameEventFlagChecker::reset() {
    mFlagStorage->initializeData();
}

GameEventFlagStorage* GameEventFlagChecker::getChunk() {
    return mFlagStorage;
}

bool GameEventFlagChecker::isOnGalaxy(const char* pGalaxyName) const {
    if (mDataHolder->calcCurrentPowerStarNum() < GameDataConst::getPowerStarNumToOpenGalaxy(pGalaxyName)) {
        return false;
    }

    return isOnGalaxyDepended(pGalaxyName);
}

bool GameEventFlagChecker::isOnGalaxyDepended(const char* pGalaxyName) const {
    MR::InlineVector< const char*, 3 > galaxyDependedFlags;
    GameEventFlagTable::getGalaxyDependedFlags(&galaxyDependedFlags, pGalaxyName);

    for (const char* const* pFlag = galaxyDependedFlags.begin(); pFlag != galaxyDependedFlags.end(); pFlag++) {
        if (!isOn(*pFlag)) {
            return false;
        }
    }

    return true;
}

bool GameEventFlagChecker::isOnComet(const GameEventFlag* pFlag) const {
    const char* pGalaxyName = pFlag->mGalaxyName;

    if (!isOn(pFlag->mRequirement)) {
        return false;
    }

    return mDataHolder->hasPowerStar(pGalaxyName, pFlag->mStarID);
}
