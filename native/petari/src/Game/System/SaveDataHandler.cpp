#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/ConfigDataHolder.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/LumaSave.hpp"
#include "Game/System/LumaSaveChunk.hpp"
#include "Game/System/SaveBinary.hpp"
#include "Game/System/SaveDataFileAccessor.hpp"
#include "Game/System/SaveFileFormat.hpp"
#include "Game/System/SaveRequest.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaClock.hpp"
#include <nebula_module.h>
#include <cstring>

namespace {
    // Nebula.sav: "NBSV", the version, the CRC-32 of everything after the header, the file count; a row per file
    // (its name, its size); the files, side by side. Little-endian. Version 5: each file named, sized records with a
    // version (BinaryDataChunkHolder.hpp, SaveRecordFile). Version 4 held each file in the console's chunk layout: it is
    // read once and its files made again as records; the host keeps the version 4 file as Nebula.sav.v4 when the game
    // first writes over it (runtime/src/save_files.cpp, keep_other_format). A console GameData.bin is never read by
    // the load: the importer converts it (convertSave, or at the start acceptStartImport) and keeps it (P-205).
    const char cSaveFileName[] = "Nebula.sav";
    const char* const cReadNames[] = {"Nebula.sav", "Nebula.sav.1", "Nebula.sav.2"};
    const u32 cMagic = 0x5653424E;
    const u32 cVersion = 5;
    const u32 cChunkVersion = 4;
    const u32 cHeaderSize = 16;
    const u32 cRowNameSize = 16;
    const u32 cRowSize = cRowNameSize + 4;
    const u32 cUserFiles = 6;
    // By SaveFileId::Kind.
    const char* const cKinds[] = {"mario", "luigi", "config"};
    const u32 cKindNum = SaveFileId::Kind_Num;
    // A user file's room past which the save is not made (no file of this game comes near it).
    const u32 cMostFileRoom = 64 * 1024 * 1024;

    // The user file an old file's files are read into to be made again as records; made once, on the game thread.
    UserFile* sConvertScratch = nullptr;

    // The importer's console save for the start (setStartImport): the host's bytes, taken once.
    const u8* sStartImport = nullptr;
    u32 sStartImportLength = 0;

    // A file's name in Nebula.sav and the old saves: its kind, then its user ("luigi3").
    void makeFileName(char (&rName)[cRowNameSize], SaveFileId file) {
        nebula_snprintf(rName, sizeof(rName), "%s%1d", cKinds[file.mKind], file.mUser);
    }

    // The file of a name makeFileName writes; false for any other name.
    bool parseFileName(const char* pName, SaveFileId* pFile) {
        for (u32 kind = 0; kind < cKindNum; kind++) {
            const u32 length = static_cast< u32 >(strlen(cKinds[kind]));
            if (!MR::isEqualStringPrefix(pName, cKinds[kind]) || pName[length] == '\0' || pName[length + 1] != '\0') {
                continue;
            }
            const u32 user = static_cast< u32 >(pName[length] - '0');
            if (user < 1 || user > cUserFiles) {
                return false;
            }
            pFile->mKind = static_cast< SaveFileId::Kind >(kind);
            pFile->mUser = static_cast< s32 >(user);
            return true;
        }
        return false;
    }

    u32 sCrcTable[256];

    void initCrcTable() {
        for (u32 i = 0; i < 256; i++) {
            u32 value = i;
            for (s32 bit = 0; bit < 8; bit++) {
                value = (value & 1) != 0 ? 0xEDB88320u ^ (value >> 1) : value >> 1;
            }
            sCrcTable[i] = value;
        }
    }

    u32 crc32(const u8* pData, u32 size) {
        u32 value = 0xFFFFFFFFu;
        for (u32 i = 0; i < size; i++) {
            value = sCrcTable[(value ^ pData[i]) & 0xFF] ^ (value >> 8);
        }
        return value ^ 0xFFFFFFFFu;
    }

