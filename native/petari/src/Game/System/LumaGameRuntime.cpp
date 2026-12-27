#include "Game/System/LumaGameMore.hpp"

#include "Game/System/GalaxyCometScheduler.hpp"
#include "Game/System/GameDataFunction.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/GameEventFlag.hpp"
#include "Game/System/GameEventFlagChecker.hpp"
#include "Game/System/GameEventFlagStorage.hpp"
#include "Game/System/GameEventFlagTable.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemObjHolder.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/GalaxyStatusAccessor.hpp"
#include "Game/System/LumaSave.hpp"
#include "Game/System/LumaSaveSession.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include "Game/Util/PlacementId.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SequenceUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/Util/FileUtil.hpp"
#include <nebula_format.h>
#include <cstring>
#include <new>

namespace luma {
    namespace game {
        namespace more {
            const LumaServiceKernel* sKernel = nullptr;

            namespace {
                const u32 kNameRoom = 96;
                const u32 kNamesMost = 256;
                const u32 kChangesMost = 256;

                // Names a change keeps: the game may hold on to one it was given (an object made by it), so they are
                // never freed or written again.
                char sNames[kNamesMost][kNameRoom];
                u32 sNameNum = 0;

                const char* intern(const char* pName) {
                    if (pName[0] == 0) {
                        return "";
                    }
                    for (u32 i = 0; i < sNameNum; i++) {
                        if (strcmp(sNames[i], pName) == 0) {
                            return sNames[i];
                        }
                    }
                    if (sNameNum == kNamesMost) {
                        return nullptr;
                    }
                    nebula_snprintf(sNames[sNameNum], kNameRoom, "%s", pName);
                    return sNames[sNameNum++];
                }

                s32 limit(const LumaMod* pMod, const char* pWhere, const char* pMost) {
                    report(pMod, pWhere, 104u, pMost);
                    return LUMA_E_LIMIT;
                }

                // The mods' standing object changes, oldest first: the last one that covers a name wins.
                struct ObjectChange {
                    const LumaMod* mOwner;
                    u32 mWhere;
                    const char* mObject;
                    const char* mBecomes;  // "": nothing
                };
                ObjectChange sObjects[kChangesMost];
                u32 sObjectNum = 0;

                // The mods' standing row changes, oldest first, and each changed row as it was before the first.
                struct FlagChange {
                    const LumaMod* mOwner;
                    GameEventFlag mRow;
                };
                FlagChange sFlags[kChangesMost];
                u32 sFlagNum = 0;
                GameEventFlag sFlagBase[kChangesMost];
                u32 sFlagBaseNum = 0;

                // Each dome's schedule changed during play: whose, and the schedule it had before any mod's.
                struct DomeChange {
                    const LumaMod* mOwner;
                    const GalaxyCometTimePaper* mBase;
                    GalaxyCometTimePaper* mPaper;  // LUMA_GAME_COMETS_MOST + 1 entries, made at the first change
                    char (*mNames)[64];
                };
                DomeChange sDomes[LUMA_GAME_DOMES_MOST];
                LumaGameComet sComets[LUMA_GAME_COMETS_MOST];

                const GameEventFlag* lastChange(const char* pName) {
                    for (u32 i = sFlagNum; i > 0; i--) {
                        if (strcmp(sFlags[i - 1].mRow.mName, pName) == 0) {
                            return &sFlags[i - 1].mRow;
                        }
                    }
                    for (u32 i = 0; i < sFlagBaseNum; i++) {
                        if (strcmp(sFlagBase[i].mName, pName) == 0) {
                            return &sFlagBase[i];
                        }
                    }
                    return nullptr;
                }

                bool isGateKind(u32 kind) {
                    return kind == LUMA_GAME_FLAG_STARS || kind == LUMA_GAME_FLAG_GALAXY_STARS || kind == LUMA_GAME_FLAG_TWO_FLAGS;
                }

