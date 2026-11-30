#pragma once

#include "Game/Speaker/SpkTable.hpp"
#include "Game/Speaker/SpkWave.hpp"
#include "Game/System/AssetFolder.hpp"

class SpkData {
public:
    SpkData(AssetFolder*);

    void loadTable(u16);
    void loadWave(u16);
    bool isValid() const;
    // A sound of the table whose wave the waves hold.
    bool knows(s32 sound) const {
        return isValid() && holds(mTable, mWave, sound);
    }
    static bool holds(const SpkTable& rTable, const SpkWave& rWave, s32 sound) {
        return sound >= 0 && sound < rTable.mResourceCount && rTable.getParameters(sound)->mWaveID < rWave.mCount;
    }

    SpkTable* getSpkTable() {
        return &mTable;
    }

    SpkWave* getWave() {
        return &mWave;
    }

    SpkTable mTable;
    SpkWave mWave;
    AssetFolder* mArchive;
};
