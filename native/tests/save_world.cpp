// SPDX-License-Identifier: GPL-3.0-only
// The save tests' world (save_world.hpp). Builds against the game's headers as they were at the base of G8.1b and as
// they are since: it names only what both have.
#include "save_world.hpp"

#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/ConfigDataHolder.hpp"
#include "Game/System/ConfigDataMii.hpp"
#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/GameDataGalaxyStorage.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameDataPlayerStatus.hpp"
#include "Game/System/GameEventFlag.hpp"
#include "Game/System/GameEventFlagChecker.hpp"
#include "Game/System/GameEventFlagStorage.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/System/GameRules.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaSave.hpp"
#include "Game/System/LumaSaveChunk.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaCalendar.hpp"
#include "Game/System/NebulaDataTables.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/System/SaveRequest.hpp"
#include "Game/System/ScenarioDataParser.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/Table.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/TextRunBuffer.hpp"

#include <nebula_game_api.h>
#include <nebula_module.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

// ---- The game and the host, stood in for ----

// The arenas: the C library's memory, through the global new[] so the delete[] the code under test uses matches it.
// The root: a place for the singletons' arena scope (SingletonHolder::init) to name, holding nothing.
namespace {
    alignas(16) unsigned char sRootPlace[64];
}  // namespace

NebulaArena* NebulaArena::sRoot = reinterpret_cast< NebulaArena* >(sRootPlace);

NebulaArena* NebulaArena::makeCurrent() {
    return this;
}

NebulaArena* NebulaArena::kept() {
    return root();
}

NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}

void* operator new[](size_t size, NebulaArena*, int) {
    return ::operator new[](size);
}

void* NebulaArena::alloc(u32 size, int, NebulaArena*) {
    return ::operator new[](size);
}

NebulaArena* Arenas::permanent() {
    return nullptr;
}

// The module's log, every line kept.
namespace {
    char sLog[32768];
    size_t sLogUsed;
}  // namespace

extern "C" void nebula_log(const char* format, ...) {
    va_list args;
    va_start(args, format);
    const int written = vsnprintf(sLog + sLogUsed, sizeof(sLog) - sLogUsed, format, args);
    va_end(args);
    if (written > 0) {
        sLogUsed += static_cast< size_t >(written);
        if (sLogUsed >= sizeof(sLog)) {
            sLogUsed = sizeof(sLog) - 1;
        }
    }
}

const char* SaveWorld::takeLog() {
    static char sTaken[sizeof(sLog)];
    memcpy(sTaken, sLog, sLogUsed + 1);
    sLogUsed = 0;
    sLog[0] = '\0';
    return sTaken;
}

// StringUtil.cpp is linked; the message system it calls is not reached.
namespace ReplaceTagProcessor {
    void ReplaceNumbers(TextRunBuffer*, const TextRuns&, const s32*, u32) {
        NEBULA_PANIC("the test reached the message system (ReplaceNumbers), which it leaves out");
    }
}  // namespace ReplaceTagProcessor

namespace MR {
    TextRuns getGameMessageDirect(const char*) {
        return TextRuns::none();
    }

    u32 getRaceBestTime(int) {
        return 0;
    }

    u32 getRaceCurrentTime() {
        return 0;
    }

    bool isNearZero(f32 x, f32 tolerance) {
        return (x < 0.0f ? -x : x) < tolerance;
    }
}  // namespace MR

// No table is attached: the story's progress table and the galaxy table read as empty.
Table::Table() : mData(nullptr), mName(nullptr) {
}

Table::~Table() {
}

bool Table::attach(const void* pData) {
    mData = static_cast< const TableData* >(pData);
    return true;
}

s32 Table::searchItemInfo(const char*) const {
    return -1;
}

const void* NebulaDataTables::getGalaxyInfoTable() {
    return nullptr;
}

const void* NebulaDataTables::getStoryProgressTable() {
    return nullptr;
}

// No story table: every event at progress 0.
StoryEventTable::StoryEventTable(const Table& rTable) : mTable(rTable), mProgress() {
}

