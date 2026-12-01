#pragma once

#include "Game/Sound/Sound.hpp"

namespace AudBgmSetting {
    struct BgmSettingInfo {
        SoundID mSoundID;
        s32 mMuteStateIndex;
        s32 mExtraChordIndex;
    };

    struct MuteState {
        u8 mMuteStates[8];  // 16 nibbles
        u8 mVolumeA;
        u8 mVolumeB;
    };

    // A multi BGM (its own sound id, MBGM_*): the sequence and stream it plays together.
    struct MultiBgmSet {
        SoundID mMultiId;
        u32 mSeqId;
        u32 mStreamId;
        f32 mBeatMul;
        u32 mIntroBeats;
        u32 mLoopBeats;
        u32 mLoopStartSamples;  // time (sec) = val / 48000
        u32 mLoopEndSamples;    // time (sec) = val / 48000
    };

    const MuteState* getMuteState(SoundID, s32);
    // ~0 for none.
    u32 getExtraChordNum(SoundID, s32);
    // A multi BGM's sequence, stream and beat by its sound id, null when the table has none.
    const MultiBgmSet* getMultiBgm(SoundID multiId);

};  // namespace AudBgmSetting
