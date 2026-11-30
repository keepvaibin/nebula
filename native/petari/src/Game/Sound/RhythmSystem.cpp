#include "Game/Sound/RhythmSystem.hpp"
#include "Game/Sound/SoundEngine.hpp"
#include "Game/Sound/StreamPlayer.hpp"
#include "Game/System/NebulaArena.hpp"
#include <new>

namespace {
    // The beat note keys of kinds 0-4.
    const u8 cRhythmKeys[5] = {0x18, 0x1e, 0x1b, 0x19, 0x1a};
    const s32 cRhythmBeat = 0;
    // Kind 5: a beat note played softer than 100 (its velocity less 10), told before the beat itself.
    const s32 cRhythmSoftBeat = 5;
    const u32 cLookAheadSteps = 1000;
}  // namespace

void TempoAdjuster::setInfo(f32 beatMul, u32 introBeats, u32 loopBeats, u32 loopStartSamples, u32 loopEndSamples) {
    mBeatMul = beatMul;
    mIntroBeats = introBeats;
    mLoopBeats = loopBeats;
    mLoopStartSamples = loopStartSamples;
    mLoopEndSamples = loopEndSamples;
}

void TempoAdjuster::setStream(StreamPlayer* pStream) {
    mStream = pStream;
    mIsNewStream = pStream != nullptr;
}

void TempoAdjuster::reject() {
    mStream = nullptr;
    mIsNewStream = false;
}

bool TempoAdjuster::takeNewStream() {
    const bool isNew = mIsNewStream;
    mIsNewStream = false;
    return isNew;
}

f64 TempoAdjuster::sequenceSeconds(void* pSelf) {
    const TempoAdjuster* const self = static_cast< const TempoAdjuster* >(pSelf);
    if (self->mStream == nullptr) {
        return -1.0;
    }
    const u32 position = self->mStream->mPosition;
    const u32 loops = self->mStream->mLoopCount;
    const u32 loopSamples = self->mLoopEndSamples - self->mLoopStartSamples;
    if (self->mLoopBeats == 0 || loopSamples == 0) {
        const u32 rate = self->mStream->rate();
        return rate != 0 ? static_cast< f64 >(position) / rate : -1.0;
    }
    const f64 secondsPerBeat = 60.0 / self->mTempo * self->mBeatMul;
    const f64 intro = self->mIntroBeats * secondsPerBeat;
    const f64 loop = self->mLoopBeats * secondsPerBeat;
    if (loops == 0 && position < self->mLoopStartSamples) {
        return position * intro / self->mLoopStartSamples;
    }
    return intro + loops * loop + (static_cast< f64 >(position) - self->mLoopStartSamples) * loop / loopSamples;
}

void RhythmSeqParser::init() {
    mIsActive = false;
    mTempo = 120.0f;
}

s32 RhythmSeqParser::rhythmType(u32 key) {
    for (s32 i = 0; i < 5; i++) {
        if (cRhythmKeys[i] == key) {
            return i;
        }
    }
    return -1;
}

bool RhythmSeqParser::registChord() {
    if (!mIsUsed || !mSystem->chord().isAvailable()) {
        return false;
    }
    return mSystem->chord().setCurChord(mChordId);
}

bool RhythmSeqParser::registScale() {
    if (!mIsUsed || !mSystem->chord().isAvailable()) {
        return false;
    }
    return mSystem->chord().setCurScale(mScaleId);
}

void RhythmSeqParser::flushChordScale() {
    registChord();
    registScale();
}

// Written without the register prefix, before it runs: the tempo (0xE0), the scale (0xE2, the bank operation's byte) and the chord
// (0xE3, the program's), each the only operation the cook makes that code from.
void RhythmSeqParser::command(SeqTrack* pTrack, const SeqOp& rOp) {
    (void)pTrack;
    switch (rOp.mCode) {
    case SEQ_TEMPO:
        mTempo = static_cast< u16 >(rOp.mArgs[0]);
        break;
    case SEQ_BANK:
        mScaleId = static_cast< u8 >(rOp.mArgs[0]);
        registScale();
        mSystem->publishChord();
        break;
    case SEQ_PROGRAM:
        mChordId = static_cast< u8 >(rOp.mArgs[0]);
        registChord();
        mSystem->publishChord();
        break;
    default:
        break;
    }
}

