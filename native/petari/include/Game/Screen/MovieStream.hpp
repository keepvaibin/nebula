#pragma once


#include "Game/System/GameAssets.hpp"
#include <cstddef>

// A movie file as the importer cooks it (crates/nebula-import/src/cook/thp.rs), host order.
struct MovieFileHeader {
    char mMagic[4];  // "NMOV"
    u32 mFrames;
    f32 mFrameRate;
    u32 mLargestFrame;
    u32 mFirstFrameSize;
    u32 mWidth;
    u32 mHeight;
    u32 mAudioTracks;
    // The picture's shape as shown, width / height (its pixels need not be square).
    f32 mDisplayAspect;
    u32 mCodec;   // 0 JPEG, 1 AV1 (the host's decoder, render/movie_playback.h)
    u32 mColour;  // the AV1 picture's range (movie_cook.rs)
    u32 mFlags;   // a mod's movie (LumaMovie.cpp): 1 loops, 2 may be skipped
    // The sound's rate in Hz (thp.rs AUDIO_RATE_AT); 0 with no sound.
    u32 mAudioRate;
    u8 mReserved[0x0C];
};

static_assert(sizeof(MovieFileHeader) == 0x40 && offsetof(MovieFileHeader, mAudioRate) == 0x30, "NMOV's header (thp.rs)");

struct MovieFrameHeader {
    u32 mNextFrameSize;
    u32 mVideoSize;
    u32 mAudioSize;  // one track's
    u32 mReserved;
};

struct MovieVideoInfo {
    u32 mWidth;
    u32 mHeight;
};

// A movie in the mapped store. Its sound is read ahead into the host's mixer; its picture is the frame at its place,
// which the host decodes off the game thread into the movie planes (movie_frame). Its place is its sound's, or for a
// movie with none, the game's steps at the movie's frame rate.
class MovieStream {
public:
    MovieStream();

    bool open(const char*);
    bool close();
    void quit();
    void start(bool);
    void stop();
    bool hasSound() const;
    // Keeps the mixer's queue full enough that a stall in the game does not reach the sound.
    void feedSound(s32 track);
    // A movie with no sound: its place moves on by one game step.
    void stepSilent();
    // Where playing has reached, in frames from the start through any loops; the frame count once the sound has gone out.
    f64 getPosition() const;
    // Names the frame nearest that place for the host to show. A next frame comes in turn; only a whole frame late are
    // any passed over. 0, or 2 when not playing.
    s32 pickFrameAtPosition();
    // The picked frame drawn at x, y (width x height, screen units); the frame drawn, or -1 before the first.
    s32 drawCurrentFrame(f32 x, f32 y, f32 width, f32 height);
    // The frame last picked (-1 before the first).
    s32 getPictureFrame() const {
        return mShownFrame;
    }
    f32 getDisplayAspect() const {
        return mHeader.mDisplayAspect;
    }
    s32 getTotalFrame() const;
    // The sound's gain (linear, 0 to 1), reached over `milliseconds`.
    void setGain(f32 gain, s32 milliseconds);
    void setUnpauseFrameFlag();

private:
    void rewindSound();
    // Moves the picture's place on a frame.
    void stepPicture();

    bool mOpen;
    bool mPlaying;
    bool mLoop;
    GameAssets::File mFile;
    const u8* mData;
    MovieFileHeader mHeader;
    MovieVideoInfo mVideoInfo;
    s32 mFrame;  // the picture's place
    u32 mSoundOffset;
    u32 mSoundFrameSize;
    s32 mSoundFrame;
    s32 mSoundFed;
    s32 mPicturesTaken;
    f64 mSilentPosition;
    s32 mShownFrame;  // the frame picked, -1 before the first
};