    u32 readU32(const u8* pSrc) {
        u32 value;
        memcpy(&value, pSrc, sizeof(value));
        return value;
    }

    void writeU32(u8* pDst, u32 value) {
        memcpy(pDst, &value, sizeof(value));
    }
}  // namespace

SaveDataHandler::SaveDataHandler(const UserFile* pUserFile)
    : mSaveRequest(new SaveRequest()), mReadIndex(0), mReadLength(0), mBuffer(nullptr), mBufferRoom(0), mFiles(nullptr),
      mMake(nullptr), mMakeRoom(0), mBaseRoom(0) {
    initCrcTable();

    // What a file takes in this game with its mods, and room beside it.
    u32 probeRoom = 0x100000;
    u32 needed = 0;
    while (needed == 0 && probeRoom <= cMostFileRoom) {
        u8* const pProbe = new u8[probeRoom];
        needed = pUserFile->makeGameDataBinary(pProbe, probeRoom);
        delete[] pProbe;
        probeRoom *= 2;
    }
    mBaseRoom = needed * 2 + 0x1000;
    mMakeRoom = mBaseRoom;
    mMake = new (Arenas::permanent(), 0) u8[mMakeRoom];
    mBufferRoom = (mMakeRoom + cRowSize) * cUserFiles * cKindNum + cHeaderSize;
    mBuffer = new (Arenas::permanent(), 0) u8[mBufferRoom];

    mFiles = new (Arenas::permanent(), 0) File[cUserFiles * cKindNum];
    for (u32 i = 0; i < cUserFiles * cKindNum; i++) {
        mFiles[i].mData = nullptr;
        mFiles[i].mSize = 0;
        mFiles[i].mRoom = 0;
    }

    initializeAllUserFileMemory(pUserFile);
}

void SaveDataHandler::initializeAllUserFileMemory(const UserFile* pUserFile) {
    for (u32 user = 0; user < cUserFiles; user++) {
        initializeUserFileMemory(user + 1, pUserFile);
    }
}

bool SaveDataHandler::requestLoadSaveData(int index) {
    if (static_cast< u32 >(index) >= ARRAY_SIZEU(cReadNames)) {
        return false;
    }
    mAskedNs = NebulaClock::nowNs();
    mAskedWrite = false;
    mStuck = false;
    if (!mSaveRequest->isDone()) {
        mQueued = Queued_Load;
        mQueuedIndex = index;
        return true;
    }
    mQueued = Queued_None;
    startLoad(index);
    return true;
}

void SaveDataHandler::startLoad(int index) {
    mReadIndex = index;
    mReadLength = 0;
    mSaveRequest->setReadSeq(cReadNames[index], mBuffer, mBufferRoom, &mReadLength);
    mSaveRequest->start();
}

bool SaveDataHandler::acceptLoaded() {
    mNewerFormat = 0;
    mConverted = false;
    return readNative(mBuffer, mReadLength, cReadNames[mReadIndex], mFiles);
}

void SaveDataHandler::setStartImport(const u8* pBytes, u32 length) {
    sStartImport = pBytes;
    sStartImportLength = pBytes != nullptr ? length : 0;
}

bool SaveDataHandler::acceptStartImport() {
    if (sStartImport == nullptr || sStartImportLength == 0) {
        return false;
    }
    const u8* const pBytes = sStartImport;
    const u32 length = sStartImportLength;
    sStartImport = nullptr;
    sStartImportLength = 0;

    // Read through the handler's buffer: the console file's accessor takes it writable.
    if (length > mBufferRoom) {
        delete[] mBuffer;
        mBufferRoom = length;
        mBuffer = new (Arenas::permanent(), 0) u8[mBufferRoom];
    }
    memcpy(mBuffer, pBytes, length);
    mNewerFormat = 0;
    mConverted = false;
    return readOld(mBuffer, length, "the console save an earlier version left", mFiles);
}

