#pragma once

#include "Game/System/BinaryDataChunkHolder.hpp"
#include "Game/System/SaveKept.hpp"

// Which mod a galaxy of a mod's is from. The game's records name a galaxy, not its mod: with this a galaxy's progress that is kept while its
// mod is away (SaveKept) is the mod's, listed under REMOVED MODS and gone with its FORGET.
namespace ModGalaxies {
    // At the mods' start (game.add_galaxy). Both texts are copied.
    void add(const char* pGalaxyName, const char* pModId);
    // The mod that added the galaxy this session, or null.
    const char* findMod(const char* pGalaxyName);
};  // namespace ModGalaxies

// The record: the count, then each galaxy's name and its mod's id (SaveWriter::writeName): those added this session, and those whose mod
// is away.
class ModGalaxyChunk : public BinaryDataChunkBase {
public:
    virtual const char* getRecordName() const override;
    virtual void writeRecord(SaveWriter& rWriter) const override;
    virtual ChunkRead readRecord(SaveReader& rReader) override;
    virtual void initializeData() override;
    // A console's save has no mods.
    virtual u32 makeHeaderHashCode() const override;
    virtual u32 getSignature() const override;
    virtual ChunkRead deserialize(const u8*, u32) override;

    // A galaxy of the mod pModId that is not there now, taken out of this record (it lasts until the next call); null when there is none.
    const char* takeAway(const char* pModId);

    // For a file makeFileBinary made: each galaxy of a mod's, by its mod's id and the bytes the file's galaxy record has for it.
    typedef void (*OwnedFn)(void* pUser, const char* pModId, u32 idLength, u32 bytes);
    static void forEachOwned(const u8* pFile, u32 size, OwnedFn fn, void* pUser);

private:
    SaveKept mAway;
    char mTaken[256];
};
