#include "Game/Sound/StreamRing.hpp"
#include <nebula_game_api.h>
#include <cstring>

namespace {
    u32 alignUp(u32 bytes) {
        return (bytes + 63u) & ~63u;
    }

    // The reader's status: stored by its thread with release ordering, read here with acquire (the block's bytes are in
    // place once it is seen done).
    s32 statusOf(const s32& rStatus) {
        return __atomic_load_n(&rStatus, __ATOMIC_ACQUIRE);
    }

    bool waiting(s32 status) {
        return status == NEBULA_READ_PENDING;
    }
}  // namespace

StreamHeaderReads::Step StreamHeaderReads::poll(StreamRing::Read read, void* pUser, s32 file, u32 length, s32* pSlot,
                                                StreamFile* pHeader) {
    if (length < sizeof(StreamFile)) {
        abandon(pSlot);
        std::memset(pHeader, 0, sizeof(*pHeader));
        return Ready;
    }
    reclaim();
    if (*pSlot == cNone) {
        for (u32 i = 0; i < cSlots; i++) {
            if (mSlots[i].mState == cFree) {
                mSlots[i].mState = cHeld;
                __atomic_store_n(&mSlots[i].mStatus, static_cast< s32 >(NEBULA_READ_BUSY), __ATOMIC_RELAXED);
                *pSlot = static_cast< s32 >(i);
                break;
            }
        }
        if (*pSlot == cNone) {
            return Waiting;
        }
    }
    Slot& rSlot = mSlots[*pSlot];
    s32 status = statusOf(rSlot.mStatus);
    if (status == NEBULA_READ_BUSY) {
        // Not asked yet, or refused (the reader's queue was full): asked now. Pending before the reader can see it; a
        // refusal leaves it the game's again.
        __atomic_store_n(&rSlot.mStatus, static_cast< s32 >(NEBULA_READ_PENDING), __ATOMIC_RELAXED);
        if (read(pUser, file, 0, static_cast< u32 >(sizeof(StreamFile)), &rSlot.mHeader, &rSlot.mStatus) == NEBULA_READ_BUSY) {
            __atomic_store_n(&rSlot.mStatus, static_cast< s32 >(NEBULA_READ_BUSY), __ATOMIC_RELAXED);
            return Waiting;
        }
        status = statusOf(rSlot.mStatus);
    }
    if (waiting(status)) {
        return Waiting;
    }
    rSlot.mState = cFree;
    *pSlot = cNone;
    if (status != static_cast< s32 >(sizeof(StreamFile))) {
        return Failed;
    }
    *pHeader = rSlot.mHeader;
    return Ready;
}

void StreamHeaderReads::abandon(s32* pSlot) {
    if (*pSlot == cNone) {
        return;
    }
    Slot& rSlot = mSlots[*pSlot];
    rSlot.mState = waiting(statusOf(rSlot.mStatus)) ? cAbandoned : cFree;
    *pSlot = cNone;
}

void StreamHeaderReads::reclaim() {
    for (u32 i = 0; i < cSlots; i++) {
        if (mSlots[i].mState == cAbandoned && !waiting(statusOf(mSlots[i].mStatus))) {
            mSlots[i].mState = cFree;
        }
    }
}

u32 StreamHeaderReads::held() const {
    u32 count = 0;
    for (u32 i = 0; i < cSlots; i++) {
        count += mSlots[i].mState != cFree ? 1u : 0u;
    }
    return count;
}

u32 StreamRing::blocksFor(u32 rate) {
    const u32 blocks = (rate + cBlock - 1) / cBlock + 1;
    return blocks < cMinBlocks ? cMinBlocks : blocks > cMaxBlocks ? cMaxBlocks : blocks;
}

u32 StreamRing::bytes(u32 channels, u32 blocks) {
    return alignUp(sizeof(StreamRing)) + alignUp(blocks * sizeof(Block)) + channels * blocks * cBlock * sizeof(s16) +
           channels * cPlay * sizeof(s16);
}

void StreamRing::setup(const StreamFile& rHeader, s32 file, u32 blocks, SoundID ownerSound) {
    u8* const base = reinterpret_cast< u8* >(this);
    mHeader = rHeader;
    mFile = file;
    mBlockCount = blocks;
    mOwnerSound = ownerSound;
    mBlocks = reinterpret_cast< Block* >(base + alignUp(sizeof(StreamRing)));
    mReads = reinterpret_cast< s16* >(base + alignUp(sizeof(StreamRing)) + alignUp(blocks * sizeof(Block)));
    mPlay = mReads + static_cast< size_t >(rHeader.channels) * blocks * cBlock;
    // A stream that does not loop plays up to its loop end (an empty one has nothing to read).
    mFeedEnded = !loops(rHeader) && rHeader.loop_end == 0;
}

u32 StreamRing::nextCount() const {
    return mHeader.loop_end - mFeed < cBlock ? mHeader.loop_end - mFeed : cBlock;
}

void StreamRing::issue(Read read, void* pUser, u32 index) {
    Block* pBlock = block(index);
    const u32 count = nextCount();
    pBlock->mState = BLOCK_READING;
    pBlock->mStart = mFeed;
    pBlock->mCount = count;
    for (u32 c = 0; c < mHeader.channels; c++) {
        pBlock->mStatus[c] = NEBULA_READ_PENDING;
        const u64 offset = sizeof(StreamFile) + (static_cast< u64 >(c) * mHeader.samples + mFeed) * sizeof(s16);
        read(pUser, mFile, offset, count * sizeof(s16), blockSamples(index, c), &pBlock->mStatus[c]);
    }
    moveFeed(count);
}

