#pragma once

#include "Game/System/SaveFileId.hpp"
#include "Game/System/StoryEvent.hpp"

class BinaryDataChunkHolder;
class GameDataAllGalaxyStorage;
class GameDataPlayerStatus;
class GameDataSomeScenarioAccessor;
class GameEventFlagChecker;
class GameEventValueChecker;
class LumaSaveChunk;
class ModGalaxyChunk;
class Table;
class SpinDriverPathStorage;
class StarPieceAlmsStorage;
class UserFile;

class GameDataHolder {
public:
    GameDataHolder(const UserFile*);

    bool isDataMario() const;
    s32 getGalaxyNumCanOpen() const;
    bool canOnGameEventFlag(const char*) const;
    bool isOnGameEventFlag(const char*) const;
    void tryOnGameEventFlag(const char*);
    s32 getGameEventValue(const char*) const;
    void setGameEventValue(const char*, u16);
    bool isOnGameEventValueForBit(const char*, int) const;
    void setGameEventValueForBit(const char*, int, bool);
    s32 getPictureBookChapterCanRead() const;
    s32 getPictureBookChapterAlreadyRead() const;
    void setPictureBookChapterAlreadyRead(int);
    void setRaceBestTime(const char*, u32);
    u32 getRaceBestTime(const char*) const;
    void addMissPoint(int);
    void resetMissPoint();
    bool isPointCollectForLetter() const;
    void incPlayerMissNum();
    s32 getPlayerMissNum() const;
    bool hasPowerStar(const char*, s32) const;
    // Grand Stars 1 to 6 by the save, or by sShownGrandStars while it is set; the last one (7) by the save alone.
    bool hasGrandStar(int) const;
    // The Grand Stars a mod's inspect.set_grand_stars shows the Observatory with for the session (Grand Stars 1 to it
    // count); -1: the save answers. The save never changes for it.
    static s32 sShownGrandStars;
    void setPowerStar(const char*, s32, bool);
    s32 getPowerStarNumOwned(const char*) const;
    s32 calcCurrentPowerStarNum() const;
    GameDataSomeScenarioAccessor makeGalaxyScenarioAccessor(const char*, s32);
    GameDataSomeScenarioAccessor makeGalaxyScenarioAccessor(const char*, s32) const;
    bool isOnGalaxyScenarioFlagAlreadyVisited(const char*, s32) const;
    void onGalaxyScenarioFlagAlreadyVisited(const char*, s32);
    bool isAppearGalaxy(const char*) const;
    s32 getPlayerLeft() const;
    void addPlayerLeft(int);
    bool isPlayerLeftSupply() const;
    void offPlayerLeftSupply();
    s32 getStockedStarPieceNum() const;
    void addStockedStarPiece(int);
    s32 setupSpinDriverPathStorage(const char*, int, int, int, f32*);
    void updateSpinDriverPathStorage(const char*, int, int, f32);
    s32 getStarPieceNumGivingToTicoSeed(int) const;
    s32 getStarPieceNumMaxGivingToTicoSeed(int) const;
    void addStarPieceGivingToTicoSeed(int, int);
    bool isCompleteMarioAndLuigi() const;
    bool isPassedStoryEvent(StoryEvent) const;
    void followStoryEvent(StoryEvent);
    // A story progress (StoryEventTable) reached.
    bool isPassedStoryProgress(u32 progress) const;
    const StoryEventTable& getStoryEvents() const {
        return *mStoryEvents;
    }
    void resetAllData();
    // The file's records (BinaryDataChunkHolder::makeFileBinary): their size, 0 when they do not fit.
    u32 makeFileBinary(u8*, u32);
    bool loadFromFileBinary(SaveFileId, const u8*, u32);
    // A game file of the console's chunk layout, read once to convert it.
    bool loadFromChunkBinary(SaveFileId, const u8*, u32);
    // Mods' values in this file (services/save.md): its record, and the bytes it adds to the file, head included.
    LumaSaveChunk* getLumaChunk() const { return mLumaChunk; }
    u32 getLumaChunkRoom() const;
    // What the records keep of the mod's galaxies that are not there now goes (the mod's FORGET). Whether there was any.
    bool forgetModGalaxies(const char* pModId);
    SaveFileId getFileId() const {
        return {mIsMario ? SaveFileId::Kind_Mario : SaveFileId::Kind_Luigi, mUser};
    }

    GameEventFlagChecker* mEventFlagChecker;
    GameEventValueChecker* mEventValueChecker;
    GameDataPlayerStatus* mPlayerStatus;
    GameDataAllGalaxyStorage* mAllGalaxyStorage;
    SpinDriverPathStorage* mSpinDriverPathStorage;
    StarPieceAlmsStorage* mStarPieceAlmsStorage;
    Table* mMapInfo;
    StoryEventTable* mStoryEvents;
    BinaryDataChunkHolder* mChunkHolder;
    // The file this holds: Mario's or Luigi's game, of user mUser.
    bool mIsMario;
    s32 mUser;
    const UserFile* mUserFile;
    LumaSaveChunk* mLumaChunk;
    ModGalaxyChunk* mModGalaxyChunk;
};