bool RhythmSeqParser::noteOn(SeqTrack* pTrack, u32 slot, u32 key, u32 velocity, u32 next) {
    if (!mIsActive) {
        return false;
    }
    const s32 noteOff = nextNoteOff(pTrack, slot, next);
    (void)noteOff;
    const s32 type = rhythmType(key);
    if (type == cRhythmBeat) {
        mTempoAdjuster.setTempo(mTempo);
        if (mTempoAdjuster.takeNewStream()) {
            pTrack->rootTrack()->setSecondsClock(TempoAdjuster::sequenceSeconds, &mTempoAdjuster);
        }
    }
    if (mIsUsed) {
        if (type == cRhythmBeat && static_cast< s32 >(velocity - 10) < 100) {
            mSystem->meBeat(cRhythmSoftBeat);
        }
        mSystem->meBeat(type);
    }
    return pTrack->noteOn(slot, key, velocity);
}

void RhythmSeqParser::noteOff(SeqTrack* pTrack, u32 slot) {
    if (!mIsActive) {
        return;
    }
    pTrack->noteOff(slot, 0);
}

// The ticks from a note on to the next note off of its slot (or the slot's next note), read ahead over the program's
// operations from `next`, following jumps, the look ahead's own calls and the track's returns. Not found within 1000
// operations: -1, and the track goes on from where the reading stopped. A finish, a branch table, a return with both stacks
// empty or the program's end ends the reading (-1, the track stays).
s32 RhythmSeqParser::nextNoteOff(SeqTrack* pTrack, u32 slot, u32 next) {
    u32* const calls = pTrack->scanStack();
    u32 depth = 0;
    u32 pc = next;
    u32 ticks = 0;
    for (u32 i = 0; i < cLookAheadSteps; i++) {
        if (pc >= pTrack->opCount()) {
            return -1;
        }
        const SeqOp& rOp = pTrack->op(pc++);
        const bool registerForm = (rOp.mRegisters & SeqOp::cRegisterForm) != 0;
        switch (rOp.mCode) {
        case SEQ_NOTE_ON:
        case SEQ_NOTE_OFF:
            if (!registerForm && rOp.mArgs[0] == slot) {
                return static_cast< s32 >(ticks);
            }
            break;
        case SEQ_NOTE_GATE:  // its slot is 0
            if ((rOp.mArgs[0] & 7) == slot) {
                return static_cast< s32 >(ticks);
            }
            break;
        case SEQ_CALL:  // the cook's stack bound covers the look ahead's calls too
            if (depth < pTrack->stackRoom()) {
                calls[depth++] = pc;
                pc = rOp.mArgs[0];
            }
            break;
        case SEQ_RETURN:  // to the look ahead's own call, else the track's
            if (depth != 0) {
                pc = calls[--depth];
            } else {
                const s32 top = pTrack->stackTopOp();
                if (top < 0) {
                    return -1;
                }
                pc = static_cast< u32 >(top);
            }
            break;
        case SEQ_JUMP:
            pc = rOp.mArgs[0];
            break;
        case SEQ_WAIT:
            ticks += (rOp.mRegisters & 1) != 0 ? pTrack->readReg(rOp.mArgs[0]) : rOp.mArgs[0];
            break;
        case SEQ_JUMP_TABLE:
        case SEQ_FINISH:
            return -1;
        default:
            break;
        }
    }
    pTrack->jumpToOp(pc);
    return -1;
}

void RhythmSystem::setup(SoundEngine* pEngine, u32 parsers, NebulaArena* pArena) {
    mEngine = pEngine;
    mParserCount = parsers;
    mParsers = static_cast< RhythmSeqParser* >(NebulaArena::alloc(sizeof(RhythmSeqParser) * (parsers + 1), 16, pArena));
    if (mParsers == nullptr) {
        NEBULA_PANIC("no memory for the rhythm parsers");
    }
    for (u32 i = 0; i < parsers; i++) {
        new (&mParsers[i]) RhythmSeqParser();
        mParsers[i].mSystem = this;
        mParsers[i].mIsUsed = i == 0;
    }
}

void RhythmSystem::publishChord() {
    mChordAvailable = mChord.isAvailable();
    mChordIndex = mChord.mCurChordIndex;
    mScaleIndex = mChord.mCurScaleIndex;
}

void RhythmSystem::meBeat(s32 type) {
    MePlayer** link = &mFirstMe;
    while (*link != nullptr) {
        MePlayer* const player = *link;
        if (player->mRoot->rhythmProc(type) < 0) {
            *link = player->mNext;
            player->mNext = nullptr;
            player->mListed = false;
        } else {
            link = &player->mNext;
        }
    }
}

