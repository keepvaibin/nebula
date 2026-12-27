#include "Game/Sound/SoundDataCheck.hpp"
#include "Game/Sound/MeTrack.hpp"

#include <cstring>

namespace {
    template < typename T >
    T read(const void* pBase, u64 at) {
        T value;
        std::memcpy(&value, static_cast< const u8* >(pBase) + at, sizeof(T));
        return value;
    }

    // `count` records of `size` bytes from `at` lie within `bytes`.
    bool within(u64 at, u64 count, u64 size, u64 bytes) {
        return at <= bytes && count * size <= bytes - at;
    }

    // [first, first + count) within `total`.
    bool range(u32 first, u32 count, u32 total) {
        return u64(first) + count <= total;
    }

    // Names of `bytes` bytes, each ended by 0: the last byte ends the last one.
    bool namesEnd(const char* pNames, u32 bytes) {
        return bytes == 0 || pNames[bytes - 1] == '\0';
    }

    // An argument the cook writes as a value, not a register's number.
    bool immediate(const SeqOp& rOp, u32 arg) {
        return ((rOp.mRegisters >> arg) & 1) == 0;
    }

    // A table of `entries` u32 values at a 4-byte boundary within the data.
    bool table(u32 offset, u32 entries, u32 dataBytes) {
        return offset % 4 == 0 && within(offset, entries, sizeof(u32), dataBytes);
    }

    bool falls(u16 code) {
        return code != SEQ_RETURN && code != SEQ_JUMP && code != SEQ_JUMP_TABLE && code != SEQ_FINISH;
    }

    // The bytes after each Me operation's code, as MeTrack::parse reads them (the cook's me_op; its test compares the two).
    // clang-format off
    const u8 cMeOperands[0xa0] = {
        1, 1, 2, 2, 10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x00
        4, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x10
        1, 0, 0, 0, 0, 0, 0, 0, 3, 0, 1, 0, 0, 0, 0, 0,  // 0x20
        3, 3, 0, 2, 0, 3, 3, 0, 0, 0, 3, 3, 0, 0, 0, 0,  // 0x30
        4, 5, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x40
        1, 1, 1, 1, 1, 0, 0, 0, 1, 1, 2, 2, 1, 2, 0, 0,  // 0x50
        1, 0, 0, 0, 0, 0, 0, 0, 2, 2, 0, 0, 0, 0, 0, 0,  // 0x60
        0, 0, 0, 0, 0, 0, 0, 0, 3, 3, 0, 0, 0, 0, 0, 0,  // 0x70
        0, 3, 3, 3, 1, 0, 1, 1, 0, 0, 2, 0, 0, 0, 0, 0,  // 0x80
        3, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,  // 0x90
    };
    // clang-format on

    // Past this many nested calls and loops a Me program nests without end: the cook refuses it.
    const u32 cMeStackLimit = 4096;

    // Whether the operation's arguments `mask` name registers.
    bool registers(const SeqOp& rOp, u32 mask) {
        return (rOp.mRegisters & mask) != 0;
    }
}  // namespace

const char* SoundDataCheck::envelope(const u8* pPoints, u64 bytes, u64 offset, u32 room) {
    if (offset % 4 != 0) {
        return "an envelope off its 4-byte boundary";
    }
    for (u32 i = 0;; i++) {
        if (i == room) {
            return "an envelope past its bound of points";
        }
        if (!within(offset, u64(i) + 1, sizeof(SeqPoint), bytes)) {
            return "an envelope past its points";
        }
        const SeqPoint point = read< SeqPoint >(pPoints, offset + u64(i) * sizeof(SeqPoint));
        if (point.mMode >= 0 && point.mMode < 4) {
            continue;  // a curve (Oscillator cCurves)
        }
        if (point.mMode < 0xd || point.mMode > 0xf) {
            return "an envelope point of no curve and no end";
        }
        // An end. The oscillator takes the first point's mode as its curve, and goes on past a loop's target.
        if (i == 0) {
            return "an envelope that ends at its first point";
        }
        if (point.mMode == 0xd && !(point.mValue >= 0.0f && point.mValue < static_cast< f32 >(i) &&
                                    point.mValue == static_cast< f32 >(static_cast< u32 >(point.mValue)))) {
            return "an envelope that loops to no point before its end";
        }
        return nullptr;
    }
}

