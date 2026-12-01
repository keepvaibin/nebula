#include "Game/AudioLib/AudSoundNameConverter.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/Sound/SoundTable.hpp"
#include <nebula_module.h>

namespace {
    // The prefixes of the game's sound categories: sound effects ("SE_" then two letters), then the other kinds.
    const char* const cSeCategoryPrefix[] = {"SY", "PV", "PM", "BV", "BM", "OJ", "AT", "DM", "EV", "EM", "SV", "SM", "RS"};
    const char* const cOtherCategoryPrefix[] = {"HO", "BG", "MB", "ST"};

    bool hasPrefix(const char* pName, const char* const* pPrefixes, u32 count) {
        for (u32 i = 0; i < count; i++) {
            if (pName[0] == pPrefixes[i][0] && pName[1] == pPrefixes[i][1]) {
                return true;
            }
        }
        return false;
    }

    // A name of one of the game's categories (others are never looked up in the game's table).
    bool isGameCategory(const char* pName) {
        if (pName[0] == 'S' && pName[1] == 'E') {
            return pName[2] != '\0' && hasPrefix(pName + 3, cSeCategoryPrefix, sizeof(cSeCategoryPrefix) / sizeof(cSeCategoryPrefix[0]));
        }
        return hasPrefix(pName, cOtherCategoryPrefix, sizeof(cOtherCategoryPrefix) / sizeof(cOtherCategoryPrefix[0]));
    }
}  // namespace

AudSoundNameConverter::AudSoundNameConverter() {
    init();
}

SoundID AudSoundNameConverter::getSoundID(const char* pName) const {
    if (NebulaMods::sHasSoundEffects) {
        const SoundID modded = NebulaMods::soundEffectSlow(pName);
        if (!modded.isAnonymous()) {
            return modded;
        }
    }

    // A name of none of the game's categories isn't one of its sounds: a mod's track, or nothing.
    SoundID id;
    if (isGameCategory(pName) && findGameSound(pName, &id)) {
        return id;
    }
    return NebulaMods::trackId(pName);
}

bool AudSoundNameConverter::findGameSound(const char* pName, SoundID* pId) const {
    const u32 place = mIndex.find(pName);
    if (place == MR::NameIndex::cNoValue) {
        return false;
    }
    *pId = mIds[place];
    return true;
}

const char* AudSoundNameConverter::nameOf(SoundID id) {
    const SoundNameTable* pTable = SoundNameTable::getInstance();
    if (pTable == nullptr || id.isAnonymous()) {
        return nullptr;
    }
    const char* pName = pTable->getName(id);
    return pName[0] != '\0' ? pName : nullptr;
}

void AudSoundNameConverter::init() {
    const SoundNameTable* pTable = SoundNameTable::getInstance();
    // Counted whole (P-192: once byte and 16-bit counters, so a group past 255 or an item past 65,535 wrapped).
    u32 count = 0;
    for (u32 section = 0; section < 3; section++) {
        for (u32 group = 0; group < pTable->getNumGroups_inSection(section); group++) {
            count += pTable->getNumItems_inGroup(section, group);
        }
    }

    mIndex.reset(count);
    mIds = new SoundID[count + 1];
    u32 held = 0;
    u32 heldTwice = 0;
    for (u32 section = 0; section < 3; section++) {
        for (u32 group = 0; group < pTable->getNumGroups_inSection(section); group++) {
            for (u32 i = 0; i < pTable->getNumItems_inGroup(section, group); i++) {
                const SoundID id(section, group, i);
                if (mIndex.add(pTable->getName(id), held)) {
                    mIds[held++] = id;
                } else {
                    heldTwice++;
                }
            }
        }
    }
    if (heldTwice != 0) {
        nebula_log("sound names: %u of %u held twice (the first is used)\n", heldTwice, count);
    }
}
