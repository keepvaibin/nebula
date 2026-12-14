#include "Game/Sound/StreamSound.hpp"
#include "Game/Sound/SoundAudience.hpp"
#include "Game/Sound/SoundChild.hpp"
#include "Game/Sound/SoundDataCheck.hpp"
#include "Game/Sound/SoundMemory.hpp"
#include "Game/Sound/StreamManager.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/NebulaArena.hpp"
#include <nebula_module.h>
#include <cstring>
#include <new>

namespace {
    // The headers being read for every stream (ST8): zero, every slot free, before anything runs.
    StreamHeaderReads sHeaderReads;
}  // namespace

StreamSound::StreamSound(StreamManager* streamMgr_) {
    mPrepareState = 0;
    mHeaderSlot = StreamHeaderReads::cNone;
    streamMgr = streamMgr_;
    mIsPaused = false;
    for (int i = 0; i < NUM_CHILDREN; i++) {
        children[i] = nullptr;
        mSentKnown[i] = false;
    }
    mStream = new (SoundMemory::alloc(sizeof(StreamPlayer))) StreamPlayer();
    mRoom = nullptr;
    mMessageRoom = StreamPlayer::cInlineMessages;
    mPosted = 0;
    mLoaded = false;
    mHeader = {};
    mRing = nullptr;
    mCanceled = false;
    mInitSerial = 0;
}

StreamSound::~StreamSound() {
    sHeaderReads.abandon(&mHeaderSlot);
    next(SOUND_STREAM_RELEASE);
    send();
    if (mRoom != nullptr) {
        SoundMemory::retire(mRoom, mRoom->mReleased);
    }
    if (mRing != nullptr) {
        SoundMemory::retire(mRing, mRing->mReleased);
    }
    SoundMemory::retire(mStream, mStream->mReleased);
}

SoundCommand& StreamSound::next(u16 kind) {
    return SoundEngine::get()->ring().next(kind, mStream);
}

// The audio thread's queue holds at most the messages sent less those it has taken (a count it only raises).
SoundCommand& StreamSound::nextMessage(u16 kind) {
    if (mPosted - static_cast< u32 >(mStream->mConsumed) >= mMessageRoom) {
        const u32 capacity = mMessageRoom * 2;
        StreamPlayer::MessageRoom* pRoom =
            new (SoundMemory::alloc(StreamPlayer::MessageRoom::bytes(capacity))) StreamPlayer::MessageRoom();
        pRoom->mCapacity = capacity;
        next(SOUND_STREAM_ROOM).payload< StreamPlayer::MessageRoom* >() = pRoom;
        send();
        if (mRoom != nullptr) {
            SoundMemory::retire(mRoom, mRoom->mReleased);
        }
        mRoom = pRoom;
        mMessageRoom = capacity;
    }
    mPosted++;
    return next(kind);
}

u64 StreamSound::send() {
    return SoundEngine::get()->ring().send();
}

void StreamSound::sendChannel(u32 channel, const SoundParams& rValues, f32 pitch) {
    StreamMixCommand mix;
    mix.mChannel = static_cast< u8 >(channel);
    mix.mVolume = rValues.mVolume;
    mix.mPan = rValues.mPan;
    mix.mFxMix = rValues.mFxMix;
    mix.mDolby = rValues.mDolby;
    mix.mPitch = pitch;
    if (channel < NUM_CHILDREN && mSentKnown[channel] && std::memcmp(&mix, &mSent[channel], sizeof(mix)) == 0) {
        return;
    }
    SoundCommand& rCommand = next(SOUND_STREAM_MIX);
    rCommand.payload< StreamMixCommand >() = mix;
    send();
    if (channel < NUM_CHILDREN) {
        mSent[channel] = mix;
        mSentKnown[channel] = true;
    } else {
        for (int i = 0; i < NUM_CHILDREN; i++) {
            mSentKnown[i] = false;
        }
    }
}

void StreamSound::initStream() {
    sHeaderReads.abandon(&mHeaderSlot);
    next(SOUND_STREAM_INIT);
    mInitSerial = send();
    mLoaded = false;
    mCanceled = false;
    for (int i = 0; i < NUM_CHILDREN; i++) {
        mSentKnown[i] = false;
    }
}