const char* SoundDataCheck::program(const SeqFile* pFile, u64 bytes) {
    if (bytes < sizeof(SeqFile) || pFile->mMagic != SeqFile::cMagic || pFile->mVersion != SeqFile::cVersion) {
        return "a sequence not cooked by this version of the importer";
    }
    const u64 words = u64(pFile->mGroupCount) + 1 + pFile->mEntryCount;
    const u64 need = sizeof(SeqFile) + words * sizeof(u32) + u64(pFile->mOpCount) * sizeof(SeqOp) + pFile->mDataBytes;
    if (need > bytes) {
        return "a sequence shorter than its tables";
    }
    const u32* groupFirst = reinterpret_cast< const u32* >(pFile + 1);
    const u32* entries = groupFirst + pFile->mGroupCount + 1;
    const SeqOp* ops = reinterpret_cast< const SeqOp* >(entries + pFile->mEntryCount);
    const u8* data = reinterpret_cast< const u8* >(ops + pFile->mOpCount);
    const u32 opCount = pFile->mOpCount;
    const u32 dataBytes = pFile->mDataBytes;
    for (u32 g = 0; g < pFile->mGroupCount; g++) {
        if (groupFirst[g] > groupFirst[g + 1]) {
            return "a sequence's entry groups out of order";
        }
    }
    if (groupFirst[pFile->mGroupCount] > pFile->mEntryCount) {
        return "a sequence's entry group past its entries";
    }
    for (u32 i = 0; i < pFile->mEntryCount; i++) {
        if (entries[i] >= opCount) {
            return "a sequence entry past its operations";
        }
    }
    for (u32 i = 0; i < opCount; i++) {
        const SeqOp& rOp = ops[i];
        const u32* a = rOp.mArgs;
        switch (rOp.mCode) {
        case SEQ_OPEN_TRACK:
            if (registers(rOp, 3) || a[0] >= cChildren) {
                return "a sequence opens a track past its children";
            }
            if (a[1] >= opCount) {
                return "a sequence branches past its operations";
            }
            break;
        case SEQ_CALL:
        case SEQ_JUMP:
            if (!immediate(rOp, 0) || a[0] >= opCount) {
                return "a sequence branches past its operations";
            }
            break;
        case SEQ_CALL_IF:
        case SEQ_JUMP_IF:
            if (!immediate(rOp, 1) || a[1] >= opCount) {
                return "a sequence branches past its operations";
            }
            break;
        case SEQ_JUMP_TABLE:
        case SEQ_CALL_TABLE:
            if (registers(rOp, 6) || !table(a[1], a[2], dataBytes)) {
                return "a sequence's branch table past its data";
            }
            for (u32 k = 0; k < a[2]; k++) {
                if (read< u32 >(data, u64(a[1]) + u64(k) * sizeof(u32)) >= opCount) {
                    return "a sequence's branch table names no operation";
                }
            }
            break;
        case SEQ_REG_TABLE:
            if (registers(rOp, 0x15)) {
                return "a sequence's register table read through a register";
            }
            if (a[0] == 0xc ? a[2] >= dataBytes : (a[0] >= 0xd && a[0] <= 0x10 && !table(a[2], a[4], dataBytes))) {
                return "a sequence's register table past its data";
            }
            break;
        case SEQ_ENV_SET:
            if (!immediate(rOp, 1)) {
                return "a sequence's envelope at an address in a register";
            }
            if (const char* pWhy = envelope(data, dataBytes, a[1], pFile->mEnvelopePoints)) {
                return pWhy;
            }
            break;
        case SEQ_FIR_SET:
            if (!immediate(rOp, 0) || !table(a[0], 8, dataBytes)) {
                return "a sequence's FIR set past its data";
            }
            break;
        case SEQ_READ_PORT:
        case SEQ_WRITE_PORT:
        case SEQ_CHECK_IMPORT:
        case SEQ_CHECK_EXPORT:
        case SEQ_PARENT_WRITE_PORT:
        case SEQ_PARENT_READ_PORT:
            // The child forms carry the child and port as four bits each.
            if (!immediate(rOp, 0) || a[0] >= cPorts) {
                return "a sequence names a port past a track's";
            }
            break;
        default:
            if (rOp.mCode >= SEQ_CODES) {
                return "a sequence operation of no code";
            }
            break;
        }
    }
    if (opCount != 0 && falls(ops[opCount - 1].mCode)) {
        return "a sequence runs past its last operation";
    }
    return nullptr;
}

