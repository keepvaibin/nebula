#include "Game/Speaker/SpkData.hpp"
#include "Game/Sound/SoundDataCheck.hpp"

SpkData::SpkData(AssetFolder* archive) {
    mArchive = archive;
}

void SpkData::loadTable(u16 table) {
    void* resource = mArchive->getResource(table);
    const u32 bytes = mArchive->getResSize(resource);
    if (const char* pWhy = SoundDataCheck::namedRecords(resource, bytes, sizeof(SpkParameters))) {
        NEBULA_PANIC("the speaker's table: %s (%u bytes)", pWhy, bytes);
    }
    mTable.setResource(resource);
}

void SpkData::loadWave(u16 wave) {
    void* resource = mArchive->getResource(wave);
    const u32 bytes = mArchive->getResSize(resource);
    if (const char* pWhy = SoundDataCheck::speakerWaves(resource, bytes)) {
        NEBULA_PANIC("%s (%u bytes)", pWhy, bytes);
    }
    mWave.setResource(resource);
}

bool SpkData::isValid() const {
    return mTable.mInitialized && mWave.mResource;
}