MeTrack* RhythmSystem::sameMe(const MeTrack* pTrack, u32 meId) {
    for (MePlayer* player = mFirstMe; player != nullptr; player = player->mNext) {
        if (player->mRoot != pTrack && player->mRoot->mMeId == meId) {
            return player->mRoot;
        }
    }
    return nullptr;
}

void RhythmSystem::unlist(MePlayer* pPlayer) {
    for (MePlayer** link = &mFirstMe; *link != nullptr; link = &(*link)->mNext) {
        if (*link == pPlayer) {
            *link = pPlayer->mNext;
            pPlayer->mNext = nullptr;
            pPlayer->mListed = false;
            return;
        }
    }
}

// The player's memory goes back once the game has let it go, it plays no more, and no note reads it.
void RhythmSystem::tryRelease(MePlayer* pPlayer) {
    if (!pPlayer->mReleaseAsked || pPlayer->mListed || pPlayer->mArena.mHolder.mHeld != 0 || pPlayer->mReleased) {
        return;
    }
    mEngine->voices().forgetOwners(pPlayer->mArena.begin(), pPlayer->mArena.end());
    pPlayer->mReleased = true;
}

void RhythmSystem::apply(const SoundCommand& rCommand) {
    MePlayer* const player = static_cast< MePlayer* >(rCommand.mTarget);
    RhythmSeqParser* const parser = rCommand.mValue < mParserCount ? &mParsers[rCommand.mValue] : nullptr;
    switch (rCommand.mKind) {
    case SOUND_ME_START: {
        const MeStartCommand& rStart = rCommand.payload< MeStartCommand >();
        MeTrack* const root = player->mRoot;
        root->setSeqData(rStart.mData, rStart.mStart);
        root->setSound(rStart.mSound);
        // The registers start at 60 with the first phrase ever played.
        if (!mMeStarted) {
            for (u32 i = 0; i < 256; i++) {
                mRegs[i] = 60;
            }
            mMeStarted = true;
        }
        if (!player->mListed) {
            player->mNext = mFirstMe;
            mFirstMe = player;
            player->mListed = true;
        }
        root->setStatus(MeTrack::STATUS_RUN);
        break;
    }
    case SOUND_ME_PARAMS:
        player->mRoot->setSound(rCommand.payload< SoundParams >());
        player->mRoot->gframeProc();
        break;
    case SOUND_ME_STOP_AT_NOTE_END:
        player->mRoot->stopAtCurrentNoteEnd();
        break;
    case SOUND_ME_STOP:
        unlist(player);
        player->mRoot->stopSeq();
        break;
    case SOUND_ME_PAUSE:
        player->mRoot->setPauseFlag(rCommand.mArg != 0);
        break;
    case SOUND_ME_RELEASE:
        player->mReleaseAsked = true;
        unlist(player);
        player->mRoot->close();
        tryRelease(player);
        break;
    case SOUND_RHYTHM_INIT:
        if (parser != nullptr) {
            parser->init();
        }
        break;
    case SOUND_RHYTHM_ACTIVATE:
        if (parser != nullptr) {
            parser->mIsActive = true;
        }
        break;
    case SOUND_RHYTHM_USE:
        for (u32 i = 0; i < mParserCount; i++) {
            mParsers[i].mIsUsed = i == rCommand.mValue;
            if (mParsers[i].mIsUsed) {
                mParsers[i].flushChordScale();
            }
        }
        publishChord();
        break;
    case SOUND_TEMPO_INFO:
        if (parser != nullptr) {
            const TempoInfoCommand& rInfo = rCommand.payload< TempoInfoCommand >();
            parser->mTempoAdjuster.setInfo(rInfo.mBeatMul, rInfo.mIntroBeats, rInfo.mLoopBeats, rInfo.mLoopStartSamples, rInfo.mLoopEndSamples);
            parser->mTempoAdjuster.setStream(rInfo.mStream);
        }
        break;
    case SOUND_TEMPO_REJECT:
        if (parser != nullptr) {
            parser->mTempoAdjuster.reject();
        }
        break;
    case SOUND_CHORD_LOAD:
        mChord.load(rCommand.payload< const void* >(), rCommand.mArg != 0);
        publishChord();
        break;
    case SOUND_CHORD_INVALIDATE:
        mChord.invalidate();
        publishChord();
        break;
    default:
        break;
    }
}
