// SPDX-License-Identifier: GPL-3.0-only
// The musical effects (Me phrases) from the game's call to the notes they start: the game's own phrase manager, commands,
// tracks and load check, with only the voices and the chord's answer the test's. The files say 0 call entries for every
// phrase, as every game file of 2.0.0 does (there every note of every phrase was dropped, and nothing said so): the notes
// must sound all the same, each from its first moment at its phrase's volume and place.
#include "Game/AudioLib/AudSystem.hpp"
#include "Game/AudioLib/AudWrap.hpp"
#include "Game/RhythmLib/AudChordInfo.hpp"
#include "Game/RhythmLib/AudMeHandles.hpp"
#include "Game/RhythmLib/AudMePlayer.hpp"
#include "Game/Sound/MeTrack.hpp"
#include "Game/Sound/RhythmSystem.hpp"
#include "Game/Sound/SeqTrack.hpp"
#include "Game/Sound/SoundDataCheck.hpp"
#include "Game/Sound/SoundEngine.hpp"
#include "Game/Sound/SoundLoss.hpp"
#include "Game/Sound/SoundMemory.hpp"
#include "Game/Sound/StreamPlayer.hpp"
#include "Game/System/NebulaArena.hpp"

#include <math.h>
#include <new>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

namespace {
    int sFailures;
    std::string sLog;

    void expect(bool ok, const char* pWhat, u32 which, f64 got) {
        if (!ok) {
            printf("FAIL %s (%u): %g\n", pWhat, which, got);
            sFailures++;
        }
    }

    // The notes started, in order, as they started.
    struct Started {
        SoundNote mNote;
        NoteParams mFirst;
    };
    std::vector< Started* > sNotes;

    void forget() {
        for (Started* pNote : sNotes) {
            delete pNote;
        }
        sNotes.clear();
        sLog.clear();
    }
}  // namespace

extern "C" void nebula_log(const char* pFormat, ...) {
    char line[256];
    va_list args;
    va_start(args, pFormat);
    vsnprintf(line, sizeof(line), pFormat, args);
    va_end(args);
    sLog += line;
}

// ---- The test's voices: every note asked for sounds.
bool SoundEngine::prepareNote(u32, s32, u8 key, u8 velocity, u16, SoundNote* pNote) {
    pNote->mKey = key;
    pNote->mVelocity = velocity;
    return true;
}

SoundNote* Voices::play(const SoundNote& rPrepared, bool) {
    Started* const started = new Started();
    started->mNote = rPrepared;
    sNotes.push_back(started);
    return &started->mNote;
}

void Voices::releaseNote(SoundNote*, u16) {
}

void Oscillator::initStart(const OscData* pData) {
    mData = pData;
}

void Voices::forgetOwners(const void*, const void*) {
}

// ---- The music's own sequence and stream, not in play here.
u32 SeqTrack::opCount() const {
    return 0;
}
u32 SeqTrack::readReg(u32) const {
    return 0;
}
void SeqTrack::setSecondsClock(f64 (*)(void*), void*) {
}
bool SeqTrack::noteOn(u32, u32, u32) {
    return true;
}
bool SeqTrack::noteOff(u32, u16) {
    return true;
}
s32 SeqTrack::stackTopOp() const {
    return -1;
}
void SeqTrack::jumpToOp(u32) {
}
SeqTrack* SeqTrack::rootTrack() {
    return this;
}

// ---- A chord in use.
// Places for the two, nothing in them read: only the functions below are called.
AudSystem* AudWrap::getSystem() {
    alignas(AudSystem) static u8 storage[sizeof(AudSystem)];
    return reinterpret_cast< AudSystem* >(storage);
}
AudChordInfo* AudSystem::getChordInfo() {
    alignas(AudChordInfo) static u8 storage[sizeof(AudChordInfo)];
    return reinterpret_cast< AudChordInfo* >(storage);
}
bool AudChordInfo::isAvailable() const {
    return true;
}