bool SaveDataHandler::readNative(const u8* pBytes, u32 length, const char* pName, File* pFiles) {
    if (length < cHeaderSize || readU32(pBytes) != cMagic) {
        return false;
    }

    const u32 version = readU32(pBytes + 4);
    const u32 count = readU32(pBytes + 12);
    if (version > cVersion) {
        // Not damaged: a later Nebula's format, which this build cannot read and must never write over.
        nebula_log("save: %s was written by a newer Nebula (save format %u; this one reads %u)\n", pName, version, cVersion);
        mNewerFormat = version;
        return false;
    }
    if ((version != cVersion && version != cChunkVersion) || count > (length - cHeaderSize) / cRowSize ||
        readU32(pBytes + 8) != crc32(pBytes + cHeaderSize, length - cHeaderSize)) {
        nebula_log("save: %s is damaged\n", pName);
        return false;
    }

    const u32 rows = cHeaderSize + count * cRowSize;
    u32 place = rows;
    for (u32 i = 0; i < count; i++) {
        const u32 size = readU32(pBytes + cHeaderSize + i * cRowSize + cRowNameSize);
        if (size > length - place) {
            nebula_log("save: %s is damaged\n", pName);
            return false;
        }
        place += size;
    }

    place = rows;
    for (u32 i = 0; i < count; i++) {
        const u8* const pRow = pBytes + cHeaderSize + i * cRowSize;
        char name[cRowNameSize + 1];  // a row's name in Nebula.sav is cRowNameSize bytes; the terminator is ours
        memcpy(name, pRow, cRowNameSize);
        name[cRowNameSize] = '\0';
        const u32 size = readU32(pRow + cRowNameSize);
        SaveFileId file;
        if (parseFileName(name, &file)) {
            if (version == cVersion) {
                putFile(pFiles, file, pBytes + place, size);
            } else {
                convertChunkFile(file, false, pBytes + place, size, pFiles);
            }
        }
        place += size;
    }

    mConverted = version != cVersion;
    if (mConverted) {
        nebula_log("save: read %s, save format %u: its files converted once to format %u\n", pName, version, cVersion);
    } else {
        nebula_log("save: read %s\n", pName);
    }
    return true;
}

bool SaveDataHandler::convertChunkFile(SaveFileId file, bool oldOrder, const u8* pData, u32 size, File* pFiles) {
    if (sConvertScratch == nullptr) {
        sConvertScratch = new UserFile();
    }
    UserFile* const pUserFile = sConvertScratch;
    pUserFile->resetAllData();
    bool loaded = false;
    {
        const OldSaveOrder order(oldOrder);  // the Wii's order for this read only
        if (file.mKind != SaveFileId::Kind_Config) {
            pUserFile->loadFromChunkGameDataBinary(file, pData, size);
            loaded = !pUserFile->mIsGameDataCorrupted;
        } else {
            pUserFile->loadFromChunkConfigDataBinary(file, pData, size);
            loaded = !pUserFile->mIsConfigDataCorrupted;
        }
    }
    u32 made = 0;
    if (loaded) {
        made = file.mKind != SaveFileId::Kind_Config ? makeGameData(pUserFile) : makeConfigData(pUserFile);
    }

    // A file that does not load stays as it is: its slot reads as damaged.
    if (made != 0) {
        putFile(pFiles, file, mMake, made);
    } else {
        putFile(pFiles, file, pData, size);
    }
    return made != 0;
}

