#pragma once

#include "Game/Util/TextReplaceMatch.hpp"
#include "Game/Util/TextRuns.hpp"

// The mods' text replacements (LumaCore's game service, luma_game.h) and the game's messages with them applied. A
// message is matched once, at its first fetch after a change of the replacements, and its result kept; with no
// replacement a fetch costs one test. Game thread throughout.
namespace NebulaTextReplace {
    static const u32 cRulesMost = 256;  // of all mods together

    extern u32 sRuleNum;  // read by isActive alone

    inline bool isActive() {
        return sRuleNum != 0;
    }

    // A rule of pOwner at `order` (its mod's place in the Mods list, top 0): its handle, never 0 and never given twice;
    // 0 when cRulesMost stand.
    u64 add(const void* pOwner, s32 order, const TextReplaceMatch::Rule& rRule);
    // False for a handle that is not one of pOwner's standing rules.
    bool remove(const void* pOwner, u64 handle);
    // pOwner's one player-name rule, in the place its first call took; textNum 0 takes it away. False when full.
    bool setPlayerName(const void* pOwner, s32 order, const char32_t* pText, u32 textNum);
    bool hasPlayerName(const void* pOwner);
    void removeOwner(const void* pOwner);
    u32 count(const void* pOwner);

    // rText as it is shown: rText itself when no rule changes it, else the kept result, good until the next scene.
    TextRuns shown(const TextRuns& rText);
    // A scene begins: results an earlier scene's objects held and no fetch gives any more are let go.
    void beginScene();

    // While one lives, shown() gives every text as it is: for a word the game writes into the save.
    class Original {
    public:
        Original();
        ~Original();
        Original(const Original&) = delete;
        Original& operator=(const Original&) = delete;
    };
}  // namespace NebulaTextReplace
