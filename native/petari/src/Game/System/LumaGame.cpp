#include "Game/System/LumaGameMore.hpp"
#include "Game/System/ModGalaxyChunk.hpp"
#include "Game/System/LumaGame.hpp"

#include "Game/Player/MarioConst.hpp"
#include "Game/System/GalaxyCometScheduler.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/System/NebulaDataTables.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/System/NebulaTextReplace.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include <luma.h>
#include <luma_game.h>
#include <luma_service_provider.h>
#include <nebula_format.h>
#include <nebula_utf8.h>
#include <cmath>
#include <cstring>

// The game service (luma_game.h). Game thread throughout. It sets what the old mod API's rows set (NebulaMods: added
// galaxies and their hungry Lumas, progression rows, object swaps, a dome's schedule for GalaxyCometScheduler, a comet
// mission's time limit; MarioConst's tables), so a converted mod's pre_standard rows and a mod's own calls land in the
// same place. Nothing is kept here past a call; the text replacements are NebulaTextReplace's, a mod's own until it is
// gone.

// The sizes luma_game.h states for 1.0: a mod built against it passes these, so they never change within 1.x.
static_assert(sizeof(LumaGameComet) == 72, "LumaGameComet 1.0 is 72 bytes");
static_assert(sizeof(LumaGameGalaxy) == 352, "LumaGameGalaxy 1.0 is 352 bytes");
static_assert(sizeof(LumaGameFlag) == 208, "LumaGameFlag 1.0 is 208 bytes");
static_assert(sizeof(LumaGameTextOptions) == 8, "LumaGameTextOptions 1.1 is 8 bytes");
static_assert(LUMA_GAME_TEXT_BYTES_MOST < TextReplaceMatch::cWordMost, "a word fits a rule");

namespace luma {
    namespace game {
        namespace {
            const LumaServiceKernel* sKernel = nullptr;
            // set_comet_schedule's comets as read (the game thread's alone; past the module's 4 KiB frame on its stack).
            LumaGameComet sComets[LUMA_GAME_COMETS_MOST];
            const char* sGalaxies[LUMA_GAME_COMETS_MOST];
            int32_t sCoins[LUMA_GAME_COMETS_MOST];

            // The report rows of the service's block (720 to 739).
            const u32 kTooLate = 720u;
            const u32 kNoGalaxy = 721u;
            const u32 kDomeGap = 722u;
            const u32 kNoScenario = 723u;
            const u32 kNameTaken = 724u;

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0, const char* pArg1) {
                const char* args[2] = {pArg0, pArg1};
                u32 count = 0;
                while (count < 2 && args[count] != nullptr) {
                    count++;
                }
                sKernel->report(pMod, pWhere, code, args, count);
            }