// Before the first arena: in storage of its own.
SoundEngine* SoundEngine::sEngine = [] {
    alignas(SoundEngine) static u8 storage[sizeof(SoundEngine)];
    return new (static_cast< void* >(storage)) SoundEngine();
}();

namespace {
    // ---- An NMES and its table, as the cook writes them.
    struct Program {
        std::vector< u8 > mCode;
        std::vector< MeEntry > mEntries;
        u32 mLevels = 1;
        std::vector< u32 > mFile;
        std::vector< u32 > mTable;

        u32 at() const {
            return static_cast< u32 >(mCode.size());
        }
        void put(std::initializer_list< int > bytes) {
            for (int b : bytes) {
                mCode.push_back(static_cast< u8 >(b));
            }
        }
        void put24(u32 value) {
            put({static_cast< int >(value & 0xff), static_cast< int >(value >> 8 & 0xff), static_cast< int >(value >> 16)});
        }
        void phrase(u32 start, u32 tracks, u32 stack) {
            mEntries.push_back({start, tracks, stack});
        }
        // A phrase of `children` tracks from `child`, every note a beat apart.
        void phraseOf(u32 children, u32 child, u32 tracks, u32 stack, std::initializer_list< int > values = {}) {
            phrase(at(), tracks, stack);
            put({0x20, 0, 0x2a, 0});
            put(values);  // set on the beat the tracks open
            for (u32 i = 0; i < children; i++) {
                put({0x10, static_cast< int >(i)});
                put24(child);
            }
            put({0x24});
        }
        const MeProgramFile* file(u32* pBytes) {
            const MeProgramFile header = {MeProgramFile::cMagic, MeProgramFile::cVersion, static_cast< u32 >(mEntries.size()), at(), mLevels};
            const u32 entries = static_cast< u32 >(mEntries.size() * sizeof(MeEntry));
            *pBytes = static_cast< u32 >(sizeof(header) + entries + mLevels * sizeof(f32) + at());
            mFile.assign(*pBytes / 4 + 1, 0);
            u8* const out = reinterpret_cast< u8* >(mFile.data());
            memcpy(out, &header, sizeof(header));
            if (entries != 0) {
                memcpy(out + sizeof(header), mEntries.data(), entries);
            }
            f32* const levels = reinterpret_cast< f32* >(out + sizeof(header) + entries);
            for (u32 i = 0; i < mLevels; i++) {
                levels[i] = 0.5f;
            }
            if (!mCode.empty()) {
                memcpy(levels + mLevels, mCode.data(), mCode.size());
            }
            return reinterpret_cast< const MeProgramFile* >(out);
        }
        // Both given to the manager, as the game gives it the archive's.
        const MeProgramFile* load(AudMeMgr& rMgr) {
            u32 bytes = 0;
            void* const names = table(&bytes);
            rMgr.setMeTable(names, bytes);
            const MeProgramFile* const program = file(&bytes);
            rMgr.setMeSeq(program, bytes);
            return program;
        }
        // Each phrase at volume 60 of 127, pan 40, dolby 10: a galaxy's own on the dome's map, but for the pan.
        void* table(u32* pBytes) {
            const u32 count = static_cast< u32 >(mEntries.size());
            const u32 names = (12 + count * sizeof(AudMePlayingParams) + 3) & ~3u;
            *pBytes = names + count * 4 + 4;
            mTable.assign(*pBytes / 4, 0);
            u8* const out = reinterpret_cast< u8* >(mTable.data());
            const u32 header[3] = {count, 12, names};
            memcpy(out, header, sizeof(header));
            for (u32 i = 0; i < count; i++) {
                const AudMePlayingParams params = {100, 60, 40, 10, 30};
                memcpy(out + 12 + i * sizeof(params), &params, sizeof(params));
                const u32 name = names + count * 4;
                memcpy(out + names + i * 4, &name, 4);
            }
            return out;
        }
    };

    const f32 cVolume = (60 / 127.0f) * (60 / 127.0f);
    const f32 cPan = 40 / 127.0f;
    const f32 cDolby = 10 / 127.0f;

