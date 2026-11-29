#pragma once

#include "Game/Sound/SoundData.hpp"

// The archive's static sequences by sound id: an open-addressed table made at load, in the caller's memory, as large as the
// archive's list asks. An id the list names twice answers with the first.
class SoundStaticMap {
public:
    // The slots a list of `count` statics needs: a power of two, at most half of it used.
    static u32 slotCount(u32 count) {
        u32 slots = 2;
        while (slots / 2 < count && slots < 0x80000000u) {
            slots <<= 1;
        }
        return slots;
    }

    // `pSlots`: slotCount(count) words of the caller's.
    void build(const SoundStatic* pStatics, u32 count, u32* pSlots) {
        mStatics = pStatics;
        mSlots = pSlots;
        mMask = slotCount(count) - 1;
        for (u32 i = 0; i <= mMask; i++) {
            mSlots[i] = 0;
        }
        for (u32 i = 0; i < count; i++) {
            u32 at = home(pStatics[i].mSoundId);
            while (mSlots[at] != 0 && mStatics[mSlots[at] - 1].mSoundId != pStatics[i].mSoundId) {
                at = (at + 1) & mMask;
            }
            if (mSlots[at] == 0) {
                mSlots[at] = i + 1;
            }
        }
    }

    // The static of a sound id, or null.
    const SoundStatic* find(u32 soundId) const {
        if (mSlots == nullptr) {
            return nullptr;
        }
        for (u32 at = home(soundId); mSlots[at] != 0; at = (at + 1) & mMask) {
            if (mStatics[mSlots[at] - 1].mSoundId == soundId) {
                return &mStatics[mSlots[at] - 1];
            }
        }
        return nullptr;
    }

private:
    // Ids differ in their low bits (the wave) and in a few high ones: both reach the slot.
    u32 home(u32 soundId) const {
        const u32 mixed = soundId * 0x9e3779b1u;
        return (mixed ^ (mixed >> 16)) & mMask;
    }

    const SoundStatic* mStatics = nullptr;
    u32* mSlots = nullptr;
    u32 mMask = 0;
};
