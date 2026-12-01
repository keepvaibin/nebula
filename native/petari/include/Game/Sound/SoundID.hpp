#pragma once

#include <nebula_types.h>

// A sound's number: its section (effect, sequence, stream; 8 bits), group (an effect's category; 24 bits) and wave
// (32 bits), 0xSSGGGGGGWWWWWWWW. P-192: the disc packs them 0xSSGGWWWW (8, 8 and 16 bits), so an added group past 255
// or wave past 65,535 had no number; a disc number (the game's constants, the cooked tables) converts from that form.
class SoundID {
public:
    enum SoundType {
        SOUND_SE = 0,
        SOUND_SEQ = 1,
        SOUND_STREAM = 2,
    };

    static const u64 cAnonymous = ~0ull;
    static const u32 cGroupMax = 0xFFFFFF;

    constexpr SoundID() : mValue(cAnonymous) {
    }

    // The disc's 0xSSGGWWWW; its all-ones is anonymous.
    constexpr SoundID(u32 packed)
        : mValue(packed == 0xffffffffu ? cAnonymous : make(packed >> 24, (packed >> 16) & 0xFF, packed & 0xFFFF)) {
    }

    constexpr SoundID(u32 sectionID, u32 groupID, u32 waveID) : mValue(make(sectionID, groupID, waveID)) {
    }

    static SoundID fromValue(u64 value) {
        SoundID id;
        id.mValue = value;
        return id;
    }

    u64 value() const {
        return mValue;
    }

    // The disc's form, when the number has one (section, group and wave each in its old width); else false.
    bool toPacked(u32* pPacked) const {
        if (isAnonymous()) {
            *pPacked = 0xffffffffu;
            return true;
        }
        if (getGroupID() > 0xFF || getWaveID() > 0xFFFF) {
            return false;
        }
        *pPacked = getSectionID() << 24 | getGroupID() << 16 | getWaveID();
        return true;
    }

    // The disc's form for a switch over the game's constants (each one of them): all ones, which no case is, for a number
    // the disc's form cannot hold.
    u32 disc() const {
        u32 packed;
        return toPacked(&packed) ? packed : 0xffffffffu;
    }

    bool operator==(const SoundID& rOther) const {
        return mValue == rOther.mValue;
    }

    bool operator!=(const SoundID& rOther) const {
        return mValue != rOther.mValue;
    }

    bool isAnonymous() const {
        return mValue == cAnonymous;
    }

    void setAnonymous() {
        mValue = cAnonymous;
    }

    u32 getSectionID() const {
        return static_cast< u32 >(mValue >> 56);
    }

    u32 getGroupID() const {
        return static_cast< u32 >(mValue >> 32) & cGroupMax;
    }

    u32 getWaveID() const {
        return static_cast< u32 >(mValue);
    }

private:
    static constexpr u64 make(u32 sectionID, u32 groupID, u32 waveID) {
        return static_cast< u64 >(sectionID & 0xFF) << 56 | static_cast< u64 >(groupID & cGroupMax) << 32 | waveID;
    }

    u64 mValue;
};
