// SPDX-License-Identifier: GPL-3.0-only
// Checked sound data and handles (P-224, P-227, P-228): each cooked sound part whole passes its load check and each fault
// planted in it is refused with a message (SoundDataCheck); a handle taken over by a new sound stays the new sound's when the
// old one ends (HandlePair); ids, groups, scenarios, music settings and track numbers past their tables are refused.
#include "Game/AudioLib/AudBgmSetting.hpp"
#include "Game/AudioLib/AudSoundId.hpp"
#include "Game/AudioLib/AudTrackController.hpp"
#include "Game/GameAudio/AudStageBgmWrap.hpp"
#include "Game/RhythmLib/AudMePlayer.hpp"
#include "Game/Sound/EffectManager.hpp"
#include "Game/Sound/HandlePair.hpp"
#include "Game/Sound/MeTrack.hpp"
#include "Game/Sound/SoundDataCheck.hpp"
#include "Game/Speaker/SpkData.hpp"

#include <stdio.h>
#include <string.h>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // The check's answer: whole (nullptr), or refused with a message.
    void whole(const char* pWhy, const char* pWhat) {
        if (pWhy != nullptr) {
            printf("FAIL %s: refused (%s)\n", pWhat, pWhy);
            sFailures++;
        }
    }

    void refused(const char* pWhy, const char* pWhat) {
        if (pWhy == nullptr || pWhy[0] == '\0') {
            printf("FAIL %s: not refused\n", pWhat);
            sFailures++;
        }
    }

    // A file's bytes, written as the cook writes them (host order), 16-byte aligned for the records read in place.
    struct Bytes {
        std::vector< u32 > mWords;  // the storage (aligned)
        u32 mSize = 0;

        u8* data() {
            return reinterpret_cast< u8* >(mWords.data());
        }
        void put(const void* pValue, u32 bytes) {
            mWords.resize((mSize + bytes + 3) / 4 + 4, 0);
            memcpy(data() + mSize, pValue, bytes);
            mSize += bytes;
        }
        void u32_(u32 value) {
            put(&value, 4);
        }
        void u16_(u16 value) {
            put(&value, 2);
        }
        void pad(u32 to) {
            while (mSize % to != 0) {
                const u8 zero = 0;
                put(&zero, 1);
            }
        }
        template < typename T >
        T* at(u32 offset) {
            return reinterpret_cast< T* >(data() + offset);
        }
    };

    void point(Bytes& rOut, s16 mode, s16 time, f32 value) {
        const SeqPoint p = {mode, time, value};
        rOut.put(&p, sizeof(p));
    }

    SeqOp op(u16 code, u32 a0 = 0, u32 a1 = 0, u32 a2 = 0, u32 a3 = 0, u32 a4 = 0, u16 registers = 0) {
        SeqOp o = {};
        o.mCode = code;
        o.mRegisters = registers;
        o.mArgs[0] = a0;
        o.mArgs[1] = a1;
        o.mArgs[2] = a2;
        o.mArgs[3] = a3;
        o.mArgs[4] = a4;
        return o;
    }

    // ---- NSEQ: a program of every operation that indexes something, then its data (an envelope, a FIR set, a table).
    const u32 cOps = 12;
    const u32 cEnvelope = 0;   // 2 points
    const u32 cFir = 16;       // 8 floats
    const u32 cTable = 48;     // 1 operation index
    const u32 cDataBytes = 52;

    Bytes program(const SeqOp* pOps = nullptr) {
        SeqOp ops[cOps] = {
            op(SEQ_OPEN_TRACK, 15, 2),
            op(SEQ_JUMP_IF, 1, 2),
            op(SEQ_CALL, 11),
            op(SEQ_WRITE_PORT, 15, 1, 0, 0, 0, SeqOp::cRegisterForm | 2),
            op(SEQ_READ_PORT, 15, 0),
            op(SEQ_CHILD_WRITE_PORT, 0xff, 1),
            op(SEQ_ENV_SET, 0, cEnvelope),
            op(SEQ_FIR_SET, cFir),
            op(SEQ_REG_TABLE, 0xd, 0, cTable, 0, 1, 8),
            op(SEQ_REG_TABLE, 0xc, 0, 44, 0, 0, 8),
            op(SEQ_JUMP_TABLE, 0, cTable, 1, 0, 0, 1),
            op(SEQ_FINISH),
        };
        if (pOps != nullptr) {
            memcpy(ops, pOps, sizeof(ops));
        }
        Bytes out;
        SeqFile header = {};
        header.mMagic = SeqFile::cMagic;
        header.mVersion = SeqFile::cVersion;
        header.mOpCount = cOps;
        header.mDataBytes = cDataBytes;
        header.mGroupCount = 1;
        header.mEntryCount = 1;
        header.mTrackBound = 2;
        header.mNoteSlots = 1;
        header.mEnvelopePoints = 2;
        out.put(&header, sizeof(header));
        out.u32_(0);  // groupFirst
        out.u32_(1);
        out.u32_(0);  // entries
        out.put(ops, sizeof(ops));
        point(out, 0, 10, 1.0f);
        point(out, 0xf, 0, 0.0f);
        for (u32 i = 0; i < 8; i++) {
            const f32 tap = 0.125f;
            out.put(&tap, 4);
        }
        out.u32_(cOps - 1);
        return out;
    }

    const char* checkProgram(Bytes& rFile) {
        return SoundDataCheck::program(rFile.at< SeqFile >(0), rFile.mSize);
    }

    u32 dataAt() {
        return sizeof(SeqFile) + 3 * sizeof(u32) + cOps * sizeof(SeqOp);
    }

    SeqOp* opAt(Bytes& rFile, u32 i) {
        return rFile.at< SeqOp >(sizeof(SeqFile) + 3 * sizeof(u32)) + i;
    }

    void programs() {
        Bytes good = program();
        whole(checkProgram(good), "a whole program");

        // Ports: 15 is a track's last; 16 and a port read from a register are refused (P-224).
        const u16 ports[] = {SEQ_READ_PORT, SEQ_WRITE_PORT, SEQ_CHECK_IMPORT, SEQ_CHECK_EXPORT, SEQ_PARENT_WRITE_PORT, SEQ_PARENT_READ_PORT};
        for (const u16 code : ports) {
            Bytes file = program();
            *opAt(file, 4) = op(code, 16, 0);
            refused(checkProgram(file), "a port past 15");
            *opAt(file, 4) = op(code, 15, 0);
            whole(checkProgram(file), "port 15");
            *opAt(file, 4) = op(code, 3, 0, 0, 0, 0, SeqOp::cRegisterForm | 1);
            refused(checkProgram(file), "a port named by a register");
        }
        struct Fault {
            u32 mOp;
            SeqOp mWith;
            const char* mWhat;
        };
        const Fault faults[] = {
            {0, op(SEQ_OPEN_TRACK, 16, 2), "a child past 15"},
            {0, op(SEQ_OPEN_TRACK, 1, cOps), "a track opened past the operations"},
            {1, op(SEQ_JUMP_IF, 1, cOps), "a branch past the operations"},
            {2, op(SEQ_CALL, cOps), "a call past the operations"},
            {2, op(SEQ_JUMP, 0, 0, 0, 0, 0, 1), "a jump to a register's value"},
            {6, op(SEQ_ENV_SET, 0, cDataBytes - 4), "an envelope past the data"},
            {6, op(SEQ_ENV_SET, 0, 1), "an envelope off its boundary"},
            {7, op(SEQ_FIR_SET, cDataBytes - 28), "a FIR set past the data"},
            {8, op(SEQ_REG_TABLE, 0xe, 0, cTable, 0, 2, 8), "a register table past the data"},
            {9, op(SEQ_REG_TABLE, 0xc, 0, cDataBytes, 0, 0, 8), "a byte table past the data"},
            {10, op(SEQ_JUMP_TABLE, 0, cTable + 4, 1, 0, 0, 1), "a branch table past the data"},
            {11, op(SEQ_NOP), "the last operation running past"},
            {11, op(SEQ_CODES), "an operation of no code"},
        };
        for (const Fault& rFault : faults) {
            Bytes file = program();
            *opAt(file, rFault.mOp) = rFault.mWith;
            refused(checkProgram(file), rFault.mWhat);
        }
        {
            Bytes file = program();
            *file.at< u32 >(dataAt() + cTable) = cOps;
            refused(checkProgram(file), "a branch table naming no operation");
        }
        {
            Bytes file = program();
            file.at< SeqFile >(0)->mEnvelopePoints = 1;
            refused(checkProgram(file), "an envelope past the track's room");
        }
        {
            Bytes file = program();
            *file.at< u32 >(sizeof(SeqFile) + 8) = cOps;
            refused(checkProgram(file), "an entry past the operations");
        }
        {
            Bytes file = program();
            *file.at< u32 >(sizeof(SeqFile) + 4) = 2;
            refused(checkProgram(file), "an entry group past the entries");
        }
        {
            Bytes file = program();
            refused(SoundDataCheck::program(file.at< SeqFile >(0), file.mSize - 1), "a program shorter than its data");
            // 0x40000000 operations of 24 bytes wrap to 0 in 32 bits.
            file.at< SeqFile >(0)->mOpCount = 0x40000000;
            refused(checkProgram(file), "an operation count past the file (64 bits)");
        }
    }

    void envelopes() {
        Bytes points;
        point(points, 1, 4, 0.25f);
        point(points, 0, 4, 0.5f);
        point(points, 0xd, 0, 1.0f);  // loops to the second point
        whole(SoundDataCheck::envelope(points.data(), points.mSize, 0, ~0u), "an envelope that loops back");
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 8, ~0u), "an envelope that loops to its own end");
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 0, 2), "an envelope past its room");
        refused(SoundDataCheck::envelope(points.data(), points.mSize - 1, 0, ~0u), "an envelope past its points");
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 2, ~0u), "an envelope off its 4-byte boundary");
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 16, ~0u), "an envelope that ends at its first point");
        points.at< SeqPoint >(16)->mValue = 2.0f;
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 0, ~0u), "an envelope that loops to its end");
        points.at< SeqPoint >(16)->mValue = 0.5f;
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 0, ~0u), "an envelope that loops between points");
        points.at< SeqPoint >(16)->mValue = -1.0f;
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 0, ~0u), "an envelope that loops to point -1");
        points.at< SeqPoint >(16)->mValue = 1.0f;
        points.at< SeqPoint >(8)->mMode = 4;
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 0, ~0u), "an envelope point of curve 4");
        points.at< SeqPoint >(8)->mMode = -1;
        refused(SoundDataCheck::envelope(points.data(), points.mSize, 0, ~0u), "an envelope point of curve -1");
    }

    // ---- NBNK: one instrument of one key and velocity, one oscillator.
    Bytes bank() {
        Bytes out;
        BankFile header = {};
        header.mMagic = BankFile::cMagic;
        header.mVersion = BankFile::cVersion;
        header.mProgramCount = 1;
        header.mKeyCount = 1;
        header.mVeloCount = 1;
        header.mOscCount = 1;
        header.mPointBytes = 16;
        out.put(&header, sizeof(header));
        const BankProgram program = {BankProgram::INSTRUMENT, 1.0f, 1.0f, {0, -1}, 0, 0, 0, 1};
        out.put(&program, sizeof(program));
        const BankKey key = {127, 0, 1};
        out.put(&key, sizeof(key));
        const BankVelo velo = {127, 3, 1.0f, 1.0f};
        out.put(&velo, sizeof(velo));
        const BankOsc osc = {0, 1.0f, 0, -1, 1.0f, 0.0f};
        out.put(&osc, sizeof(osc));
        point(out, 0, 10, 1.0f);
        point(out, 0xe, 0, 0.0f);
        return out;
    }

    void banks() {
        const u32 programAt = sizeof(BankFile);
        const u32 keyAt = programAt + sizeof(BankProgram);
        const u32 oscAt = keyAt + sizeof(BankKey) + sizeof(BankVelo);
        Bytes good = bank();
        whole(SoundDataCheck::bank(good.at< BankFile >(0), good.mSize), "a whole bank");
        {
            Bytes file = bank();
            file.at< BankProgram >(programAt)->mOsc[1] = 1;
            refused(SoundDataCheck::bank(file.at< BankFile >(0), file.mSize), "a program's oscillator past the bank's");
        }
        {
            Bytes file = bank();
            file.at< BankProgram >(programAt)->mCount = 2;
            refused(SoundDataCheck::bank(file.at< BankFile >(0), file.mSize), "an instrument's keys past the bank's");
        }
        {
            Bytes file = bank();
            file.at< BankProgram >(programAt)->mKind = 3;
            refused(SoundDataCheck::bank(file.at< BankFile >(0), file.mSize), "a program of no kind");
        }
        {
            Bytes file = bank();
            file.at< BankKey >(keyAt)->mVeloFirst = 1;
            refused(SoundDataCheck::bank(file.at< BankFile >(0), file.mSize), "a key's velocities past the bank's");
        }
        {
            Bytes file = bank();
            file.at< BankOsc >(oscAt)->mRelease = 16;
            refused(SoundDataCheck::bank(file.at< BankFile >(0), file.mSize), "an oscillator's envelope past the points");
        }
        {
            Bytes file = bank();
            // 0x40000000 velocities of 16 bytes wrap to 0 in 32 bits.
            file.at< BankFile >(0)->mVeloCount = 0x40000000;
            refused(SoundDataCheck::bank(file.at< BankFile >(0), file.mSize), "a velocity count past the file (64 bits)");
        }
    }

    // ---- NWBK: one group of one wave, its name.
    Bytes waveBank() {
        Bytes out;
        WaveBankFile header = {};
        header.mMagic = WaveBankFile::cMagic;
        header.mVersion = WaveBankFile::cVersion;
        header.mGroupCount = 1;
        header.mWaveCount = 1;
        header.mIdCount = 1;
        header.mNameBytes = 4;
        out.put(&header, sizeof(header));
        const WaveGroup group = {0, 0, 1};
        out.put(&group, sizeof(group));
        WaveEntry wave = {};
        out.put(&wave, sizeof(wave));
        out.put("aw0", 4);
        return out;
    }

    void waveBanks() {
        Bytes good = waveBank();
        whole(SoundDataCheck::waveBank(good.at< WaveBankFile >(0), good.mSize), "a whole wave bank");
        {
            Bytes file = waveBank();
            file.data()[file.mSize - 1] = 'x';
            refused(SoundDataCheck::waveBank(file.at< WaveBankFile >(0), file.mSize), "a wave bank's names not ended");
        }
        {
            Bytes file = waveBank();
            file.at< WaveGroup >(sizeof(WaveBankFile))->mName = 4;
            refused(SoundDataCheck::waveBank(file.at< WaveBankFile >(0), file.mSize), "a group's name past the names");
        }
        {
            Bytes file = waveBank();
            // 0x20000000 waves of 40 bytes wrap to 0 in 32 bits.
            file.at< WaveBankFile >(0)->mWaveCount = 0x20000001;
            refused(SoundDataCheck::waveBank(file.at< WaveBankFile >(0), file.mSize), "a wave count past the file (64 bits)");
        }
    }

    // ---- NSND: one section, group and item, one static sequence, one wave bank part, the names.
    Bytes archive() {
        Bytes out;
        SoundArchiveFile header = {};
        header.mMagic = SoundArchiveFile::cMagic;
        header.mVersion = SoundArchiveFile::cVersion;
        header.mSectionCount = 1;
        header.mGroupCount = 1;
        header.mItemCount = 1;
        header.mStaticCount = 1;
        header.mWaveBankCount = 1;
        header.mNameBytes = 4;
        out.put(&header, sizeof(header));
        const SoundSection section = {cInTable | cInNames, 0, 1, 1};
        out.put(&section, sizeof(section));
        const SoundGroup group = {cInTable | cInNames, 0, 1, 1};
        out.put(&group, sizeof(group));
        SoundItem item = {};
        item.mStreamPath = ~0u;
        item.mName = 0;
        out.put(&item, sizeof(item));
        const u32 staticAt = 160;
        const SoundStatic seq = {0x01000000, staticAt, 16};
        out.put(&seq, sizeof(seq));
        const SoundPart wave = {0, 0};
        out.put(&wave, sizeof(wave));
        out.put("se0", 4);
        out.pad(16);
        while (out.mSize < staticAt + 16) {
            out.u32_(0);
        }
        return out;
    }

    void archives() {
        const u32 sectionAt = sizeof(SoundArchiveFile);
        const u32 groupAt = sectionAt + sizeof(SoundSection);
        const u32 itemAt = groupAt + sizeof(SoundGroup);
        const u32 staticAt = itemAt + sizeof(SoundItem);
        const u32 partAt = staticAt + sizeof(SoundStatic);
        Bytes good = archive();
        whole(SoundDataCheck::archive(good.at< SoundArchiveFile >(0), good.mSize), "a whole archive");
        // Each fault: one or two words of the whole archive written over.
        struct Fault {
            u32 mAt;
            u32 mValue;
            u32 mAt2;
            u32 mValue2;
            const char* mWhat;
        };
        const Fault faults[] = {
            {sectionAt + 12, 2, 0, 0, "a section's name groups past the archive's"},
            {groupAt + 4, 1, 0, 0, "a group's items past the archive's"},
            {itemAt + 40, 4, 0, 0, "an item's name past the names"},
            {itemAt + 36, 9, 0, 0, "an item's stream path past the names"},
            {staticAt + 8, 17, 0, 0, "a static sequence past the file"},
            {staticAt + 4, 162, 0, 0, "a static sequence off its boundary"},
            {partAt, 160, partAt + 4, 17, "a wave bank past the file"},
            {36, 160, 40, 17, "the effect programs past the file"},
            {16, 0x40000000, 0, 0, "an item count past the file (64 bits)"},
            {groupAt + 4, 0xffffffff, 0, 0, "a group's first item wrapping past the archive's (64 bits)"},
        };
        for (const Fault& rFault : faults) {
            Bytes file = archive();
            *file.at< u32 >(rFault.mAt) = rFault.mValue;
            if (rFault.mAt2 != 0) {
                *file.at< u32 >(rFault.mAt2) = rFault.mValue2;
            }
            refused(SoundDataCheck::archive(file.at< SoundArchiveFile >(0), file.mSize), rFault.mWhat);
        }
    }

    // ---- NSTR: two channels of four samples.
    Bytes stream(u32 channels = 2, u32 samples = 4) {
        Bytes out;
        StreamFile header = {StreamFile::cTag, channels, 32000, samples, 1, 0, samples, 127};
        out.put(&header, sizeof(header));
        for (u32 i = 0; i < 2 * 4; i++) {
            out.u16_(static_cast< u16 >(i));
        }
        return out;
    }

    void streams() {
        Bytes good = stream();
        whole(SoundDataCheck::stream(good.data(), good.mSize), "a whole stream");
        Bytes six = stream(6, 1);
        six.u16_(0);
        six.u16_(0);
        whole(SoundDataCheck::stream(six.data(), six.mSize), "a stream of 6 channels");
        Bytes seven = stream(7, 1);
        seven.u16_(0);
        seven.u16_(0);
        seven.u16_(0);
        refused(SoundDataCheck::stream(seven.data(), seven.mSize), "a stream of more than 6 channels");
        Bytes none = stream(0, 4);
        refused(SoundDataCheck::stream(none.data(), none.mSize), "a stream of no channel");
        Bytes past = stream(2, 5);
        refused(SoundDataCheck::stream(past.data(), past.mSize), "a stream's samples past the file");
        // 2 channels of 0x80000000 samples of 2 bytes wrap to 0 in 32 bits.
        Bytes wrap = stream(2, 0x80000000u);
        refused(SoundDataCheck::stream(wrap.data(), wrap.mSize), "a stream's samples past the file (64 bits)");
        Bytes loop = stream();
        loop.at< StreamFile >(0)->loop_end = 5;
        refused(SoundDataCheck::stream(loop.data(), loop.mSize), "a stream's loop past its samples");
        loop.at< StreamFile >(0)->loop_end = 2;
        loop.at< StreamFile >(0)->loop_start = 3;
        refused(SoundDataCheck::stream(loop.data(), loop.mSize), "a stream's loop that starts after its end");
        refused(SoundDataCheck::stream(good.data(), sizeof(StreamFile) - 1), "a stream shorter than its header");
        Bytes tag = stream();
        tag.at< StreamFile >(0)->tag = 0;
        refused(SoundDataCheck::stream(tag.data(), tag.mSize), "a stream of another tag");
    }

    // ---- NMES: two phrases.
    void mePrograms() {
        Bytes file;
        const MeProgramFile header = {MeProgramFile::cMagic, MeProgramFile::cVersion, 2, 8, 1};
        file.put(&header, sizeof(header));
        const MeEntry entries[2] = {{0, 1, 1}, {7, 1, 1}};
        file.put(entries, sizeof(entries));
        const f32 level = 0.5f;
        file.put(&level, sizeof(level));
        file.u32_(0);
        file.u32_(0);
        whole(SoundDataCheck::meProgram(file.at< MeProgramFile >(0), file.mSize), "a whole Me program");
        refused(SoundDataCheck::meProgram(file.at< MeProgramFile >(0), file.mSize - 1), "a Me program shorter than its data");
        file.at< MeEntry >(sizeof(MeProgramFile) + sizeof(MeEntry))->mStart = 8;
        refused(SoundDataCheck::meProgram(file.at< MeProgramFile >(0), file.mSize), "a Me phrase starting past its program");
    }

    // ---- Named records (the Me table, the speaker's table): two speaker records and their names.
    const u32 cRecordBytes = sizeof(SpkParameters);
    const u32 cNamesAt = 12 + 2 * cRecordBytes;

    Bytes namedTable(u32 secondWave) {
        Bytes out;
        out.u32_(2);
        out.u32_(12);
        out.u32_(cNamesAt);
        const SpkParameters first = {0, 40, 100};
        const SpkParameters second = {secondWave, 40, 100};
        out.put(&first, cRecordBytes);
        out.put(&second, cRecordBytes);
        out.u32_(cNamesAt + 8);
        out.u32_(cNamesAt + 11);
        out.put("ab", 3);
        out.put("cd", 3);
        return out;
    }

    void namedRecords() {
        Bytes good = namedTable(1);
        whole(SoundDataCheck::namedRecords(good.data(), good.mSize, cRecordBytes), "a whole table of records");
        refused(SoundDataCheck::namedRecords(good.data(), good.mSize, 20), "records past the table");
        {
            Bytes file = namedTable(1);
            *file.at< u32 >(cNamesAt + 4) = file.mSize;
            refused(SoundDataCheck::namedRecords(file.data(), file.mSize, cRecordBytes), "a name past the table");
        }
        {
            Bytes file = namedTable(1);
            file.data()[file.mSize - 1] = 'x';
            refused(SoundDataCheck::namedRecords(file.data(), file.mSize, cRecordBytes), "names not ended");
        }
        {
            Bytes file = namedTable(1);
            *file.at< u32 >(0) = 0x40000001;
            refused(SoundDataCheck::namedRecords(file.data(), file.mSize, cRecordBytes), "a record count past the table (64 bits)");
        }
    }

    // ---- The speaker's waves: two waves, the second looping.
    Bytes speakerWaves() {
        Bytes out;
        out.u32_(0);
        out.u32_(2);
        out.u32_(16);
        out.u32_(36);
        out.u32_(8);  // 4 samples
        out.u32_(0);
        out.u32_(0);
        for (u32 i = 0; i < 4; i++) {
            out.u16_(0);
        }
        out.u32_(4);
        out.u32_(1);
        out.u32_(3);  // loops to sample 3
        for (u32 i = 0; i < 3; i++) {
            out.u16_(0);
        }
        return out;
    }

    void speaker() {
        Bytes good = speakerWaves();
        whole(SoundDataCheck::speakerWaves(good.data(), good.mSize), "whole speaker waves");
        {
            Bytes file = speakerWaves();
            *file.at< u32 >(16) = 100;
            refused(SoundDataCheck::speakerWaves(file.data(), file.mSize), "a speaker wave's samples past the file");
        }
        {
            Bytes file = speakerWaves();
            *file.at< u32 >(44) = 4;
            refused(SoundDataCheck::speakerWaves(file.data(), file.mSize), "a speaker wave's loop past the file");
        }
        {
            Bytes file = speakerWaves();
            *file.at< u32 >(12) = file.mSize - 8;
            refused(SoundDataCheck::speakerWaves(file.data(), file.mSize), "a speaker wave past the file");
        }

        // Ids (P-227): a sound past the table, or whose wave the waves do not hold, is unknown.
        Bytes table = namedTable(5);
        SpkTable spkTable;
        spkTable.setResource(table.data());
        SpkWave spkWave;
        spkWave.setResource(good.data());
        expect(SpkData::holds(spkTable, spkWave, 0), "speaker sound 0 is known");
        expect(!SpkData::holds(spkTable, spkWave, 1), "speaker sound 1 (wave 5 of 2) is refused");
        expect(!SpkData::holds(spkTable, spkWave, 2), "speaker sound 2 (of 2) is refused");
        expect(!SpkData::holds(spkTable, spkWave, -1), "speaker sound -1 is refused");
    }

    // ---- The takeover (P-227): a handle and its sound detach as a pair.
    struct Phrase;
    struct PhraseHandle {
        Phrase* mMe = nullptr;
    };
    struct Phrase {
        PhraseHandle* mHandle = nullptr;

        void attach(PhraseHandle* pHandle) {
            HandlePair::attach(this, pHandle, &Phrase::mHandle, &PhraseHandle::mMe);
        }
        // Its end (AudMe::release, SpkSound's destructor).
        void end() {
            HandlePair::release(this, &Phrase::mHandle, &PhraseHandle::mMe);
        }
    };

    void takeover() {
        PhraseHandle handle;
        Phrase old;
        Phrase next;
        old.attach(&handle);
        next.attach(&handle);
        expect(handle.mMe == &next && next.mHandle == &handle, "the new sound holds the handle");
        expect(old.mHandle == nullptr, "the old sound let the handle go");
        old.end();
        expect(handle.mMe == &next && next.mHandle == &handle, "the old sound's end leaves the new sound on the handle");
        next.end();
        expect(handle.mMe == nullptr && next.mHandle == nullptr, "the new sound's end lets the handle go");

        // A handle freed first: its sound lets go of it, so the sound's end writes nothing there.
        PhraseHandle* pFreed = new PhraseHandle();
        Phrase sound;
        sound.attach(pFreed);
        Phrase other;
        other.attach(pFreed);
        HandlePair::release(&other, &Phrase::mHandle, &PhraseHandle::mMe);  // the handle's release before its free
        delete pFreed;
        expect(sound.mHandle == nullptr && other.mHandle == nullptr, "no sound names a freed handle");

        // A sound moving to another handle leaves its first.
        PhraseHandle first;
        PhraseHandle second;
        Phrase moving;
        moving.attach(&first);
        moving.attach(&second);
        expect(first.mMe == nullptr && second.mMe == &moving, "a sound holds one handle");
    }

    // ---- Ids and numbers checked against their tables (P-224, P-227, P-228).
    void tables() {
        const int gameCategories = static_cast< int >(EffectManager::categoryCountOf(16));
        expect(EffectManager::hasCategoryOf(15, gameCategories) && !EffectManager::hasCategoryOf(16, gameCategories) &&
                   !EffectManager::hasCategoryOf(-1, gameCategories),
               "the game's 16 effect groups have their categories, a group past them none");
        const int addedCategories = static_cast< int >(EffectManager::categoryCountOf(300));
        expect(EffectManager::categoryCountOf(3) == 16 && EffectManager::hasCategoryOf(299, addedCategories) &&
                   !EffectManager::hasCategoryOf(300, addedCategories),
               "300 effect groups in the data make 300 categories (P-224)");

        const MeProgramFile me = {MeProgramFile::cMagic, MeProgramFile::cVersion, 3, 0, 0};
        expect(AudMeMgr::knows(&me, 2, 1), "Me phrase 1 is known");
        expect(!AudMeMgr::knows(&me, 2, 2), "a Me phrase past the parameter table is refused");
        expect(!AudMeMgr::knows(&me, 5, 3), "a Me phrase past the program is refused");
        expect(!AudMeMgr::knows(nullptr, 5, 0), "a Me phrase with no program is refused");
        expect(!AudMeMgr::knows(&me, 5, 0xffffffffu), "Me phrase -1 is refused");

        expect(AudStageBgmWrap::inScenarioRow(3, 5, 1) && AudStageBgmWrap::inScenarioRow(3, 5, 6), "scenarios 1 to 6 are in the row");
        expect(!AudStageBgmWrap::inScenarioRow(3, 5, 7), "a scenario past 6 plays the stage's own music");
        expect(!AudStageBgmWrap::inScenarioRow(3, 5, 0), "scenario 0 plays the stage's own music");
        expect(!AudStageBgmWrap::inScenarioRow(5, 5, 1) && !AudStageBgmWrap::inScenarioRow(-1, 5, 1), "a group past the rows");

        // The music settings by sound id (P-228): BGM_GALAXY_01 (wave 5) has mute states, BGM_GALAXY_01_TOMB (wave 6)
        // none; a sound of another section or a wave past 16 bits with the same wave number has none; a track past 8.
        expect(AudBgmSetting::getMuteState(BGM_GALAXY_01, 7) != nullptr, "BGM_GALAXY_01's mute state of track 7");
        expect(AudBgmSetting::getMuteState(BGM_GALAXY_01_TOMB, 0) == nullptr, "BGM_GALAXY_01_TOMB has no mute state");
        expect(AudBgmSetting::getMuteState(SoundID(SoundID::SOUND_SE, 0, 5), 0) == nullptr,
               "an effect with BGM_GALAXY_01's wave number has no music settings");
        expect(AudBgmSetting::getMuteState(SoundID(SoundID::SOUND_SEQ, 0, 0x10005), 0) == nullptr,
               "a sequence whose wave past 16 bits ends in 5 has no music settings");
        expect(AudBgmSetting::getMuteState(BGM_GALAXY_01, 8) == nullptr, "a track past 8 is refused");
        expect(AudBgmSetting::getMuteState(BGM_GALAXY_01, -1) == nullptr, "track -1 is refused");
        expect(AudBgmSetting::getExtraChordNum(SoundID(SoundID::SOUND_SEQ, 0, 0xffff), 0) == ~0u, "a sound with no settings has no chord");
        expect(AudBgmSetting::getMultiBgm(MBGM_LIBRARY) != nullptr && AudBgmSetting::getMultiBgm(MBGM_LIBRARY)->mSeqId == BGM_LIBRARY,
               "multi BGM MBGM_LIBRARY");
        expect(AudBgmSetting::getMultiBgm(MBGM_ASTRO_DOME_LOFT) != nullptr &&
                   AudBgmSetting::getMultiBgm(MBGM_ASTRO_DOME_LOFT)->mStreamId == STM_ASTRO_DOME_LOFT,
               "multi BGM MBGM_ASTRO_DOME_LOFT, the last");
        expect(AudBgmSetting::getMultiBgm(SoundID(SoundID::SOUND_SEQ, 1, 62)) == nullptr, "a multi BGM past the table is refused");
        expect(AudBgmSetting::getMultiBgm(BGM_LIBRARY) == nullptr, "a sequence's own id is no multi BGM");

        expect(AudTrackController::isChild(0, 16) && AudTrackController::isChild(15, 16), "tracks 0 to 15 of 16");
        expect(!AudTrackController::isChild(16, 16) && !AudTrackController::isChild(-1, 16), "a track past its table is refused");
    }

    // ---- Sound ids whole (P-192): section 8 bits, group 24, wave 32; the disc's 0xSSGGWWWW converts in.
    void soundIds() {
        const SoundID disc(static_cast< u32 >(BGM_GALAXY_01));
        expect(disc.getSectionID() == SoundID::SOUND_SEQ && disc.getGroupID() == 0 && disc.getWaveID() == 5, "BGM_GALAXY_01 is section 1, wave 5");
        expect(disc.disc() == static_cast< u32 >(BGM_GALAXY_01), "a disc number reads back as itself");
        const SoundID coin(static_cast< u32 >(SE_SY_COIN));
        expect(!coin.isAnonymous() && coin.disc() == 0, "SE_SY_COIN (0) is a sound, not anonymous");
        expect(SoundID(0xffffffffu).isAnonymous() && SoundID().isAnonymous(), "the disc's all ones and the default are anonymous");

        const SoundID wide(SoundID::SOUND_SE, 300, 70000);
        expect(wide.getGroupID() == 300 && wide.getWaveID() == 70000, "group 300 and wave 70,000 are kept whole");
        u32 packed = 0;
        expect(!wide.toPacked(&packed) && wide.disc() == 0xffffffffu, "a number past the disc's form has none");
        expect(wide != SoundID(SoundID::SOUND_SE, 300 & 0xFF, 70000 & 0xFFFF), "it is not the sound of its low bits");
        const SoundID most(SoundID::SOUND_STREAM, SoundID::cGroupMax, 0xFFFFFFFFu);
        expect(most.getSectionID() == SoundID::SOUND_STREAM && most.getGroupID() == SoundID::cGroupMax && most.getWaveID() == 0xFFFFFFFFu &&
                   !most.isAnonymous(),
               "the largest group and wave of a section are a sound");
    }
}  // namespace

int main() {
    programs();
    envelopes();
    banks();
    waveBanks();
    archives();
    streams();
    mePrograms();
    namedRecords();
    speaker();
    takeover();
    tables();
    soundIds();
    if (sFailures != 0) {
        printf("%d failures\n", sFailures);
        return 1;
    }
    printf("sound data checks: ok\n");
    return 0;
}
