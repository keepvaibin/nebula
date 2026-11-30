#pragma once

#include "Game/Sound/SoundData.hpp"
#include "Game/Sound/SoundEngine.hpp"
#include "Game/Sound/StreamRing.hpp"

// A streamed piece of music or sound on the audio thread: its samples are read ahead into the stream's ring (StreamRing, P-225)
// and each channel is a note looping over the ring's play samples. The game thread owns the record and talks to it only by
// command; it reads the atomics.
class StreamPlayer {
public:
    // The NSTR format's channels (SoundData.hpp StreamFile); StreamSound refuses a file whose header is not whole
    // (SoundDataCheck::stream) before its ring reaches a player.
    static const u32 cChannels = StreamFile::cChannels;

    // The sample playing and the loops played (what the music's beat follows, TempoAdjuster on the audio thread). No step
    // reads when the stream ends here: StreamSound counts that on the step clock (StreamClock).
    NebulaAtomic< u32 > mPosition = 0;
    NebulaAtomic< u32 > mLoopCount = 0;
    // The pause its messages have set so far, and that the memory is free.
    NebulaAtomic< bool > mShownPaused = false;
    NebulaAtomic< bool > mReleased = false;
    // Messages taken from the queue (run, or cleared by init): the game's sent count less this bounds the queue.
    NebulaAtomic< u32 > mConsumed = 0;

    // A bigger queue the game makes (SoundMemory) and sends before a message could fill the one in use; the record is followed
    // by mCapacity messages.
    struct MessageRoom {
        NebulaAtomic< bool > mReleased = false;
        u32 mCapacity = 0;
        u32* messages() {
            return reinterpret_cast< u32* >(this + 1);
        }
        static u32 bytes(u32 capacity) {
            return sizeof(MessageRoom) + capacity * sizeof(u32);
        }
    };
    static const u32 cInlineMessages = 16;

    // Audio thread. Init, a new ring, a cancel and the release each let the ring in use go (letGo).
    void init(SoundEngine* pEngine);
    void prepare(SoundEngine* pEngine, StreamRing* pRing, u32 ownerSound);
    // Start, stop and pause run in the stream's job, in the order sent.
    void post(u32 message);
    // The queue moves into `pRoom`; the room it leaves is let go.
    void grow(MessageRoom* pRoom);
    void cancel();
    // The game has let it go: nothing reads it after this.
    void release(SoundEngine* pEngine);
    void mix(const StreamMixCommand& rMix);
    enum Message : u32 { MESSAGE_START, MESSAGE_STOP, MESSAGE_PAUSE, MESSAGE_RESUME };
    // The release a stop gives its channels (directRelease, Oscillator), and its envelope's rate.
    static const u16 cStopRelease = 10;
    static f32 envelopeRate();
    static void runJob(void* pSelf);
    static void noteEvent(u32 event, SoundNote* pNote, NebulaVoice* pVoice, StreamRing* pRing);
    // A ring let go, each tick: true once its voices have ended and its reads are done (the engine then gives it back).
    static bool drain(SoundEngine* pEngine, StreamRing* pRing);
    u32 rate() const {
        return mRate;
    }

private:
    void process();
    void channelStart();
    void channelStop(u16 directRelease);
    // The ring is no longer this player's: its voices end on the stop's release and it goes to the engine to drain.
    void letGo();
    static void service(SoundEngine* pEngine, StreamRing* pRing, bool feed);

    SoundEngine* mEngine = nullptr;
    SoundJob mJob;
    StreamRing* mRing = nullptr;
    u32 mRate = 0;
    bool mPaused = false;
    // A start waits until the ring holds the stream's start (StreamRing::primed).
    bool mStartWaiting = false;
    // Posted on the audio thread and read by the next job run: inline, then the last room the game sent.
    u32 mInline[cInlineMessages] = {};
    u32* mMessages = mInline;
    u32 mMessageRoom = cInlineMessages;
    MessageRoom* mRoom = nullptr;
    u32 mMessageHead = 0;
    u32 mMessageCount = 0;
    f32 mVolume = 1.0f;
    f32 mPitch = 1.0f;
    f32 mChannelVolume[cChannels] = {};
    f32 mChannelPan[cChannels] = {};
    f32 mChannelFxMix[cChannels] = {};
    f32 mChannelDolby[cChannels] = {};
};