    // The audio thread's turn: the commands the game has sent, then a beat of the music.
    void commands() {
        SoundRing& rRing = SoundEngine::get()->ring();
        while (const SoundCommand* pCommand = rRing.front()) {
            SoundEngine::get()->rhythm().apply(*pCommand);
            rRing.done();
        }
    }

    void beat(s32 kind = 0) {
        const size_t before = sNotes.size();
        SoundEngine::get()->rhythm().meBeat(kind);
        for (size_t i = before; i < sNotes.size(); i++) {
            sNotes[i]->mFirst = sNotes[i]->mNote.mParams;
        }
    }

    void frame(AudMeMgr& rMgr) {
        rMgr.update();
        SoundMemory::collect();
        commands();
    }

    bool near(f32 a, f32 b) {
        return fabsf(a - b) < 1e-6f;
    }

    // The phrase played to its end: the notes it started.
    u32 play(AudMeMgr& rMgr, u32 id) {
        forget();
        expect(rMgr.startMe(id, nullptr, nullptr), "a phrase refused", id, 0);
        frame(rMgr);
        for (u32 i = 0; i < 8; i++) {
            beat();
            frame(rMgr);
        }
        SoundLoss::report();
        return static_cast< u32 >(sNotes.size());
    }

    u32 stackNeed(const MeProgramFile* pFile) {
        std::vector< u32 > room(SoundDataCheck::meStackRoomWords(pFile) + 1, 0xcdcdcdcd);
        const u32 need = SoundDataCheck::meStackNeed(pFile, room.data());
        expect(room.back() == 0xcdcdcdcd, "the walk stays in its room", 0, 0);
        return need;
    }

    // The child tracks of the disc's 40 phrases, in the table's order (sound_tests.rs DISC_PHRASES).
    const u8 cDisc[40] = {
        1, 1, 2, 1, 2, 2, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,  //
        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 3, 4, 1, 1, 1, 1, 1, 1,
    };

    // Phrases as the disc's: the root waits for a beat and opens its tracks, each plays its notes by their definitions.
    // `stack` is what the file says each needs.
    void discPhrases(u32 stack) {
        Program program;
        const u32 note = program.at();
        program.put({0x70, 0x86, 60, 0x71});
        const u32 child = program.at();
        for (u32 i = 0; i < 3; i++) {
            program.put({0x40});
            program.put24(note);
            program.put({100});
        }
        program.put({0x24});
        for (u32 children : cDisc) {
            program.phraseOf(children, child, 1 + children, stack);
        }
        AudMeMgr mgr(NebulaArena::current());
        const MeProgramFile* const file = program.load(mgr);
        expect(stackNeed(file) == 1, "the disc's phrases need one entry", stack, stackNeed(file));
        for (u32 id = 0; id < 40; id++) {
            const u32 notes = play(mgr, id);
            expect(notes == 3u * cDisc[id], "a phrase's notes", id, notes);
            for (const Started* pNote : sNotes) {
                expect(near(pNote->mFirst.mVolume, cVolume), "a note starts at its phrase's volume", id, pNote->mFirst.mVolume);
                expect(near(pNote->mFirst.mPan, cPan), "a note starts at its phrase's place", id, pNote->mFirst.mPan);
                expect(near(pNote->mFirst.mDolby, cDolby), "a note starts at its phrase's depth", id, pNote->mFirst.mDolby);
            }
            expect(sLog.empty(), "nothing lost", id, 0);
        }
    }

