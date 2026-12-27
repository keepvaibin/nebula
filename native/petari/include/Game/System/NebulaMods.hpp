#pragma once

#include <nebula_mod_api.h>
#include <nebula_game_api.h>
#include "Game/Sound/Sound.hpp"
#include "Game/Util/TextRuns.hpp"

class LiveActor;
struct LumaMod;

// The game's side of the mods' rows (nebula_mod_api.h). An event nothing waits for is one load and one branch.
namespace NebulaMods {
    // An event the host's rows wait for (an achievement's) or a mod watches (the events service): raised.
    extern bool sWanted[NEBULA_MOD_EVENT_COUNT];
    // The events service (LumaEvents.cpp), game thread: whether some mod watches `event` now.
    void setWatched(u32 event, bool watched);
    // Whether any mod has rows: a scene then makes what it otherwise only makes when its story needs it.
    bool hasCode();

    // The event to the host's rows that wait for it, then to the mods that watch it (at the next frame's start).
    void dispatch(NebulaModEvent event, s32 value, void* pActor, const char* pName);
    // A sound effect's name by its number (NEBULA_MOD_EVENT_SOUND_START), or null.
    const char* soundName(SoundID id);

    inline void fire(NebulaModEvent event, s32 value = 0, void* pActor = nullptr, const char* pName = nullptr) {
        if (sWanted[event]) {
            dispatch(event, value, pActor, pName);
        }
    }

    // Each frame of a stage (GameScene::update), before its objects move: the player's spin, jump and landing, then
    // NEBULA_MOD_EVENT_STAGE_FRAME, for what waits for them (an achievement's "event"). Nothing when none does.
    void stageFrame();

    // Power-ups mods add. Numbers from here on are theirs; a mode below is the game's and these do nothing.
    const u16 cFirstPowerUp = 32;
    // How long it lasts, once started on the player.
    s32 powerUpStart(u16 mode, LiveActor* pPlayer);
    void powerUpEnd(u16 mode, LiveActor* pPlayer);
    s32 powerUpCount();
    const char* powerUpModel(s32 index);
    // The game's power-up a mode looks like: itself, if it's the game's.
    u16 powerUpLook(u16 mode);
    // A mod's power-up: whether `mode` is one, and the game's form the player is in under it (what he can do).
    bool isPowerUp(u16 mode);
    u16 powerUpActsLike(u16 mode);
    // The frame of Mario.arc's ColorChange the player wears in mode (a game's or a mod's power-up).
    u32 powerUpColorFrame(u16 mode);
    // A mod's words for a message, a text in runs: none (TextRuns::isNone) if no mod has any. ppLike, if given: the game
    // message whose talk a new line takes (nullptr: none named).
    TextRuns text(const char* pId, const char** ppLike = nullptr);
    // What a hungry Luma of this slot costs, if a mod says: -1 otherwise.
    s32 hungryLumaPrice(s32 slot);
    s32 hungryLumaSlots();

    // Tracks mods add, streams with waves from here on (past the disc's 16 bits; P-192: once 0x4000, inside them): no row
    // in the game's tables. Anonymous where there's no such track.
    const u32 cFirstTrackWave = 0x80000000u;
    SoundID trackId(const char* pName);
    s32 trackFile(u32 wave);
    SoundID stageTrack(const char* pStage, s32 scenario);
    SoundID areaTrack(const char* pStage, s32 area);

    // A galaxy whose icon has no pane in the map's layout: the pane to make, under `pParent`.
    bool mapSpot(const char* pGalaxy, f32* pX, f32* pY, s32* pDome);

    // What a mod has made of an object of the game's, where `where` (NEBULA_OBJECTS_*) is: its own name unchanged, another's, or null: gone.
    // *ppOwner (when asked): the mod that says so, null when it is not known (a mod of the old API) or none does.
    const char* objectBecomes(s32 where, const char* pName, const LumaMod** ppOwner = nullptr);
    // Steps of play, from what mods say of a comet mission; 0: they say nothing.
    u32 cometTimeLimit(const char* pGalaxy, s32 mission);
    // The old mod API's set_comet_schedule and set_comet_time_limit, for the game service (LumaGame.cpp): the same
    // rows, so a converted mod's pre_standard rows and a mod's own calls land in one place. 0, or -1 for an argument
    // they do not take.
    int32_t setCometSchedule(int32_t dome, const char* const* ppGalaxies, const int32_t* pCoins, int32_t count);
    int32_t setCometTimeLimit(const char* pGalaxy, int32_t mission, int32_t seconds);
    // The old mod API's add_galaxy, add_hungry_luma, set_event_flag and set_object_change, as above (add_galaxy: -2 for
    // no scenario archive).
    int32_t addGalaxy(const NebulaGalaxy* pGalaxy);
    int32_t addHungryLuma(const char* pGalaxy, int32_t slot, int32_t starBits);
    int32_t setEventFlag(const char* pName, int32_t kind, int32_t a, int32_t b, const char* pFirst, const char* pSecond);
    int32_t setObjectChange(int32_t where, const char* pObject, const char* pBecomes, const LumaMod* pOwner);
    // The journey, if a mod says: the stage named, or the game's own.
    const char* firstStage();
    s32 firstMission();
    const char* hubStage();
    bool noStoryScenes();
    // The mods' player animations (add_player_animation), each name once (the last added), for the player's tables;
    // taken the first time the player is built: none are added after.
    struct PlayerAnimation {
        const char* mName;
        const char* mFile;
        f32 mRate;
        u32 mBlendFrames;  // 0: the game's
    };
    s32 takePlayerAnimations(const PlayerAnimation** ppAnimations);
    // A sound a mod plays from a file, by its name: -1 for none.
    extern bool sHasSoundEffects;
    SoundID soundEffectSlow(const char* pName);
    // The sound to start for id: a mod's in place of a game sound it replaced (by name, wherever the game plays it, by name
    // or by number, as the player's voices are), with one for Luigi ("<name>@luigi") while he plays; else id.
    SoundID soundFor(SoundID id, bool luigi);
    // A stage asked about by its name. 1: a mod says this stage plays by that one's rules. 0: it says it doesn't. -1: nothing said.
    extern bool sHasStageRules;
    s32 stageRuleSlow(const char* pStage, const char* pAskedName);
    inline s32 stageRule(const char* pStage, const char* pAskedName) {
        return sHasStageRules ? stageRuleSlow(pStage, pAskedName) : -1;
    }
    // With a mod on: an object a level places whose mod-made class names an archive the store lacks. It's left out and
    // the log says so, not a stop. The game's own archives are in every store (a mod store lies over the base).
    bool isMissingFiles(const char* pName);
    // A name a level places that a mod has made as another of the game's objects: that object's name. The name itself otherwise.
    const char* objectLike(const char* pName);
    // What a model named by an object of that class comes from.
    const char* modelFor(const char* pObjectName, const char* pModelName);
    // The archive of the model named `pResName` in an object of that class's archive: the class's archive when its model
    // is that one (a mod's "<id>:<path>" holds <leaf>.bmd), else the name itself.
    const char* archiveOf(const char* pObjectName, const char* pResName);
}  // namespace NebulaMods
