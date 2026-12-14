#pragma once

#include "Game/Sound/SoundID.hpp"

#include "Game/Sound/SoundData.hpp"
#include "Game/System/NebulaAtomic.hpp"
#include <nebula_types.h>
#include <stdint.h>

struct SoundNote;
class StreamPlayer;

// A stream's samples read ahead of its play (G6.5, P-225): the stream file is never mapped, and the mix reads only this
// record. Reads of fixed blocks go to the host's reader (asset_read_async) about a second ahead; each block whose status the
// audio thread reads as done (an acquire load of the reader's release store) is copied into the play ring the stream's
// voices loop over. A block still being read when the play comes within cGuard samples of it is late: the ring gets
// silence in its place and the late count 1 more; the drive is never read on the audio thread. The game thread makes the
// record (SoundMemory) and hands it over with SOUND_STREAM_PREPARE; the audio thread sets mReleased once no voice plays it
// and no read into it is pending.
struct StreamRing {
    static const u32 cChannels = StreamFile::cChannels;
    // Samples of each channel one read brings.
    static const u32 cBlock = 2048;
    // Samples of each channel the voices loop over (a power of two).
    static const u32 cPlay = 16384;
    // A block not yet read when the play is this near the samples copied is late; its silence stands in for it.
    static const u32 cGuard = 4096;
    // Samples the play ring holds before the voices start (fewer when the stream is shorter).
    static const u32 cPrime = 2 * cGuard;
    // Blocks in flight: about a second ahead at the stream's rate.
    static const u32 cMinBlocks = 4;
    static const u32 cMaxBlocks = 32;

    // A block's reads: free, being read (each channel's status), or late (played as silence: its read still owns its
    // memory until done).
    enum BlockState : u32 { BLOCK_FREE, BLOCK_READING, BLOCK_LATE };
    struct Block {
        u32 mState;
        u32 mStart;  // the stream's sample it starts at
        u32 mCount;  // samples of each channel
        s32 mStatus[cChannels];
    };

    // The host's asset_read_async (a stand-in in the tests), in the interface's own types (uint64_t is not u64 everywhere).
    typedef int32_t (*Read)(void* pUser, int32_t file, uint64_t offset, uint32_t size, void* pDst, int32_t* pStatus);

    static u32 blocksFor(u32 rate);
    static u32 bytes(u32 channels, u32 blocks);
    // A stream loops when its header says so and its loop holds a sample: a loop of none ends as a stream that does not loop.
    static bool loops(const StreamFile& rHeader) {
        return rHeader.loop != 0 && rHeader.loop_end > rHeader.loop_start;
    }

    // Game thread, in the memory of bytes(header.channels, blocks) (zeroed), before it is handed over.
    void setup(const StreamFile& rHeader, s32 file, u32 blocks, SoundID ownerSound);

    // Audio thread. Issues the reads of the free blocks ahead and copies the done ones (in order) into the play ring while it
    // has room; with `started`, a block still read when the play is within cGuard of the samples copied is late. `feed`:
    // new reads are issued (not while the ring is let go). A block whose read failed plays as silence too (failedBlocks).
    void service(Read read, void* pUser, bool started, bool feed);
    // The voices played `samples` more of the play ring.
    void advance(u32 samples) {
        mPlayed += samples;
    }
    // The start is in the play ring: cPrime samples, or the whole stream when it is shorter.
    bool primed() const {
        return mCopied >= cPrime || fed();
    }
    // Every sample of a stream that does not loop is in the play ring: it ends at end().
    bool fed() const {
        return mFeedEnded && mTaken == mIssued;
    }
    u64 end() const {
        return mCopied;
    }
    u64 copied() const {
        return mCopied;
    }
    u64 played() const {
        return mPlayed;
    }
    // A read into the record has not finished.
    bool pending() const;
    // The stream's sample `played` samples from its start, and the loops played to it.
    u32 position(u64 played, u32* pLoops) const;
    const u8* play(u32 channel) const {
        return reinterpret_cast< const u8* >(mPlay + static_cast< size_t >(channel) * cPlay);
    }
    u32 channels() const {
        return mHeader.channels;
    }
    const StreamFile& header() const {
        return mHeader;
    }
    u32 lateBlocks() const {
        return mLate;
    }
    u32 failedBlocks() const {
        return mFailed;
    }