                // Whether the row `pName`, through the rows it waits for, waits for `pTarget`.
                bool waitsFor(const char* pName, const char* pTarget, u32 depth) {
                    if (pName == nullptr || pName[0] == 0) {
                        return false;
                    }
                    if (strcmp(pName, pTarget) == 0 || depth > 64u) {
                        return true;
                    }
                    const GameEventFlag* pFlag = GameEventFlagTable::findFlag(pName);
                    if (pFlag == nullptr || pFlag->mType != GameEventFlag::Type_EventFlag) {
                        return false;
                    }
                    return waitsFor(pFlag->mRequirement1, pTarget, depth + 1) || waitsFor(pFlag->mRequirement2, pTarget, depth + 1);
                }

                bool saveAllowed(const LumaMod* pMod) {
                    return luma::save::sessionOn() || sKernel->granted(pMod, "save.game") == 1;
                }

                // The file in play's data; null outside a stage.
                GameDataHolder* holder() {
                    return inStage() ? GameDataFunction::getCurrentGameDataHolder() : nullptr;
                }

                s32 setStar(const LumaMod* pMod, const char* pWhere, const char* pGalaxy, u32 star, u32 on) {
                    if (on > 1u) {
                        return badArgument(pMod, pWhere, "on");
                    }
                    GameDataHolder* pHolder = holder();
                    if (pHolder == nullptr) {
                        return LUMA_E_STATE;
                    }
                    const char* pName = GameDataFunction::findStarGalaxyName(pGalaxy);
                    if (pName == nullptr || star == 0 ||
                        star > static_cast< u32 >(MR::makeGalaxyStatusAccessor(pName).getPowerStarNum())) {
                        return LUMA_E_NOT_FOUND;
                    }
                    if (!saveAllowed(pMod)) {
                        report(pMod, pWhere, 725u, nullptr);
                        return LUMA_E_DENIED;
                    }
                    pHolder->setPowerStar(pName, static_cast< s32 >(star), on != 0);
                    return LUMA_OK;
                }

                // A Grand or Green Star by its progression row: the galaxy and star the row names.
                s32 setSpecial(const LumaMod* pMod, const char* pWhere, const char* pKind, u32 number, u32 most, u32 on) {
                    if (number == 0 || number > most) {
                        return badArgument(pMod, pWhere, "number");
                    }
                    MR::FormattedName name("SpecialStar%s%u", pKind, number);
                    const GameEventFlag* pFlag = GameEventFlagTable::findFlag(name.c_str());
                    if (pFlag == nullptr) {
                        return LUMA_E_NOT_FOUND;
                    }
                    return setStar(pMod, pWhere, pFlag->mGalaxyName, pFlag->mStarID, on);
                }

                s32 setFlagOn(const LumaMod* pMod, const char* pWhere, const char* pName, u32 on) {
                    if (on > 1u) {
                        return badArgument(pMod, pWhere, "on");
                    }
                    GameDataHolder* pHolder = holder();
                    if (pHolder == nullptr) {
                        return LUMA_E_STATE;
                    }
                    const GameEventFlag* pFlag = GameEventFlagTable::findFlag(pName);
                    if (pFlag == nullptr) {
                        return LUMA_E_NOT_FOUND;
                    }
                    // A row worked out from others is not kept in the save.
                    if ((pFlag->mSaveFlag & 0x1) != 0) {
                        return LUMA_E_DENIED;
                    }
                    if (!saveAllowed(pMod)) {
                        report(pMod, pWhere, 725u, nullptr);
                        return LUMA_E_DENIED;
                    }
                    pHolder->mEventFlagChecker->mFlagStorage->set(pFlag, on != 0);
                    return LUMA_OK;
                }

            }  // namespace