// The galaxies (the scenario tables'): a name, its missions, its highest mission number and its stars.
namespace {
    struct TestGalaxy {
        const char* mName;
        s32 mScenarios;
        s32 mScenarioNoMax;
        s32 mPowerStars;
    };
}  // namespace

const char SaveWorld::cGarden[] = "NebulaTestGardenGalaxy";
const char SaveWorld::cLong[] = "NebulaTestLongGalaxy";
const char SaveWorld::cNoStar[] = "NebulaTestNoStarGalaxy";

namespace {
    const TestGalaxy cGalaxies[] = {
        {SaveWorld::cGarden, 3, 3, 3},
        {SaveWorld::cLong, 11, 11, 11},
        {SaveWorld::cNoStar, 2, 2, 0},
    };
    // With a mod away that brought the garden and eight of the long galaxy's missions.
    const TestGalaxy cFewer[] = {
        {SaveWorld::cLong, 3, 3, 3},
        {SaveWorld::cNoStar, 2, 2, 0},
    };
    const TestGalaxy* sGalaxies = cGalaxies;
    s32 sGalaxyNum = sizeof(cGalaxies) / sizeof(cGalaxies[0]);

    const TestGalaxy* galaxyOf(const GalaxyStatusAccessor& rAccessor) {
        return reinterpret_cast< const TestGalaxy* >(rAccessor.mScenarioData);
    }
}  // namespace

void SaveWorld::setModAway(bool isAway) {
    sGalaxies = isAway ? cFewer : cGalaxies;
    sGalaxyNum = isAway ? sizeof(cFewer) / sizeof(cFewer[0]) : sizeof(cGalaxies) / sizeof(cGalaxies[0]);
}

GalaxyStatusAccessor::GalaxyStatusAccessor(const ScenarioData* pScenarioData) : mScenarioData(pScenarioData) {
}

const char* GalaxyStatusAccessor::getName() const {
    return galaxyOf(*this) != nullptr ? galaxyOf(*this)->mName : "";
}

s32 GalaxyStatusAccessor::getScenarioNum() const {
    return galaxyOf(*this) != nullptr ? galaxyOf(*this)->mScenarios : 0;
}

s32 GalaxyStatusAccessor::getScenarioNoMax() const {
    return galaxyOf(*this) != nullptr ? galaxyOf(*this)->mScenarioNoMax : 0;
}

s32 GalaxyStatusAccessor::getPowerStarNum() const {
    return galaxyOf(*this) != nullptr ? galaxyOf(*this)->mPowerStars : 0;
}

ScenarioDataIter::ScenarioDataIter(const ScenarioDataParser* pParser, int index) : mParser(pParser), mCur(index) {
}

bool ScenarioDataIter::isEnd() const {
    return mCur >= sGalaxyNum;
}

void ScenarioDataIter::goNext() {
    mCur++;
}

GalaxyStatusAccessor ScenarioDataIter::makeAccessor() const {
    return GalaxyStatusAccessor(reinterpret_cast< const ScenarioData* >(&sGalaxies[mCur]));
}

ScenarioDataIter MR::makeBeginScenarioDataIter() {
    return ScenarioDataIter(nullptr, 0);
}

GalaxyStatusAccessor MR::makeGalaxyStatusAccessor(const char* pName) {
    for (s32 i = 0; i < sGalaxyNum; i++) {
        if (strcmp(sGalaxies[i].mName, pName) == 0) {
            return GalaxyStatusAccessor(reinterpret_cast< const ScenarioData* >(&sGalaxies[i]));
        }
    }
    return GalaxyStatusAccessor();
}

// The game's rules, mods (none), the clock and the save service's other halves.
s32 GameRules::maxCoins() {
    return 999;
}

s32 GameRules::maxStarBits() {
    return 9999;
}

s32 NebulaMods::hungryLumaSlots() {
    return 0;
}

s32 NebulaMods::hungryLumaPrice(s32) {
    return -1;
}

namespace {
    const NebulaCalendar::SaveTime cNow = 700000000;
}  // namespace

NebulaCalendar::SaveTime NebulaCalendar::now() {
    return cNow;
}

// No session save in these programs (save.session).
bool luma::save::sessionOn() {
    return false;
}