const char* SoundDataCheck::bank(const BankFile* pFile, u64 bytes) {
    if (bytes < sizeof(BankFile) || pFile->mMagic != BankFile::cMagic || pFile->mVersion != BankFile::cVersion) {
        return "a sound bank not cooked by this version of the importer";
    }
    const u64 need = sizeof(BankFile) + u64(pFile->mProgramCount) * sizeof(BankProgram) + u64(pFile->mKeyCount) * sizeof(BankKey) +
                     u64(pFile->mVeloCount) * sizeof(BankVelo) + u64(pFile->mPercCount) * sizeof(BankPerc) +
                     u64(pFile->mEffectCount) * sizeof(BankEffect) + u64(pFile->mOscCount) * sizeof(BankOsc) + pFile->mPointBytes;
    if (need > bytes) {
        return "a sound bank shorter than its tables";
    }
    const BankProgram* programs = reinterpret_cast< const BankProgram* >(pFile + 1);
    const BankKey* keys = reinterpret_cast< const BankKey* >(programs + pFile->mProgramCount);
    const BankVelo* velos = reinterpret_cast< const BankVelo* >(keys + pFile->mKeyCount);
    const BankPerc* percs = reinterpret_cast< const BankPerc* >(velos + pFile->mVeloCount);
    const BankEffect* effects = reinterpret_cast< const BankEffect* >(percs + pFile->mPercCount);
    const BankOsc* oscs = reinterpret_cast< const BankOsc* >(effects + pFile->mEffectCount);
    const u8* points = reinterpret_cast< const u8* >(oscs + pFile->mOscCount);
    for (u32 i = 0; i < pFile->mProgramCount; i++) {
        const BankProgram& rProgram = programs[i];
        for (u32 k = 0; k < 2; k++) {
            if (rProgram.mOsc[k] < -1 || (rProgram.mOsc[k] >= 0 && static_cast< u32 >(rProgram.mOsc[k]) >= pFile->mOscCount)) {
                return "a sound bank program names no oscillator";
            }
        }
        if (!range(rProgram.mEffectFirst, rProgram.mEffectCount, pFile->mEffectCount)) {
            return "a sound bank program's effects past the bank's";
        }
        switch (rProgram.mKind) {
        case BankProgram::NONE:
            break;
        case BankProgram::INSTRUMENT:
            if (!range(rProgram.mFirst, rProgram.mCount, pFile->mKeyCount)) {
                return "a sound bank instrument's keys past the bank's";
            }
            break;
        case BankProgram::DRUMS:
            if (!range(rProgram.mFirst, rProgram.mCount, pFile->mPercCount)) {
                return "a sound bank's drums past the bank's percussion";
            }
            break;
        default:
            return "a sound bank program of no kind";
        }
    }
    for (u32 i = 0; i < pFile->mKeyCount; i++) {
        if (!range(keys[i].mVeloFirst, keys[i].mVeloCount, pFile->mVeloCount)) {
            return "a sound bank key's velocities past the bank's";
        }
    }
    for (u32 i = 0; i < pFile->mPercCount; i++) {
        if (!range(percs[i].mEffectFirst, percs[i].mEffectCount, pFile->mEffectCount) ||
            !range(percs[i].mVeloFirst, percs[i].mVeloCount, pFile->mVeloCount)) {
            return "a sound bank percussion's effects or velocities past the bank's";
        }
    }
    for (u32 i = 0; i < pFile->mOscCount; i++) {
        const s32 envelopes[2] = {oscs[i].mTable, oscs[i].mRelease};
        for (const s32 offset : envelopes) {
            if (offset < -1) {
                return "a sound bank oscillator's envelope at no offset";
            }
            if (offset >= 0) {
                if (const char* pWhy = envelope(points, pFile->mPointBytes, static_cast< u64 >(offset), ~0u)) {
                    return pWhy;
                }
            }
        }
    }
    return nullptr;
}