// The header is read by the host's reader (asset_read_async, StreamHeaderReads: the game thread never waits for the
// drive) and checked here once read; the samples are read ahead on the audio side into a ring of the stream's own
// (StreamRing), never mapped. The ring of the stream before goes back once the audio thread has let it go. False while
// the header is read: asked again at the next step.
bool StreamSound::prepareStream() {
    GameAssets::File file;
    if (!GameAssets::open(mStreamFileEntry, &file)) {
        return false;
    }
    StreamFile header = {};
    const NebulaHostServices* const host = nebula_host();
    switch (sHeaderReads.poll(host->asset_read_async, host->user, file.mEntry, file.mLength, &mHeaderSlot, &header)) {
    case StreamHeaderReads::Waiting:
        return false;
    case StreamHeaderReads::Failed:
        // The drive could not give it (the host has logged the read and tried it again): the stream does not play
        // (finished: managerCalc_ stops it), never a crash for game content that could not be read (ST8).
        mCanceled = true;
        return false;
    case StreamHeaderReads::Ready:
        break;
    }
    if (const char* pWhy = SoundDataCheck::stream(&header, file.mLength)) {
        NEBULA_PANIC("%s (%u bytes)", pWhy, file.mLength);
    }
    mHeader = header;
    const u32 blocks = StreamRing::blocksFor(header.rate);
    StreamRing* ring = new (SoundMemory::alloc(StreamRing::bytes(header.channels, blocks))) StreamRing();
    ring->setup(header, file.mEntry, blocks, getID());
    if (mRing != nullptr) {
        SoundMemory::retire(mRing, mRing->mReleased);
    }
    mRing = ring;
    SoundCommand& rCommand = next(SOUND_STREAM_PREPARE);
    rCommand.payload< StreamRing* >() = ring;
    send();
    mLoaded = true;
    return true;
}

bool StreamSound::finished() const {
    return mCanceled || mClock.ended();
}

u32 StreamSound::stopSteps() {
    return StreamClock::stepsOfTicks(Oscillator::directReleaseTicks(StreamPlayer::cStopRelease, StreamPlayer::envelopeRate()),
                                     SoundEngine::cTicksPerSecond);
}

bool StreamSound::isPaused() const {
    return SoundEngine::get()->applied() >= mInitSerial ? static_cast< bool >(mStream->mShownPaused) : false;
}

void StreamSound::startID_(SoundID id, s32 streamFileEntry, const Vec3f* posPtr, SoundAudience* audience, int category) {
    mCategory = category;
    mStreamFileEntry = streamFileEntry;
    startSound_(id, posPtr, audience);
    mPrepareState = 0;
}

bool StreamSound::prepare_prepareStream_() {
    switch (mPrepareState) {
    case 0:
        initStream();
        mPrepareState = 1;
        mPrepareCount = 0;
        break;
    case 1:
        if (mAudible != nullptr) {
            const SoundParams& rSoundParams = mAudible->getOuterParams(0);
            sendChannel(0xff, rSoundParams, rSoundParams.mPitch);
        }

        mLoaded = false;

        if (prepareStream()) {
            mPrepareState = 2;
        }
        break;
    case 2:
        if (mLoaded) {
            mLoaded = false;
            mPrepareState = 3;
        } else {
            increasePrepareCount_();
        }
        break;
    case 3:
        return true;
    case 4:
        break;
    }

    return false;
}

void StreamSound::prepare_() {
    if (finished()) {
        return;
    }

    switch (mStatus.getState()) {
    case SoundStatus::State_DEAD:
        break;
    case SoundStatus::State_PREPARE:
        if (prepare_prepareStream_()) {
            mStatus.setPlaying();
            prepare_startStream_();
        }
        break;
    case SoundStatus::State_LOCK_PREPARE:
        if (prepare_prepareStream_()) {
            mStatus.setReadyLocked();
        }
        break;
    case SoundStatus::State_READY:
        mStatus.setPlaying();
        prepare_startStream_();
        break;
    case SoundStatus::State_PLAYING:
        break;
    }
}

void StreamSound::prepare_startStream_() {
    nextMessage(SOUND_STREAM_START);
    send();
    mClock.start(mHeader.rate, StreamRing::loops(mHeader), mHeader.loop_end);
    mCanceled = false;
    mIsPaused = false;
    mPrepareState = 4;
}

