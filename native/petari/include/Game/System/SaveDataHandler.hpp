#pragma once

#include "Game/System/SaveFileId.hpp"
#include "Game/System/SaveRequest.hpp"
#include <nebula_types.h>

class UserFile;

// The save: each user's files in memory, read from and written to one file through the host (save_request).
class SaveDataHandler {
public:
    SaveDataHandler(const UserFile*);

    // The save's file at `index`: Nebula.sav, then its copies. False past the last. A console save is never read here:
    // the importer converts it (convertSave, acceptStartImport). Neither request waits: one asked while the host still
    // has the one before is queued and started by isDone when that one ends (a later ask replaces it).
    bool requestLoadSaveData(int index);
    // What the read found: taken into memory, or not usable.
    bool acceptLoaded();
    // The save format of the file the last acceptLoaded refused because a newer Nebula wrote it (above the one this
    // build writes); 0 when it was not that.
    u32 getNewerFormat() const {
        return mNewerFormat;
    }
    // The last read save (acceptLoaded, convertSave, acceptStartImport) was of an older form, its files converted to
    // Nebula.sav's records: a version 4 Nebula.sav or a console GameData.bin. False for a Nebula.sav of this build's
    // form, read as it is.
    bool wasConverted() const {
        return mConverted;
    }
    void initializeUserFileMemory(int, const UserFile*);
    // Every user file in memory as `pUserFile` (a blank one: as the start holds them before the save is read).
    void initializeAllUserFileMemory(const UserFile* pUserFile);
    void copyUserFileMemory(int, int);
    const u8* getFile(SaveFileId, u32* pSize) const;
    void storeUserFile(const UserFile*);
    void requestSaveSaveData();
    // pSrc's game data and config into pDst, as a save and a load of them would (the backup the sequence keeps).
    void copyUserFile(UserFile* pDst, const UserFile* pSrc);
    // The request asked last is done. A write still with the host cStuckNs after it was asked (a drive that stopped
    // answering) is done too, failed (getLastResult): the game's save flow says the save failed, and later requests wait
    // behind it. A read is waited for as long as it takes (an unanswered read failed would be read as no save), but past
    // the same bound isLoadStuck says so (SV8). A write the drive refused is tried once more by itself before it is
    // answered failed (SV1).
    bool isDone();
    // Nothing is with the host and nothing waits to be: a write answered as stuck counts until the host ends it. Where
    // saves go may then change (save.session).
    bool isIdle();
    SaveRequest::Result getLastResult() const;
    // SV8: the read asked last has been with the host cStuckNs and is still waited for (isDone false): the load asks the
    // player whether to wait on (keepWaiting) or play without saving.
    bool isLoadStuck() const {
        return mLoadStuck;
    }
    // SV8: the player waits on for the stuck read: isLoadStuck is false again until cStuckNs more pass.
    void keepWaiting();
    // SV3: the last load's files salvaged from damaged copies: kept over the copy acceptLoaded read, or (acceptSalvage)
    // all there is when no copy could be read whole.
    u32 getRestoredNum() const {
        return mRestoredNum;
    }
    // SV3: no copy could be read whole: the files of the damaged copies whose own checks hold, in memory (the rest
    // as they were: empty). False when there were none.
    bool acceptSalvage();
    // Writes the host can have at once (SV7): every save goes to the host when it is asked, so the exit counts it.
    static const u32 cWriteSlots = 3;
    // RC5: writes that ended done since the start, and the current file's Power Stars the latest of them held (-1 before
    // any, or when it was made with no file in play). Star-count unlocks wait for a committed save.
    static u32 getCommittedSaveNum();
    static s32 getCommittedPowerStarNum();
    // RC5: the current file's Power Stars in the files the next writes hold (-1: no file in play). The save sequence
    // sets it before it asks for a save.
    void setPowerStarsOfSave(s32 stars) {
        mNextPowerStars = stars;
    }
    // Ten seconds: a slow card or network folder writes Nebula.sav well within it.
    static const s64 cStuckNs = 10000000000ll;
    // FORGET (services/save.md 5): `pId`'s values out of each game-data file in memory (written by the next save). True
    // when a file held some.
    bool forgetLumaMod(const char* pId);
    bool forgetModGalaxies(const char* pId);

    // save.game's export (services/save.md 8): user file `user` (1 to 6) in the export form, cExportMagic, u16 version
    // 1, u16 parts 3, then Mario's game data, Luigi's and the config, each u32 length and its bytes; the frame's
    // numbers little-endian, each part as Nebula.sav holds it. The loaded file's game data for its character and its
    // config (pLoaded: the loaded user file, else null) as the game's next save would write them, every other part as
    // stored. Export_Ok: *ppBytes is new[] (the caller deletes it) of *pLength bytes.
    enum ExportResult {
        Export_Ok,
        Export_Empty,  // the user file is not created
        Export_Memory,
    };
    static const u32 cExportHead = 8;
    static const char cExportMagic[5];
    ExportResult makeExport(int user, const UserFile* pLoaded, u8** ppBytes, u32* pLength);
    // save.game's offer (services/save.md 8): the export form's parts (Mario's game data, Luigi's, the config) in
    // ppParts and pSizes, each pointing into pBytes (never null). False: not the form (the magic, version 1, 3 parts,
    // the lengths framing exactly `length` bytes).
    static bool splitExport(const u8* pBytes, u32 length, const u8* ppParts[], u32 pSizes[]);
    // User file `user` (1 to 6) in memory replaced by the parts, kind by kind, as copyUserFileMemory copies a file;
    // the next save writes it.
    void replaceUserFile(int user, const u8* const ppParts[], const u32 pSizes[]);

