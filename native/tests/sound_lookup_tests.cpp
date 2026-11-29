// SPDX-License-Identifier: GPL-3.0-only
// The sound lookups by map (P-223): a wave bank far larger than the disc's, its groups made live and not in a fixed random
// order, answers every id as the searches before did (the last group made live holding it, else the highest live group, its
// first wave of the id), and the static sequences' map answers as the first match of the list.
#include "Game/Sound/SoundBank.hpp"
#include "Game/Sound/SoundStaticMap.hpp"

#include <stdio.h>
#include <string.h>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, u32 at) {
        if (!ok) {
            printf("FAIL %s (%u)\n", pWhat, static_cast< unsigned >(at));
            sFailures++;
        }
    }

    u32 sSeed = 0x2545f491;
    u32 random(u32 below) {
        sSeed ^= sSeed << 13;
        sSeed ^= sSeed >> 17;
        sSeed ^= sSeed << 5;
        return sSeed % below;
    }

    const u32 cGroups = 300;
    const u32 cPerGroup = 40;
    const u32 cWaves = cGroups * cPerGroup;
    const u32 cIds = 4000;

    struct Bank {
        WaveBankFile mFile;
        WaveGroup mGroups[cGroups];
        WaveEntry mWaves[cWaves];
    };

    Bank sBank;
    s32 sCurrent[cIds];
    s32 sHolder[cIds];
    s32 sNextHolder[cWaves];
    u32 sLive[cGroups];
    const u8* sData[cGroups];
    u32 sDataBytes[cGroups];
    u8 sBytes[cGroups];

    // The searches before P-223 (SoundBank.cpp), on arrays of their own.
    struct Before {
        s32 mCurrent[cIds];
        u32 mLive[cGroups];

        void activate(u32 group) {
            mLive[group] = 1;
            const WaveGroup& rGroup = sBank.mGroups[group];
            for (u32 i = 0; i < rGroup.mCount; i++) {
                mCurrent[sBank.mWaves[rGroup.mFirst + i].mId] = static_cast< s32 >(rGroup.mFirst + i);
            }
        }

        void deactivate(u32 group) {
            if (mLive[group] == 0) {
                return;
            }
            mLive[group] = 0;
            const WaveGroup& rGroup = sBank.mGroups[group];
            for (u32 i = 0; i < rGroup.mCount; i++) {
                const u32 wave = rGroup.mFirst + i;
                const u32 id = sBank.mWaves[wave].mId;
                if (mCurrent[id] != static_cast< s32 >(wave)) {
                    continue;
                }
                mCurrent[id] = -1;
                for (u32 g = cGroups; g-- > 0;) {
                    if (mLive[g] == 0) {
                        continue;
                    }
                    for (u32 w = sBank.mGroups[g].mFirst; w < sBank.mGroups[g].mFirst + sBank.mGroups[g].mCount; w++) {
                        if (sBank.mWaves[w].mId == id) {
                            mCurrent[id] = static_cast< s32 >(w);
                            break;
                        }
                    }
                    if (mCurrent[id] >= 0) {
                        break;
                    }
                }
            }
        }
    };

    Before sBefore;

    void testWaves() {
        memset(&sBank, 0, sizeof(sBank));
        sBank.mFile.mMagic = WaveBankFile::cMagic;
        sBank.mFile.mVersion = WaveBankFile::cVersion;
        sBank.mFile.mGroupCount = cGroups;
        sBank.mFile.mWaveCount = cWaves;
        sBank.mFile.mIdCount = cIds;
        for (u32 g = 0; g < cGroups; g++) {
            sBank.mGroups[g] = {0, g * cPerGroup, cPerGroup};
            for (u32 i = 0; i < cPerGroup; i++) {
                WaveEntry& rWave = sBank.mWaves[g * cPerGroup + i];
                // A narrow range for some groups: ids in many groups and twice in one.
                rWave.mId = g % 3 == 0 ? random(64) : random(cIds);
                rWave.mGroup = g;
                rWave.mOffset = i;
            }
        }
        for (u32 i = 0; i < cIds; i++) {
            sBefore.mCurrent[i] = -1;
        }
        WaveBank bank;
        const WaveBank::Memory memory = {sCurrent, sHolder, sNextHolder, sLive, sData, sDataBytes};
        expect(bank.setup(&sBank.mFile, sizeof(sBank), memory), "the bank is set up", 0);
        for (u32 step = 0; step < 4000; step++) {
            const u32 group = random(cGroups);
            // More switched on than off at first, so many groups hold an id at once.
            if (random(step < 2000 ? 3 : 2) != 0) {
                bank.activate(group, &sBytes[group], 1);
                sBefore.activate(group);
            } else {
                bank.deactivate(group);
                sBefore.deactivate(group);
            }
            const u32 from = step % 50 == 0 ? 0 : random(cIds);
            const u32 to = step % 50 == 0 ? cIds : from + 1;
            for (u32 id = from; id < to; id++) {
                const u32* live = nullptr;
                const u8* wave = nullptr;
                const u8* end = nullptr;
                const WaveEntry* found = bank.find(id, &live, &wave, &end);
                const s32 want = sBefore.mCurrent[id];
                expect(found == (want < 0 ? nullptr : &sBank.mWaves[want]), "an id's wave", id);
                if (found != nullptr) {
                    expect(live == &sLive[found->mGroup] && wave == &sBytes[found->mGroup] + found->mOffset, "its group's data", id);
                }
            }
        }
        // A wave naming a group not its own or an id the bank does not have, and groups out of order, are refused.
        expect(bank.setup(&sBank.mFile, sizeof(sBank), memory), "the bank is set up again", 0);
        sBank.mWaves[7].mGroup = 1;
        expect(!bank.setup(&sBank.mFile, sizeof(sBank), memory), "a wave of another group is refused", 7);
        sBank.mWaves[7].mGroup = 0;
        sBank.mWaves[7].mId = cIds;
        expect(!bank.setup(&sBank.mFile, sizeof(sBank), memory), "a wave of no id is refused", 7);
        sBank.mWaves[7].mId = 0;
        sBank.mGroups[1].mFirst = 0;
        expect(!bank.setup(&sBank.mFile, sizeof(sBank), memory), "a group whose waves are not next is refused", 1);
        sBank.mGroups[1].mFirst = cPerGroup;
        sBank.mGroups[cGroups - 1].mCount = cPerGroup + 1;
        expect(!bank.setup(&sBank.mFile, sizeof(sBank), memory), "a group past the waves is refused", cGroups - 1);
        sBank.mGroups[cGroups - 1].mCount = cPerGroup - 1;
        expect(!bank.setup(&sBank.mFile, sizeof(sBank), memory), "a wave of no group is refused", cWaves - 1);
    }

    const u32 cStatics = 20000;
    SoundStatic sStatics[cStatics];
    u32 sSlots[1 << 17];

    void testStatics() {
        const u32 counts[] = {0u, 1u, 2u, 31u, 32u, 33u, cStatics};
        for (u32 count : counts) {
            for (u32 i = 0; i < count; i++) {
                // Sound ids as the game packs them (section, group, wave), some named twice.
                sStatics[i] = {(random(3) << 24) | (random(8) << 16) | random(count + 1), i, 0};
            }
            SoundStaticMap map;
            expect(SoundStaticMap::slotCount(count) <= sizeof(sSlots) / sizeof(u32), "the slots fit", count);
            map.build(sStatics, count, sSlots);
            for (u32 k = 0; k < 3000; k++) {
                const u32 id = count != 0 && k % 2 == 0 ? sStatics[random(count)].mSoundId : (random(4) << 24) | random(70000);
                const SoundStatic* want = nullptr;
                for (u32 i = 0; i < count && want == nullptr; i++) {
                    if (sStatics[i].mSoundId == id) {
                        want = &sStatics[i];
                    }
                }
                expect(map.find(id) == want, "a static by its id", id);
            }
        }
        const SoundStaticMap empty;
        expect(empty.find(1) == nullptr, "a map not built answers none", 1);
    }
}  // namespace

int main() {
    testWaves();
    testStatics();
    if (sFailures != 0) {
        printf("%d failures\n", sFailures);
        return 1;
    }
    printf("ok\n");
    return 0;
}