void StreamSound::managerMixOut_(const SoundParams& inParams, SoundActivity activity) {
    SoundParams outParams;
    mParams.mixOutAll(inParams, &outParams, (mStatus.isMute() || activity.isMute()) ? 0.0f : mFader.getIntensity());

    // A stream is heard from the first listener only.
    const SoundParams* mixParams = &outParams;
    if (mAudible != nullptr && mAudience != nullptr) {
        mAudience->mixChannelOut(outParams, mAudible, 0);
        mixParams = &mAudible->getOuterParams(0);
    }

    for (int i = 0; i < NUM_CHILDREN; i++) {
        SoundParams channel;
        if (children[i] != nullptr) {
            const SoundParams& rChild = children[i]->mMove.mParams;
            channel.mVolume = rChild.mVolume * mixParams->mVolume;
            channel.mPan = (rChild.mPan + mixParams->mPan) - 0.5f;
            channel.mFxMix = rChild.mFxMix + mixParams->mFxMix;
            channel.mDolby = rChild.mDolby + mixParams->mDolby;
        } else {
            channel.mVolume = mixParams->mVolume;
            channel.mPan = mixParams->mPan;
            channel.mFxMix = mixParams->mFxMix;
            channel.mDolby = mixParams->mDolby;
        }
        sendChannel(static_cast< u32 >(i), channel, mixParams->mPitch);
    }

    // A stream started before this step plays it on the step clock (the step it starts on is its place 0).
    const bool started = mPrepareState == 4;
    prepare_();

    if (mPrepareState == 4) {
        const bool isPaused = mStatus.isPaused() || activity.isPaused();
        if (isPaused != mIsPaused) {
            SoundCommand& rCommand = nextMessage(SOUND_STREAM_PAUSE);
            rCommand.mArg = isPaused ? 1 : 0;
            send();
            mIsPaused = isPaused;
        }
        if (started && !mIsPaused) {
            mClock.step(mixParams->mPitch);
        }
    }
}

void StreamSound::dieStream_() {
    sHeaderReads.abandon(&mHeaderSlot);
    dieSound_();

    for (int i = 0; i < NUM_CHILDREN; i++) {
        if (children[i] != nullptr) {
            delete children[i];
            children[i] = nullptr;
        }
    }
}

bool StreamSound::tryDie_() {
    if (finished()) {
        dieStream_();
        return true;
    }

    switch (mPrepareState) {
    case 0:
    case 1:
        dieStream_();
        return true;
    case 2:
    case 3:
        mPrepareState = 5;
        next(SOUND_STREAM_CANCEL);
        send();
        mCanceled = true;
        break;
    case 4: {
        mPrepareState = 6;
        SoundCommand& rCommand = nextMessage(SOUND_STREAM_STOP);
        rCommand.mArg = StreamPlayer::cStopRelease;
        send();
        mClock.stop(stopSteps());
        break;
    }
    case 6:
        mClock.stopStep();
        if (finished()) {
            dieStream_();
            return true;
        }
        break;
    }

    return false;
}

void StreamSound::managerCalc_() {
    if (finished()) {
        mPrepareState = 0;
        stopSound_();
    }

    if (calcSound_()) {
        for (int i = 0; i < NUM_CHILDREN; i++) {
            if (children[i] != nullptr) {
                children[i]->calc();
            }
        }
    }
}

s32 StreamSound::getNumChild() const {
    return NUM_CHILDREN;
}

SoundChild* StreamSound::getChild(int index) {
    if (children[index] == nullptr) {
        children[index] = new (SoundMemory::arena(), 0) SoundChild();
    }
    return children[index];
}

void StreamSound::releaseChild(int index) {
    if (children[index] != nullptr) {
        delete children[index];
        children[index] = nullptr;
    }
}

PlayerLink* StreamSound::getPlayer() {
    return nullptr;
}

PlayerLink* StreamSound::getChildTrack(int, TrackPath*) {
    return nullptr;
}

StreamSound* StreamSound::asStream() {
    return this;
}

SoundTempo* StreamSound::getTempoMgr() {
    return nullptr;
}