const char* SoundDataCheck::waveBank(const WaveBankFile* pFile, u64 bytes) {
    if (bytes < sizeof(WaveBankFile) || pFile->mMagic != WaveBankFile::cMagic || pFile->mVersion != WaveBankFile::cVersion) {
        return "a wave bank not cooked by this version of the importer";
    }
    const u64 need = sizeof(WaveBankFile) + u64(pFile->mGroupCount) * sizeof(WaveGroup) + u64(pFile->mWaveCount) * sizeof(WaveEntry) +
                     pFile->mNameBytes;
    if (need > bytes) {
        return "a wave bank shorter than its tables";
    }
    const WaveGroup* groups = reinterpret_cast< const WaveGroup* >(pFile + 1);
    const char* names = reinterpret_cast< const char* >(reinterpret_cast< const WaveEntry* >(groups + pFile->mGroupCount) + pFile->mWaveCount);
    if (!namesEnd(names, pFile->mNameBytes)) {
        return "a wave bank's names not ended";
    }
    for (u32 g = 0; g < pFile->mGroupCount; g++) {
        if (groups[g].mName >= pFile->mNameBytes) {
            return "a wave group's name past the bank's names";
        }
    }
    return nullptr;
}

const char* SoundDataCheck::archive(const SoundArchiveFile* pFile, u64 bytes) {
    if (bytes < sizeof(SoundArchiveFile) || pFile->mMagic != SoundArchiveFile::cMagic || pFile->mVersion != SoundArchiveFile::cVersion) {
        return "a sound archive not cooked by this version of the importer";
    }
    const u64 need = sizeof(SoundArchiveFile) + u64(pFile->mSectionCount) * sizeof(SoundSection) + u64(pFile->mGroupCount) * sizeof(SoundGroup) +
                     u64(pFile->mItemCount) * sizeof(SoundItem) + u64(pFile->mStaticCount) * sizeof(SoundStatic) +
                     (u64(pFile->mBankCount) + pFile->mWaveBankCount) * sizeof(SoundPart) + pFile->mNameBytes;
    if (need > bytes) {
        return "a sound archive shorter than its tables";
    }
    const SoundSection* sections = reinterpret_cast< const SoundSection* >(pFile + 1);
    const SoundGroup* groups = reinterpret_cast< const SoundGroup* >(sections + pFile->mSectionCount);
    const SoundItem* items = reinterpret_cast< const SoundItem* >(groups + pFile->mGroupCount);
    const SoundStatic* statics = reinterpret_cast< const SoundStatic* >(items + pFile->mItemCount);
    const SoundPart* parts = reinterpret_cast< const SoundPart* >(statics + pFile->mStaticCount);
    const char* names = reinterpret_cast< const char* >(parts + pFile->mBankCount + pFile->mWaveBankCount);
    for (u32 i = 0; i < pFile->mSectionCount; i++) {
        const u32 count = sections[i].mGroupCount > sections[i].mNameGroupCount ? sections[i].mGroupCount : sections[i].mNameGroupCount;
        if (!range(sections[i].mGroupFirst, count, pFile->mGroupCount)) {
            return "a sound section's groups past the archive's";
        }
    }
    for (u32 i = 0; i < pFile->mGroupCount; i++) {
        const u32 count = groups[i].mItemCount > groups[i].mNameCount ? groups[i].mItemCount : groups[i].mNameCount;
        if (!range(groups[i].mItemFirst, count, pFile->mItemCount)) {
            return "a sound group's items past the archive's";
        }
    }
    if (!namesEnd(names, pFile->mNameBytes)) {
        return "a sound archive's names not ended";
    }
    for (u32 i = 0; i < pFile->mItemCount; i++) {
        if ((items[i].mName != ~0u && items[i].mName >= pFile->mNameBytes) ||
            (items[i].mStreamPath != ~0u && items[i].mStreamPath >= pFile->mNameBytes)) {
            return "a sound item's name past the archive's names";
        }
    }
    for (u32 i = 0; i < pFile->mStaticCount; i++) {
        if (statics[i].mFile % 4 != 0 || !within(statics[i].mFile, statics[i].mBytes, 1, bytes)) {
            return "a sound archive's sequence past its bytes";
        }
    }
    for (u32 i = 0; i < pFile->mBankCount + pFile->mWaveBankCount; i++) {
        if (parts[i].mFile != 0 && (parts[i].mFile % 4 != 0 || !within(parts[i].mFile, parts[i].mBytes, 1, bytes))) {
            return "a sound archive's bank past its bytes";
        }
    }
    if (pFile->mEffects != 0 && (pFile->mEffects % 4 != 0 || !within(pFile->mEffects, pFile->mEffectBytes, 1, bytes))) {
        return "a sound archive's effect programs past its bytes";
    }
    return nullptr;
}

