#include "Game/Sound/SoundVoices.hpp"
#include "Game/Sound/SoundEngine.hpp"
#include <cstring>
#include <new>
#include <nebula_geometry.hpp>
#include <nebula_module.h>

namespace {
    const f32 cCurveLinear[17] = {
        1.0f, 0.9375f, 0.875f, 0.8125f, 0.75f, 0.6875f, 0.625f, 0.5625f, 0.5f, 0.4375f, 0.375f, 0.3125f, 0.25f, 0.1875f, 0.125f, 0.0625f, 0.0f,
    };
    const f32 cCurveSampleCell[17] = {1.0f,          0.9704890251159668f,   0.7812740206718445f,  0.5462809801101685f,   0.39979198575019836f,
                                      0.28931498527526855f, 0.21210399270057678f, 0.15747599303722382f, 0.1126129999756813f,  0.08178959786891937f,
                                      0.057985201478004456f, 0.04364150017499924f, 0.03082370012998581f, 0.023712899535894394f, 0.015259300358593464f,
                                      0.00915555004030466f,  0.0f};
    const f32 cCurveSqRoot[17] = {1.0f,      0.8789060115814209f, 0.765625f, 0.6601560115814209f, 0.5625f,   0.4726560115814209f,
                                  0.390625f, 0.3164060115814209f, 0.25f,     0.1914059966802597f, 0.140625f, 0.09765619784593582f,
                                  0.0625f,   0.03515620157122612f, 0.015625f, 0.00390625f,        0.0f};
    const f32 cCurveSquare[17] = {
        1.0f,  0.9682459831237793f, 0.9354140162467957f, 0.9013879895210266f, 0.8660249710083008f,  0.8291559815406799f,
        0.790569007396698f, 0.75f, 0.7071070075035095f, 0.66143798828125f,   0.6123719811439514f,  0.55901700258255f,
        0.5f,  0.433012992143631f,  0.35355299711227417f, 0.25f,              0.0f,
    };
    const f32* const cCurves[4] = {cCurveLinear, cCurveSquare, cCurveSqRoot, cCurveSampleCell};

    // A full note's gain on its way to the mix.
    const f32 cNoteGain = 0.18310547f;
    // Envelope and LFO steps of one tick.
    const f32 cLfoStep = 1.000890625f;
    const f32 cEnvelopeStep = Oscillator::cEnvelopeStep;

    void effectOsc(const Oscillator& rOsc, OscEffect* pEffect) {
        f32 value = rOsc.getValue();
        switch (rOsc.mData->mTarget) {
        case Oscillator::TARGET_PITCH:
            pEffect->mPitch *= value;
            break;
        case Oscillator::TARGET_VOLUME:
            pEffect->mVolume *= value;
            break;
        case Oscillator::TARGET_PAN:
            value -= 0.5;
            pEffect->mPan += value;
            break;
        case Oscillator::TARGET_FXMIX:
            pEffect->mFxMix += value;
            break;
        case Oscillator::TARGET_DOLBY:
            pEffect->mDolby += value;
            break;
        case Oscillator::TARGET_VIBRATO:
            pEffect->mVibrato *= value;
            break;
        case Oscillator::TARGET_TREMOLO:
            pEffect->mTremolo *= value;
            break;
        default:
            break;
        }
    }

    f32 sumEffect(f32 sound, f32 effect, f32 channel) {
        return sound + effect + channel;
    }

    f32 sumPan(f32 sound, f32 effect, f32 channel) {
        return 0.5f + (sound - 0.5f) + (effect - 0.5f) + (channel - 0.5f);
    }

