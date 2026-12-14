#pragma once

#include "Game/Sound/Sound.hpp"
#include "Game/Sound/StreamClock.hpp"
#include "Game/Sound/StreamPlayer.hpp"
#include "Game/System/NebulaList.hpp"

class StreamManager;

// A streamed sound (music, voices, cutscenes): a StreamPlayer the audio thread runs, made with the sound and given back when it
// goes. Children name its channels.
class StreamSound final : public Sound, public NebulaListLink< StreamSound > {
public:
    explicit StreamSound(StreamManager* streamMgr);
    virtual ~StreamSound();
    void startID_(SoundID id, s32 streamFileEntry, const Vec3f* posPtr, SoundAudience* audience, int category);
    bool prepare_prepareStream_();
    void prepare_();
    void prepare_startStream_();
    void managerMixOut_(const SoundParams& inParams, SoundActivity activity);
    void dieStream_();
    bool tryDie_();
    void managerCalc_();
    s32 getNumChild() const;
    SoundChild* getChild(int index);
    void releaseChild(int index);
    PlayerLink* getPlayer();
    PlayerLink* getChildTrack(int index, TrackPath* pPath);
    StreamSound* asStream();
    SoundTempo* getTempoMgr();

    void stopStream(bool stop) {
        mLoaded = stop;
    }

    // The pause the stream's messages have set (init clears it at once).
    bool isPaused() const;
    // The audio thread's player, for commands that name it.
    StreamPlayer* player() const {
        return mStream;
    }
    // Where the stream is on the step clock (G9.2's staff roll reads it).
    const StreamClock& clock() const {
        return mClock;
    }
    // A stop's release (StreamPlayer::cStopRelease on the stream's envelope) in whole steps.
    static u32 stopSteps();

    static const int NUM_CHILDREN = StreamPlayer::cChannels;

    int mPrepareState;
    s32 mStreamFileEntry;
    int mCategory;
    SoundChild* children[NUM_CHILDREN];
    StreamManager* streamMgr;
    bool mIsPaused;

private:
    SoundCommand& next(u16 kind);
    // A start, stop or pause: a bigger room goes first when the messages not yet taken could fill the stream's.
    SoundCommand& nextMessage(u16 kind);
    u64 send();
    void sendChannel(u32 channel, const SoundParams& rValues, f32 pitch);
    void initStream();
    bool prepareStream();
    bool finished() const;

    StreamPlayer* mStream;
    // The room the stream's messages have (the last one sent; null: inline) and the messages sent.
    StreamPlayer::MessageRoom* mRoom;
    u32 mMessageRoom;
    u32 mPosted;
    // The stream is prepared: its header read and checked, its ring sent (its samples are read ahead on the audio side).
    bool mLoaded;
    // The slot of StreamHeaderReads its header is being read into (StreamHeaderReads::cNone: none).
    s32 mHeaderSlot;
    // The checked header of the stream prepared (rate, loop, end), and the ring its samples are read into (the last one sent).
    StreamFile mHeader;
    StreamRing* mRing;
    // Finished: its end or its stop's end on the step clock, or it was cancelled.
    StreamClock mClock;
    bool mCanceled;
    u64 mInitSerial;
    // Each channel's values as last sent (none since init: unknown).
    bool mSentKnown[NUM_CHILDREN];
    StreamMixCommand mSent[NUM_CHILDREN];
};