const char* SoundDataCheck::stream(const void* pData, u64 bytes) {
    if (bytes < sizeof(StreamFile)) {
        return "a stream shorter than its header";
    }
    const StreamFile header = read< StreamFile >(pData, 0);
    if (header.tag != StreamFile::cTag) {
        return "a stream not cooked by this version of the importer";
    }
    if (header.channels == 0 || header.channels > StreamFile::cChannels) {
        return "a stream of no channel or more than the 6 a stream plays";
    }
    if (!within(sizeof(StreamFile), u64(header.channels) * header.samples, sizeof(s16), bytes)) {
        return "a stream's samples past its bytes";
    }
    if (header.loop_start > header.loop_end || header.loop_end > header.samples) {
        return "a stream's loop past its samples";
    }
    return nullptr;
}

const char* SoundDataCheck::meProgram(const MeProgramFile* pFile, u64 bytes) {
    if (bytes < sizeof(MeProgramFile) || pFile->mMagic != MeProgramFile::cMagic || pFile->mVersion != MeProgramFile::cVersion) {
        return "a Me program not cooked by this version of the importer";
    }
    if (u64(pFile->mEntryCount) * sizeof(MeEntry) + u64(pFile->mLevelCount) * sizeof(f32) + pFile->mDataBytes >
        bytes - sizeof(MeProgramFile)) {
        return "a Me program shorter than its tables";
    }
    const MeEntry* entries = reinterpret_cast< const MeEntry* >(pFile + 1);
    for (u32 i = 0; i < pFile->mEntryCount; i++) {
        if (entries[i].mStart >= pFile->mDataBytes) {
            return "a Me phrase starting past its program";
        }
    }
    return nullptr;
}

// Two words for each byte of the program.
u32 SoundDataCheck::meStackRoomWords(const MeProgramFile* pFile) {
    return 2 * pFile->mDataBytes;
}