    // The volume setting of a sound id: by its archive section and its sound table category (the id's group).
    bool categoryOfSound(SoundID id, u8* pCategory) {
        if (id.isAnonymous()) {
            return false;
        }
        const u32 section = id.getSectionID();
        const u32 category = id.getGroupID();
        if (section == 0x01 || section == 0x02) {
            *pCategory = NEBULA_SOUND_MUSIC;
            return true;
        }
        if (section != 0) {
            return false;
        }
        switch (category) {
        case 0x01:  // player voice
        case 0x03:  // boss voice
        case 0x08:  // enemy voice
        case 0x0a:  // supporter voice
            *pCategory = NEBULA_SOUND_VOICE;
            return true;
        case 0x06:  // atmosphere
            *pCategory = NEBULA_SOUND_AMBIENCE;
            return true;
        case 0x07:  // in-engine cutscenes
            *pCategory = NEBULA_SOUND_CUTSCENE;
            return true;
        case 0x00:
        case 0x02:
        case 0x04:
        case 0x05:
        case 0x09:
        case 0x0b:
        case 0x0c:
        case 0x0d:
            *pCategory = NEBULA_SOUND_EFFECT;
            return true;
        default:
            return false;
        }
    }

    void initVoice(NebulaVoice* pVoice) {
        pVoice->paused = 0;
        pVoice->finished = 0;
        pVoice->forced_stop = 0;
        pVoice->active = 0;
        pVoice->panner = 0;
        pVoice->restart = 0;
        pVoice->category = NEBULA_SOUND_EFFECT;
        pVoice->named = 0;
        for (int i = 0; i < 8; i++) {
            pVoice->fir[i] = 0.0f;
        }
        pVoice->fir[0] = VoiceFilter::cPass;
        for (int i = 0; i < 4; i++) {
            pVoice->iir[i] = 0.0f;
        }
        pVoice->iir[0] = VoiceFilter::cPass;
    }

    // `skip`: samples to start into the wave (1: from its loop start). The wave's category holds until a sound names the
    // voice.
    void setVoiceWave(NebulaVoice* pVoice, const SoundNote& rNote, u32 skip) {
        pVoice->wave = rNote.mWave;
        pVoice->format = rNote.mPlayable ? NEBULA_AUDIO_PCM16 : NEBULA_AUDIO_SILENT;
        pVoice->category = rNote.mCategory;
        pVoice->restart = 0;
        if (pVoice->format == NEBULA_AUDIO_SILENT) {
            return;
        }
        pVoice->loop = static_cast< u16 >(rNote.mLoop);
        if (pVoice->loop) {
            if (skip == 1) {
                skip = rNote.mLoopStart;
            }
            pVoice->loop_start = rNote.mLoopStart;
            pVoice->end = rNote.mLoopEnd;
        } else {
            pVoice->end = rNote.mSampleCount;
        }
        if (skip != 0 && pVoice->end > skip) {
            pVoice->restart = skip;
        }
    }

    // The tape's factor (Voices::setRateScale): 1 at real time.
    f32 sRateScale = 1.0f;

    // A constant oscillator's `rate` is its value, not a speed: the tape leaves it.
    void setVoiceRate(NebulaVoice* pVoice, f32 samples) {
        pVoice->rate = pVoice->format == NEBULA_AUDIO_OSCILLATOR && pVoice->oscillator == NEBULA_AUDIO_CONSTANT ? samples / 8000.0f
                                                                                                                 : samples * sRateScale;
    }
}  // namespace

f32 SoundMath::pow2(f32 x) {
    const f32 scaleFrac[] = {0.0f, 0.5f};
    const f32 twoToFrac[] = {1.0f, 0.70710677f};
    const f32 twoToX[] = {0.6931472f, 0.24022661f, 0.055502914f, 0.009625022f, 0.0013131053f, 1.8300806E-4f};
    s32 fracIndex = 0;
    s32 exponent = x >= 0.0f ? static_cast< s32 >(x - 0.5f) : static_cast< s32 >(x + 0.5f);
    const f32 rest = x - exponent;
    if (exponent > 128) {
        return __builtin_inff();
    }
    exponent += 127;
    exponent = static_cast< s32 >(static_cast< u32 >(exponent) << 23);
    f32 scale;
    memcpy(&scale, &exponent, sizeof(scale));
    if (rest < 0.0f) {
        fracIndex = 1;
    }
    const f32 frac = rest + scaleFrac[fracIndex];
    // 2^frac - 1 by its series.
    const f32 fracPowMinusOne = frac * (frac * (frac * (frac * (frac * (frac * twoToX[5] + twoToX[4]) + twoToX[3]) + twoToX[2]) + twoToX[1]) + twoToX[0]);
    return scale * (0.75f * twoToFrac[fracIndex] + ((0.25f + fracPowMinusOne) * twoToFrac[fracIndex]));
}