// A console save (the importer's conversion only: convertSave, acceptStartImport), once: the new file is written from
// what this keeps, the old file stays as it was.
bool SaveDataHandler::readOld(u8* pBytes, u32 length, const char* pName, File* pFiles) {
    NebulaSaveFormat::Header header;
    const NebulaSaveFormat::Error error = NebulaSaveFormat::validate(pBytes, length, header);
    if (error != NebulaSaveFormat::Error::None) {
        nebula_log("save: %s: %s\n", pName, NebulaSaveFormat::message(error));
        return false;
    }

    // The file table, then each file, read in the file's order (the Wii's big-endian, else host order); each file made
    // again as records. The table's count and offsets are numbers of the file's order too.
    const bool oldOrder = header.format == NebulaSaveFormat::Format::Wii2;
    struct Part {
        SaveFileId mId;
        u8* mData;
        u32 mSize;
    };
    Part parts[24];  // NebulaSaveFormat::validate: fewer than 24 entries
    u32 count = 0;
    {
        const OldSaveOrder order(oldOrder);
        SaveDataFileAccessor file(pBytes);
        const u32 num = file.getUserFileInfoNum();
        for (u32 i = 0; i < num && count < ARRAY_SIZEU(parts); i++) {
            const char* const pFileName = file.getFileName(i);
            SaveDataUserFileInfo info;
            file.makeUserFileInfo(&info, pFileName);
            SaveFileId id;
            if (info.mData == nullptr || info.mKind == SaveDataUserFileKind_SysConf || !parseFileName(pFileName, &id)) {
                continue;
            }
            parts[count++] = {id, info.mData, info.mDataSize};
        }
    }
    for (u32 i = 0; i < count; i++) {
        convertChunkFile(parts[i].mId, oldOrder, parts[i].mData, parts[i].mSize, pFiles);
    }

    mConverted = true;
    nebula_log("save: read %s, a console save: its files converted once to format %u\n", pName, cVersion);
    return true;
}

SaveDataHandler::File* SaveDataHandler::findFile(SaveFileId file) const {
    if (file.mUser < 1 || static_cast< u32 >(file.mUser) > cUserFiles || file.mKind >= cKindNum) {
        return nullptr;
    }

    return &mFiles[(file.mUser - 1) * cKindNum + file.mKind];
}

void SaveDataHandler::setFile(SaveFileId file, const u8* pData, u32 size) {
    putFile(mFiles, file, pData, size);
}

void SaveDataHandler::putFile(File* pFiles, SaveFileId file, const u8* pData, u32 size) {
    if (file.mUser < 1 || static_cast< u32 >(file.mUser) > cUserFiles || file.mKind >= cKindNum) {
        return;
    }
    File* const pFile = &pFiles[(file.mUser - 1) * cKindNum + file.mKind];
    const bool memory = pFiles == mFiles;

    if (size > pFile->mRoom) {
        delete[] pFile->mData;
        // The save in memory lives as long as the game; an imported save's files only while it is read.
        pFile->mData = memory ? new (Arenas::permanent(), 0) u8[size] : new u8[size];
        pFile->mRoom = size;
    }

    if (size != 0) {
        memcpy(pFile->mData, pData, size);
    }
    pFile->mSize = size;
    // The REMOVED MODS line's count of mods' values in memory (services/save.md 5).
    if (memory && file.mKind != SaveFileId::Kind_Config) {
        luma::save::fileStored(static_cast< u32 >(file.mUser - 1) * 2 + file.mKind, pFile->mData, pFile->mSize);
    }
}

bool SaveDataHandler::forgetLumaMod(const char* pId) {
    bool held = false;
    for (u32 user = 1; user <= cUserFiles; user++) {
        for (u32 kind = 0; kind < SaveFileId::Kind_Config; kind++) {
            const SaveFileId id = {static_cast< SaveFileId::Kind >(kind), static_cast< s32 >(user)};
            const File* const pFile = findFile(id);
            u32 sizeAt = 0;
            u32 dataAt = 0;
            u32 oldSize = 0;
            if (pFile == nullptr || !LumaSaveChunk::findInFile(pFile->mData, pFile->mSize, &sizeAt, &dataAt, &oldSize)) {
                continue;
            }
            LumaSaveChunk values(nullptr);
            if (values.parse(pFile->mData + dataAt, oldSize) != LumaSaveChunk::Result_Ok ||
                (values.getModBytes(pId) == 0 && values.getForBytes(pId) == 0)) {
                continue;
            }
            held = true;
            values.forgetMod(pId);
            // The file again with the record's data shorter: the part before its data, its size field the new size,
            // the data, and the records after it as they were.
            const u32 dataSize = values.getDataSize();
            const u32 tail = pFile->mSize - dataAt - oldSize;
            const u32 newSize = dataAt + dataSize + tail;
            u8* const pNew = new u8[newSize];
            if (pNew == nullptr) {
                continue;  // no memory now: the next save tries again (the id stays forgotten)
            }
            memcpy(pNew, pFile->mData, dataAt);
            MR::storeSaveU32(pNew + sizeAt, dataSize);
            (void)values.serialize(pNew + dataAt, dataSize);
            memcpy(pNew + dataAt + dataSize, pFile->mData + dataAt + oldSize, tail);
            setFile(id, pNew, newSize);
            delete[] pNew;
        }
    }
    return held;
}

