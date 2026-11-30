#include "Game/Sound/SoundBank.hpp"

namespace {
    template < typename T >
    const T* after(const void* pBase, u32 bytes) {
        return reinterpret_cast< const T* >(static_cast< const u8* >(pBase) + bytes);
    }
}  // namespace

bool WaveBank::setup(const WaveBankFile* pFile, u32 size, const Memory& rMemory) {
    if (size < sizeof(WaveBankFile) || pFile->mMagic != WaveBankFile::cMagic || pFile->mVersion != WaveBankFile::cVersion) {
        return false;
    }
    const u64 bytes = sizeof(WaveBankFile) + u64(pFile->mGroupCount) * sizeof(WaveGroup) + u64(pFile->mWaveCount) * sizeof(WaveEntry) +
                      pFile->mNameBytes;
    if (bytes > size) {
        return false;
    }
    mFile = pFile;
    mGroups = after< WaveGroup >(pFile, sizeof(WaveBankFile));
    mWaves = after< WaveEntry >(mGroups, pFile->mGroupCount * sizeof(WaveGroup));
    mNames = after< char >(mWaves, pFile->mWaveCount * sizeof(WaveEntry));
    mCurrent = rMemory.mCurrent;
    mHolder = rMemory.mHolder;
    mNextHolder = rMemory.mNextHolder;
    mLive = rMemory.mLive;
    mData = rMemory.mData;
    mDataBytes = rMemory.mDataBytes;
    for (u32 i = 0; i < pFile->mIdCount; i++) {
        mCurrent[i] = -1;
        mHolder[i] = -1;
    }
    // Each id's waves from the last to the first. The groups' waves follow one another in group order, each naming its group,
    // so an id's list meets its groups from the highest down (liveHolder).
    u32 wave = 0;
    for (u32 g = 0; g < pFile->mGroupCount; g++) {
        if (mGroups[g].mFirst != wave || mGroups[g].mCount > pFile->mWaveCount - wave) {
            return false;
        }
        for (const u32 end = wave + mGroups[g].mCount; wave < end; wave++) {
            const WaveEntry& rWave = mWaves[wave];
            if (rWave.mId >= pFile->mIdCount || rWave.mGroup != g) {
                return false;
            }
            mNextHolder[wave] = mHolder[rWave.mId];
            mHolder[rWave.mId] = static_cast< s32 >(wave);
        }
    }
    if (wave != pFile->mWaveCount) {
        return false;
    }
    for (u32 i = 0; i < pFile->mGroupCount; i++) {
        mLive[i] = 0;
        mData[i] = nullptr;
        mDataBytes[i] = 0;
    }
    return true;
}

void WaveBank::activate(u32 group, const u8* pData, u32 bytes) {
    if (group >= mFile->mGroupCount) {
        return;
    }
    mData[group] = pData;
    mDataBytes[group] = bytes;
    mLive[group] = 1;
    const WaveGroup& rGroup = mGroups[group];
    for (u32 i = 0; i < rGroup.mCount; i++) {
        const u32 wave = rGroup.mFirst + i;
        mCurrent[mWaves[wave].mId] = static_cast< s32 >(wave);
    }
}

void WaveBank::deactivate(u32 group) {
    if (group >= mFile->mGroupCount || mLive[group] == 0) {
        return;
    }
    mLive[group] = 0;
    const WaveGroup& rGroup = mGroups[group];
    for (u32 i = 0; i < rGroup.mCount; i++) {
        const u32 wave = rGroup.mFirst + i;
        const u32 id = mWaves[wave].mId;
        if (mCurrent[id] == static_cast< s32 >(wave)) {
            mCurrent[id] = liveHolder(id);
        }
    }
}

// The wave an id falls back to: in the highest live group that holds it, that group's first of the id; -1 none.
s32 WaveBank::liveHolder(u32 id) const {
    s32 found = -1;
    for (s32 wave = mHolder[id]; wave >= 0; wave = mNextHolder[wave]) {
        const u32 group = mWaves[wave].mGroup;
        if (found >= 0 && group != mWaves[found].mGroup) {
            break;
        }
        if (mLive[group] != 0) {
            found = wave;
        }
    }
    return found;
}

const WaveEntry* WaveBank::find(u32 id, const u32** ppLive, const u8** ppWave, const u8** ppEnd) const {
    if (id >= mFile->mIdCount || mCurrent[id] < 0) {
        return nullptr;
    }
    const u32 wave = static_cast< u32 >(mCurrent[id]);
    const u32 group = mWaves[wave].mGroup;
    const u8* data = mData[group];
    if (data == nullptr) {
        return nullptr;
    }
    *ppLive = &mLive[group];
    *ppWave = data + mWaves[wave].mOffset;
    *ppEnd = data + mDataBytes[group];
    return &mWaves[wave];
}