void Oscillator::initStart(const OscData* pData) {
    mData = pData;
    mTime = 0.0f;
    mValue = 0.0f;
    mFrom = 0.0f;
    mPoint = 0;
    mDirectRelease = 0;
    if (pData == nullptr) {
        mState = STOP;
        return;
    }
    if (mData->mTable == nullptr) {
        mState = HOLD;
        mValue = 1.0f;
        return;
    }
    mTo = mData->mTable[0].mValue;
    mCurve = mData->mTable[0].mMode;
    mState = RUN;
}

void Oscillator::incCounter(f32 step) {
    if (mState == STOP || mState == HOLD) {
        return;
    }
    mTime += step * mData->mRate;
    update();
}

void Oscillator::release() {
    if (mData->mRelease == nullptr && mDirectRelease == 0) {
        mState = STOP;
        return;
    }
    if (mDirectRelease != 0) {
        mTime = 0.0f;
        mFrom = mValue;
        mTo = 0.0f;
        mPoint = 0;
        mCurve = (mDirectRelease >> 14) & 3;
        mState = DIRECT_RELEASE;
        update();
        return;
    }
    if (mData->mTable != mData->mRelease) {
        mTime = 0.0f;
        mFrom = mValue;
        mTo = mData->mRelease[0].mValue;
        mPoint = 0;
        mCurve = mData->mRelease[0].mMode;
    }
    mState = RELEASE;
    update();
}

void Oscillator::update() {
    if (mState == DIRECT_RELEASE) {
        const s32 length = mDirectRelease & 0x3FFF;
        if (mTime < length) {
            updateCurrentValue(length);
        } else {
            mValue = mTo;
            mState = STOP;
        }
        return;
    }
    if (mState == HOLD) {
        return;
    }
    const SeqPoint* points = mState == RUN ? mData->mTable : mData->mRelease;
    if (points == nullptr) {
        mState = HOLD;
        return;
    }
    while (mTime >= points[mPoint].mTime) {
        mTime -= points[mPoint].mTime;
        mValue = mTo;
        mPoint++;
        mFrom = mValue;
        const SeqPoint& rNext = points[mPoint];
        switch (rNext.mMode) {
        case 0xf:
            mState = STOP;
            return;
        case 0xe:
            mState = HOLD;
            return;
        case 0xd:
            mPoint = static_cast< u32 >(rNext.mValue);
            break;
        default:
            mCurve = rNext.mMode;
            mTo = rNext.mValue;
            break;
        }
    }
    updateCurrentValue(points[mPoint].mTime);
}

void Oscillator::updateCurrentValue(f32 length) {
    const f32* table = cCurves[mCurve];
    const f32 position = 16.0f * (mTime / length);
    const u32 index = static_cast< u32 >(position);
    const f32 fraction = position - index;
    const f32 curve = (1.0f - fraction) * table[index] + fraction * table[index + 1];
    mValue = mFrom * curve + mTo * (1.0f - curve);
}

f32 Lfo::getValue() const {
    if (mWait != 0) {
        return 0.0f;
    }
    if (mDepth == 0.0f) {
        return 0.0f;
    }
    return mDepth * Angle::sinLap(mPhase);
}

void Lfo::incCounter(f32 step) {
    if (mWait != 0) {
        mWait--;
        return;
    }
    mPhase += step * ((1.0f / 72.0f) * mPitch);
    if (mPhase >= 1.0f) {
        mPhase -= 1.0f;
    }
}

