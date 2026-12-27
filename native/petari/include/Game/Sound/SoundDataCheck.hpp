#pragma once

#include "Game/Sound/SoundData.hpp"

struct MeProgramFile;

// The load checks of the cooked sound data (P-224): every count, index and offset a part holds is checked in 64 bits against
// the bytes that hold it and the tables it names, so the game reads nothing past them. Each check answers nullptr for a whole
// part, else what is wrong with it; the loader refuses the part with that message. Values an operation reads from a register
// at run time are not the data's: the cook refuses them where a bound depends on them (crates/nebula-import/src/cook/sound.rs).
namespace SoundDataCheck {
    // The ports of a sequence track (SeqTrack::mPorts) and the children a track opens.
    const u32 cPorts = 16;
    const u32 cChildren = 16;

    // An NSEQ: its tables, each entry and branch target an operation, each table, envelope and FIR set within its data, each
    // port and child within the track's, and no operation running past the last.
    const char* program(const SeqFile* pFile, u64 bytes);
    // An envelope at `offset` of `bytes` of points: each point within them through the one whose mode ends it, each mode a
    // curve or an end, a loop to one of its points before it; at most `room` points (a track's room, ~0u for a bank's).
    const char* envelope(const u8* pPoints, u64 bytes, u64 offset, u32 room);
    // An NBNK: its tables, each program's, key's and percussion's ranges within the next table, each oscillator's envelopes.
    const char* bank(const BankFile* pFile, u64 bytes);
    // An NWBK's tables and names (WaveBank::setup checks the groups' waves).
    const char* waveBank(const WaveBankFile* pFile, u64 bytes);
    // An NSND's tables, each section's groups, each group's items, each name and each part's bytes within the file.
    const char* archive(const SoundArchiveFile* pFile, u64 bytes);
    // An NSTR: 1 to StreamFile::cChannels channels whose samples are within the file, the loop within the samples.
    const char* stream(const void* pData, u64 bytes);
    // An NMES: its entries and data within the file, each entry's start within the data.
    const char* meProgram(const MeProgramFile* pFile, u64 bytes);
    // The most call and loop entries any track of a whole NMES's phrases holds at once, counted from the program: what
    // the cook writes as each phrase's mStackBound, which is 0 in every game file of 2.0.0. `pRoom`: meStackRoomWords words
    // for it to work in.
    u32 meStackNeed(const MeProgramFile* pFile, u32* pRoom);
    u32 meStackRoomWords(const MeProgramFile* pFile);
    // A table of named records as native_data.rs named_records cooks it (the Me table, the speaker's table): its count, then
    // the record and name-offset tables' offsets; each record of `recordBytes`, each name ended within the file.
    const char* namedRecords(const void* pFile, u64 bytes, u32 recordBytes);
    // The speaker's waves as native_data.rs speaker cooks them: the wave count, an offset per wave, each wave's header and
    // samples within the file, its loop within its samples.
    const char* speakerWaves(const void* pFile, u64 bytes);
}  // namespace SoundDataCheck
