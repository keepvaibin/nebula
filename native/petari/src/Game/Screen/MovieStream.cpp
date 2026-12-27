#include "Game/Util/ScreenUtil.hpp"
#include "Game/Screen/MovieStream.hpp"
#include "Game/Screen/MovieDraw.hpp"
#include "Game/System/NebulaClock.hpp"
#include "Game/System/NebulaSystemSettings.hpp"
#include "Game/Util/Array.hpp"
#include "Game/Util/MemoryUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include <cstring>
#include <nebula_game_api.h>

extern "C" const NebulaHostServices* nebula_host(void);

namespace {
    // The open movie's path in the game's data, for the host's replacement videos (one movie plays at a time).
    MR::GrowBuffer< char > sMovieName{nullptr, 0, 1};

    void movieFrame(const char* pName, s32 frame, f32 frameRate, const void* pData, u64 size, u32 width, u32 height) {
        const NebulaHostServices* const host = nebula_host();
        host->movie_frame(host->user, pName, frame, frameRate, pData, size, width, height);
    }

    void movieAudioControl(u32 what) {
        const NebulaHostServices* const host = nebula_host();
        host->movie_audio_control(host->user, what);
    }
}  // namespace

MovieStream::MovieStream()
    : mOpen(false), mPlaying(false), mLoop(false), mData(nullptr), mFrame(0), mSoundFrame(0),
      mSoundFed(0), mPicturesTaken(0), mSilentPosition(0.0), mShownFrame(-1) {
    mFile.mEntry = -1;
    mFile.mLength = 0;
    MR::zeroMemory(&mHeader, sizeof(mHeader));
    MR::zeroMemory(&mVideoInfo, sizeof(mVideoInfo));
}

void MovieStream::quit() {
    movieAudioControl(NEBULA_MOVIE_AUDIO_CLOSE);
}

bool MovieStream::open(const char* pName) {
    if (mOpen || !GameAssets::open(pName, &mFile)) {
        return false;
    }

    const u32 nameLength = static_cast< u32 >(strlen(pName)) + 1;
    char* const pMovieName = sMovieName.room(nameLength);
    memcpy(pMovieName, pName, nameLength);

    mData = static_cast< const u8* >(GameAssets::map(mFile.mEntry));
    if (mData == nullptr) {
        NEBULA_PANIC("%s cannot be loaded", pMovieName);
    }

    memcpy(&mHeader, mData, sizeof(mHeader));
    if (!MR::isEqualStringPrefix(mHeader.mMagic, "NMOV")) {
        NEBULA_PANIC("%s: a movie not cooked (the importer rewrites THP files)", pMovieName);
    }
    if (!(mHeader.mDisplayAspect > 0.0f) || mHeader.mWidth == 0 || mHeader.mHeight == 0) {
        NEBULA_PANIC("%s: a movie with no picture shape", pMovieName);
    }
    // Every frame's entry inside the file, naming a frame inside it that holds its video and sound.
    for (u32 i = 0; i < mHeader.mFrames; i++) {
        NebulaMovieFrame frame;
        if (nebula_movie_frame(mData, mFile.mLength, mHeader.mFrameTable, mHeader.mFrames, mHeader.mAudioTracks, i, &frame) == 0) {
            NEBULA_PANIC("%s: frame %u of %u not inside the movie (its frame table)", pMovieName, i, mHeader.mFrames);
        }
    }
    if (mHeader.mAudioTracks != 0 &&
        (mHeader.mAudioRate < NEBULA_MOVIE_AUDIO_LOWEST_RATE || mHeader.mAudioRate > NEBULA_MOVIE_AUDIO_HIGHEST_RATE)) {
        NEBULA_PANIC("%s: sound at %u Hz (a movie's sound is %u to %u Hz)", pMovieName, mHeader.mAudioRate,
                     NEBULA_MOVIE_AUDIO_LOWEST_RATE, NEBULA_MOVIE_AUDIO_HIGHEST_RATE);
    }

    mVideoInfo.mWidth = mHeader.mWidth;
    mVideoInfo.mHeight = mHeader.mHeight;
    // The host starts decoding now, ahead of the first frame drawn.
    movieFrame(pMovieName, NEBULA_MOVIE_OPENING, mHeader.mFrameRate, mData, mFile.mLength, mVideoInfo.mWidth, mVideoInfo.mHeight);
    mFrame = 0;
    rewindSound();
    mSoundFed = 0;
    mPicturesTaken = 0;
    mSilentPosition = 0.0;
    mShownFrame = -1;
    mPlaying = false;
    mLoop = false;
    mOpen = true;

    // The movie's sound plays from the host, at its own rate, while the movie with it is open.
    if (mHeader.mAudioTracks != 0) {
        const NebulaHostServices* const host = nebula_host();
        host->movie_audio_open(host->user, mHeader.mAudioRate,
                               NebulaSystemSettings::soundMode() == NebulaSystemSettings::SoundModeMono ? 1u : 0u);
    } else {
        movieAudioControl(NEBULA_MOVIE_AUDIO_CLOSE);
    }

    return true;
}

void MovieStream::rewindSound() {
    mSoundFrame = 0;
}