void Voices::setup(SoundEngine* pEngine, NebulaVoice* pVoices, u32 count, Slot* pSlots, SoundNote* pNotes) {
    mEngine = pEngine;
    mVoices = pVoices;
    mCount = count;
    mSlots = pSlots;
    mFirstNotes[0] = pNotes;
    mNoteBlocks = mFirstNotes;
    if (count == 0 || (count & (count - 1)) != 0) {
        NEBULA_PANIC("the voices made at the start (%u) are not a power of two", count);
    }
    mBlock = count;
    mBlockShift = 0;
    while ((1u << mBlockShift) < count) {
        mBlockShift++;
    }
    mUsed = 0;
}

namespace {
    // Host memory aligned to `alignment`; the start of the allocation is kept just before the address returned.
    void* alignedHeap(u32 bytes, u32 alignment) {
        const NebulaHostServices* const host = nebula_host();
        u8* const raw = static_cast< u8* >(host->heap_alloc(host->user, bytes + alignment + sizeof(void*)));
        if (raw == nullptr) {
            return nullptr;
        }
        const uintptr_t start = reinterpret_cast< uintptr_t >(raw + sizeof(void*));
        u8* const aligned = reinterpret_cast< u8* >((start + alignment - 1) & ~static_cast< uintptr_t >(alignment - 1));
        reinterpret_cast< void** >(aligned)[-1] = raw;
        std::memset(aligned, 0, bytes);
        return aligned;
    }

    void freeAlignedHeap(void* pMemory) {
        if (pMemory != nullptr) {
            const NebulaHostServices* const host = nebula_host();
            host->heap_free(host->user, static_cast< void** >(pMemory)[-1]);
        }
    }
};  // namespace

bool Voices::grow() {
    const NebulaHostServices* const host = nebula_host();
    const u32 blocks = mCount / mBlock;
    const u32 count = mCount + mBlock;
    if (count < mCount || host->voices_grow == nullptr) {
        return false;
    }
    NebulaVoice* const voices = static_cast< NebulaVoice* >(alignedHeap(sizeof(NebulaVoice) * count, 32));
    Slot* const slots = static_cast< Slot* >(alignedHeap(sizeof(Slot) * count, 16));
    SoundNote* const notes = static_cast< SoundNote* >(alignedHeap(sizeof(SoundNote) * mBlock, 16));
    SoundNote** const noteBlocks = static_cast< SoundNote** >(host->heap_alloc(host->user, sizeof(SoundNote*) * (blocks + 1)));
    if (voices == nullptr || slots == nullptr || notes == nullptr || noteBlocks == nullptr) {
        freeAlignedHeap(voices);
        freeAlignedHeap(slots);
        freeAlignedHeap(notes);
        if (noteBlocks != nullptr) {
            host->heap_free(host->user, noteBlocks);
        }
        return false;
    }
    std::memcpy(voices, mVoices, sizeof(NebulaVoice) * mCount);
    for (u32 i = 0; i < count; i++) {
        new (&slots[i]) Slot(i < mCount ? mSlots[i] : Slot());
    }
    for (u32 i = 0; i < mBlock; i++) {
        new (&notes[i]) SoundNote();
    }
    for (u32 i = 0; i < blocks; i++) {
        noteBlocks[i] = mNoteBlocks[i];
    }
    noteBlocks[blocks] = notes;

    host->voices_grow(host->user, voices, count);
    nebula_log("audio: the voices grow to %u\n", count);
    freeAlignedHeap(mGrownVoices);
    freeAlignedHeap(mGrownSlots);
    if (mNoteBlocks != mFirstNotes) {
        host->heap_free(host->user, mNoteBlocks);
    }
    mVoices = voices;
    mSlots = slots;
    mNoteBlocks = noteBlocks;
    mGrownVoices = voices;
    mGrownSlots = slots;
    mCount = count;
    return true;
}

