#pragma once

#include "Game/AudioLib/AudFader.hpp"

class SoundHandle;

class AudTrackController {
public:
    AudTrackController();

    // A track number that names one of a sound's `children`.
    static bool isChild(s32 trackNo, s32 children) {
        return trackNo >= 0 && trackNo < children;
    }

    void start(SoundHandle*);
    void stop();
    void mute();
    void unmute();
    void setMuteState(u8, s32, bool);
    void update();
    void muteIfVolumeZero();

    s32 mTrackNo;
    SoundHandle* mHandle;
    AudFader mFader;
    f32 mVolume;
    bool mAutoMute;
};