    // A track's own volume and place, set just before its note, are the note's from its start; and so are its phrase's.
    void ownValues() {
        Program program;
        const u32 note = program.at();
        program.put({0x70, 0x86, 60, 0x71});
        const u32 child = program.at();
        program.put({0x58, 127, 0x5a, 0, 0, 0x40});  // to the right, half the volume (the curve squares it)
        program.put24(note);
        program.put({100, 0x24});
        program.phraseOf(1, child, 2, 0);
        const u32 plain = program.at();
        program.put({0x40});
        program.put24(note);
        program.put({100, 0x24});
        program.phraseOf(1, plain, 2, 0, {0x58, 127, 0x5a, 0, 0});
        AudMeMgr mgr(NebulaArena::current());
        program.load(mgr);
        expect(play(mgr, 1) == 1, "a note after its phrase's own values", 1, static_cast< f64 >(sNotes.size()));
        if (!sNotes.empty()) {
            expect(near(sNotes[0]->mFirst.mVolume, cVolume * 0.25f), "the first track's volume", 1, sNotes[0]->mFirst.mVolume);
            expect(near(sNotes[0]->mFirst.mPan, cPan + 0.5f), "the first track's place", 1, sNotes[0]->mFirst.mPan);
        }
        expect(play(mgr, 0) == 1, "a note after its track's own values", 0, static_cast< f64 >(sNotes.size()));
        if (!sNotes.empty()) {
            expect(near(sNotes[0]->mFirst.mVolume, cVolume * 0.25f), "the track's own volume", 0, sNotes[0]->mFirst.mVolume);
            expect(near(sNotes[0]->mFirst.mPan, cPan + 0.5f), "the track's own place", 0, sNotes[0]->mFirst.mPan);
        }
    }

    // `depth` calls inside one another, the last a note; before them an operation of code `code` with every operand byte an
    // end (0x24), which the walk must step over as the game does (code < 0: none).
    void nested(u32 depth, s32 code, u32 operands) {
        Program program;
        program.mLevels = 0x2425;
        u32 inner = program.at();
        program.put({0x70, 0x86, 60, 0x71});
        for (u32 i = 1; i < depth; i++) {
            const u32 outer = program.at();
            program.put({0x31});
            program.put24(inner);
            program.put({0x32});
            inner = outer;
        }
        const u32 child = program.at();
        if (code >= 0) {
            program.put({static_cast< int >(code)});
            for (u32 i = 0; i < operands; i++) {
                program.put({0x24});
            }
        }
        program.put({0x40});
        program.put24(inner);
        program.put({100, 0x24});
        program.phraseOf(1, child, 2, 0);
        AudMeMgr mgr(NebulaArena::current());
        const MeProgramFile* const file = program.load(mgr);
        const u32 which = code >= 0 ? static_cast< u32 >(code) : 1000 + depth;
        expect(stackNeed(file) == depth, "the calls counted", which, stackNeed(file));
        const u32 notes = play(mgr, 0);
        expect(notes == 1, "a note deep in calls", which, notes);
        expect(sLog.empty(), "nothing lost deep in calls", which, 0);
    }

    // Every operation that only sets something, or does nothing, is as long to the walk as to the game.
    void lengths() {
        const u8 operands[0xa0] = {
            1, 1, 2, 2, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x00
            4, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  //
            1, 0, 0, 0, 0, 0, 0, 0, 3, 0, 1, 0, 0, 0, 0, 0,  // 0x20
            3, 3, 0, 2, 0, 3, 3, 0, 0, 0, 3, 3, 0, 0, 0, 0,  //
            4, 5, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x40
            1, 1, 1, 1, 1, 0, 0, 0, 1, 1, 2, 2, 1, 2, 0, 0,  //
            1, 0, 0, 0, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 0,  // 0x60
            0, 0, 0, 0, 0, 0, 0, 0, 3, 3, 0, 0, 0, 0, 0, 0,  //
            0, 3, 3, 3, 1, 0, 1, 1, 0, 0, 2, 0, 0, 0, 0, 0,  // 0x80
            3, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  //
        };
        for (s32 code = 0; code < 0xa0; code++) {
            const bool steers = code == 0x10 || code == 0x20 || code == 0x24 || code == 0x28 || code == 0x2a || (code >= 0x30 && code <= 0x3b) ||
                                code == 0x40 || code == 0x70 || code == 0x71 || (code >= 0x81 && code <= 0x83);
            if (!steers) {
                nested(12, code, operands[code]);
            }
        }
    }