s32 Voices::lowestSlot(int priority) {
    s16 bestPriority = 0xff;
    s32 best = -1;
    u32 bestAge = 0;
    for (u32 i = 0; i < mUsed; i++) {
        const s16 slotPriority = mSlots[i].mPriority;
        if (slotPriority < 0) {
            return static_cast< s32 >(i);
        }
        if (slotPriority <= priority && slotPriority <= bestPriority) {
            if (slotPriority != bestPriority || mSlots[i].mAge > bestAge) {
                bestAge = mSlots[i].mAge;
                best = static_cast< s32 >(i);
                bestPriority = slotPriority;
            }
        }
    }
    if (mUsed < mCount || grow()) {
        return static_cast< s32 >(mUsed++);
    }
    return best;
}

// The slot's note gone: whoever owns it hears it stop.
void Voices::endNote(s32 slot) {
    Slot& rSlot = mSlots[slot];
    rSlot.mHasNote = false;
    SoundNote& rNote = note(slot);
    rNote.mSlot = -1;
    if (rNote.mOwner != OWNER_NONE) {
        mEngine->noteEvent(&rNote, NOTE_STOP, nullptr);
    }
    rNote.mOwner = OWNER_NONE;
    rNote.mOwnerData = nullptr;
    if (rNote.mHolder != nullptr) {
        mEngine->releaseHolder(rNote.mHolder);
        rNote.mHolder = nullptr;
    }
}

void Voices::drop(s32 slot) {
    Slot& rSlot = mSlots[slot];
    if (rSlot.mHasNote) {
        endNote(slot);
    }
    rSlot.mPriority = -1;
    rSlot.mFlags &= ~1u;
    if (rSlot.mStatus == SLOT_ACTIVE) {
        rSlot.mFlags |= 2;
        rSlot.mStatus = SLOT_DROP;
    }
}

SoundNote* Voices::play(const SoundNote& rPrepared, bool force) {
    const u8 priority = rPrepared.mPriority & 0xff;
    const s32 slot = lowestSlot(priority);
    if (slot < 0) {
        // The note never played: its owner hears it stop.
        if (rPrepared.mOwner != OWNER_NONE) {
            SoundNote dead = rPrepared;
            mEngine->noteEvent(&dead, NOTE_STOP, nullptr);
        }
        return nullptr;
    }
    Slot& rSlot = mSlots[slot];
    if (force) {
        rSlot.mStatus = SLOT_INACTIVE;
    }
    drop(slot);
    rSlot.mPriority = priority;
    rSlot.mAge = 0;
    rSlot.mHasNote = true;
    SoundNote& rNote = note(slot);
    rNote = rPrepared;
    rNote.mSlot = slot;
    rSlot.mFlags |= 1;
    rNote.mStatus = SoundNote::STATUS_PLAY;
    return &rNote;
}

void Voices::releaseNote(SoundNote* pNote, u16 directRelease) {
    if (pNote->mStatus != SoundNote::STATUS_PLAY) {
        return;
    }
    if (directRelease != 0) {
        pNote->mOsc[0].mDirectRelease = directRelease;
    }
    for (u32 i = 0; i < 2; i++) {
        if (pNote->mOsc[i].isValid()) {
            pNote->mOsc[i].release();
        }
    }
    mSlots[pNote->mSlot].mPriority = pNote->mPriority >> 8;
    pNote->mStatus = SoundNote::STATUS_RELEASE;
}

s32 Voices::noteCallback(s32 slot, u32 type) {
    switch (type) {
    case SLOT_PLAY:
        return update(slot);
    case SLOT_START:
        return initialUpdate(slot);
    default:
        mSlots[slot].mHasNote = false;
        endNote(slot);
        return -1;
    }
}