bool MovieStream::close() {
    if (!mOpen || mPlaying) {
        return false;
    }

    mOpen = false;
    movieAudioControl(NEBULA_MOVIE_AUDIO_CLOSE);
    movieFrame(nullptr, NEBULA_MOVIE_NONE, 0.0f, nullptr, 0, 0, 0);
    return true;
}

void MovieStream::start(bool loop) {
    if (mOpen) {
        mLoop = loop;
        mPlaying = true;
    }
}

void MovieStream::stop() {
    if (!mOpen) {
        return;
    }

    mPlaying = false;
    mShownFrame = -1;
    mFrame = 0;
    rewindSound();
    mSoundFed = 0;
    mPicturesTaken = 0;
    mSilentPosition = 0.0;
    movieAudioControl(NEBULA_MOVIE_AUDIO_RESET);
}

bool MovieStream::hasSound() const {
    return mOpen && mHeader.mAudioTracks != 0;
}

void MovieStream::feedSound(s32 track) {
    if (!mPlaying || track < 0 || track >= static_cast< s32 >(mHeader.mAudioTracks)) {
        return;
    }

    // A sixth of a second ahead, whatever the frame rate.
    const NebulaHostServices* const host = nebula_host();
    s32 ahead = static_cast< s32 >(mHeader.mFrameRate / 6.0f) + 1;
    if (ahead > NEBULA_MOVIE_AUDIO_QUEUE_FRAMES) {
        ahead = NEBULA_MOVIE_AUDIO_QUEUE_FRAMES;
    }

    while (NEBULA_MOVIE_AUDIO_QUEUE_FRAMES - host->movie_audio(host->user, nullptr, 0) < ahead) {
        if (mSoundFrame >= static_cast< s32 >(mHeader.mFrames)) {
            if (!mLoop) {
                return;
            }
            rewindSound();
        }

        // Checked when the movie opened.
        NebulaMovieFrame frame;
        memcpy(&frame, mData + mHeader.mFrameTable + static_cast< u32 >(mSoundFrame) * sizeof(frame), sizeof(frame));
        if (host->movie_audio(host->user, mData + frame.at + frame.video + frame.audio * track, frame.audio) == 0) {
            return;
        }

        mSoundFrame++;
        mSoundFed++;
    }
}

void MovieStream::stepSilent() {
    if (!mPlaying || hasSound()) {
        return;
    }
    // Through any loops, as the sound's place runs (the pictures start over by themselves).
    mSilentPosition += static_cast< f64 >(mHeader.mFrameRate) / NebulaFrameClock::cStepsPerSecond;
    if (!mLoop && mSilentPosition > mHeader.mFrames) {
        mSilentPosition = mHeader.mFrames;
    }
}

f64 MovieStream::getPosition() const {
    if (!hasSound()) {
        return mSilentPosition;
    }
    const NebulaHostServices* const host = nebula_host();
    return host->movie_audio_position(host->user);
}

void MovieStream::stepPicture() {
    if (mFrame >= static_cast< s32 >(mHeader.mFrames)) {
        mFrame = 0;
    }
    mFrame++;
    mPicturesTaken++;
}

// 0: the frame at the place is named (or the one on show still is). 2: not playing.
s32 MovieStream::pickFrameAtPosition() {
    if (!mPlaying) {
        return 2;
    }

    const f64 position = getPosition();
    if (position < mPicturesTaken - 0.5) {
        return 0;
    }

    // Every frame stands alone, so those passed over cost nothing.
    if (position >= mPicturesTaken + 1.0) {
        const s32 nearest = static_cast< s32 >(position + 0.5);
        while (mPicturesTaken < nearest) {
            stepPicture();
        }
    }

    const s32 number = mFrame >= static_cast< s32 >(mHeader.mFrames) ? 0 : mFrame;
    stepPicture();
    mShownFrame = number;
    return 0;
}

s32 MovieStream::drawCurrentFrame(f32 x, f32 y, f32 width, f32 height) {
    if (mShownFrame < 0) {
        return -1;
    }

    movieFrame(sMovieName.mItems, mHeader.mFrames > 0 ? mShownFrame % static_cast< s32 >(mHeader.mFrames) : mShownFrame, mHeader.mFrameRate,
               mData, mFile.mLength, mVideoInfo.mWidth, mVideoInfo.mHeight);
    MovieDraw::drawFrame(MR::getScreenWidth(), MR::getScreenHeight(), mVideoInfo.mWidth, mVideoInfo.mHeight, x, y, width, height);

    return mShownFrame;
}

s32 MovieStream::getTotalFrame() const {
    return mOpen ? mHeader.mFrames : 0;
}

void MovieStream::setGain(f32 gain, s32 milliseconds) {
    if (!mOpen || mHeader.mAudioTracks == 0) {
        return;
    }

    gain = gain > 1.0f ? 1.0f : (gain > 0.0f ? gain : 0.0f);
    milliseconds = milliseconds > 60000 ? 60000 : (milliseconds < 0 ? 0 : milliseconds);
    const NebulaHostServices* const host = nebula_host();
    host->movie_audio_gain(host->user, gain, static_cast< u32 >(milliseconds));
}

void MovieStream::setUnpauseFrameFlag() {
    movieAudioControl(NEBULA_MOVIE_AUDIO_RESUME);
}