            s32 enter(const LumaMod* pMod, const char* pWhere) {
                if (pMod == nullptr || sKernel->mod_id(pMod) == nullptr) {
                    sKernel->unknown_mod(pWhere);
                    return LUMA_E_ARGUMENT;
                }
                if (sKernel->mod_live(pMod) == 0) {
                    return LUMA_E_CANCELLED;
                }
                if (sKernel->game_thread() == 0) {
                    report(pMod, pWhere, 100u, nullptr, nullptr);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pName) {
                report(pMod, pWhere, 101u, pName, nullptr);
                return LUMA_E_ARGUMENT;
            }

            // The mod's text into out (cap bytes): false when it is null, unreadable or too long.
            bool textIn(const LumaMod* pMod, const char* pText, char* pOut, u32 cap) {
                return pText != nullptr && sKernel->copy_text(pMod, pText, pOut, cap, nullptr) == LUMA_OK;
            }

            // A galaxy of the game or of a mod: its scenario archive is in the store (as the old API's add_galaxy asks
            // of a new galaxy). The store is open before any mod starts, unlike the game's scene and its scenario
            // parser, so this answers the same in the mod's start and later.
            bool isGalaxy(const char* pName) {
                MR::FormattedName scenarioFile;
                MR::makeScenarioArchiveFileName(scenarioFile, pName);
                return GameAssets::find(scenarioFile.c_str()) >= 0;
            }

            // Whether the mods' start is over: the host applies the rows and starts each mod before the game builds
            // its progression and its tables (the comet scheduler is the first made; the galaxy table is read later,
            // but a table read early must not miss a galaxy added after it).
            bool startOver() {
                return GalaxyCometScheduler::isMade() || NebulaDataTables::isGalaxyInfoTableMade();
            }

            s32 tooLate(const LumaMod* pMod, const char* pWhere) {
                report(pMod, pWhere, kTooLate, nullptr, nullptr);
                return LUMA_E_STATE;
            }

            // A struct the mod passes, read whole after its size is checked against 1.0's.
            template < typename T >
            s32 structIn(const LumaMod* pMod, const char* pWhere, const char* pType, const T* pFrom, T* pOut) {
                u32 size = 0;
                if (pFrom == nullptr) {
                    return badArgument(pMod, pWhere, pType);
                }
                if (luma_struct_size(sKernel, pMod, pFrom, &size) != LUMA_OK || size < sizeof(T)) {
                    char foundText[16];
                    char expectedText[16];
                    nebula_snprintf(foundText, sizeof(foundText), "%u", size);
                    nebula_snprintf(expectedText, sizeof(expectedText), "%u", static_cast< u32 >(sizeof(T)));
                    const char* args[3] = {pType, foundText, expectedText};
                    sKernel->report(pMod, pWhere, 103u, args, 3);
                    return LUMA_E_ARGUMENT;
                }
                if (sKernel->copy_in(pMod, pOut, pFrom, sizeof(T)) != LUMA_OK) {
                    return badArgument(pMod, pWhere, pType);
                }
                return LUMA_OK;
            }

            // A fixed text field ended inside its room: false when it fills it (too long to be a name).
            template < size_t N >
            bool ended(const char (&rText)[N]) {
                for (size_t i = 0; i < N; i++) {
                    if (rText[i] == 0) {
                        return true;
                    }
                }
                return false;
            }

            // A text field as the old API takes it: null for "".
            template < size_t N >
            const char* orNull(const char (&rText)[N]) {
                return rText[0] != 0 ? rText : nullptr;
            }

            int32_t svcAddGalaxy(const LumaMod* pMod, const LumaGameGalaxy* pGalaxy) {
                const char* const pWhere = "game.add_galaxy";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (startOver()) {
                    return tooLate(pMod, pWhere);
                }
                LumaGameGalaxy galaxy;
                if (const s32 status = structIn(pMod, pWhere, "LumaGameGalaxy", pGalaxy, &galaxy); status != LUMA_OK) {
                    return status;
                }
                if (!ended(galaxy.name) || galaxy.name[0] == 0) {
                    return badArgument(pMod, pWhere, "name");
                }
                if (!ended(galaxy.map_pane) || !ended(galaxy.open_conditions[0]) || !ended(galaxy.open_conditions[1]) ||
                    !ended(galaxy.open_conditions[2])) {
                    return badArgument(pMod, pWhere, "galaxy");
                }
                if (galaxy.stars_to_open > 255u) {
                    return badArgument(pMod, pWhere, "stars_to_open");
                }
                if (galaxy.dome > LUMA_GAME_DOMES_MOST) {
                    return badArgument(pMod, pWhere, "dome");
                }
                if (galaxy.has_map_position > 1u || !std::isfinite(galaxy.map_position[0]) || !std::isfinite(galaxy.map_position[1])) {
                    return badArgument(pMod, pWhere, "map_position");
                }
                const bool hungry = galaxy.hungry_slot != -1;
                if (hungry && (galaxy.hungry_slot < 0 || galaxy.hungry_slot > 200 || galaxy.hungry_star_bits == 0u || galaxy.hungry_star_bits > 32767u)) {
                    return badArgument(pMod, pWhere, "hungry_slot");
                }
                // Each name checked before anything is added, so a refusal leaves nothing behind.
                char luma[sizeof("StarPiece") + sizeof(galaxy.name)];
                nebula_snprintf(luma, sizeof(luma), "StarPiece%s", galaxy.name);
                if (!GameEventFlagTable::isNameFree(galaxy.name) || (hungry && !GameEventFlagTable::isNameFree(luma))) {
                    report(pMod, pWhere, kNameTaken, hungry && GameEventFlagTable::isNameFree(galaxy.name) ? luma : galaxy.name, nullptr);
                    return LUMA_E_EXISTS;
                }
                NebulaGalaxy row = {};
                row.size = sizeof(NebulaGalaxy);
                row.name = galaxy.name;
                row.map_pane = orNull(galaxy.map_pane);
                for (int i = 0; i < 3; i++) {
                    row.open_condition[i] = orNull(galaxy.open_conditions[i]);
                }
                row.stars_to_open = static_cast< int32_t >(galaxy.stars_to_open);
                row.dome = static_cast< int32_t >(galaxy.dome);
                row.has_map_position = static_cast< int32_t >(galaxy.has_map_position);
                row.map_position[0] = galaxy.map_position[0];
                row.map_position[1] = galaxy.map_position[1];
                const int32_t added = NebulaMods::addGalaxy(&row);
                if (added == -2) {
                    report(pMod, pWhere, kNoScenario, galaxy.name, nullptr);
                    return LUMA_E_NOT_FOUND;
                }
                if (added != 0) {
                    return badArgument(pMod, pWhere, "galaxy");
                }
                // Whose the save's entries of the galaxy are, once the mod is gone (REMOVED MODS, FORGET).
                ModGalaxies::add(galaxy.name, sKernel->mod_id(pMod));
                // Its name was free and is the galaxy's own: the Luma's row cannot clash now.
                if (hungry) {
                    (void)NebulaMods::addHungryLuma(galaxy.name, galaxy.hungry_slot, static_cast< int32_t >(galaxy.hungry_star_bits));
                }
                return LUMA_OK;
            }

            int32_t svcSetEventFlag(const LumaMod* pMod, const LumaGameFlag* pFlag) {
                const char* const pWhere = "game.set_event_flag";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (startOver()) {
                    return tooLate(pMod, pWhere);
                }
                LumaGameFlag flag;
                if (const s32 status = structIn(pMod, pWhere, "LumaGameFlag", pFlag, &flag); status != LUMA_OK) {
                    return status;
                }
                if (!ended(flag.name) || flag.name[0] == 0) {
                    return badArgument(pMod, pWhere, "name");
                }
                if (flag.kind < LUMA_GAME_FLAG_STARS || flag.kind > LUMA_GAME_FLAG_STORY_SYNC) {
                    return badArgument(pMod, pWhere, "kind");
                }
                if (flag.a > 65535u || flag.b > 65535u) {
                    return badArgument(pMod, pWhere, flag.a > 65535u ? "a" : "b");
                }
                if (!ended(flag.first) || !ended(flag.second)) {
                    return badArgument(pMod, pWhere, !ended(flag.first) ? "first" : "second");
                }
                return NebulaMods::setEventFlag(flag.name, static_cast< int32_t >(flag.kind), static_cast< int32_t >(flag.a),
                                                static_cast< int32_t >(flag.b), orNull(flag.first), orNull(flag.second)) == 0
                           ? LUMA_OK
                           : badArgument(pMod, pWhere, "flag");
            }

            int32_t svcSetObjectChange(const LumaMod* pMod, uint32_t where, const char* pObject, const char* pBecomes) {
                const char* const pWhere = "game.set_object_change";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (startOver()) {
                    return tooLate(pMod, pWhere);
                }
                if (where > LUMA_GAME_OBJECTS_TREASURE_BOX) {
                    return badArgument(pMod, pWhere, "where");
                }
                char object[96];
                if (!textIn(pMod, pObject, object, sizeof(object)) || object[0] == 0) {
                    return badArgument(pMod, pWhere, "object");
                }
                char becomes[96] = {};
                if (pBecomes != nullptr && !textIn(pMod, pBecomes, becomes, sizeof(becomes))) {
                    return badArgument(pMod, pWhere, "becomes");
                }
                return NebulaMods::setObjectChange(static_cast< int32_t >(where), object, orNull(becomes), pMod) == 0
                           ? LUMA_OK
                           : badArgument(pMod, pWhere, "object");
            }

            int32_t svcSetCometSchedule(const LumaMod* pMod, uint32_t dome, const LumaGameComet* pComets, uint32_t count) {
                const char* const pWhere = "game.set_comet_schedule";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (dome == 0 || dome > LUMA_GAME_DOMES_MOST) {
                    return badArgument(pMod, pWhere, "dome");
                }
                if (count == 0 || count > LUMA_GAME_COMETS_MOST) {
                    return badArgument(pMod, pWhere, "count");
                }
                if (pComets == nullptr) {
                    return badArgument(pMod, pWhere, "comets");
                }
                if (startOver()) {
                    return tooLate(pMod, pWhere);
                }
                if (dome > 7 && !GalaxyCometScheduler::hasTimePaper(static_cast< s32 >(dome) - 2)) {
                    char domeText[16];
                    nebula_snprintf(domeText, sizeof(domeText), "%u", dome);
                    report(pMod, pWhere, kDomeGap, domeText, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                // Each comet's size is the first's: the array is of one build.
                u32 size = 0;
                if (const s32 status = structIn(pMod, pWhere, "LumaGameComet", pComets, &sComets[0]); status != LUMA_OK) {
                    return status;
                }
                (void)luma_struct_size(sKernel, pMod, pComets, &size);
                // Each comet read whole first: nothing is set unless every one is good.
                LumaGameComet* const comets = sComets;
                const char** const galaxies = sGalaxies;
                int32_t* const coins = sCoins;
                const u8* const pBytes = reinterpret_cast< const u8* >(pComets);
                for (u32 i = 0; i < count; i++) {
                    LumaGameComet& rComet = comets[i];
                    if (sKernel->copy_in(pMod, &rComet, pBytes + static_cast< u64 >(i) * size, sizeof(LumaGameComet)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "comets");
                    }
                    rComet.galaxy[sizeof(rComet.galaxy) - 1] = 0;
                    if (rComet.galaxy[0] == 0 || rComet.purple_coins > 1u) {
                        return badArgument(pMod, pWhere, "comets");
                    }
                    if (!isGalaxy(rComet.galaxy)) {
                        report(pMod, pWhere, kNoGalaxy, rComet.galaxy, nullptr);
                        return LUMA_E_NOT_FOUND;
                    }
                    galaxies[i] = rComet.galaxy;
                    coins[i] = rComet.purple_coins != 0u ? GalaxyCometCategory_Coin100 : GalaxyCometCategory_Normal;
                }
                return NebulaMods::setCometSchedule(static_cast< int32_t >(dome), galaxies, coins, static_cast< int32_t >(count)) == 0
                           ? LUMA_OK
                           : badArgument(pMod, pWhere, "comets");
            }

            int32_t svcSetCometTimeLimit(const LumaMod* pMod, const char* pGalaxy, uint32_t mission, uint32_t seconds) {
                const char* const pWhere = "game.set_comet_time_limit";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char galaxy[64];
                if (!textIn(pMod, pGalaxy, galaxy, sizeof(galaxy)) || galaxy[0] == 0) {
                    return badArgument(pMod, pWhere, "galaxy");
                }
                if (mission == 0 || mission > 8) {
                    return badArgument(pMod, pWhere, "mission");
                }
                if (seconds == 0 || seconds > 3600) {
                    return badArgument(pMod, pWhere, "seconds");
                }
                return NebulaMods::setCometTimeLimit(galaxy, static_cast< int32_t >(mission), static_cast< int32_t >(seconds)) == 0
                           ? LUMA_OK
                           : badArgument(pMod, pWhere, "galaxy");
            }

            // The constant's name and character, read and checked; LUMA_OK with name.
            s32 constantIn(const LumaMod* pMod, const char* pWhere, uint32_t character, const char* pName, char* pOut, u32 cap) {
                if (character > 1u) {
                    return badArgument(pMod, pWhere, "character");
                }
                if (!textIn(pMod, pName, pOut, cap) || pOut[0] == 0) {
                    return badArgument(pMod, pWhere, "name");
                }
                return LUMA_OK;
            }

            int32_t svcSetPlayerConstant(const LumaMod* pMod, uint32_t character, const char* pName, uint32_t index, float value) {
                const char* const pWhere = "game.set_player_constant";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char name[96];
                if (const s32 status = constantIn(pMod, pWhere, character, pName, name, sizeof(name)); status != LUMA_OK) {
                    return status;
                }
                if (!std::isfinite(value)) {
                    return badArgument(pMod, pWhere, "value");
                }
                if (index > 0x7FFFFFFFu || !hasMarioConstant(name, static_cast< s32 >(index))) {
                    return LUMA_E_NOT_FOUND;
                }
                return setMarioConstant(static_cast< s32 >(character), name, static_cast< s32 >(index), value) ? LUMA_OK : LUMA_E_NOT_FOUND;
            }

            int32_t svcPlayerConstant(const LumaMod* pMod, uint32_t character, const char* pName, uint32_t index, float* pOut) {
                const char* const pWhere = "game.player_constant";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char name[96];
                if (const s32 status = constantIn(pMod, pWhere, character, pName, name, sizeof(name)); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (index > 0x7FFFFFFFu || !hasMarioConstant(name, static_cast< s32 >(index))) {
                    return LUMA_E_NOT_FOUND;
                }
                const float value = getMarioConstant(static_cast< s32 >(character), name, static_cast< s32 >(index));
                return luma_value_out(sKernel, pMod, pOut, value) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            // A target or replacement as the mod gave it, as code points: false for one the service refuses (unreadable,
            // too long, a control character, "" unless allowed).
            bool wordIn(const LumaMod* pMod, const char* pText, char32_t (&rOut)[TextReplaceMatch::cWordMost], u32* pNum, bool empty) {
                // copy_text refuses a text of cap - 1 bytes or more, so one byte past the longest and its end.
                char text[LUMA_GAME_TEXT_BYTES_MOST + 2];
                *pNum = 0;
                if (!textIn(pMod, pText, text, sizeof(text)) || strlen(text) > LUMA_GAME_TEXT_BYTES_MOST) {
                    return false;
                }
                const u8* p = reinterpret_cast< const u8* >(text);
                const u8* const pEnd = p + strlen(text);
                while (p < pEnd) {
                    const u32 code = nebula_utf8::next(p, pEnd);
                    if (code < 0x20u || code == 0x7Fu) {
                        return false;
                    }
                    rOut[(*pNum)++] = static_cast< char32_t >(code);
                }
                return empty || *pNum != 0;
            }

            s32 tooMany(const LumaMod* pMod, const char* pWhere) {
                char most[16];
                const u32 mine = NebulaTextReplace::count(pMod);
                nebula_snprintf(most, sizeof(most), "%u",
                                mine >= LUMA_GAME_TEXT_REPLACEMENTS_MOST ? static_cast< u32 >(LUMA_GAME_TEXT_REPLACEMENTS_MOST)
                                                                         : NebulaTextReplace::cRulesMost);
                report(pMod, pWhere, 104u, most, nullptr);
                return LUMA_E_LIMIT;
            }

            // A rule as add_text_replacement reads it (static: the game thread's alone, and past the stack's frame).
            TextReplaceMatch::Rule sRule;

            int32_t svcAddTextReplacement(const LumaMod* pMod, const char* pTarget, const char* pReplacement,
                                          const LumaGameTextOptions* pOptions, LumaGameTextReplacement* pOut) {
                const char* const pWhere = "game.add_text_replacement";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_value_out(sKernel, pMod, pOut, LumaGameTextReplacement{0}) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                u32 flags = 0;
                if (pOptions != nullptr) {
                    LumaGameTextOptions options;
                    if (const s32 status = structIn(pMod, pWhere, "LumaGameTextOptions", pOptions, &options); status != LUMA_OK) {
                        return status;
                    }
                    flags = options.flags;
                }
                if ((flags & ~static_cast< u32 >(LUMA_GAME_TEXT_MATCH_CASE | LUMA_GAME_TEXT_ANY_PART)) != 0) {
                    return badArgument(pMod, pWhere, "options");
                }
                sRule = {};
                sRule.mFlags = ((flags & LUMA_GAME_TEXT_MATCH_CASE) != 0 ? TextReplaceMatch::Rule_MatchCase : 0) |
                               ((flags & LUMA_GAME_TEXT_ANY_PART) != 0 ? TextReplaceMatch::Rule_AnyPart : 0);
                if (!wordIn(pMod, pTarget, sRule.mTarget, &sRule.mTargetNum, false)) {
                    return badArgument(pMod, pWhere, "target");
                }
                if (!wordIn(pMod, pReplacement, sRule.mText, &sRule.mTextNum, false)) {
                    return badArgument(pMod, pWhere, "replacement");
                }
                if (NebulaTextReplace::count(pMod) >= LUMA_GAME_TEXT_REPLACEMENTS_MOST) {
                    return tooMany(pMod, pWhere);
                }
                const u64 handle = NebulaTextReplace::add(pMod, sKernel->mod_order(pMod), sRule);
                if (handle == 0) {
                    return tooMany(pMod, pWhere);
                }
                return luma_value_out(sKernel, pMod, pOut, static_cast< LumaGameTextReplacement >(handle)) == LUMA_OK
                           ? LUMA_OK
                           : badArgument(pMod, pWhere, "out");
            }

            int32_t svcRemoveTextReplacement(const LumaMod* pMod, LumaGameTextReplacement replacement) {
                const char* const pWhere = "game.remove_text_replacement";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (!NebulaTextReplace::remove(pMod, replacement)) {
                    report(pMod, pWhere, 102u, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                return LUMA_OK;
            }

            int32_t svcSetPlayerNameReplacement(const LumaMod* pMod, const char* pReplacement) {
                const char* const pWhere = "game.set_player_name_replacement";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char32_t name[TextReplaceMatch::cWordMost];
                u32 num = 0;
                if (pReplacement != nullptr && !wordIn(pMod, pReplacement, name, &num, true)) {
                    return badArgument(pMod, pWhere, "replacement");
                }
                // A name the mod has set already is changed in its place; a first one counts as one more.
                if (num != 0 && !NebulaTextReplace::hasPlayerName(pMod) &&
                    NebulaTextReplace::count(pMod) >= LUMA_GAME_TEXT_REPLACEMENTS_MOST) {
                    return tooMany(pMod, pWhere);
                }
                return NebulaTextReplace::setPlayerName(pMod, sKernel->mod_order(pMod), name, num) ? LUMA_OK : tooMany(pMod, pWhere);
            }

            void modGone(void*, const LumaMod* pMod) {
                NebulaTextReplace::removeOwner(pMod);
                luma::game::modGone(pMod);
            }

            const LumaGameService cTable = {
                {sizeof(LumaGameService), LUMA_GAME_MAJOR, LUMA_GAME_MINOR},
                svcAddGalaxy,
                svcSetEventFlag,
                svcSetObjectChange,
                svcSetCometSchedule,
                svcSetCometTimeLimit,
                svcSetPlayerConstant,
                svcPlayerConstant,
                svcAddTextReplacement,
                svcRemoveTextReplacement,
                svcSetPlayerNameReplacement,
                more::changeObject,
                more::objectChange,
                more::changeEventFlag,
                more::eventFlag,
                more::changeCometSchedule,
                more::cometSchedule,
                more::progress,
                more::powerStar,
                more::setPowerStar,
                more::setGrandStar,
                more::setGreenStar,
                more::setOpenDomes,
                more::storyFlag,
                more::setStoryFlag,
                more::setLuigiUnlocked,
                more::warp,
                more::seedRandom,
                more::randomState,
                more::addCollider,
                more::moveCollider,
                more::removeCollider,
            };

            const LumaServiceRow cRows[] = {
                {kTooLate, "Game.TooLate", {"where", nullptr, nullptr, nullptr}},
                {kNoGalaxy, "Game.NoGalaxy", {"where", "galaxy", nullptr, nullptr}},
                {kDomeGap, "Game.DomeGap", {"where", "dome", nullptr, nullptr}},
                {kNoScenario, "Game.NoScenario", {"where", "galaxy", nullptr, nullptr}},
                {kNameTaken, "Game.NameTaken", {"where", "name", nullptr, nullptr}},
                {725u, "Game.SaveDenied", {"where", nullptr, nullptr, nullptr}},
            };

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
                luma::game::setKernel(pKernel);
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_GAME_NAME,
                &cTable.base,
                nullptr,
                cRows,
                static_cast< uint32_t >(sizeof(cRows) / sizeof(cRows[0])),
                nullptr,
                nullptr,
                modGone,
                nullptr,
                registered,
            };
        }  // namespace

        const LumaServiceProvider* provider() { return &cProvider; }
    }
}