// A place reached again no deeper than before leads to nothing new, so each is walked once a depth and the walk ends. An
// operation cut short by the program's end leads nowhere.
u32 SoundDataCheck::meStackNeed(const MeProgramFile* pFile, u32* pRoom) {
    const MeEntry* entries = reinterpret_cast< const MeEntry* >(pFile + 1);
    const u8* data = meData(pFile);
    const u32 cEnd = ~0u;
    u32* const reached = pRoom;                      // the most entries held there, plus one; 0: not reached
    u32* const waiting = pRoom + pFile->mDataBytes;  // the next place to walk on from, plus one; 0: not waiting
    std::memset(pRoom, 0, meStackRoomWords(pFile) * sizeof(u32));
    u32 first = cEnd;
    u32 most = 0;
    const auto reach = [&](u32 at, u32 depth) {
        depth = depth < cMeStackLimit ? depth : cMeStackLimit;
        if (at < pFile->mDataBytes && reached[at] < depth + 1) {
            reached[at] = depth + 1;
            most = most > depth ? most : depth;
            if (waiting[at] == 0) {
                waiting[at] = first == cEnd ? cEnd : first + 1;
                first = at;
            }
        }
    };
    for (u32 i = 0; i < pFile->mEntryCount; i++) {
        reach(entries[i].mStart, 0);
    }
    while (first != cEnd) {
        const u32 at = first;
        first = waiting[at] == cEnd ? cEnd : waiting[at] - 1;
        waiting[at] = 0;
        const u32 depth = reached[at] - 1;
        const u32 code = data[at];
        const u32 operands = code < sizeof(cMeOperands) ? cMeOperands[code] : 0;
        if (operands >= pFile->mDataBytes - at) {
            continue;
        }
        const auto address = [&](u32 offset) { return read< u16 >(data, at + offset) | u32(data[at + offset + 2]) << 16; };
        const u32 next = at + 1 + operands;
        switch (code) {
        case 0x10:  // a track, its stack its own
            reach(address(2), 0);
            reach(next, depth);
            break;
        case 0x31:  // calls, and a note's definition
        case 0x3a:
        case 0x3b:
        case 0x40:
            reach(address(1), depth + 1);
            reach(next, depth);
            break;
        case 0x30:  // jumps
            reach(address(1), depth);
            break;
        case 0x35:
        case 0x36:
            reach(address(1), depth);
            reach(next, depth);
            break;
        case 0x33:  // a loop, and its end
            reach(next, depth + 1);
            break;
        case 0x34:
            reach(next, depth != 0 ? depth - 1 : 0);
            break;
        case 0x24:  // the end, a return, a lock, a note definition's end
        case 0x32:
        case 0x38:
        case 0x71:
            break;
        default:
            reach(next, depth);
            break;
        }
    }
    return most;
}

const char* SoundDataCheck::namedRecords(const void* pFile, u64 bytes, u32 recordBytes) {
    if (bytes < 3 * sizeof(u32)) {
        return "a table of records shorter than its header";
    }
    const u32 count = read< u32 >(pFile, 0);
    const u32 records = read< u32 >(pFile, 4);
    const u32 names = read< u32 >(pFile, 8);
    if (records % 2 != 0 || names % 4 != 0 || !within(records, count, recordBytes, bytes) || !within(names, count, sizeof(u32), bytes)) {
        return "a table's records past its bytes";
    }
    if (count != 0 && static_cast< const u8* >(pFile)[bytes - 1] != 0) {
        return "a table's names not ended";
    }
    for (u32 i = 0; i < count; i++) {
        if (read< u32 >(pFile, u64(names) + u64(i) * sizeof(u32)) >= bytes) {
            return "a table's name past its bytes";
        }
    }
    return nullptr;
}

const char* SoundDataCheck::speakerWaves(const void* pFile, u64 bytes) {
    if (bytes < 2 * sizeof(u32)) {
        return "the speaker's waves shorter than their header";
    }
    const u32 count = read< u32 >(pFile, 4);
    if (!within(8, count, sizeof(u32), bytes)) {
        return "the speaker's wave offsets past their bytes";
    }
    for (u32 i = 0; i < count; i++) {
        const u32 at = read< u32 >(pFile, 8 + u64(i) * sizeof(u32));
        if (at % 2 != 0 || !within(at, 3, sizeof(u32), bytes)) {
            return "a speaker wave past the waves' bytes";
        }
        const u32 size = read< u32 >(pFile, at);
        const s32 loopStart = read< s32 >(pFile, u64(at) + 4);
        const s32 loopEnd = read< s32 >(pFile, u64(at) + 8);
        // SpeakerMixer reads mSize / 2 samples, or to the loop's end when it loops.
        const u64 samples = loopStart >= 0 && loopEnd > loopStart ? static_cast< u64 >(loopEnd) : size / 2;
        if (!within(u64(at) + 3 * sizeof(u32), samples, sizeof(s16), bytes)) {
            return "a speaker wave's samples past the waves' bytes";
        }
    }
    return nullptr;
}