const u8* SaveDataHandler::getFile(SaveFileId file, u32* pSize) const {
    const File* const pFile = findFile(file);
    *pSize = pFile != nullptr ? pFile->mSize : 0;
    return pFile != nullptr ? pFile->mData : nullptr;
}

void SaveDataHandler::initializeUserFileMemory(int index, const UserFile* pUserFile) {
    for (u32 kind = 0; kind < cKindNum; kind++) {
        const u32 size = kind != SaveFileId::Kind_Config ? makeGameData(pUserFile) : makeConfigData(pUserFile);
        setFile({static_cast< SaveFileId::Kind >(kind), index}, mMake, size);
    }
}

void SaveDataHandler::copyUserFileMemory(int indexDst, int indexSrc) {
    for (u32 kind = 0; kind < cKindNum; kind++) {
        u32 size;
        const u8* const pData = getFile({static_cast< SaveFileId::Kind >(kind), indexSrc}, &size);
        setFile({static_cast< SaveFileId::Kind >(kind), indexDst}, pData, size);
    }
}

void SaveDataHandler::storeUserFile(const UserFile* pUserFile) {
    luma::save::applyForgets(this, pUserFile->mGameDataHolder);
    u32 size = makeGameData(pUserFile);
    setFile(pUserFile->getGameDataFile(), mMake, size);
    size = makeConfigData(pUserFile);
    setFile(pUserFile->getConfigDataFile(), mMake, size);
}

const char SaveDataHandler::cExportMagic[5] = "NSAV";

namespace {
    void putLittle32(u8* pAt, u32 value) {
        for (u32 i = 0; i < 4; i++) {
            pAt[i] = static_cast< u8 >(value >> (8 * i));
        }
    }

    // export's scratch for a stored file's config (is it created?); made once, on the game thread.
    ConfigDataHolder* sExportConfig = nullptr;
}  // namespace

bool SaveDataHandler::splitExport(const u8* pBytes, u32 length, const u8* ppParts[], u32 pSizes[]) {
    if (pBytes == nullptr || length < cExportHead + 4 * cKindNum || memcmp(pBytes, cExportMagic, 4) != 0 ||
        pBytes[4] != 1 || pBytes[5] != 0 || pBytes[6] != cKindNum || pBytes[7] != 0) {
        return false;
    }
    u32 at = cExportHead;
    for (u32 kind = 0; kind < cKindNum; kind++) {
        if (length - at < 4) {
            return false;
        }
        const u32 size = static_cast< u32 >(pBytes[at]) | static_cast< u32 >(pBytes[at + 1]) << 8 |
                         static_cast< u32 >(pBytes[at + 2]) << 16 | static_cast< u32 >(pBytes[at + 3]) << 24;
        at += 4;
        if (size > length - at) {
            return false;
        }
        ppParts[kind] = pBytes + at;
        pSizes[kind] = size;
        at += size;
    }
    return at == length;
}

void SaveDataHandler::replaceUserFile(int user, const u8* const ppParts[], const u32 pSizes[]) {
    for (u32 kind = 0; kind < cKindNum; kind++) {
        setFile({static_cast< SaveFileId::Kind >(kind), user}, ppParts[kind], pSizes[kind]);
    }
}

