// SPDX-License-Identifier: GPL-3.0-only
// A stream's samples read ahead (P-225, StreamRing): a stream file that nothing has mapped or touched is read only by a reader
// thread of the test's own, with a slow drive's delay on each read, as the host's asset_read_async reads it; the "mix" here
// reads only the ring's play samples, at four times the real rate, and every sample it plays is the file's sample for its
// place (loops and a stream's end included), with no block late. A drive that stops makes the blocks it holds late: they
// play as silence, each counted, the samples after them are still the file's for their places, and a late block's memory
// is not read into again until its read is done. A read the reader refuses (its queue full) is asked again; a read that
// fails plays as silence and is counted. The reader stores each status with release ordering and the ring loads it with
// acquire: the thread sanitizer (the Linux sanitizer builds) checks the pair.
#include "Game/Sound/StreamRing.hpp"

#include <nebula_game_api.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <new>
#include <thread>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    const s32 cFile = 7;

    // Never 0, so a silent sample is told from the file's.
    s16 sampleOf(u32 channel, u32 at) {
        return static_cast< s16 >(static_cast< u16 >((channel * 7919u + at * 31u) % 65535u + 1u));
    }

    // An NSTR file in memory: its header, then each channel's samples.
    std::vector< u8 > makeFile(u32 channels, u32 rate, u32 samples, bool loop, u32 loopStart, u32 loopEnd) {
        StreamFile header = {};
        header.tag = StreamFile::cTag;
        header.channels = channels;
        header.rate = rate;
        header.samples = samples;
        header.loop = loop ? 1 : 0;
        header.loop_start = loopStart;
        header.loop_end = loopEnd;
        header.volume = 127;
        std::vector< u8 > file(sizeof(header) + static_cast< size_t >(channels) * samples * sizeof(s16));
        std::memcpy(file.data(), &header, sizeof(header));
        for (u32 c = 0; c < channels; c++) {
            for (u32 i = 0; i < samples; i++) {
                const s16 value = sampleOf(c, i);
                std::memcpy(file.data() + sizeof(header) + (static_cast< size_t >(c) * samples + i) * sizeof(s16), &value, sizeof(value));
            }
        }
        return file;
    }

    // The test's stand-in for the host's reader: one thread doing the reads in the order asked, each after the drive's delay.
    // `hold` stops it before its next read (a drive that stops); `refuse` refuses that many requests first (a full queue);
    // `failAt` fails the read at that offset.
    class Reader {
    public:
        explicit Reader(const std::vector< u8 >& rFile, u32 delayUs) : mFile(rFile), mDelayUs(delayUs) {
            mThread = std::thread([this] { run(); });
        }
        ~Reader() {
            {
                std::lock_guard< std::mutex > lock(mLock);
                mStop = true;
                mHold = false;
            }
            mWake.notify_all();
            mThread.join();
        }
        static int32_t submit(void* pUser, int32_t file, uint64_t offset, uint32_t size, void* pDst, int32_t* pStatus) {
            Reader* self = static_cast< Reader* >(pUser);
            std::lock_guard< std::mutex > lock(self->mLock);
            if (self->mRefuse != 0) {
                self->mRefuse--;
                self->mRefused++;
                __atomic_store_n(pStatus, static_cast< s32 >(NEBULA_READ_BUSY), __ATOMIC_RELEASE);
                return NEBULA_READ_BUSY;
            }
            self->mQueue.push_back(Request{file, offset, size, pDst, pStatus, std::chrono::steady_clock::now()});
            self->mWake.notify_all();
            return NEBULA_READ_PENDING;
        }
        void hold(bool held) {
            {
                std::lock_guard< std::mutex > lock(mLock);
                mHold = held;
            }
            mWake.notify_all();
        }
        void refuse(u32 count) {
            std::lock_guard< std::mutex > lock(mLock);
            mRefuse = count;
        }
        void failAt(u64 offset) {
            std::lock_guard< std::mutex > lock(mLock);
            mFailAt = offset;
        }
        u32 reads() {
            std::lock_guard< std::mutex > lock(mLock);
            return mReads;
        }
        u32 refused() {
            std::lock_guard< std::mutex > lock(mLock);
            return mRefused;
        }
        // The reader behind its own pace, which only a thread the machine does not run is (a loaded PC, a sanitizer build
        // beside 28 others): its oldest read asked longer ago than every outstanding read takes, and 5 ms more. The ring
        // runs about a second of blocks ahead, so a read this late is the machine's, never a read the ring asked late.
        bool starved() {
            std::lock_guard< std::mutex > lock(mLock);
            const size_t outstanding = mQueue.size() + (mBusy ? 1 : 0);
            if (mHold || outstanding == 0) {
                return false;
            }
            const auto oldest = mBusy ? mServing : mQueue.front().mAsked;
            return std::chrono::steady_clock::now() - oldest > std::chrono::microseconds(mDelayUs * outstanding + 5000);
        }

    private:
        struct Request {
            s32 mFile;
            u64 mOffset;
            u32 mSize;
            void* mDst;
            s32* mStatus;
            std::chrono::steady_clock::time_point mAsked;
        };

        void run() {
            for (;;) {
                Request request;
                {
                    std::unique_lock< std::mutex > lock(mLock);
                    mWake.wait(lock, [this] { return mStop || (!mHold && !mQueue.empty()); });
                    if (mStop) {
                        return;
                    }
                    request = mQueue.front();
                    mQueue.pop_front();
                    mBusy = true;
                    mServing = request.mAsked;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(mDelayUs));
                s32 result = NEBULA_READ_FAILED;
                bool fail = false;
                {
                    std::lock_guard< std::mutex > lock(mLock);
                    fail = request.mOffset == mFailAt;
                    mReads++;
                }
                if (!fail && request.mFile == cFile && request.mOffset <= mFile.size() && mFile.size() - request.mOffset >= request.mSize) {
                    std::memcpy(request.mDst, mFile.data() + request.mOffset, request.mSize);
                    result = static_cast< s32 >(request.mSize);
                }
                __atomic_store_n(request.mStatus, result, __ATOMIC_RELEASE);
                std::lock_guard< std::mutex > lock(mLock);
                mBusy = false;
            }
        }

        const std::vector< u8 >& mFile;
        const u32 mDelayUs;
        std::mutex mLock;
        std::condition_variable mWake;
        std::deque< Request > mQueue;
        bool mStop = false;
        bool mHold = false;
        u32 mRefuse = 0;
        u32 mRefused = 0;
        u64 mFailAt = ~0ull;
        u32 mReads = 0;
        bool mBusy = false;
        std::chrono::steady_clock::time_point mServing;
        std::thread mThread;
    };

    // A ring in memory as the game makes it (64-aligned, zeroed).
    struct RingMemory {
        explicit RingMemory(const StreamFile& rHeader) {
            const u32 blocks = StreamRing::blocksFor(rHeader.rate);
            mBytes = StreamRing::bytes(rHeader.channels, blocks);
            mStore.assign(mBytes + 64, 0);
            const uintptr_t at = reinterpret_cast< uintptr_t >(mStore.data());
            mMemory = mStore.data() + ((64 - at % 64) % 64);
            mRing = new (mMemory) StreamRing();
            mRing->setup(rHeader, cFile, blocks, 1);
        }
        // The ring's play samples lie in its own memory.
        bool holds(const u8* p, size_t bytes) const {
            const u8* begin = static_cast< const u8* >(mMemory);
            return p >= begin && p + bytes <= begin + mBytes;
        }
        std::vector< u8 > mStore;
        void* mMemory;
        u32 mBytes;
        StreamRing* mRing;
    };

    StreamFile headerOf(const std::vector< u8 >& rFile) {
        StreamFile header;
        std::memcpy(&header, rFile.data(), sizeof(header));
        return header;
    }

    // What the mix played: samples of each channel, those that were not the file's for their place (wrong) or were silence in
    // its place (silent), and those it would have played past the samples copied (passed).
    struct Mix {
        u64 mPlayed = 0;
        u32 mWrong = 0;
        u32 mSilent = 0;
        u32 mPassed = 0;  // the play went past the samples copied
        bool mStarted = false;
        bool mEnded = false;
    };

    // The mix's part: `ticks` ticks (of 2.5 ms with `realTime`), each servicing the ring then playing `perTick` samples of
    // each channel from its play ring, each compared with the file's sample for its place.
    void play(StreamRing& rRing, Reader& rReader, Mix& rMix, u32 ticks, u32 perTick, bool realTime = true) {
        const StreamFile& header = rRing.header();
        for (u32 t = 0; t < ticks && !rMix.mEnded; t++) {
            // The mix's clock stands while the machine does not run the reader (Reader::starved), at most 10 s a tick: the
            // ring is judged on the drive's pace it was given, not on the PC's load.
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (realTime && rReader.starved() && std::chrono::steady_clock::now() < until) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            rRing.service(Reader::submit, &rReader, rMix.mStarted, true);
            if (!rMix.mStarted && rRing.primed()) {
                rMix.mStarted = true;
            }
            if (rMix.mStarted) {
                u32 count = perTick;
                if (rRing.fed() && rRing.end() - rMix.mPlayed < count) {
                    count = static_cast< u32 >(rRing.end() - rMix.mPlayed);
                    rMix.mEnded = true;
                }
                for (u32 i = 0; i < count; i++) {
                    const u64 at = rMix.mPlayed + i;
                    if (at >= rRing.copied()) {
                        rMix.mPassed++;
                        continue;
                    }
                    u32 loops = 0;
                    const u32 place = rRing.position(at, &loops);
                    for (u32 c = 0; c < header.channels; c++) {
                        s16 value;
                        std::memcpy(&value, rRing.play(c) + (at % StreamRing::cPlay) * sizeof(s16), sizeof(value));
                        if (value == 0 && sampleOf(c, place) != 0) {
                            rMix.mSilent++;
                        } else if (value != sampleOf(c, place)) {
                            rMix.mWrong++;
                        }
                    }
                }
                rRing.advance(count);
                rMix.mPlayed += count;
            }
            if (realTime) {
                std::this_thread::sleep_for(std::chrono::microseconds(2500));
            }
        }
    }

    bool settles(StreamRing& rRing) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (rRing.pending()) {
            if (std::chrono::steady_clock::now() > until) {
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }

    void sizes() {
        expect(StreamRing::blocksFor(32000) == 17, "32 kHz: 16 blocks of 2048 are a second, and one more");
        expect(StreamRing::blocksFor(48000) == 25, "48 kHz: 24 and one more");
        expect(StreamRing::blocksFor(0) == StreamRing::cMinBlocks, "never fewer than the least");
        expect(StreamRing::blocksFor(1000000) == StreamRing::cMaxBlocks, "never more than the most");
        StreamFile header = {};
        header.loop = 1;
        header.loop_start = 5;
        header.loop_end = 5;
        expect(!StreamRing::loops(header), "a loop of no sample does not loop");
        header.loop_end = 6;
        expect(StreamRing::loops(header), "a loop of one sample loops");
        header.loop = 0;
        expect(!StreamRing::loops(header), "a stream that says no loop does not loop");
    }

    void positions() {
        const std::vector< u8 > file = makeFile(1, 32000, 40000, true, 10000, 40000);
        RingMemory memory(headerOf(file));
        u32 loops = 9;
        expect(memory.mRing->position(39999, &loops) == 39999 && loops == 0, "before the loop's end: the place itself");
        expect(memory.mRing->position(40000, &loops) == 10000 && loops == 1, "at the loop's end: its start, one loop");
        expect(memory.mRing->position(70001, &loops) == 10001 && loops == 2, "two loops on");
        const std::vector< u8 > once = makeFile(1, 32000, 40000, false, 0, 30000);
        RingMemory memoryOnce(headerOf(once));
        expect(memoryOnce.mRing->position(50000, &loops) == 30000 && loops == 0, "a stream that does not loop stays at its end");
    }

    // A cold store: nothing touched the file before its reads; a drive of 300 us a read; the mix at four times the rate.
    void coldLoop() {
        const std::vector< u8 > file = makeFile(2, 32000, 40000, true, 10000, 40000);
        RingMemory memory(headerOf(file));
        StreamRing& ring = *memory.mRing;
        Mix mix;
        {
            Reader reader(file, 300);
            play(ring, reader, mix, 400, 320);
            expect(settles(ring), "the reads in flight finish");
        }
        expect(mix.mStarted, "the start was read in");
        expect(mix.mPlayed > 40000 + 2 * 30000, "it played past two loops");
        expect(mix.mWrong == 0 && mix.mSilent == 0, "every sample played is the file's for its place");
        expect(mix.mPassed == 0, "the play never passed the samples copied");
        expect(ring.lateBlocks() == 0 && ring.failedBlocks() == 0, "no block late, none failed");
        for (u32 c = 0; c < 2; c++) {
            expect(memory.holds(ring.play(c), StreamRing::cPlay * sizeof(s16)), "the play samples are the ring's own memory");
        }
    }

    // A stream that does not loop ends at its loop end; a short one is primed once all of it is in.
    void ends() {
        const std::vector< u8 > file = makeFile(2, 32000, 30000, false, 0, 25000);
        RingMemory memory(headerOf(file));
        Mix mix;
        {
            Reader reader(file, 200);
            play(*memory.mRing, reader, mix, 400, 320);
            expect(settles(*memory.mRing), "the reads finish");
        }
        expect(mix.mEnded && mix.mPlayed == 25000, "it ends at its loop end");
        expect(memory.mRing->fed() && memory.mRing->end() == 25000, "every sample to its end went into the ring");
        expect(mix.mWrong == 0 && mix.mSilent == 0 && mix.mPassed == 0, "each sample is the file's");

        const std::vector< u8 > shortFile = makeFile(1, 32000, 3000, false, 0, 3000);
        RingMemory shortMemory(headerOf(shortFile));
        Mix shortMix;
        {
            Reader reader(shortFile, 200);
            play(*shortMemory.mRing, reader, shortMix, 100, 320);
            expect(settles(*shortMemory.mRing), "the short stream's reads finish");
        }
        expect(shortMix.mEnded && shortMix.mPlayed == 3000 && shortMix.mWrong == 0, "a stream shorter than the start plays whole");

        const std::vector< u8 > empty = makeFile(1, 32000, 0, false, 0, 0);
        RingMemory emptyMemory(headerOf(empty));
        Mix emptyMix;
        {
            Reader reader(empty, 0);
            play(*emptyMemory.mRing, reader, emptyMix, 4, 320, false);
            expect(reader.reads() == 0, "an empty stream reads nothing");
        }
        expect(emptyMix.mEnded && emptyMix.mPlayed == 0, "an empty stream ends at once");
    }

    // The drive stops after the start: the blocks it holds play as silence, each counted, and so do the places after them
    // once every block waits for a late read; the play never passes the samples in the ring. After the drive goes on (and
    // the ring has filled again) the samples are the file's for their places, and a late block's place is read into only
    // after its read is done.
    void late() {
        const std::vector< u8 > file = makeFile(2, 32000, 400000, false, 0, 400000);
        RingMemory memory(headerOf(file));
        StreamRing& ring = *memory.mRing;
        Mix mix;
        Reader reader(file, 100);
        play(ring, reader, mix, 40, 320);
        expect(mix.mStarted && ring.lateBlocks() == 0 && mix.mSilent == 0, "the start came in time");
        reader.hold(true);
        // Played with no wait, the stopped drive's blocks fall behind at once: well past the second of blocks ahead.
        play(ring, reader, mix, 400, 320, false);
        expect(ring.lateBlocks() > ring.header().rate / StreamRing::cBlock, "the blocks the stopped drive holds, and the places after, are late");
        expect(mix.mSilent > 0, "a late block plays as silence");
        expect(mix.mWrong == 0 && mix.mPassed == 0, "nothing else was played in its place");
        expect(ring.pending(), "the late blocks' reads are still pending");
        reader.hold(false);
        expect(settles(ring), "the held reads finish once the drive goes on");
        play(ring, reader, mix, 100, 320);
        const u32 late = ring.lateBlocks();
        const u32 silent = mix.mSilent;
        play(ring, reader, mix, 200, 320);
        expect(ring.lateBlocks() == late && mix.mSilent == silent, "once the ring has filled again, no more late blocks");
        expect(mix.mSilent == late * StreamRing::cBlock * 2, "each late block played as silence, whole, and nothing else");
        expect(mix.mWrong == 0 && mix.mPassed == 0, "every other sample is the file's for its place");
        expect(settles(ring), "the reads finish");
    }

    // A full queue: each refused read is asked again on the next service; nothing is lost.
    void refused() {
        const std::vector< u8 > file = makeFile(2, 32000, 40000, true, 0, 40000);
        RingMemory memory(headerOf(file));
        Mix mix;
        {
            Reader reader(file, 100);
            reader.refuse(5);
            play(*memory.mRing, reader, mix, 200, 320);
            expect(reader.refused() == 5, "five reads were refused");
            expect(settles(*memory.mRing), "the reads finish");
        }
        expect(mix.mStarted && mix.mWrong == 0 && mix.mSilent == 0 && mix.mPassed == 0, "the refused reads were asked again");
        expect(memory.mRing->lateBlocks() == 0 && memory.mRing->failedBlocks() == 0, "none late, none failed");
    }

    // A read that fails: its block plays as silence and is counted, never a crash.
    void failed() {
        const std::vector< u8 > file = makeFile(1, 32000, 40000, false, 0, 40000);
        RingMemory memory(headerOf(file));
        Mix mix;
        {
            Reader reader(file, 100);
            reader.failAt(sizeof(StreamFile) + 4 * StreamRing::cBlock * sizeof(s16));
            play(*memory.mRing, reader, mix, 400, 320);
            expect(settles(*memory.mRing), "the reads finish");
        }
        expect(memory.mRing->failedBlocks() == 1 && memory.mRing->lateBlocks() == 0, "one block failed");
        expect(mix.mSilent == StreamRing::cBlock && mix.mWrong == 0 && mix.mEnded, "it played as silence and the stream went on");
    }

    // ST8: a stream's header read by the reader thread into a slot of StreamHeaderReads, never on the game thread; a
    // refused read asked again; a failed one said; a stream gone while its read is in flight leaves the slot to the reader
    // until the read is done.
    void headers() {
        std::vector< u8 > file(4096);
        const StreamFile written = {StreamFile::cTag, 2, 32000, 1000, 1, 10, 900, 127};
        std::memcpy(file.data(), &written, sizeof(written));
        const u32 length = static_cast< u32 >(file.size());
        StreamHeaderReads reads{};
        StreamFile got = {};
        s32 slot = StreamHeaderReads::cNone;
        const auto readUntil = [&](Reader& rReader, StreamHeaderReads::Step want) {
            for (int i = 0; i < 20000; i++) {
                const StreamHeaderReads::Step step = reads.poll(&Reader::submit, &rReader, cFile, length, &slot, &got);
                if (step != StreamHeaderReads::Waiting) {
                    return step == want;
                }
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            return false;
        };
        {
            Reader reader(file, 200);
            reader.hold(true);
            expect(reads.poll(&Reader::submit, &reader, cFile, length, &slot, &got) == StreamHeaderReads::Waiting &&
                       slot != StreamHeaderReads::cNone && reads.held() == 1,
                   "a header is asked of the reader and the game goes on");
            expect(reads.poll(&Reader::submit, &reader, cFile, length, &slot, &got) == StreamHeaderReads::Waiting,
                   "a header still read is waited for, not read on the game thread");
            reader.hold(false);
            expect(readUntil(reader, StreamHeaderReads::Ready) && std::memcmp(&got, &written, sizeof(got)) == 0 &&
                       slot == StreamHeaderReads::cNone && reads.held() == 0 && reader.reads() == 1,
                   "the header read is the file's, read once, and its slot is free again");
        }
        {
            Reader reader(file, 50);
            reader.refuse(2);
            got = {};
            expect(readUntil(reader, StreamHeaderReads::Ready) && reader.refused() == 2 && got.rate == 32000,
                   "a read the reader refused (its queue full) is asked again");
        }
        {
            Reader reader(file, 50);
            reader.failAt(0);
            expect(readUntil(reader, StreamHeaderReads::Failed) && slot == StreamHeaderReads::cNone && reads.held() == 0,
                   "a header the drive could not give is said, and its slot is free again");
        }
        {
            Reader reader(file, 50);
            reader.hold(true);
            expect(reads.poll(&Reader::submit, &reader, cFile, length, &slot, &got) == StreamHeaderReads::Waiting,
                   "a read in flight");
            reads.abandon(&slot);
            expect(slot == StreamHeaderReads::cNone && reads.held() == 1,
                   "a stream that goes leaves its slot to the read in flight (the reader still writes into it)");
            s32 others[StreamHeaderReads::cSlots];
            u32 asked = 0;
            for (s32& rOther : others) {
                rOther = StreamHeaderReads::cNone;
                asked += reads.poll(&Reader::submit, &reader, cFile, length, &rOther, &got) == StreamHeaderReads::Waiting &&
                                 rOther != StreamHeaderReads::cNone
                             ? 1u
                             : 0u;
            }
            expect(asked == StreamHeaderReads::cSlots - 1 && others[StreamHeaderReads::cSlots - 1] == StreamHeaderReads::cNone,
                   "the abandoned slot is not given out while its read is in flight; the last stream waits for a slot");
            reader.hold(false);
            u32 done = 0;
            for (int i = 0; i < 20000 && done < StreamHeaderReads::cSlots - 1; i++) {
                done = 0;
                for (u32 o = 0; o + 1 < StreamHeaderReads::cSlots; o++) {
                    if (others[o] == StreamHeaderReads::cNone ||
                        reads.poll(&Reader::submit, &reader, cFile, length, &others[o], &got) == StreamHeaderReads::Ready) {
                        done++;
                    }
                }
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            expect(done == StreamHeaderReads::cSlots - 1, "the other streams' headers are read");
            expect(readUntil(reader, StreamHeaderReads::Ready) && reads.held() == 0,
                   "once the abandoned read is done its slot is free again, and the waiting stream gets one");
        }
        {
            got.rate = 1;
            expect(reads.poll(nullptr, nullptr, cFile, 16, &slot, &got) == StreamHeaderReads::Ready && got.tag == 0 &&
                       got.rate == 0 && slot == StreamHeaderReads::cNone,
                   "a file shorter than a header is not read: a zero header, which the stream check refuses");
        }
    }
}  // namespace

int main() {
    sizes();
    positions();
    coldLoop();
    ends();
    late();
    refused();
    failed();
    headers();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("stream ring: pass\n");
    return 0;
}