void StreamRing::moveFeed(u32 count) {
    mFeed += count;
    if (mFeed >= mHeader.loop_end) {
        if (loops(mHeader)) {
            mFeed = mHeader.loop_start;
        } else {
            mFeedEnded = true;
        }
    }
}

void StreamRing::copy(const Block& rBlock, u32 index, bool silent) {
    const u32 at = static_cast< u32 >(mCopied % cPlay);
    const u32 first = cPlay - at < rBlock.mCount ? cPlay - at : rBlock.mCount;
    for (u32 c = 0; c < mHeader.channels; c++) {
        s16* const pPlay = mPlay + static_cast< size_t >(c) * cPlay;
        if (silent) {
            std::memset(pPlay + at, 0, first * sizeof(s16));
            std::memset(pPlay, 0, (rBlock.mCount - first) * sizeof(s16));
        } else {
            const s16* const pRead = blockSamples(index, c);
            std::memcpy(pPlay + at, pRead, first * sizeof(s16));
            std::memcpy(pPlay, pRead + first, (rBlock.mCount - first) * sizeof(s16));
        }
    }
    mCopied += rBlock.mCount;
}

void StreamRing::service(Read read, void* pUser, bool started, bool feed) {
    // A read the reader refused (its queue full) is asked again.
    for (u32 i = mTaken; feed && i != mIssued; i++) {
        Block* pBlock = block(i);
        for (u32 c = 0; c < mHeader.channels; c++) {
            if (statusOf(pBlock->mStatus[c]) == NEBULA_READ_BUSY) {
                pBlock->mStatus[c] = NEBULA_READ_PENDING;
                const u64 offset = sizeof(StreamFile) + (static_cast< u64 >(c) * mHeader.samples + pBlock->mStart) * sizeof(s16);
                read(pUser, mFile, offset, pBlock->mCount * sizeof(s16), blockSamples(i, c), &pBlock->mStatus[c]);
            }
        }
    }
    // The blocks in order into the play ring, while it has room past the samples not yet played.
    while (mTaken != mIssued) {
        Block* pBlock = block(mTaken);
        if (mCopied + pBlock->mCount > mPlayed + cPlay) {
            break;
        }
        bool done = true;
        bool whole = true;
        for (u32 c = 0; c < mHeader.channels; c++) {
            const s32 status = statusOf(pBlock->mStatus[c]);
            if (status == NEBULA_READ_PENDING || status == NEBULA_READ_BUSY) {
                done = false;
            } else if (status != static_cast< s32 >(pBlock->mCount * sizeof(s16))) {
                whole = false;
            }
        }
        if (!done) {
            if (!started || !near()) {
                break;
            }
            // Late: silence in its place; its memory stays the read's until the read is done.
            copy(*pBlock, mTaken, true);
            pBlock->mState = BLOCK_LATE;
            mLate++;
            mTaken++;
            continue;
        }
        copy(*pBlock, mTaken, !whole);
        if (!whole) {
            mFailed++;
        }
        pBlock->mState = BLOCK_FREE;
        mTaken++;
    }
    // The free blocks ahead read next; a late block's place waits for its read.
    while (feed && !mFeedEnded && mIssued - mTaken < mBlockCount) {
        Block* pBlock = block(mIssued);
        if (pBlock->mState == BLOCK_LATE) {
            bool open = false;
            for (u32 c = 0; c < mHeader.channels; c++) {
                open = open || waiting(statusOf(pBlock->mStatus[c]));
            }
            if (open) {
                break;
            }
            pBlock->mState = BLOCK_FREE;
        }
        issue(read, pUser, mIssued);
        mIssued++;
    }
    // No block in flight to take and the play near (every block's place waits for a late read: a drive that stopped for a
    // while): the places after play as silence too, each block's worth counted late, so the play never passes the samples
    // in the ring; the reads go on from the place after them.
    while (started && mTaken == mIssued && !mFeedEnded && near()) {
        Block skipped = {};
        skipped.mCount = nextCount();
        copy(skipped, 0, true);
        moveFeed(skipped.mCount);
        mLate++;
    }
}

bool StreamRing::near() const {
    return mCopied < mPlayed + cGuard;
}

bool StreamRing::pending() const {
    for (u32 i = 0; i < mBlockCount; i++) {
        const Block& rBlock = mBlocks[i];
        if (rBlock.mState == BLOCK_FREE) {
            continue;
        }
        for (u32 c = 0; c < mHeader.channels; c++) {
            if (waiting(statusOf(rBlock.mStatus[c]))) {
                return true;
            }
        }
    }
    return false;
}

u32 StreamRing::position(u64 played, u32* pLoops) const {
    *pLoops = 0;
    const u32 end = mHeader.loop_end;
    if (played < end) {
        return static_cast< u32 >(played);
    }
    if (!loops(mHeader)) {
        return end;
    }
    const u64 length = end - mHeader.loop_start;
    const u64 over = played - end;
    *pLoops = static_cast< u32 >(1 + over / length);
    return mHeader.loop_start + static_cast< u32 >(over % length);
}