void luma::save::fileStored(u32, const u8*, u32) {
}

void luma::save::applyForgets(SaveDataHandler*, GameDataHolder*) {
}

const luma::modlog::Entry* luma::modlog::add(const LumaModLogEntry&, const char*) {
    return nullptr;
}

// The host's save requests: taken in order (the host's one save worker, FIFO), each with the host until the test ends
// it. A write's bytes are kept (lastWritten); a read ends with the bytes setReadBytes gave.
namespace {
    struct Request {
        const SaveRequest* mRequest;
        bool mPending;
        bool mDeliver;  // ended since the code last looked: a read's bytes not given yet
        SaveRequest::Result mResult;
    };
    const int cRequestNum = 16;
    Request sRequests[cRequestNum];
    int sRequestNum = 0;
    const SaveRequest* sOrder[64];  // the started requests still pending, oldest first
    int sOrderNum = 0;
    int sStarted = 0;
    bool sStartedWrite = false;
    s64 sClockNs = 1;
    u8 sWritten[1 << 20];
    u32 sWrittenSize = 0;
    u8 sReadBytes[1 << 20];
    u32 sReadSize = 0;

    Request* requestOf(const SaveRequest* pRequest) {
        for (int i = 0; i < sRequestNum; i++) {
            if (sRequests[i].mRequest == pRequest) {
                return &sRequests[i];
            }
        }
        if (sRequestNum == cRequestNum) {
            NEBULA_PANIC("the save tests' world holds more requests than it has room for");
        }
        sRequests[sRequestNum] = {pRequest, false, false, SaveRequest::Result_Done};
        return &sRequests[sRequestNum++];
    }

    uint64_t clockNs(void*) {
        return static_cast< uint64_t >(sClockNs);
    }
}  // namespace

// The host's services the save code asks: the steady clock.
extern "C" const NebulaHostServices* nebula_host(void) {
    static NebulaHostServices sHost;
    sHost.clock_ns = clockNs;
    return &sHost;
}

int SaveWorld::startedRequests() {
    return sStarted;
}

int SaveWorld::pendingRequests() {
    return sOrderNum;
}

bool SaveWorld::lastStartedWrite() {
    return sStartedWrite;
}

void SaveWorld::endRequest(int result) {
    if (sOrderNum == 0) {
        NEBULA_PANIC("the save tests' world ended a request when none was with the host");
    }
    const SaveRequest* const pRequest = sOrder[0];
    memmove(sOrder, sOrder + 1, sizeof(sOrder[0]) * static_cast< size_t >(sOrderNum - 1));
    sOrderNum--;
    Request* const pState = requestOf(pRequest);
    pState->mPending = false;
    pState->mDeliver = true;
    pState->mResult = static_cast< SaveRequest::Result >(result);
}

const u8* SaveWorld::lastWritten(u32* pSize) {
    *pSize = sWrittenSize;
    return sWritten;
}

void SaveWorld::setReadBytes(const u8* pBytes, u32 size) {
    if (size > sizeof(sReadBytes)) {
        NEBULA_PANIC("the save tests' read is larger than the world's room");
    }
    memcpy(sReadBytes, pBytes, size);
    sReadSize = size;
}

void SaveWorld::advanceClockNs(s64 ns) {
    sClockNs += ns;
}

SaveRequest::SaveRequest() : mName(nullptr), mType(Type_None), mBuffer(nullptr), mSize(0), mReadLength(nullptr) {
}

// A read the world ended gives its bytes when the code first looks.
bool SaveRequest::isDone() const {
    Request* const pState = requestOf(this);
    if (pState->mDeliver) {
        pState->mDeliver = false;
        if (mType == Type_Read) {
            if (mReadLength != nullptr) {
                *mReadLength = sReadSize;
            }
            // As the host's: a file longer than the room is not read, and says so (NEBULA_SAVE_TOO_LARGE).
            if (pState->mResult == Result_Done && sReadSize > mSize) {
                pState->mResult = Result_Corrupted;
            } else if (pState->mResult == Result_Done && mBuffer != nullptr) {
                memcpy(mBuffer, sReadBytes, sReadSize);
            }
        }
    }
    return !pState->mPending;
}

