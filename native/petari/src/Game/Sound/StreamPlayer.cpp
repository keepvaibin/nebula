#include "Game/Sound/StreamPlayer.hpp"
#include <nebula_module.h>

namespace {
    const SeqPoint cReleaseTable[2] = {
        {0x0000, 0x0002, 0x0000},
        {0x000F, 0x0000, 0x0000},
    };
    const OscData cStreamEnv = {Oscillator::TARGET_VOLUME, 1.0f, nullptr, cReleaseTable, 1.0f, 0.0f};
    // The play ring stays while a voice plays it (a ring is given back only once its voices have ended).
    const u32 cAlwaysLive = 1;
}  // namespace

void StreamPlayer::init(SoundEngine* pEngine) {
    mEngine = pEngine;
    letGo();
    mPaused = false;
    mShownPaused = false;
    mStartWaiting = false;
    mVolume = 1.0f;
    mPitch = 1.0f;
    for (u32 i = 0; i < cChannels; i++) {
        mChannelVolume[i] = 1.0f;
        mChannelPan[i] = 0.5f;
        mChannelFxMix[i] = 0.0f;
        mChannelDolby[i] = 0.0f;
    }
    mConsumed = static_cast< u32 >(mConsumed) + mMessageCount;
    mMessageHead = 0;
    mMessageCount = 0;
}

void StreamPlayer::prepare(SoundEngine* pEngine, StreamRing* pRing, u32 ownerSound) {
    mEngine = pEngine;
    letGo();
    mRing = pRing;
    pRing->mPlayer = this;
    pRing->mOwnerSound = ownerSound;
    pRing->mPaused = mPaused;
    mRate = pRing->header().rate;
    mVolume = pRing->header().volume / 127.0f;
    mPosition = 0;
    mLoopCount = 0;
    mJob.mKind = SoundJob::JOB_STREAM;
    mJob.mData = this;
    mJob.mCall = runJob;
    mEngine->addJob(&mJob);
    // The first reads go out now: the start is read while the game sends its start.
    service(mEngine, pRing, true);
}

// StreamSound::nextMessage sends a room first whenever its sent count could reach this one.
void StreamPlayer::post(u32 message) {
    if (mMessageCount == mMessageRoom) {
        NEBULA_PANIC("a stream message past the %u its game side made room for", mMessageRoom);
    }
    mMessages[(mMessageHead + mMessageCount) % mMessageRoom] = message;
    mMessageCount++;
}

void StreamPlayer::grow(MessageRoom* pRoom) {
    u32* messages = pRoom->messages();
    for (u32 i = 0; i < mMessageCount; i++) {
        messages[i] = mMessages[(mMessageHead + i) % mMessageRoom];
    }
    if (mRoom != nullptr) {
        mRoom->mReleased = true;
    }
    mRoom = pRoom;
    mMessages = messages;
    mMessageRoom = pRoom->mCapacity;
    mMessageHead = 0;
}

f32 StreamPlayer::envelopeRate() {
    return cStreamEnv.mRate;
}

void StreamPlayer::cancel() {
    letGo();
}

void StreamPlayer::release(SoundEngine* pEngine) {
    mEngine = pEngine;
    letGo();
    if (mRoom != nullptr) {
        mRoom->mReleased = true;
    }
    mReleased = true;
}

void StreamPlayer::letGo() {
    if (mJob.mListed) {
        mEngine->removeJob(&mJob);
    }
    StreamRing* const ring = mRing;
    if (ring == nullptr) {
        return;
    }
    mRing = nullptr;
    mStartWaiting = false;
    ring->mPlayer = nullptr;
    for (u32 i = 0; i < ring->channels(); i++) {
        if (ring->mChannels[i] != nullptr) {
            mEngine->voices().releaseNote(ring->mChannels[i], cStopRelease);
        }
    }
    mEngine->letGoStream(ring);
}

void StreamPlayer::mix(const StreamMixCommand& rMix) {
    mPitch = rMix.mPitch;
    for (u32 i = 0; i < cChannels; i++) {
        if (rMix.mChannel == 0xff || rMix.mChannel == i) {
            mChannelVolume[i] = rMix.mVolume;
            mChannelPan[i] = rMix.mPan;
            mChannelFxMix[i] = rMix.mFxMix;
            mChannelDolby[i] = rMix.mDolby;
        }
    }
}

void StreamPlayer::runJob(void* pSelf) {
    static_cast< StreamPlayer* >(pSelf)->process();
}

void StreamPlayer::service(SoundEngine* pEngine, StreamRing* pRing, bool feed) {
    const NebulaHostServices* const host = nebula_host();
    const u32 late = pRing->lateBlocks();
    const u32 failed = pRing->failedBlocks();
    pRing->service(host->asset_read_async, host->user, pRing->mStarted, feed);
    pEngine->countStreamSilence(pRing->lateBlocks() - late, pRing->failedBlocks() - failed);
}

bool StreamPlayer::drain(SoundEngine* pEngine, StreamRing* pRing) {
    service(pEngine, pRing, false);
    for (u32 i = 0; i < pRing->channels(); i++) {
        if (pRing->mChannels[i] != nullptr) {
            return false;
        }
    }
    return !pRing->pending();
}

