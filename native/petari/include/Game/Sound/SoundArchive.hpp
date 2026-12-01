#pragma once

#include "Game/Sound/SeqSource.hpp"
#include "Game/Sound/SoundData.hpp"
#include "Game/Sound/SoundStaticMap.hpp"

class AssetFolder;
class NebulaArena;
class SoundNameTable;
class SoundTable;

// What the sound system plays from: the cooked sound archive (tables, effect programs, banks, wave banks) mapped from the
// store for the process's life, and the music programs of the sequence archive. Its own lookups give the archive's static
// sequences and the music; the effect programs answer for the effect manager.
class SoundArchive : public SeqSource {
public:
    explicit SoundArchive(NebulaArena* pArena);

    NebulaArena* getArena() const {
        return mArena;
    }

    // The archive at pPath (none: no tables, no banks). Sets the engine's banks up: before its clock starts.
    void load(const char* pPath);

    void setSeqArchive(AssetFolder* pArchive) {
        mSeqArchive = pArchive;
    }

    // Every wave group of every wave bank but one, whose groups hold the same waves and are chosen (setWaveGroups).
    void setAllWaves(u32 exceptWaveBank);
    // The groups `groups` names, a bit each, of a wave bank: playable or not.
    // A wave group of a wave bank, by its number, loaded (live) or let go (P-192: once a 32-bit mask of the first 32).
    void setWaveGroup(u32 waveBank, u32 group, bool live);

    SeqSource* getEffectSource() {
        return mEffects.mFile != nullptr ? &mEffects : nullptr;
    }
    // The effect programs' groups (each a category of the effect manager), 0 with none.
    u32 getEffectGroupCount() const {
        return mEffects.mFile != nullptr ? mEffects.mFile->mGroupCount : 0;
    }

    SoundTable* getSoundTable() const {
        return mSoundTable;
    }

    virtual bool getSeqData(SoundID id, SeqData* pOut);

private:
    // The effect programs: one program, an entry for each effect, the sound id's group and wave numbering them.
    struct EffectSource : public SeqSource {
        virtual bool getSeqData(SoundID id, SeqData* pOut);
        virtual const SeqFile* program() const {
            return mFile;
        }
        const SeqFile* mFile = nullptr;
    };

    NebulaArena* mArena;
    AssetFolder* mSeqArchive = nullptr;
    const SoundArchiveFile* mFile = nullptr;
    const SoundStatic* mStatics = nullptr;
    SoundStaticMap mStaticMap;
    const WaveBankFile* const* mWaveBanks = nullptr;
    EffectSource mEffects;
    SoundTable* mSoundTable = nullptr;
    SoundNameTable* mSoundNameTable = nullptr;
};