            s32 enter(const LumaMod* pMod, const char* pWhere) {
                if (pMod == nullptr || sKernel->mod_id(pMod) == nullptr) {
                    sKernel->unknown_mod(pWhere);
                    return LUMA_E_ARGUMENT;
                }
                if (sKernel->mod_live(pMod) == 0) {
                    return LUMA_E_CANCELLED;
                }
                if (sKernel->game_thread() == 0) {
                    report(pMod, pWhere, 100u, nullptr);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0) {
                const char* args[1] = {pArg0};
                sKernel->report(pMod, pWhere, code, args, pArg0 != nullptr ? 1u : 0u);
            }

            s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pName) {
                report(pMod, pWhere, 101u, pName);
                return LUMA_E_ARGUMENT;
            }

            bool textIn(const LumaMod* pMod, const char* pText, char* pOut, u32 cap) {
                return pText != nullptr && sKernel->copy_text(pMod, pText, pOut, cap, nullptr) == LUMA_OK;
            }

            bool isGalaxy(const char* pName) {
                MR::FormattedName scenarioFile;
                MR::makeScenarioArchiveFileName(scenarioFile, pName);
                return GameAssets::find(scenarioFile.c_str()) >= 0;
            }

            // A mission of the galaxy that can be entered: a hidden star's has no start of its own, it is found inside another.
            bool isMission(const char* pName, uint32_t scenario) {
                const GalaxyStatusAccessor galaxy = MR::makeGalaxyStatusAccessor(pName);
                // The galaxies are listed when the game starts: a stage a mod brought later is not among them.
                return galaxy.mScenarioData != nullptr && scenario <= static_cast< u32 >(galaxy.getScenarioNoMax()) &&
                       !galaxy.isHiddenStar(static_cast< s32 >(scenario));
            }

            bool inStage() {
                const GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                const GameSystemSceneController* const pController = pSystem != nullptr ? pSystem->mSceneController : nullptr;
                return pController != nullptr && pController->isExistSceneObjHolder() && pController->isNerveNormal() &&
                       pController->mCurrSceneControlInfo.mScene == SceneKind_Game && MR::isExistSceneObj(SceneObj_AllLiveActorGroup) &&
                       MR::isExistSceneObj(SceneObj_StageDataHolder);
            }

            int32_t changeObject(const LumaMod* pMod, uint32_t where, const char* pObject, const char* pBecomes) {
                const char* const pWhere = "game.change_object";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (where > LUMA_GAME_OBJECTS_TREASURE_BOX) {
                    return badArgument(pMod, pWhere, "where");
                }
                char object[kNameRoom];
                if (!textIn(pMod, pObject, object, sizeof(object)) || object[0] == 0) {
                    return badArgument(pMod, pWhere, "object");
                }
                char becomes[kNameRoom] = {};
                if (pBecomes != nullptr && !textIn(pMod, pBecomes, becomes, sizeof(becomes))) {
                    return badArgument(pMod, pWhere, "becomes");
                }
                const char* const pKeptObject = intern(object);
                const char* const pKeptBecomes = intern(becomes);
                if (pKeptObject == nullptr || pKeptBecomes == nullptr) {
                    return limit(pMod, pWhere, "256");
                }
                // The mod's earlier change of the same name goes; this one is the newest.
                u32 kept = 0;
                for (u32 i = 0; i < sObjectNum; i++) {
                    const ObjectChange& rChange = sObjects[i];
                    if (rChange.mOwner != pMod || rChange.mWhere != where || !MR::isEqualStringCase(rChange.mObject, object)) {
                        sObjects[kept++] = rChange;
                    }
                }
                sObjectNum = kept;
                if (sObjectNum == kChangesMost) {
                    return limit(pMod, pWhere, "256");
                }
                sObjects[sObjectNum++] = {pMod, where, pKeptObject, pKeptBecomes};
                return LUMA_OK;
            }