    // Loops hold an entry each until their end; a program that calls itself without end, or stops in the middle of an
    // operation, ends the walk.
    void walks() {
        u32 bytes = 0;
        Program loops;
        const u32 child = loops.at();
        loops.put({0x33, 2, 0, 0x33, 2, 0, 0x33, 2, 0, 0x34, 0x34, 0x34, 0x34, 0x33, 2, 0, 0x34, 0x24});
        loops.phraseOf(1, child, 2, 0);
        expect(stackNeed(loops.file(&bytes)) == 3, "three loops at once", 0, stackNeed(loops.file(&bytes)));
        Program endless;
        endless.phrase(0, 1, 0);
        endless.put({0x31, 0, 0, 0, 0x24});
        expect(stackNeed(endless.file(&bytes)) == 4096, "calls without end", 0, stackNeed(endless.file(&bytes)));
        Program cut;
        cut.phrase(0, 1, 0);
        cut.put({0x2b, 0x31, 0});
        expect(stackNeed(cut.file(&bytes)) == 0, "an operation cut short", 0, stackNeed(cut.file(&bytes)));
        Program none;
        expect(stackNeed(none.file(&bytes)) == 0, "no phrase", 0, 0);
    }

    // The player started by the file's own number, as code outside the manager may: the console's 8 entries are the least.
    // And a phrase that finds no room says so, once a kind.
    void rooms() {
        Program program;
        const u32 note = program.at();
        program.put({0x70, 0x86, 60, 0x71});
        const u32 child = program.at();
        for (u32 i = 0; i < 2; i++) {
            program.put({0x40});
            program.put24(note);
            program.put({100});
        }
        program.put({0x24});
        program.phraseOf(1, child, 2, 0);
        u32 bytes = 0;
        const MeProgramFile* const file = program.file(&bytes);
        const u32 start = program.mEntries[0].mStart;
        forget();
        MeLink link;
        link.start(2, 0, file, start, SoundParams());
        commands();
        for (u32 i = 0; i < 3; i++) {
            beat();
        }
        expect(sNotes.size() == 2, "a player made by the file's number", 0, static_cast< f64 >(sNotes.size()));
        link.release();
        commands();
        SoundLoss::report();
        expect(sLog.empty(), "nothing lost by the file's number", 0, 0);

        const u32 rooms[2][2] = {{2, 0}, {1, 8}};  // no call entry; no memory for the child
        for (u32 i = 0; i < 2; i++) {
            for (u32 again = 0; again < 2; again++) {
                forget();
                void* const memory = SoundMemory::alloc(MePlayer::bytes(rooms[i][0], rooms[i][1]));
                MePlayer* const player = MePlayer::create(memory, rooms[i][0], rooms[i][1]);
                player->mRoot->setSeqData(file, start);
                player->mRoot->setStatus(MeTrack::STATUS_RUN);
                for (u32 step = 0; step < 3; step++) {
                    player->mRoot->rhythmProc(0);
                }
                SoundLoss::report();
                SoundLoss::report();
                size_t lines = 0;
                for (const char c : sLog) {
                    lines += c == '\n';
                }
                expect(sNotes.empty(), "no room, no note", i, static_cast< f64 >(sNotes.size()));
                expect(lines == (again == 0 ? 1u : 0u), "a loss is said once", i, static_cast< f64 >(lines));
                SoundMemory::free(memory);
            }
        }
    }
}  // namespace

int main() {
    NebulaArena* const arena = NebulaArena::create(nullptr);
    arena->makeCurrent();
    SoundMemory::setArena(arena);
    SoundEngine* const engine = SoundEngine::get();
    engine->ring().setup(arena);
    engine->rhythm().setup(engine, 1, arena);
    discPhrases(0);  // as every game file of 2.0.0 says it
    discPhrases(1);  // as a new one does
    ownValues();
    nested(1, -1, 0);
    nested(8, -1, 0);
    nested(9, -1, 0);
    nested(40, -1, 0);
    lengths();
    walks();
    rooms();
    forget();
    printf("%s\n", sFailures == 0 ? "PASS" : "FAILED");
    return sFailures == 0 ? 0 : 1;
}