SaveRequest::Result SaveRequest::getResult() const {
    (void)isDone();
    return requestOf(this)->mResult;
}

void SaveRequest::start() {
    Request* const pState = requestOf(this);
    if (pState->mPending) {
        NEBULA_PANIC("a save request started while the host still had it");
    }
    pState->mPending = true;
    pState->mResult = Result_Pending;
    sOrder[sOrderNum++] = this;
    sStarted++;
    sStartedWrite = mType == Type_Write;
    if (mType == Type_Write) {
        sWrittenSize = mSize <= sizeof(sWritten) ? mSize : 0;
        memcpy(sWritten, mBuffer, sWrittenSize);
    }
}

const char* SaveRequest::setWriteSeq(const char* pName, const void* pBuffer, u32 size) {
    mType = Type_Write;
    mName = pName;
    mBuffer = const_cast< void* >(pBuffer);
    mSize = size;
    return pName;
}

const char* SaveRequest::setReadSeq(const char* pName, void* pBuffer, u32 capacity, u32* pLength) {
    mType = Type_Read;
    mName = pName;
    mBuffer = pBuffer;
    mSize = capacity;
    mReadLength = pLength;
    return pName;
}

// The flags as the save keeps them: the conditions of the game's progress are not this world's.
GameEventFlagChecker::GameEventFlagChecker(GameDataHolder* pHolder)
    : mDataHolder(pHolder), mFlagStorage(nullptr), mStoryEventProgress(nullptr) {
    // As the game's: the table's name and save-hash index, which the flags' reads ask.
    SingletonHolder< GameEventFlagTableInstance >::init();
    mFlagStorage = new GameEventFlagStorage();
}

bool GameEventFlagChecker::canOn(const char*) const {
    return false;
}

bool GameEventFlagChecker::isOn(const char* pFlagName) const {
    const GameEventFlag* const pFlag = GameEventFlagTable::findFlag(pFlagName);
    return pFlag != nullptr && (pFlag->mSaveFlag & 0x1) == 0 && mFlagStorage->isOn(pFlag);
}

bool GameEventFlagChecker::tryOn(const char*) {
    return false;
}

void GameEventFlagChecker::reset() {
    mFlagStorage->initializeData();
}

GameEventFlagStorage* GameEventFlagChecker::getChunk() {
    return mFlagStorage;
}

// ---- The set of values ----

namespace {
    const char cModId[] = "test.mod";
    const char cModKey[] = "best";
    const u8 cModValue[] = {1, 2, 3};
    const char cRace[] = "サーフィン[トライアル]";

    // The table's saved flags (mSaveFlag bit 0 clear): how many, and the nth.
    s32 savedFlagNum() {
        s32 num = 0;
        for (s32 i = 0; i < GameEventFlagTable::getTableSize(); i++) {
            num += (GameEventFlagTable::getFlag(i)->mSaveFlag & 0x1) == 0 ? 1 : 0;
        }
        return num;
    }

    const GameEventFlag* savedFlag(s32 nth) {
        for (s32 i = 0; i < GameEventFlagTable::getTableSize(); i++) {
            const GameEventFlag* const pFlag = GameEventFlagTable::getFlag(i);
            if ((pFlag->mSaveFlag & 0x1) == 0 && nth-- == 0) {
                return pFlag;
            }
        }
        return nullptr;
    }

    // The flags on in the set: user 1's, then user 2's (the others are off).
    bool isFlagOn(int user, s32 nth) {
        const s32 last = savedFlagNum() - 1;
        if (user == 1) {
            return nth == 0 || nth == 7 || nth == last;
        }
        return user == 2 && (nth == 1 || nth == last - 1);
    }

    // A spin driver path of the set.
    struct Path {
        int mUser;
        const char* mGalaxy;
        int mScenario;
        int mZone;
        int mId;
        f32 mRange;
    };