            int64_t objectChange(const LumaMod* pMod, uint32_t where, const char* pObject, char* pOut, uint64_t size) {
                const char* const pWhere = "game.object_change";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (where > LUMA_GAME_OBJECTS_TREASURE_BOX) {
                    return badArgument(pMod, pWhere, "where");
                }
                char object[kNameRoom];
                if (!textIn(pMod, pObject, object, sizeof(object)) || object[0] == 0) {
                    return badArgument(pMod, pWhere, "object");
                }
                if (pOut == nullptr || size == 0) {
                    return badArgument(pMod, pWhere, "out");
                }
                const char* pBecomes = NebulaMods::objectBecomes(static_cast< s32 >(where), object);
                if (pBecomes == nullptr) {
                    pBecomes = "";
                }
                const u64 length = strlen(pBecomes);
                char text[kNameRoom];
                nebula_snprintf(text, sizeof(text), "%s", pBecomes);
                u64 copied = length < size - 1 ? length : size - 1;
                while (copied > 0 && copied < length && (static_cast< u8 >(text[copied]) & 0xC0u) == 0x80u) {
                    copied--;
                }
                text[copied] = 0;
                if (sKernel->copy_out(pMod, pOut, text, copied + 1) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return static_cast< int64_t >(length);
            }

            int32_t changeEventFlag(const LumaMod* pMod, const LumaGameFlag* pFlag) {
                const char* const pWhere = "game.change_event_flag";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                LumaGameFlag flag;
                if (pFlag == nullptr || luma_struct_size(sKernel, pMod, pFlag, &size) != LUMA_OK || size < sizeof(flag) ||
                    sKernel->copy_in(pMod, &flag, pFlag, sizeof(flag)) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "flag");
                }
                flag.name[sizeof(flag.name) - 1] = 0;
                flag.first[sizeof(flag.first) - 1] = 0;
                flag.second[sizeof(flag.second) - 1] = 0;
                if (!isGateKind(flag.kind)) {
                    return badArgument(pMod, pWhere, "kind");
                }
                if (flag.a > 65535u || flag.b > 65535u) {
                    return badArgument(pMod, pWhere, flag.a > 65535u ? "a" : "b");
                }
                const GameEventFlag* const pNow = GameEventFlagTable::findFlag(flag.name);
                if (pNow == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                if (!isGateKind(pNow->mType)) {
                    return badArgument(pMod, pWhere, "name");
                }
                if (flag.kind == LUMA_GAME_FLAG_GALAXY_STARS && !isGalaxy(flag.first)) {
                    return LUMA_E_NOT_FOUND;
                }
                if (flag.kind == LUMA_GAME_FLAG_TWO_FLAGS) {
                    if ((flag.first[0] != 0 && GameEventFlagTable::findFlag(flag.first) == nullptr) ||
                        (flag.second[0] != 0 && GameEventFlagTable::findFlag(flag.second) == nullptr)) {
                        return LUMA_E_NOT_FOUND;
                    }
                    if (waitsFor(flag.first, flag.name, 0) || waitsFor(flag.second, flag.name, 0)) {
                        return badArgument(pMod, pWhere, "first");
                    }
                }
                const char* const pFirst = intern(flag.first);
                const char* const pSecond = intern(flag.second);
                if (pFirst == nullptr || pSecond == nullptr || sFlagNum == kChangesMost) {
                    return limit(pMod, pWhere, "256");
                }
                GameEventFlag row = *pNow;
                row.mType = static_cast< u8 >(flag.kind);
                row.mCondition1 = static_cast< u16 >(flag.a);
                row.mCondition2 = static_cast< u16 >(flag.b);
                row.mCondition3 = pFirst[0] != 0 ? pFirst : nullptr;
                row.mCondition4 = pSecond[0] != 0 ? pSecond : nullptr;
                if (lastChange(row.mName) == nullptr) {
                    sFlagBase[sFlagBaseNum++] = *pNow;
                }
                sFlags[sFlagNum++] = {pMod, row};
                GameEventFlagTable::replaceRow(row);
                return LUMA_OK;
            }

            int32_t eventFlag(const LumaMod* pMod, const char* pName, LumaGameFlag* pOut) {
                const char* const pWhere = "game.event_flag";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char name[64];
                if (!textIn(pMod, pName, name, sizeof(name)) || name[0] == 0) {
                    return badArgument(pMod, pWhere, "name");
                }
                u32 size = 0;
                LumaGameFlag out = {};
                if (pOut == nullptr || luma_struct_size(sKernel, pMod, pOut, &size) != LUMA_OK || size < sizeof(out)) {
                    return badArgument(pMod, pWhere, "out");
                }
                const GameEventFlag* const pFlag = GameEventFlagTable::findFlag(name);
                if (pFlag == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                nebula_snprintf(out.name, sizeof(out.name), "%s", pFlag->mName);
                out.kind = pFlag->mType;
                out.a = pFlag->mCondition1;
                out.b = pFlag->mCondition2;
                nebula_snprintf(out.first, sizeof(out.first), "%s", pFlag->mCondition3 != nullptr ? pFlag->mCondition3 : "");
                nebula_snprintf(out.second, sizeof(out.second), "%s", pFlag->mCondition4 != nullptr ? pFlag->mCondition4 : "");
                if (luma_struct_out(sKernel, pMod, pOut, size, out) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            int32_t changeCometSchedule(const LumaMod* pMod, uint32_t dome, const LumaGameComet* pComets, uint32_t count) {
                const char* const pWhere = "game.change_comet_schedule";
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
                if (!GalaxyCometScheduler::isMade()) {
                    return LUMA_E_STATE;
                }
                const GalaxyCometTimePaper* const pNow = GalaxyCometScheduler::timePaper(static_cast< s32 >(dome) - 1);
                if (pNow == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                u32 size = 0;
                if (luma_struct_size(sKernel, pMod, pComets, &size) != LUMA_OK || size < sizeof(LumaGameComet)) {
                    return badArgument(pMod, pWhere, "comets");
                }
                const u8* const pBytes = reinterpret_cast< const u8* >(pComets);
                for (u32 i = 0; i < count; i++) {
                    LumaGameComet& rComet = sComets[i];
                    if (sKernel->copy_in(pMod, &rComet, pBytes + static_cast< u64 >(i) * size, sizeof(LumaGameComet)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "comets");
                    }
                    rComet.galaxy[sizeof(rComet.galaxy) - 1] = 0;
                    if (rComet.galaxy[0] == 0 || rComet.purple_coins > 1u) {
                        return badArgument(pMod, pWhere, "comets");
                    }
                    if (!isGalaxy(rComet.galaxy)) {
                        return LUMA_E_NOT_FOUND;
                    }
                }
                DomeChange& rDome = sDomes[dome - 1];
                if (rDome.mPaper == nullptr) {
                    rDome.mPaper = new (NebulaArena::kept(), 0) GalaxyCometTimePaper[LUMA_GAME_COMETS_MOST + 1];
                    rDome.mNames = new (NebulaArena::kept(), 0) char[LUMA_GAME_COMETS_MOST][64];
                }
                if (rDome.mOwner == nullptr) {
                    rDome.mBase = pNow;
                }
                rDome.mOwner = pMod;
                for (u32 i = 0; i < count; i++) {
                    nebula_snprintf(rDome.mNames[i], 64, "%s", sComets[i].galaxy);
                    rDome.mPaper[i].mGalaxyName = rDome.mNames[i];
                    rDome.mPaper[i].mCategory = sComets[i].purple_coins != 0u ? GalaxyCometCategory_Coin100 : GalaxyCometCategory_Normal;
                }
                rDome.mPaper[count].mGalaxyName = nullptr;
                rDome.mPaper[count].mCategory = 0;
                GalaxyCometScheduler::replaceTimePaper(static_cast< s32 >(dome) - 1, rDome.mPaper);
                return LUMA_OK;
            }

            int32_t cometSchedule(const LumaMod* pMod, uint32_t dome, LumaGameComet* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "game.comet_schedule";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pCount) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "count");
                }
                if (pOut == nullptr && capacity != 0) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (!GalaxyCometScheduler::isMade()) {
                    return LUMA_E_STATE;
                }
                const GalaxyCometTimePaper* const pPaper =
                    dome != 0 && dome <= LUMA_GAME_DOMES_MOST ? GalaxyCometScheduler::timePaper(static_cast< s32 >(dome) - 1) : nullptr;
                if (pPaper == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                u32 count = 0;
                for (; pPaper[count].mGalaxyName != nullptr; count++) {
                    if (count < capacity) {
                        LumaGameComet comet = {};
                        comet.size = sizeof(comet);
                        nebula_snprintf(comet.galaxy, sizeof(comet.galaxy), "%s", pPaper[count].mGalaxyName);
                        comet.purple_coins = pPaper[count].mCategory == GalaxyCometCategory_Coin100 ? 1u : 0u;
                        if (sKernel->copy_out(pMod, pOut + count, &comet, sizeof(comet)) != LUMA_OK) {
                            return badArgument(pMod, pWhere, "out");
                        }
                    }
                }
                return luma_value_out(sKernel, pMod, pCount, count) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "count");
            }

            int32_t progress(const LumaMod* pMod, LumaGameProgress* pOut) {
                const char* const pWhere = "game.progress";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                LumaGameProgress out = {};
                if (pOut == nullptr || luma_struct_size(sKernel, pMod, pOut, &size) != LUMA_OK || size < sizeof(out)) {
                    return badArgument(pMod, pWhere, "out");
                }
                GameDataHolder* const pHolder = holder();
                if (pHolder == nullptr) {
                    return LUMA_E_STATE;
                }
                out.power_stars = static_cast< u32 >(pHolder->calcCurrentPowerStarNum());
                s32 grand = 0;
                for (s32 i = 1; i <= 7; i++) {
                    if (pHolder->hasGrandStar(i)) {
                        out.grand_stars |= 1u << (i - 1);
                        grand++;
                    }
                }
                for (u32 i = 1; i <= 3; i++) {
                    MR::FormattedName name("SpecialStarGreen%u", i);
                    if (pHolder->isOnGameEventFlag(name.c_str())) {
                        out.green_stars |= 1u << (i - 1);
                    }
                }
                // As the Observatory counts them: the seventh Grand Star opens no dome.
                const s32 domes = grand - (pHolder->hasGrandStar(7) ? 1 : 0);
                out.open_domes = static_cast< u32 >(domes < 0 ? 0 : domes > 6 ? 6 : domes);
                out.luigi_unlocked = pHolder->isOnGameEventFlag("ViewCompleteEnding") ? 1u : 0u;
                out.playing_luigi = pHolder->isDataMario() ? 0u : 1u;
                out.protected_save = luma::save::sessionOn() ? 1u : 0u;
                return luma_struct_out(sKernel, pMod, pOut, size, out) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            int32_t powerStar(const LumaMod* pMod, const char* pGalaxy, uint32_t star, uint32_t* pOut) {
                const char* const pWhere = "game.power_star";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char galaxy[64];
                if (!textIn(pMod, pGalaxy, galaxy, sizeof(galaxy)) || galaxy[0] == 0) {
                    return badArgument(pMod, pWhere, "galaxy");
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                GameDataHolder* const pHolder = holder();
                if (pHolder == nullptr) {
                    return LUMA_E_STATE;
                }
                const char* pName = GameDataFunction::findStarGalaxyName(galaxy);
                if (pName == nullptr || star == 0 || star > static_cast< u32 >(MR::makeGalaxyStatusAccessor(pName).getPowerStarNum())) {
                    return LUMA_E_NOT_FOUND;
                }
                const uint32_t has = pHolder->hasPowerStar(pName, static_cast< s32 >(star)) ? 1u : 0u;
                return luma_value_out(sKernel, pMod, pOut, has) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            int32_t setPowerStar(const LumaMod* pMod, const char* pGalaxy, uint32_t star, uint32_t on) {
                const char* const pWhere = "game.set_power_star";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char galaxy[64];
                if (!textIn(pMod, pGalaxy, galaxy, sizeof(galaxy)) || galaxy[0] == 0) {
                    return badArgument(pMod, pWhere, "galaxy");
                }
                return setStar(pMod, pWhere, galaxy, star, on);
            }

            int32_t setGrandStar(const LumaMod* pMod, uint32_t number, uint32_t on) {
                const char* const pWhere = "game.set_grand_star";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                return setSpecial(pMod, pWhere, "Grand", number, 7u, on);
            }

            int32_t setGreenStar(const LumaMod* pMod, uint32_t number, uint32_t on) {
                const char* const pWhere = "game.set_green_star";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                return setSpecial(pMod, pWhere, "Green", number, 3u, on);
            }

            int32_t setOpenDomes(const LumaMod* pMod, uint32_t count) {
                const char* const pWhere = "game.set_open_domes";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (count > 6u) {
                    return badArgument(pMod, pWhere, "count");
                }
                for (u32 i = 1; i <= 6u; i++) {
                    if (const s32 status = setSpecial(pMod, pWhere, "Grand", i, 7u, i <= count ? 1u : 0u); status != LUMA_OK) {
                        return status;
                    }
                }
                return LUMA_OK;
            }

            int32_t storyFlag(const LumaMod* pMod, const char* pName, uint32_t* pOut) {
                const char* const pWhere = "game.story_flag";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char name[64];
                if (!textIn(pMod, pName, name, sizeof(name)) || name[0] == 0) {
                    return badArgument(pMod, pWhere, "name");
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                GameDataHolder* const pHolder = holder();
                if (pHolder == nullptr) {
                    return LUMA_E_STATE;
                }
                if (GameEventFlagTable::findFlag(name) == nullptr) {
                    return LUMA_E_NOT_FOUND;
                }
                const uint32_t on = pHolder->isOnGameEventFlag(name) ? 1u : 0u;
                return luma_value_out(sKernel, pMod, pOut, on) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

            int32_t setStoryFlag(const LumaMod* pMod, const char* pName, uint32_t on) {
                const char* const pWhere = "game.set_story_flag";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char name[64];
                if (!textIn(pMod, pName, name, sizeof(name)) || name[0] == 0) {
                    return badArgument(pMod, pWhere, "name");
                }
                return setFlagOn(pMod, pWhere, name, on);
            }

            int32_t setLuigiUnlocked(const LumaMod* pMod, uint32_t on) {
                const char* const pWhere = "game.set_luigi_unlocked";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                return setFlagOn(pMod, pWhere, "ViewCompleteEnding", on);
            }

            // The stage asked for by warp: the request may read the name after the scene it came from went.
            char sWarpStage[64];
            bool sWarpPending = false;  // a warp asked for, the scene not yet left
            alignas(PlacementId) u8 sWarpSpawn[sizeof(PlacementId)];

            int32_t warp(const LumaMod* pMod, const char* pStage, uint32_t scenario, uint32_t spawn) {
                const char* const pWhere = "game.warp";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                char stage[64];
                if (!textIn(pMod, pStage, stage, sizeof(stage)) || stage[0] == 0) {
                    return badArgument(pMod, pWhere, "stage");
                }
                if (scenario == 0 || scenario > 8u) {
                    return badArgument(pMod, pWhere, "scenario");
                }
                if (spawn > 255u) {
                    return badArgument(pMod, pWhere, "spawn");
                }
                if (!isGalaxy(stage) || !isMission(stage, scenario)) {
                    return LUMA_E_NOT_FOUND;
                }
                if (!inStage() || sWarpPending || SingletonHolder< GameSystem >::get()->mSceneController->isExistRequest()) {
                    return LUMA_E_BUSY;
                }
                memcpy(sWarpStage, stage, sizeof(sWarpStage));
                const PlacementId* const pSpawn = new (sWarpSpawn) PlacementId(static_cast< s32 >(spawn), 0);
                MR::requestChangeStageInGameMoving(sWarpStage, static_cast< s32 >(scenario), *pSpawn);
                sWarpPending = true;
                return LUMA_OK;
            }

            int32_t seedRandom(const LumaMod* pMod, uint32_t seed) {
                const char* const pWhere = "game.seed_random";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                SingletonHolder< GameSystem >::get()->mObjHolder->mRandom = FastRandom(seed);
                return LUMA_OK;
            }

            int32_t randomState(const LumaMod* pMod, uint32_t* pOut) {
                const char* const pWhere = "game.random_state";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                static_assert(sizeof(FastRandom) == sizeof(uint32_t), "FastRandom is its state alone");
                uint32_t state = 0;
                memcpy(&state, &SingletonHolder< GameSystem >::get()->mObjHolder->mRandom, sizeof(state));
                return luma_value_out(sKernel, pMod, pOut, state) == LUMA_OK ? LUMA_OK : badArgument(pMod, pWhere, "out");
            }

        }  // namespace more

        void setKernel(const LumaServiceKernel* pKernel) { more::sKernel = pKernel; }

        bool runtimeObjectChange(s32 where, const char* pName, const char** ppBecomes, const LumaMod** ppOwner) {
            using namespace more;
            for (u32 i = sObjectNum; i > 0; i--) {
                const ObjectChange& rChange = sObjects[i - 1];
                if (static_cast< s32 >(rChange.mWhere) == where && MR::isEqualStringCase(rChange.mObject, pName)) {
                    if (ppOwner != nullptr) {
                        *ppOwner = rChange.mOwner;
                    }
                    // A name changed to itself shows the original.
                    *ppBecomes = rChange.mBecomes[0] == 0 ? nullptr
                                 : MR::isEqualStringCase(rChange.mBecomes, pName) ? pName
                                                                                  : rChange.mBecomes;
                    return true;
                }
            }
            return false;
        }

        void modGone(const LumaMod* pMod) {
            using namespace more;
            removeColliders(pMod);
            u32 kept = 0;
            for (u32 i = 0; i < sObjectNum; i++) {
                if (sObjects[i].mOwner != pMod) {
                    sObjects[kept++] = sObjects[i];
                }
            }
            sObjectNum = kept;
            // Its row changes go; each row is what the newest change left says, else what it was.
            kept = 0;
            bool any = false;
            for (u32 i = 0; i < sFlagNum; i++) {
                if (sFlags[i].mOwner != pMod) {
                    sFlags[kept++] = sFlags[i];
                } else {
                    any = true;
                }
            }
            sFlagNum = kept;
            if (any) {
                for (u32 i = 0; i < sFlagBaseNum; i++) {
                    GameEventFlagTable::replaceRow(*lastChange(sFlagBase[i].mName));
                }
            }
            for (u32 dome = 0; dome < LUMA_GAME_DOMES_MOST; dome++) {
                if (sDomes[dome].mOwner == pMod) {
                    sDomes[dome].mOwner = nullptr;
                    GalaxyCometScheduler::replaceTimePaper(static_cast< s32 >(dome), sDomes[dome].mBase);
                }
            }
        }

        u64 stateMark() {
            return more::colliderStateMark();
        }

        void stateRewinding(u64 mark) {
            more::colliderStateRewinding(mark);
        }

        // The memory holds the capture's flag rows and comet schedules: what the mods ask now is set again.
        void stateRewound() {
            using namespace more;
            sWarpPending = false;
            for (u32 i = 0; i < sFlagBaseNum; i++) {
                GameEventFlagTable::replaceRow(*lastChange(sFlagBase[i].mName));
            }
            for (u32 dome = 0; dome < LUMA_GAME_DOMES_MOST; dome++) {
                const DomeChange& rDome = sDomes[dome];
                const GalaxyCometTimePaper* const pPaper = rDome.mOwner != nullptr ? rDome.mPaper : rDome.mBase;
                if (pPaper != nullptr) {
                    GalaxyCometScheduler::keepTimePaper(static_cast< s32 >(dome), pPaper);
                }
            }
            colliderStateRewound();
        }

        void sceneGone() {
            more::forgetColliders();
            more::sWarpPending = false;
        }

        void applyColliders() {
            more::applyColliders();
        }
    }
}