void Voices::updateSlot(s32 slot) {
    Slot& rSlot = mSlots[slot];
    NebulaVoice* voice = &mVoices[slot];
    // A note's callback below 0 ends it; a slot without a note always ends. An ended slot gives up its priority.
    auto stopNote = [&]() {
        if ((rSlot.mHasNote ? noteCallback(slot, SLOT_STOP) : -1) < 0) {
            rSlot.mPriority = -1;
        }
    };
    if (voice->finished != 0) {
        rSlot.mFlags &= ~2u;
        if (rSlot.mStatus == SLOT_ACTIVE) {
            stopNote();
        }
        rSlot.mStatus = SLOT_INACTIVE;
        voice->finished = 0;
        voice->active = 0;
    } else if (rSlot.mFlags & 2) {
        rSlot.mFlags &= ~2u;
        voice->forced_stop = 1;
    } else if (rSlot.mStatus != SLOT_DROP) {
        if ((rSlot.mFlags & 1) && rSlot.mStatus == SLOT_INACTIVE) {
            rSlot.mFlags &= ~1u;
            rSlot.mStatus = SLOT_ACTIVE;
            initVoice(voice);
            if ((rSlot.mHasNote ? noteCallback(slot, SLOT_START) : 0) < 0) {
                rSlot.mStatus = SLOT_INACTIVE;
                stopNote();
            } else {
                voice->starting = 1;
                voice->active = 1;
                nameSound(slot);
            }
        } else if (rSlot.mStatus != SLOT_INACTIVE) {
            if ((rSlot.mHasNote ? noteCallback(slot, SLOT_PLAY) : 0) < 0) {
                rSlot.mStatus = SLOT_INACTIVE;
                stopNote();
                voice->active = 0;
            } else {
                rSlot.mAge++;
                if (voice->named == 0) {
                    nameSound(slot);
                }
            }
        }
    }
}

void Voices::dropActive() {
    for (u32 i = 0; i < mUsed; i++) {
        if (mSlots[i].mStatus == SLOT_ACTIVE) {
            drop(static_cast< s32 >(i));
        }
    }
}

void Voices::forgetOwners(const void* pBegin, const void* pEnd) {
    const u8* const begin = static_cast< const u8* >(pBegin);
    const u8* const end = static_cast< const u8* >(pEnd);
    for (u32 i = 0; i < mUsed; i++) {
        SoundNote& rNote = note(i);
        const u8* const owner = static_cast< const u8* >(rNote.mOwnerData);
        if (mSlots[i].mHasNote && rNote.mOwner != OWNER_NONE && owner >= begin && owner < end) {
            rNote.free();
        }
    }
}

void Voices::updateAll() {
    updateSlots();
    mix();
}

void Voices::updateSlots() {
    for (u32 i = 0; i < mUsed; i++) {
        updateSlot(static_cast< s32 >(i));
    }
}

void Voices::mix() {
    mEngine->mixVoices(mUsed);
}

void Voices::setRateScale(f32 scale) {
    sRateScale = scale;
}

void Voices::nameSound(s32 slot) {
    if (mSlots[slot].mStatus != SLOT_ACTIVE) {
        return;
    }
    NebulaVoice* voice = &mVoices[slot];
    SoundID id;
    const u8 route = mSlots[slot].mHasNote ? mEngine->noteSound(note(slot), &id) : 0;
    voice->named = route != 0;
    if (route != 0) {
        categoryOfSound(id, &voice->category);
    }
}