// The voices' events reach the ring they play (their owner), whether a player still has it or it was let go.
void StreamPlayer::noteEvent(u32 event, SoundNote* pNote, NebulaVoice* pVoice, StreamRing* pRing) {
    switch (event) {
    case NOTE_START:
        if (pRing->mUpdateChannel == nullptr) {
            pRing->mUpdateChannel = pNote;
            pRing->mUpdateIndex = 0;
        }
        break;
    case NOTE_PLAY: {
        if (pVoice->starting != 0) {
            break;
        }
        // Every channel's voice plays the same sample of the ring (they start on one tick at one rate): the update
        // channel's moves the play place; another takes its part, from the same place, once it is gone.
        const u32 index = (pVoice->address / sizeof(s16)) % StreamRing::cPlay;
        if (pRing->mUpdateChannel == nullptr) {
            pRing->mUpdateChannel = pNote;
        }
        const u32 moved = (index - pRing->mUpdateIndex) & (StreamRing::cPlay - 1);
        const u64 played = pRing->played() + moved;
        if (pNote == pRing->mUpdateChannel) {
            pRing->advance(moved);
            pRing->mUpdateIndex = index;
            StreamPlayer* const player = pRing->mPlayer;
            if (player != nullptr) {
                u32 loops = 0;
                player->mPosition = pRing->position(played, &loops);
                player->mLoopCount = loops;
            }
        }
        // A stream that does not loop: once its last sample is in the ring, the voice stops there instead of going round.
        if (pRing->fed() && pVoice->loop != 0) {
            const u64 remaining = pRing->end() > played ? pRing->end() - played : 0;
            if (remaining <= pVoice->left) {
                pVoice->left = static_cast< u32 >(remaining);
                pVoice->loop = 0;
            }
        }
        break;
    }
    case NOTE_STOP:
        for (u32 i = 0; i < cChannels; i++) {
            if (pNote == pRing->mChannels[i]) {
                pRing->mChannels[i] = nullptr;
            }
        }
        if (pNote == pRing->mUpdateChannel) {
            pRing->mUpdateChannel = nullptr;
        }
        break;
    }
    pNote->mPause = pRing->mPaused;
}

void StreamPlayer::process() {
    StreamRing* const ring = mRing;
    if (ring == nullptr) {
        return;
    }
    mConsumed = static_cast< u32 >(mConsumed) + mMessageCount;
    while (mMessageCount != 0) {
        const u32 message = mMessages[mMessageHead];
        mMessageHead = (mMessageHead + 1) % mMessageRoom;
        mMessageCount--;
        switch (message & 0xff) {
        case MESSAGE_START:
            mStartWaiting = !ring->mStarted;
            break;
        case MESSAGE_STOP:
            // A stop before the start was read in: nothing plays.
            mStartWaiting = false;
            channelStop(static_cast< u16 >(message >> 16));
            break;
        case MESSAGE_PAUSE:
            mPaused = true;
            break;
        case MESSAGE_RESUME:
            mPaused = false;
            break;
        }
        mShownPaused = mPaused;
    }
    ring->mPaused = mPaused;
    service(mEngine, ring, true);
    if (mStartWaiting && ring->primed()) {
        mStartWaiting = false;
        channelStart();
    }
    for (u32 i = 0; i < ring->channels(); i++) {
        SoundNote* note = ring->mChannels[i];
        if (note != nullptr) {
            NoteParams params;
            params.mVolume = mVolume * mChannelVolume[i];
            params.mPitch = mPitch;
            params.mPan = mChannelPan[i];
            params.mFxMix = mChannelFxMix[i];
            params.mDolby = mChannelDolby[i];
            note->mParams = params;
        }
    }
}

// Each channel a note over its part of the play ring: round and round while the stream goes on, or to the stream's end when
// the whole of it is already in the ring.
void StreamPlayer::channelStart() {
    StreamRing* const ring = mRing;
    const bool whole = ring->fed() && ring->end() <= StreamRing::cPlay;
    ring->mUpdateChannel = nullptr;
    ring->mStarted = true;
    for (u32 i = 0; i < ring->channels(); i++) {
        SoundNote prepared;
        prepared.mOwner = OWNER_STREAM;
        prepared.mOwnerData = ring;
        prepared.mPriority = 0x7f7f;
        for (u32 j = 0; j < 6; j++) {
            prepared.mSends[j] = SoundSends::cPanner[j];
        }
        prepared.mSourceRate = static_cast< f32 >(mRate);
        prepared.mOsc[0].initStart(&cStreamEnv);
        prepared.mCategory = NEBULA_SOUND_MUSIC;
        prepared.mLoop = whole ? 0u : 0xffffffffu;
        prepared.mLoopStart = 0;
        prepared.mLoopEnd = StreamRing::cPlay;
        prepared.mSampleCount = whole ? static_cast< u32 >(ring->end()) : StreamRing::cPlay;
        prepared.mWaveLive = &cAlwaysLive;
        prepared.mWave = ring->play(i);
        prepared.mWaveEnd = prepared.mWave + StreamRing::cPlay * sizeof(s16);
        prepared.mKind = SoundNote::KIND_WAVE;
        prepared.mPause = mPaused;
        ring->mChannels[i] = mEngine->voices().play(prepared, true);
    }
}

void StreamPlayer::channelStop(u16 directRelease) {
    for (u32 i = 0; i < mRing->channels(); i++) {
        SoundNote* note = mRing->mChannels[i];
        if (note != nullptr) {
            mEngine->voices().releaseNote(note, directRelease);
        }
    }
}