SaveDataHandler::ExportResult SaveDataHandler::makeExport(int user, const UserFile* pLoaded, u8** ppBytes, u32* pLength) {
    *ppBytes = nullptr;
    *pLength = 0;
    const SaveFileId config = {SaveFileId::Kind_Config, user};
    if (pLoaded != nullptr) {
        if (!pLoaded->isCreated()) {
            return Export_Empty;
        }
    } else {
        const File* const pConfig = findFile(config);
        if (pConfig == nullptr || pConfig->mSize == 0) {
            return Export_Empty;
        }
        if (sExportConfig == nullptr) {
            sExportConfig = new ConfigDataHolder();
            if (sExportConfig == nullptr) {
                return Export_Memory;
            }
        }
        sExportConfig->resetAllData();
        if (!sExportConfig->loadFromFileBinary(config, pConfig->mData, pConfig->mSize) || !sExportConfig->isCreated()) {
            return Export_Empty;
        }
    }

    // The loaded file's game data, made now into mMake (as storeUserFile makes it, the forgotten ids out first).
    const SaveFileId loadedGame = pLoaded != nullptr ? pLoaded->getGameDataFile() : SaveFileId{SaveFileId::Kind_Num, 0};
    u32 made = 0;
    if (pLoaded != nullptr) {
        luma::save::applyForgets(this, pLoaded->mGameDataHolder);
        made = makeGameData(pLoaded);
    }
    // Room: the head, three lengths, the game data parts, and the config: made into the form directly (it is at most
    // the fixed part's room), else as stored.
    u32 room = cExportHead + 4 * cKindNum;
    for (u32 kind = 0; kind < cKindNum; kind++) {
        const SaveFileId file = {static_cast< SaveFileId::Kind >(kind), user};
        if (pLoaded != nullptr && kind == SaveFileId::Kind_Config) {
            room += mBaseRoom;
        } else if (pLoaded != nullptr && kind == loadedGame.mKind) {
            room += made;
        } else {
            const File* const pFile = findFile(file);
            room += pFile != nullptr ? pFile->mSize : 0;
        }
    }
    u8* const pBytes = new u8[room];
    if (pBytes == nullptr) {
        return Export_Memory;
    }
    memcpy(pBytes, cExportMagic, 4);
    pBytes[4] = 1;  // version, little-endian u16
    pBytes[5] = 0;
    pBytes[6] = static_cast< u8 >(cKindNum);
    pBytes[7] = 0;
    u32 at = cExportHead;
    for (u32 kind = 0; kind < cKindNum; kind++) {
        u32 size = 0;
        if (pLoaded != nullptr && kind == SaveFileId::Kind_Config) {
            size = pLoaded->makeConfigDataBinary(pBytes + at + 4, room - at - 4);
        } else if (pLoaded != nullptr && kind == loadedGame.mKind) {
            size = made;
            memcpy(pBytes + at + 4, mMake, size);
        } else {
            const File* const pFile = findFile({static_cast< SaveFileId::Kind >(kind), user});
            size = pFile != nullptr ? pFile->mSize : 0;
            if (size != 0) {
                memcpy(pBytes + at + 4, pFile->mData, size);
            }
        }
        putLittle32(pBytes + at, size);
        at += 4 + size;
    }
    *ppBytes = pBytes;
    *pLength = at;
    return Export_Ok;
}

void SaveDataHandler::copyUserFile(UserFile* pDst, const UserFile* pSrc) {
    u32 size = makeGameData(pSrc);
    pDst->loadFromGameDataBinary(pSrc->getGameDataFile(), mMake, size);
    size = makeConfigData(pSrc);
    pDst->loadFromConfigDataBinary(pSrc->getConfigDataFile(), mMake, size);
}

void SaveDataHandler::fitMake(const UserFile* pUserFile) {
    growMake(mBaseRoom + pUserFile->mGameDataHolder->getLumaChunkRoom());
}

