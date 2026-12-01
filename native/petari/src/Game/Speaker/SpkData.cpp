#include "Game/Speaker/SpkData.hpp"
#include "Game/Sound/SoundDataCheck.hpp"

SpkData::SpkData(AssetFolder* archive) {
    mArchive = archive;
}

void SpkData::loadTable(u16 table) {
    AssetFolder::Resource resource;
    mArchive->findResource(table, &resource);
    const u32 bytes = resource.mSize;
    if (const char* pWhy = SoundDataCheck::namedRecords(resource.mData, bytes, sizeof(SpkParameters))) {
        NEBULA_PANIC("the speaker's table: %s (%u bytes)", pWhy, bytes);
    }
    mTable.setResource(resource.mData);
}

void SpkData::loadWave(u16 wave) {
    AssetFolder::Resource resource;
    mArchive->findResource(wave, &resource);
    const u32 bytes = resource.mSize;
    if (const char* pWhy = SoundDataCheck::speakerWaves(resource.mData, bytes)) {
        NEBULA_PANIC("%s (%u bytes)", pWhy, bytes);
    }
    mWave.setResource(resource.mData);
}

bool SpkData::isValid() const {
    return mTable.mInitialized && mWave.mResource;
}