    const Path cPaths[] = {
        {1, SaveWorld::cGarden, 1, 0, 5, 1.0f},
        {1, SaveWorld::cGarden, 1, 2, 7, 0.5f},
        {1, SaveWorld::cNoStar, 2, 1, 3, 0.25f},
        {2, SaveWorld::cLong, 11, 3, 63, 1.0f},
    };

    // The file of user `user` and `kind` in pUserFile, its values those of a blank file.
    u8 sBlank[1 << 20];

    void becomeFile(UserFile* pUserFile, int user, SaveFileId::Kind kind) {
        pUserFile->resetAllData();
        const u32 game = pUserFile->makeGameDataBinary(sBlank, sizeof(sBlank));
        pUserFile->loadFromGameDataBinary({kind, user}, sBlank, game);
        const u32 config = pUserFile->makeConfigDataBinary(sBlank, sizeof(sBlank));
        pUserFile->loadFromConfigDataBinary({SaveFileId::Kind_Config, user}, sBlank, config);
    }
}  // namespace

void SaveWorld::fill(UserFile* pUserFile, int user, bool console) {
    becomeFile(pUserFile, user, user == 1 ? SaveFileId::Kind_Mario : SaveFileId::Kind_Luigi);
    GameDataHolder* const pHolder = pUserFile->mGameDataHolder;

    // Flags.
    for (s32 nth = 0; nth < savedFlagNum(); nth++) {
        if (isFlagOn(user, nth)) {
            pHolder->mEventFlagChecker->getChunk()->set(savedFlag(nth), true);
        }
    }

    // Paths, and one not drawn at all (not kept).
    for (const Path& rPath : cPaths) {
        if (rPath.mUser == user) {
            f32 range = 0.0f;
            const s32 index = pHolder->setupSpinDriverPathStorage(rPath.mGalaxy, rPath.mScenario, rPath.mZone, rPath.mId, &range);
            pHolder->updateSpinDriverPathStorage(rPath.mGalaxy, rPath.mScenario, index, rPath.mRange);
        }
    }
    f32 notDrawn = 0.0f;
    pHolder->setupSpinDriverPathStorage(cGarden, 3, 0, 9, &notDrawn);

    if (user == 1) {
        pHolder->setPowerStar(cGarden, 1, true);
        pHolder->setPowerStar(cGarden, 3, true);
        pHolder->onGalaxyScenarioFlagAlreadyVisited(cGarden, 2);
        pHolder->makeGalaxyScenarioAccessor(cGarden, 1).updateMaxCoinNum(123);
        pHolder->setPowerStar(cLong, 10, true);
        pHolder->setPowerStar(cLong, 11, true);
        pHolder->onGalaxyScenarioFlagAlreadyVisited(cLong, 9);
        pHolder->makeGalaxyScenarioAccessor(cLong, 10).updateMaxCoinNum(77);
        pHolder->makeGalaxyScenarioAccessor(cLong, 11).updateMaxCoinNum(999);

        pHolder->setGameEventValue("LibraryOpenNewStarCount", 7);
        pHolder->setGameEventValue("MissNum", 321);
        pHolder->setGameEventValue("Comet1Status", 0x1234);
        pHolder->setRaceBestTime(cRace, 0x00012345);

        pHolder->mPlayerStatus->mStoryProgress = 5;
        pHolder->addStockedStarPiece(1234);
        pHolder->addPlayerLeft(8);  // 12: the next session starts with lives (isPlayerLeftSupply)
        pHolder->addStarPieceGivingToTicoSeed(8, 300);
        pHolder->addStarPieceGivingToTicoSeed(15, 999);

        if (!console) {
            pHolder->getLumaChunk()->set(cModId, cModKey, cModValue, sizeof(cModValue));
        }

        const u32 icon = ConfigDataMii::IconId_Peach;
        pUserFile->setCreated();
        pUserFile->setMiiOrIconId(nullptr, &icon);
        pUserFile->setLastLoadedMario(true);
        pUserFile->mConfigDataHolder->onCompleteEndingMario();
        pUserFile->updateLastModified();
    } else {
        pHolder->setPowerStar(cGarden, 2, true);
        pHolder->makeGalaxyScenarioAccessor(cGarden, 3).updateMaxCoinNum(50);

        pHolder->setGameEventValue("MissNum", 5);
        pHolder->setGameEventValue("WarpPodSaveBits", 0xA5A5);

        pHolder->mPlayerStatus->mStoryProgress = 2;
        pHolder->addStockedStarPiece(99);
        pHolder->addPlayerLeft(-1);  // 3
        pHolder->addStarPieceGivingToTicoSeed(9, 5);

        Mii::Id mii;
        for (u32 i = 0; i < sizeof(mii.data); i++) {
            mii.data[i] = static_cast< u8 >(0x11 * (i + 1));
        }
        pUserFile->setCreated();
        pUserFile->setMiiOrIconId(&mii, nullptr);
        pUserFile->setLastLoadedMario(false);
        pUserFile->updateLastModified();
    }
}

