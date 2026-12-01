#pragma once

#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/NameIndex.hpp"
#include "Game/Sound/Sound.hpp"

class SoundNameTable;

// The game's sound names to their ids, from the sound name table.
class AudSoundNameConverter : public AudSingletonHolder< AudSoundNameConverter > {
public:
    AudSoundNameConverter();

    SoundID getSoundID(const char*) const;
    // The game's own sound of that name (no mod's): false when it has none.
    bool findGameSound(const char* pName, SoundID* pId) const;
    // The game's name of a sound, null when the name table has none.
    static const char* nameOf(SoundID id);
    void init();

    MR::NameIndex mIndex;  // a name to its place in mIds
    SoundID* mIds = nullptr;
};