s32 Voices::initialUpdate(s32 slot) {
    SoundNote& rNote = note(slot);
    NebulaVoice* voice = &mVoices[slot];
    if (rNote.isPannerMode()) {
        if (voice->panner) {
            voice->panner_volume = voice->panner_target;
        } else {
            voice->panner_volume = 0;
            voice->panner = NEBULA_VOICE_PANNER;
        }
    }
    if (rNote.mOwner != OWNER_NONE) {
        mEngine->noteEvent(&rNote, NOTE_START, voice);
    }
    if (rNote.mWaveLive != nullptr && *rNote.mWaveLive == 0) {
        mSlots[slot].mHasNote = false;
        endNote(slot);
        return -1;
    }
    switch (rNote.mKind) {
    case SoundNote::KIND_WAVE:
        setVoiceWave(voice, rNote, rNote.mSkipSamples);
        voice->wave_end = rNote.mWaveEnd;
        break;
    case SoundNote::KIND_OSC:
        voice->wave = nullptr;
        voice->format = NEBULA_AUDIO_OSCILLATOR;
        voice->category = NEBULA_SOUND_EFFECT;
        voice->oscillator = static_cast< uint16_t >(rNote.mOscillatorWave);
        break;
    }
    const u32 outputMode = mEngine->outputMode();
    for (u8 i = 0; i < 6; i++) {
        voice->sends[i].bus = SoundSends::busFor(rNote.mSends[i], outputMode);
    }
    OscEffect effect;
    for (u32 i = 0; i < 2; i++) {
        if (rNote.mOsc[i].isValid()) {
            rNote.mOsc[i].update();
            effectOsc(rNote.mOsc[i], &effect);
        }
    }
    rNote.mVibrato.resetCounter();
    rNote.mTremolo.resetCounter();
    f32 volumes[6] = {};
    effectorParams(rNote, voice, volumes, effect);
    for (u8 i = 0; i < 6; i++) {
        voice->sends[i].current = volumes[i];
        voice->sends[i].target = volumes[i];
    }
    if (voice->panner == NEBULA_VOICE_PLACED) {
        voice->panner_volume = voice->panner_target;
    }
    f32 pitch = SoundMath::pow2(rNote.mParams.mBend + (rNote.mKey + rNote.mKeySweep) / 12.0f + effect.mVibrato * rNote.mVibrato.getValue());
    pitch = rNote.mSound.mPitch * effect.mPitch * pitch * rNote.mParams.mPitch;
    if (pitch < 0.0f) {
        pitch = 0.0f;
    }
    setVoiceRate(voice, pitch * rNote.mSourceRate);
    voice->paused = rNote.mPause;
    return 0;
}

s32 Voices::update(s32 slot) {
    SoundNote& rNote = note(slot);
    NebulaVoice* voice = &mVoices[slot];
    if (rNote.mOwner != OWNER_NONE) {
        mEngine->noteEvent(&rNote, NOTE_PLAY, voice);
    }
    if (rNote.mWaveLive != nullptr && *rNote.mWaveLive == 0) {
        mSlots[slot].mHasNote = false;
        endNote(slot);
        return -1;
    }
    voice->paused = rNote.mPause;
    OscEffect effect;
    if (rNote.mPause) {
        if (rNote.mOsc[0].isRelease()) {
            mSlots[slot].mHasNote = false;
            endNote(slot);
            return -1;
        }
    } else {
        rNote.mVibrato.incCounter(cLfoStep);
        rNote.mTremolo.incCounter(cLfoStep);
        if (rNote.mUpdateTimer != 0) {
            rNote.mUpdateTimer--;
            if (rNote.mUpdateTimer == 0 && rNote.mOwner != OWNER_NONE) {
                mEngine->noteEvent(&rNote, NOTE_TIMER, voice);
            }
        }
        for (u32 i = 0; i < 2; i++) {
            if (rNote.mOsc[i].isValid()) {
                rNote.mOsc[i].incCounter(cEnvelopeStep);
                effectOsc(rNote.mOsc[i], &effect);
                if (i == 0 && rNote.mOsc[i].isStop()) {
                    mSlots[slot].mHasNote = false;
                    endNote(slot);
                    return -1;
                }
            }
        }
    }
    f32 volumes[6] = {};
    effectorParams(rNote, voice, volumes, effect);
    for (u8 i = 0; i < 6; i++) {
        if (voice->forced_stop == 0) {
            voice->sends[i].target = volumes[i];
        }
    }
    f32 pitch = SoundMath::pow2(rNote.mParams.mBend + (rNote.mKey + rNote.mKeySweep) / 12.0f + effect.mVibrato * rNote.mVibrato.getValue());
    pitch = rNote.mSound.mPitch * effect.mPitch * pitch * rNote.mParams.mPitch;
    if (pitch < 0.0f) {
        pitch = 0.0f;
    }
    setVoiceRate(voice, pitch * rNote.mSourceRate);
    if (!rNote.mPause && rNote.mKeySweepCount != 0) {
        rNote.mKeySweep += (rNote.mKeySweepTarget - rNote.mKeySweep) / rNote.mKeySweepCount;
        rNote.mKeySweepCount--;
    }
    return 0;
}