    // The settings' per-file import (nebula_save_import.h). Each call on the game thread, with no request with the host.
    // `pBytes` (a Nebula.sav, or a GameData.bin of any version) read as the start reads a save, an older form's files
    // made again as records, and written in Nebula.sav's form into *ppSave (new[]; the caller deletes it). False:
    // neither form, damaged, or no memory.
    bool convertSave(u8* pBytes, u32 length, u8** ppSave, u32* pLength);
    // The importer's console save for the start (nebula_save_import_start): a GameData.bin an earlier version left, which
    // the host found with no Nebula.sav beside it. Kept by the caller for the process's life; taken once.
    static void setStartImport(const u8* pBytes, u32 length);
    // When the start's load found no Nebula.sav: the start's console save, if the importer gave one, converted into
    // memory as convertSave converts it (wasConverted: the game then writes Nebula.sav at once). False: none was
    // given, it was taken already, or it does not read.
    bool acceptStartImport();
    // The save in memory in Nebula.sav's form, as the next save writes it (new[]; the caller deletes it). False: no
    // memory.
    bool makeSave(u8** ppSave, u32* pLength);
    // A Nebula.sav (new[], as makeSave's) whose only files are user `user`'s three parts of an export (splitExport).
    bool makeSaveOfExport(int user, const u8* const ppParts[], const u32 pSizes[], u8** ppSave, u32* pLength);
    // A Nebula.sav these make: each file (cFileNum, by user then kind) pointing into it, empty when it has no row for
    // one. False: not one.
    static bool splitSave(const u8* pSave, u32 length, const u8* ppParts[], u32 pSizes[]);
    static const u32 cFileNum = 18;  // 6 users, 3 kinds

private:
    // Indexed by user, then kind.
    struct File {
        u8* mData;
        u32 mSize;
        u32 mRoom;
    };

    // A read file into `pFiles` (cFileNum of them): a Nebula.sav, or (readOld, the importer's conversion only) a console
    // GameData.bin; `pName` names it in the log.
    bool readNative(const u8* pBytes, u32 length, const char* pName, File* pFiles);
    bool readOld(u8* pBytes, u32 length, const char* pName, File* pFiles);
    // A file of the console's chunk layout (in the Wii's order when oldOrder) made again as records into pFiles; one
    // that does not load is put as it is, so its slot reads as damaged. False for that.
    bool convertChunkFile(SaveFileId file, bool oldOrder, const u8* pData, u32 size, File* pFiles);
    // Null for a user past the last.
    File* findFile(SaveFileId) const;
    void setFile(SaveFileId, const u8*, u32);
    // setFile into `pFiles`: the save in memory (mFiles, its mods' values counted), or another set.
    void putFile(File* pFiles, SaveFileId, const u8*, u32);
    // Nebula.sav of `pFiles`: its size, then the file made into `pOut` (that size).
    static u32 saveSize(const File* pFiles);
    static void makeSaveInto(const File* pFiles, u8* pOut, u32 total);
    // mMake made big enough for pUserFile's game data: the fixed part's room and its mods' values (services/save.md).
    void fitMake(const UserFile* pUserFile);
    // mMake made at least `room` bytes.
    void growMake(u32 room);
    // pUserFile's game data or config made into mMake, mMake grown until the file fits: its size.
    u32 makeGameData(const UserFile* pUserFile);
    u32 makeConfigData(const UserFile* pUserFile);
    // The request started now: mBuffer is the host's until it ends.
    void startLoad(int index);
    // A write on request `slot` (0: mSaveRequest and mBuffer, the reads' too; 1 and 2: mWriteRequests).
    void startSave(int slot);
    SaveRequest* slotRequest(int slot) const;
    // A request the host does not have, or -1.
    int freeWriteSlot() const;
    static SaveFileId fileOfIndex(u32 index);
    void salvage(const u8* pBytes, u32 length, const char* pName);
    void clearSalvage();

    SaveRequest* mSaveRequest;
    int mReadIndex;
    u32 mReadLength;
    u8* mBuffer;
    u32 mBufferRoom;
    File* mFiles;
    u8* mMake;
    u32 mMakeRoom;
    // The room a file takes without mods' values, and room beside it.
    u32 mBaseRoom;
    u32 mNewerFormat = 0;
    bool mConverted = false;
    // The request asked while the host had the one before (started by isDone), when the last ask was made
    // (NebulaClock), whether it was a write, and whether it was answered as stuck.
    enum Queued { Queued_None, Queued_Load, Queued_Save };
    Queued mQueued = Queued_None;
    int mQueuedIndex = 0;
    s64 mAskedNs = 0;
    bool mAskedWrite = false;
    bool mStuck = false;
    bool mLoadStuck = false;
    // SV1: the write asked last has been tried again once.
    bool mWriteRetried = false;
    // SV7: the writes' other requests and buffers, and the request asked last.
    SaveRequest* mWriteRequests[cWriteSlots - 1];
    u8* mWriteBuffers[cWriteSlots - 1];
    u32 mWriteRooms[cWriteSlots - 1];
    int mLastSlot = 0;
    // RC5: each write's Power Stars, and whether the asked write's end was counted.
    s32 mSlotPowerStars[cWriteSlots] = {-1, -1, -1};
    s32 mNextPowerStars = -1;
    bool mCommitCounted = true;
    static u32 sCommittedSaveNum;
    static s32 sCommittedPowerStarNum;
    // SV3: files salvaged from this load's damaged copies, by user then kind (the newest copy's first).
    File mSalvage[cFileNum];
    bool mSalvaged[cFileNum];
    u32 mRestoredNum = 0;
};
