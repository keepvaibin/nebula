#include "Game/AudioLib/AudTrackController.hpp"
#include "Game/Sound/Sound.hpp"
#include "Game/Sound/SoundChild.hpp"
#include "Game/Sound/SoundControls.hpp"
#include "Game/Sound/PlayerLink.hpp"

AudTrackController::AudTrackController() : mTrackNo(-1), mHandle(nullptr), mVolume(1.0f), mAutoMute(false) {
}

void AudTrackController::start(SoundHandle* pHandle) {
    mHandle = pHandle;
    mAutoMute = false;
}

void AudTrackController::stop() {
    mHandle = nullptr;
    mAutoMute = false;
}

namespace {
    // The handle's sound when the track number is one of its children.
    Sound* soundOfTrack(SoundHandle* pHandle, s32 trackNo) {
        Sound* sound = pHandle != nullptr ? pHandle->getSound() : nullptr;
        return sound != nullptr && AudTrackController::isChild(trackNo, sound->getNumChild()) ? sound : nullptr;
    }

    void muteTrack(SoundHandle* pHandle, s32 trackNo, bool isMute) {
        Sound* sound = soundOfTrack(pHandle, trackNo);
        if (sound == nullptr) {
            return;
        }

        TrackPath path;
        PlayerLink* player = sound->getChildTrack(trackNo, &path);
        if (player != nullptr) {
            player->mute(path, isMute);
        }
    }
}  // namespace

void AudTrackController::mute() {
    ::muteTrack(mHandle, mTrackNo, true);
}

void AudTrackController::unmute() {
    ::muteTrack(mHandle, mTrackNo, false);
}

void AudTrackController::setMuteState(u8 state, s32 fadeTime, bool autoMute) {
    switch (state) {
    case AudFader::FadeState_FadeOut:
        mFader.set(0.0f, fadeTime);
        break;
    case AudFader::FadeState_FadeIn:
        unmute();
        mFader.set(1.0f, fadeTime);
        break;
    case AudFader::FadeState_Mute:
        mute();
        break;
    case AudFader::FadeState_Unmute:
        unmute();
        break;
    default:
        return;
    }

    mAutoMute = autoMute;
}

void AudTrackController::update() {
    if (mHandle != nullptr && mHandle->isSoundAttached()) {
        if (mTrackNo < 0) {
            return;
        }

        mFader.update();

        f32 volume = mVolume * mFader.getVolume();
        Sound* sound = soundOfTrack(mHandle, mTrackNo);
        SoundChild* child = sound != nullptr ? sound->getChild(mTrackNo) : nullptr;
        SoundMove* params = child != nullptr ? child->getMoveParams() : nullptr;
        if (params == nullptr) {
            return;
        }
        params->moveVolume(volume, 0);
    }

    muteIfVolumeZero();
}

void AudTrackController::muteIfVolumeZero() {
    if (mTrackNo < 0) {
        return;
    }

    if (!mAutoMute) {
        return;
    }

    Sound* sound = soundOfTrack(mHandle, mTrackNo);
    if (sound == nullptr) {
        return;
    }

    SoundChild* child = sound->getChild(mTrackNo);
    if (child == nullptr) {
        return;
    }

    TrackPath path;
    PlayerLink* player = mHandle->getSound()->getChildTrack(mTrackNo, &path);
    if (player == nullptr) {
        return;
    }

    player->mute(path, child->mParams.mVolume == 0.0f);
}