void SaveDataHandler::growMake(u32 room) {
    if (room <= mMakeRoom) {
        return;
    }
    if (room > cMostFileRoom) {
        NEBULA_PANIC("save: a user file needs more than %u bytes", cMostFileRoom);
    }
    delete[] mMake;
    mMake = new (Arenas::permanent(), 0) u8[room];
    mMakeRoom = room;
}

u32 SaveDataHandler::makeGameData(const UserFile* pUserFile) {
    fitMake(pUserFile);
    for (;;) {
        const u32 size = pUserFile->makeGameDataBinary(mMake, mMakeRoom);
        if (size != 0) {
            return size;
        }
        growMake(mMakeRoom * 2);
    }
}

u32 SaveDataHandler::makeConfigData(const UserFile* pUserFile) {
    for (;;) {
        const u32 size = pUserFile->makeConfigDataBinary(mMake, mMakeRoom);
        if (size != 0) {
            return size;
        }
        growMake(mMakeRoom * 2);
    }
}

static_assert(SaveDataHandler::cFileNum == cUserFiles * cKindNum, "a Nebula.sav row for each user's each kind");

u32 SaveDataHandler::saveSize(const File* pFiles) {
    u32 total = cHeaderSize + cFileNum * cRowSize;
    for (u32 i = 0; i < cFileNum; i++) {
        total += pFiles[i].mSize;
    }
    return total;
}

void SaveDataHandler::makeSaveInto(const File* pFiles, u8* pOut, u32 total) {
    writeU32(pOut, cMagic);
    writeU32(pOut + 4, cVersion);
    writeU32(pOut + 12, cFileNum);
    u32 place = cHeaderSize + cFileNum * cRowSize;
    for (u32 i = 0; i < cFileNum; i++) {
        u8* const pRow = pOut + cHeaderSize + i * cRowSize;
        char name[cRowNameSize];  // the file's fixed-width row name (makeFileName fits it)
        makeFileName(name, {static_cast< SaveFileId::Kind >(i % cKindNum), static_cast< s32 >(i / cKindNum + 1)});
        memset(pRow, 0, cRowNameSize);
        memcpy(pRow, name, strlen(name));
        writeU32(pRow + cRowNameSize, pFiles[i].mSize);
        if (pFiles[i].mSize != 0) {
            memcpy(pOut + place, pFiles[i].mData, pFiles[i].mSize);
        }
        place += pFiles[i].mSize;
    }
    writeU32(pOut + 8, crc32(pOut + cHeaderSize, total - cHeaderSize));
}

void SaveDataHandler::requestSaveSaveData() {
    mAskedNs = NebulaClock::nowNs();
    mAskedWrite = true;
    mStuck = false;
    if (!mSaveRequest->isDone()) {
        mQueued = Queued_Save;
        return;
    }
    mQueued = Queued_None;
    startSave();
}

// The files in memory as they are now: a save queued behind another writes the latest.
void SaveDataHandler::startSave() {
    luma::save::applyForgets(this, nullptr);
    const u32 total = saveSize(mFiles);
    if (total > mBufferRoom) {
        delete[] mBuffer;
        mBufferRoom = total;
        mBuffer = new (Arenas::permanent(), 0) u8[mBufferRoom];
    }
    makeSaveInto(mFiles, mBuffer, total);

    mReadLength = 0;
    mSaveRequest->setWriteSeq(cSaveFileName, mBuffer, total);
    mSaveRequest->start();
}