void Voices::effectorParams(SoundNote& rNote, NebulaVoice* pVoice, f32* pVolumes, const OscEffect& rEffect) {
    f32 pan = 0.5f;
    f32 dolby = 0.0f;
    switch (mEngine->outputMode()) {
    case 0:
        break;
    case 1:
        pan = sumPan(rNote.mSound.mPan, rEffect.mPan, rNote.mParams.mPan);
        break;
    case 2:
        pan = sumPan(rNote.mSound.mPan, rEffect.mPan, rNote.mParams.mPan);
        dolby = sumEffect(rNote.mSound.mDolby, rEffect.mDolby, rNote.mParams.mDolby);
        break;
    }
    f32 fxmix = sumEffect(rNote.mSound.mFxMix, rEffect.mFxMix, rNote.mParams.mFxMix);
    f32 volume = rNote.mVelocity / 127.0f;
    volume *= volume;
    volume *= rNote.mSound.mVolume * rEffect.mVolume * rNote.mParams.mVolume * (rEffect.mTremolo * rNote.mTremolo.getValue() + 1.0f);
    if (volume < 0.0f) {
        volume = 0.0f;
    }
    pan = SoundMath::clamp01(pan);
    fxmix = SoundMath::clamp01(fxmix);
    dolby = SoundMath::clamp01(dolby);
    // Where the sound is, for an output that places each one for itself (headphones). Mono places nothing.
    const SoundPlace& rPlace = rNote.mParams.mPlace;
    const bool placed = rPlace.mSet != 0 && mEngine->outputMode() != 0;
    pVoice->has_place = placed;
    if (placed) {
        pVoice->place[0] = rPlace.mRight;
        pVoice->place[1] = rPlace.mUp;
        pVoice->place[2] = rPlace.mBehind;
        pVoice->occlusion = rPlace.mOcclusion;
    }
    if (rNote.isPannerMode()) {
        if (mEngine->outputMode() == 0) {
            volume *= 0.707f;
        }
        volume = SoundMath::clamp01(volume);
        pVoice->pan = pan;
        pVoice->rear = dolby;
        pVoice->panner_send = fxmix;
        pVoice->panner_target = volume * cNoteGain;
        pVoice->panner = NEBULA_VOICE_PANNER;
    } else {
        mixerVolumes(rNote, volume, pan, fxmix, dolby, pVolumes);
        // Sends with a rear amount, or a sound with a place: the panner's pan, rear and volume too, which speakers of their
        // own play instead.
        if (placed || (mEngine->outputMode() == 2 && SoundSends::carriesRear(rNote.mSends))) {
            pVoice->pan = pan;
            pVoice->rear = dolby;
            pVoice->panner_send = fxmix;
            pVoice->panner_target = SoundMath::clamp01(volume) * cNoteGain;
            pVoice->panner = NEBULA_VOICE_PLACED;
        } else {
            pVoice->panner = NEBULA_VOICE_SENDS;
        }
    }
}

void Voices::mixerVolumes(const SoundNote& rNote, f32 volumeIn, f32 pan, f32 fxmix, f32 dolby, f32* pVolumes) {
    const bool flat = mEngine->outputMode() == 0;
    for (u32 i = 0; i < 6; i++) {
        pVolumes[i] = SoundSends::gain(rNote.mSends[i], volumeIn, pan, fxmix, dolby, flat) * cNoteGain;
    }
}