// The check reads the file's records: built only with them (the generator at the base fills alone).
#ifndef SAVE_WORLD_FILL_ONLY
namespace {
    int sFailures;
    const char* sWhere;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s: %s\n", sWhere, pWhat);
            sFailures++;
        }
    }
}  // namespace

int SaveWorld::check(UserFile* pUserFile, int user, const char* pWhere, bool chunks, bool console) {
    sFailures = 0;
    sWhere = pWhere;
    GameDataHolder* const pHolder = pUserFile->mGameDataHolder;
    const bool filled = user >= 1 && user <= cFilledUsers;

    // Flags.
    bool flags = true;
    for (s32 nth = 0; nth < savedFlagNum(); nth++) {
        flags = flags && pHolder->mEventFlagChecker->getChunk()->isOn(savedFlag(nth)) == isFlagOn(user, nth);
    }
    expect(flags, "the flags on are the set's");

    // Galaxies.
    const bool one = user == 1;
    const bool two = user == 2;
    expect(pHolder->hasPowerStar(cGarden, 1) == one && pHolder->hasPowerStar(cGarden, 2) == two &&
               pHolder->hasPowerStar(cGarden, 3) == one,
           "the garden's stars");
    expect(pHolder->isOnGalaxyScenarioFlagAlreadyVisited(cGarden, 2) == one &&
               !pHolder->isOnGalaxyScenarioFlagAlreadyVisited(cGarden, 1),
           "the garden's visits");
    expect(pHolder->makeGalaxyScenarioAccessor(cGarden, 1).getMaxCoinNum() == (one ? 123 : 0) &&
               pHolder->makeGalaxyScenarioAccessor(cGarden, 3).getMaxCoinNum() == (two ? 50 : 0),
           "the garden's coins");
    expect(pHolder->hasPowerStar(cLong, 10) == one && pHolder->hasPowerStar(cLong, 11) == one && !pHolder->hasPowerStar(cLong, 9),
           "the stars past the eighth mission");
    expect(pHolder->isOnGalaxyScenarioFlagAlreadyVisited(cLong, 9) == one && !pHolder->isOnGalaxyScenarioFlagAlreadyVisited(cLong, 10),
           "a visit past the eighth mission");
    expect(pHolder->makeGalaxyScenarioAccessor(cLong, 10).getMaxCoinNum() == (one ? 77 : 0) &&
               pHolder->makeGalaxyScenarioAccessor(cLong, 11).getMaxCoinNum() == (one ? 999 : 0),
           "the coins past the eighth mission");
    expect(pHolder->calcCurrentPowerStarNum() == (one ? 4 : two ? 1 : 0), "the stars in all");

    // Values.
    expect(pHolder->getGameEventValue("LibraryOpenNewStarCount") == (one ? 7 : 1), "LibraryOpenNewStarCount");
    expect(pHolder->getGameEventValue("MissNum") == (one ? 321 : two ? 5 : 0), "MissNum");
    expect(pHolder->getGameEventValue("Comet1Status") == (one ? 0x1234 : 0), "Comet1Status");
    expect(pHolder->getGameEventValue("WarpPodSaveBits") == (two ? 0xA5A5 : 0), "WarpPodSaveBits");
    expect(pHolder->getRaceBestTime(cRace) == (one ? 0x00012345u : static_cast< u32 >(NebulaFrameClock::stepsOfSeconds(90))), "the race's best time");

    // The player: the lives saved are the next session's (read back from the file's record).
    expect(pHolder->mPlayerStatus->mStoryProgress == (one ? 5 : two ? 2 : 0), "the story's progress");
    expect(pHolder->getStockedStarPieceNum() == (one ? 1234 : two ? 99 : 0), "the stocked star bits");
    expect(pHolder->isPlayerLeftSupply() == one, "the lives the next session starts with");
    u8* const pFile = new u8[1 << 20];
    const u32 size = pHolder->makeFileBinary(pFile, 1 << 20);
    u32 sizeAt = 0;
    u32 dataAt = 0;
    u32 dataSize = 0;
    u32 lives = 0;
    if (BinaryDataChunkHolder::findRecord(pFile, size, "player", &sizeAt, &dataAt, &dataSize) && dataSize == 12) {
        memcpy(&lives, pFile + dataAt + 8, sizeof(lives));
    }
    delete[] pFile;
    // Read as chunks only to convert: the lives are as saved, so the record made holds them. A record's load starts them again.
    const s32 left = chunks ? (one ? 12 : two ? 3 : 4) : 4;
    expect(pHolder->getPlayerLeft() == left && lives == static_cast< u32 >(left),
           chunks ? "the lives as saved, for the record made from the file" : "the lives start again on a load");

    // The star bits given.
    expect(pHolder->getStarPieceNumGivingToTicoSeed(8) == (one ? 300 : 0) && pHolder->getStarPieceNumGivingToTicoSeed(15) == (one ? 999 : 0) &&
               pHolder->getStarPieceNumGivingToTicoSeed(9) == (two ? 5 : 0),
           "the star bits given to the hungry lumas");

    // Paths: each of the set's drawn as far as it was; the one not drawn is not kept (a new one is registered).
    for (const Path& rPath : cPaths) {
        f32 range = -1.0f;
        const s32 index = pHolder->setupSpinDriverPathStorage(rPath.mGalaxy, rPath.mScenario, rPath.mZone, rPath.mId, &range);
        expect(index >= 0 && range == (rPath.mUser == user ? rPath.mRange : 0.0f), "a spin driver's path");
    }
    f32 notDrawn = -1.0f;
    pHolder->setupSpinDriverPathStorage(cGarden, 3, 0, 9, &notDrawn);
    expect(notDrawn == 0.0f, "a path not drawn");

    // Mods' values.
    u8 value[8] = {};
    const s64 length = pHolder->getLumaChunk()->get(cModId, cModKey, value, sizeof(value));
    expect(one && !console ? length == static_cast< s64 >(sizeof(cModValue)) && memcmp(value, cModValue, sizeof(cModValue)) == 0
                           : length < 0,
           "a mod's value");

    // The config.
    u32 icon = 0;
    u8 mii[8] = {};
    const bool hasIcon = pUserFile->getIconId(&icon);
    const bool hasMii = pUserFile->getMiiId(mii);
    expect(pUserFile->isCreated() == filled, "created");
    if (one) {
        expect(hasIcon && icon == ConfigDataMii::IconId_Peach && !hasMii, "the icon");
        expect(pUserFile->isLastLoadedMario() && pUserFile->mConfigDataHolder->isOnCompleteEndingMario() &&
                   !pUserFile->mConfigDataHolder->isOnCompleteEndingLuigi(),
               "the last character and the endings");
    } else if (two) {
        bool same = hasMii && !hasIcon;
        for (u32 i = 0; i < sizeof(mii); i++) {
            same = same && mii[i] == static_cast< u8 >(0x11 * (i + 1));
        }
        expect(same, "the Mii");
        expect(!pUserFile->isLastLoadedMario() && !pUserFile->mConfigDataHolder->isOnCompleteEndingMario(), "the last character");
    } else {
        expect(hasIcon && icon == ConfigDataMii::IconId_Mario && pUserFile->isLastLoadedMario(), "a blank config");
    }
    expect(pUserFile->getLastModified() == (filled ? cNow : 0), "the last save's time");

    return sFailures;
}
#endif