bool SaveDataHandler::convertSave(u8* pBytes, u32 length, u8** ppSave, u32* pLength) {
    *ppSave = nullptr;
    *pLength = 0;
    mConverted = false;
    File* const pFiles = new File[cFileNum];
    if (pFiles == nullptr) {
        return false;
    }
    for (u32 i = 0; i < cFileNum; i++) {
        pFiles[i] = {nullptr, 0, 0};
    }
    // As the start reads it; an older form's files are made again as records through mMake.
    const char cName[] = "the imported save";
    bool read = readNative(pBytes, length, cName, pFiles) || readOld(pBytes, length, cName, pFiles);
    if (read) {
        const u32 total = saveSize(pFiles);
        u8* const pSave = new u8[total];
        if (pSave != nullptr) {
            makeSaveInto(pFiles, pSave, total);
            *ppSave = pSave;
            *pLength = total;
        } else {
            read = false;
        }
    }
    for (u32 i = 0; i < cFileNum; i++) {
        delete[] pFiles[i].mData;
    }
    delete[] pFiles;
    return read;
}

bool SaveDataHandler::makeSave(u8** ppSave, u32* pLength) {
    *ppSave = nullptr;
    *pLength = 0;
    luma::save::applyForgets(this, nullptr);  // as requestSaveSaveData writes them
    const u32 total = saveSize(mFiles);
    u8* const pSave = new u8[total];
    if (pSave == nullptr) {
        return false;
    }
    makeSaveInto(mFiles, pSave, total);
    *ppSave = pSave;
    *pLength = total;
    return true;
}

bool SaveDataHandler::splitSave(const u8* pSave, u32 length, const u8* ppParts[], u32 pSizes[]) {
    for (u32 i = 0; i < cFileNum; i++) {
        ppParts[i] = pSave;
        pSizes[i] = 0;
    }
    if (pSave == nullptr || length < cHeaderSize || readU32(pSave) != cMagic || readU32(pSave + 4) != cVersion) {
        return false;
    }
    const u32 count = readU32(pSave + 12);
    if (count > (length - cHeaderSize) / cRowSize || readU32(pSave + 8) != crc32(pSave + cHeaderSize, length - cHeaderSize)) {
        return false;
    }
    u32 place = cHeaderSize + count * cRowSize;
    for (u32 i = 0; i < count; i++) {
        const u8* const pRow = pSave + cHeaderSize + i * cRowSize;
        const u32 size = readU32(pRow + cRowNameSize);
        if (size > length - place) {
            return false;
        }
        char name[cRowNameSize + 1];
        memcpy(name, pRow, cRowNameSize);
        name[cRowNameSize] = '\0';
        SaveFileId file;
        if (parseFileName(name, &file)) {
            const u32 index = static_cast< u32 >(file.mUser - 1) * cKindNum + file.mKind;
            ppParts[index] = pSave + place;
            pSizes[index] = size;
        }
        place += size;
    }
    return true;
}

bool SaveDataHandler::isDone() {
    if (!mSaveRequest->isDone()) {
        if (mAskedWrite && NebulaClock::nowNs() - mAskedNs >= cStuckNs) {
            if (!mStuck) {
                nebula_log("save: a write has been with the host for %d s (a drive that stopped answering): the game is "
                           "told the save failed; later requests wait behind it\n",
                           static_cast< int >(cStuckNs / 1000000000ll));
            }
            mStuck = true;
            mQueued = Queued_None;  // the asker has its answer; its next ask is queued behind the write anew
            return true;
        }
        return false;
    }
    if (mQueued != Queued_None) {
        const Queued queued = mQueued;
        mQueued = Queued_None;
        if (queued == Queued_Load) {
            startLoad(mQueuedIndex);
        } else {
            startSave();
        }
        return false;
    }
    if (mStuck) {
        return true;  // the stuck write ended since; the asker was answered then
    }

    // Larger than the room (a save made with more mods): read again with room for it.
    if (mReadLength > mBufferRoom && mSaveRequest->getResult() == SaveRequest::Result_Corrupted) {
        const u32 length = mReadLength;
        delete[] mBuffer;
        mBufferRoom = length;
        mBuffer = new (Arenas::permanent(), 0) u8[mBufferRoom];
        requestLoadSaveData(mReadIndex);
        return false;
    }

    return true;
}

SaveRequest::Result SaveDataHandler::getLastResult() const {
    return mStuck ? SaveRequest::Result_Failed : mSaveRequest->getResult();
}