    // The audio thread's voices of the stream (StreamPlayer): their notes name this record as their owner, so a ring let go
    // keeps its voices to their end. `mPlayer`: the player it plays for, null once let go.
    StreamPlayer* mPlayer;
    SoundNote* mChannels[cChannels];
    SoundNote* mUpdateChannel;
    u32 mUpdateIndex;  // the play ring sample the update channel's voice was at
    bool mStarted;
    bool mPaused;
    SoundID mOwnerSound;
    StreamRing* mNextLetGo;
    // Set by the audio thread: nothing reads or writes the record after it.
    NebulaAtomic< bool > mReleased;

private:
    Block* block(u32 index) const {
        return &mBlocks[index % mBlockCount];
    }
    s16* blockSamples(u32 index, u32 channel) const {
        return mReads + (static_cast< size_t >(index % mBlockCount) * mHeader.channels + channel) * cBlock;
    }
    // The samples of each channel the next block takes (to the loop's end at most), and the read place moved past them.
    u32 nextCount() const;
    void moveFeed(u32 count);
    void issue(Read read, void* pUser, u32 index);
    // The play is within cGuard of the samples copied.
    bool near() const;
    // The block's samples into the play ring after the samples copied, or silence in their place.
    void copy(const Block& rBlock, u32 index, bool silent);

    StreamFile mHeader;
    s32 mFile;
    u32 mBlockCount;
    Block* mBlocks;
    s16* mReads;
    s16* mPlay;
    // The next sample to read and whether the reads have reached a stream's end; blocks issued and taken (copied or late), as
    // counts; samples of each channel copied into the play ring and played from it, from the stream's start.
    u32 mFeed;
    bool mFeedEnded;
    u32 mIssued;
    u32 mTaken;
    u64 mCopied;
    u64 mPlayed;
    u32 mLate;
    u32 mFailed;
};

// The headers of streams being prepared (ST8): the game thread asks the host's reader (asset_read_async) for a stream's
// header and goes on, and a later step finds it read; no drive is waited for on the game thread. The header lands in a
// slot of this table, never in the stream that asked: a stream that goes while its read is in flight
// (StreamSound::tryDie_) leaves its slot to the reader, and the slot is free again once that read is done. Game thread
// only; the reader stores each status with release ordering and poll loads it with acquire.
class StreamHeaderReads {
public:
    static const u32 cSlots = 16;
    static const s32 cNone = -1;
    enum Step { Waiting, Ready, Failed };

    // Starts the read of the header of `file` (`length` bytes long) into a free slot when *pSlot is cNone, then follows
    // it. Ready: *pHeader holds the file's first sizeof(StreamFile) bytes (all zero when the file is shorter: nothing is
    // read, and the stream check refuses it) and *pSlot is cNone. Failed: the reader could not read it (the drive); *pSlot
    // is cNone. Waiting: the read is queued or being read, or the reader or every slot was busy (asked again at the next
    // call).
    Step poll(StreamRing::Read read, void* pUser, s32 file, u32 length, s32* pSlot, StreamFile* pHeader);
    // The stream goes: a read it left in flight keeps its slot until the read is done. *pSlot is cNone.
    void abandon(s32* pSlot);
    // Slots a stream holds or a read left in flight holds.
    u32 held() const;

private:
    enum : u8 { cFree = 0, cHeld = 1, cAbandoned = 2 };
    struct Slot {
        StreamFile mHeader;
        s32 mStatus;
        u8 mState;
    };
    // An abandoned slot whose read is done is free again.
    void reclaim();

    // Zero (every slot free) as a namespace-scope object, or value-initialised (StreamHeaderReads reads{}).
    Slot mSlots[cSlots];
};
