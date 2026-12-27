#include "Game/System/LumaPlayer.hpp"
#include "Game/System/LumaModEnum.hpp"

#include "Game/LiveActor/AllLiveActorGroup.hpp"
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Player/MarioHolder.hpp"
#include "Game/Player/Mario.hpp"
#include "Game/Player/MarioConst.hpp"
#include "Game/System/PlayerInput.hpp"
#include "Game/System/PlayerInputs.hpp"
#include "Game/Util/ActorSensorUtil.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <luma.h>
#include <luma_player.h>
#include <luma_service_provider.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <cmath>

// The player service. Game thread throughout: the calls, the provider, NebulaArena::destroy.
//
// An extra player is a MarioActor made as the scene's own is (init2, then initAfterPlacement) but marked extra: the
// scene's player stays the one the MarioHolder, the camera, the HUD, the light director and the game over follow. Its
// control reads the controller its channel names (MR::PlayerChannelScope); its deaths and death-area falls bring it back
// at its home (MarioActor::respawnExtra). It is made in the scene's arena, in the main stage's zone, so it goes with the
// scene: released() forgets it then.
//
// An object that holds an extra player (a ride, a launch star, a pipe) is written for "the player": while its step, its
// pose or a message from that player runs, the game's player functions and player 1's controller mean the one it holds
// (MarioAccess::ActingPlayer; NameObjCategoryList::execute and MarioActor::tellRide open it).
//
// No cost with no mod: released() is a few loads while no extra player stands or waits.

// MarioConst.cpp: a player's own two tables.
void copyMarioTables(MarioConstTable* pFirst, MarioConstTable* pSecond);
void tuneMarioTables(MarioConstTable* pFirst, MarioConstTable* pSecond, const char* pName, s32 index, f32 value);
bool hasMarioConstant(const char* pName, s32 index);

namespace luma {
    namespace player {
        namespace {
            struct Extra {
                const LumaMod* mod;  // null: a free slot
                MarioActor* actor;
                bool pad;            // driven by the second controller (holds the co-star's reads)
                u64 made;            // the number of the make that gave it (svc.state)
            };

            const LumaServiceKernel* sKernel = nullptr;
            Extra sExtras[LUMA_PLAYER_MOST_EXTRA];
            u32 sLive = 0;  // extra players standing
            u64 sMade = 0;  // makes so far

            // Extra players this scene made that no mod holds now (removed, or their mod gone): dead and hidden, each
            // made to stand again by a later make in place of a new one, so a scene holds at most
            // LUMA_PLAYER_MOST_EXTRA of them however often mods make and remove (M-030). Standing plus ended is never
            // more than that, so the list never runs out.
            MarioActor* sEnded[LUMA_PLAYER_MOST_EXTRA];
            u32 sEndedCount = 0;

            // set_drawn: the players a mod draws only part of (the game's own and each extra), its mod the newest to set
            // them; drawn whole again at the mod's end. A slot goes with its player's memory (released).
            struct Drawn {
                const LumaMod* mod;  // null: a free slot
                MarioActor* actor;
                u8 hidden;  // mModHidden's bits it asks for
            };
            Drawn sDrawn[1 + LUMA_PLAYER_MOST_EXTRA];
            u32 sDrawnLive = 0;

            // set_input: the controller of the extra in the same slot of sExtras. Made in the scene's arena at the first
            // set_input of the slot's player in this scene (released forgets it), its channel cVirtualChannel + slot.
            struct Pad {
                PlayerInput* input;          // null: none made in this scene
                PlayerInputReader* reader;
                bool driven;                 // its extra takes it
                u32 buttons;                 // as the mod last said, LUMA_PLAYER_BUTTON_*
                u32 spins;                   // presses of SPIN not yet given
                f32 stick[2];
                f32 direction[3];
                bool world;
            };
            Pad sPads[LUMA_PLAYER_MOST_EXTRA];
            u32 sDriven = 0;

            // set_tuning: a player's own tables, the game's player among them.
            struct Tuned {
                const LumaMod* mod;  // null: a free slot
                MarioActor* actor;
                MarioConstTable first;
                MarioConstTable second;
            };
            Tuned sTuned[1 + LUMA_PLAYER_MOST_EXTRA];
            u32 sTunedLive = 0;

            // set_pvp: what each mod asks; sPvp is all of it.
            struct Pvp {
                const LumaMod* mod;
                u32 flags;
            };
            const u32 cPvpMods = 16;
            Pvp sPvpAsks[cPvpMods];
            u32 sPvp = 0;
            // The players a spin in progress has hit already (bits by place in gather's list), by the spinner's place.
            u32 sHit[1 + LUMA_PLAYER_MOST_EXTRA];

            void pvpChanged() {
                sPvp = 0;
                for (const Pvp& rAsk : sPvpAsks) {
                    if (rAsk.mod != nullptr) {
                        sPvp |= rAsk.flags;
                    }
                }
            }

            void dropPad(u32 slot) {
                if (sPads[slot].driven) {
                    sPads[slot].driven = false;
                    sDriven--;
                }
            }

            // The tables given back; `alive`: the player is still there to take the game's.
            void dropTuned(Tuned& rTuned, bool alive) {
                if (alive) {
                    rTuned.actor->mConst->useTables(nullptr, nullptr);
                }
                rTuned.mod = nullptr;
                rTuned.actor = nullptr;
                sTunedLive--;
            }

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0, const char* pArg1,
                        const char* pArg2) {
                const char* args[3] = {pArg0, pArg1, pArg2};
                u32 count = 0;
                while (count < 3 && args[count] != nullptr) {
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
                    report(pMod, pWhere, 100u, nullptr, nullptr, nullptr);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            // A scene that runs (past its start, its objects' arena there) with its player.
            bool sceneWithPlayer() {
                const GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                const GameSystemSceneController* const pController = pSystem != nullptr ? pSystem->mSceneController : nullptr;
                return Arenas::scene() != nullptr && pController != nullptr && pController->isExistSceneObjHolder() &&
                       pController->isNerveNormal() && MR::isExistSceneObj(SceneObj_MarioHolder) &&
                       MR::getMarioHolder()->getMarioActor() != nullptr && MR::isExistSceneObj(SceneObj_AllLiveActorGroup);
            }

            // The main stage's zone while the player is made (its connections and areas are the main stage's).
            struct InMainStage {
                s32 mBefore;
                InMainStage() : mBefore(MR::getCurrentPlacementZoneId()) { MR::setCurrentPlacementZoneId(0); }
                ~InMainStage() {
                    if (mBefore < 0) {
                        MR::clearCurrentPlacementZoneId();
                    } else {
                        MR::setCurrentPlacementZoneId(mBefore);
                    }
                }
            };

            bool finite3(const float* pValues) {
                return std::isfinite(pValues[0]) && std::isfinite(pValues[1]) && std::isfinite(pValues[2]);
            }

            Extra* extraOf(const LumaMod* pMod, const void* pActor) {
                for (Extra& rExtra : sExtras) {
                    if (rExtra.mod != nullptr && rExtra.actor == pActor) {
                        return rExtra.mod == pMod ? &rExtra : nullptr;
                    }
                }
                return nullptr;
            }

            // The slot goes. ended: the player was ended (endExtra) and stays dead in its scene, its memory the
            // scene's, for a later make to stand again; otherwise its memory went with the scene (released).
            void forget(Extra& rExtra, bool ended) {
                if (rExtra.pad) {
                    MR::takeCoStar(false);
                }
                // What any mod drew of it is forgotten with it: its set_drawn slot is free again, and the player stands
                // again drawn whole (M-065).
                for (Drawn& rDrawn : sDrawn) {
                    if (rDrawn.mod != nullptr && rDrawn.actor == rExtra.actor) {
                        rDrawn = Drawn{};
                        sDrawnLive--;
                    }
                }
                dropPad(static_cast< u32 >(&rExtra - sExtras));
                for (Tuned& rTuned : sTuned) {
                    if (rTuned.mod != nullptr && rTuned.actor == rExtra.actor) {
                        dropTuned(rTuned, ended);
                    }
                }
                if (ended) {
                    rExtra.actor->mModHidden &= kModHiddenAttached;
                    if (sEndedCount < LUMA_PLAYER_MOST_EXTRA) {
                        sEnded[sEndedCount++] = rExtra.actor;
                    }
                }
                rExtra = Extra{};
                sLive--;
            }

            int32_t svcMake(const LumaMod* pMod, const LumaPlayerInit* pInitGiven, LumaActor* pOut) {
                const char* const pWhere = "player.make";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's memory through the kernel (M-029): init copied in, out checked first (a wrong one makes no
                // player).
                u32 size = 0;
                const char* const pUnusable = luma_struct_size(sKernel, pMod, pInitGiven, &size) != LUMA_OK        ? "init"
                                              : luma_out_ready(sKernel, pMod, pOut) != LUMA_OK                     ? "out"
                                                                                                                 : nullptr;
                if (pUnusable != nullptr) {
                    report(pMod, pWhere, 101u, pUnusable, nullptr, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                LumaPlayerInit init;
                const LumaPlayerInit* const pInit = &init;
                if (size >= sizeof(LumaPlayerInit) && luma_struct_in(sKernel, pMod, pInitGiven, size, &init) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "init", nullptr, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (size < sizeof(LumaPlayerInit)) {
                    char found[16];
                    char expected[16];
                    nebula_snprintf(found, sizeof(found), "%u", static_cast< u32 >(size));
                    nebula_snprintf(expected, sizeof(expected), "%u", static_cast< u32 >(sizeof(LumaPlayerInit)));
                    report(pMod, pWhere, 103u, "LumaPlayerInit", found, expected);
                    return LUMA_E_ARGUMENT;
                }
                const u32 input = modEnum(pInit->input);
                const char* pWrong = input > static_cast< u32 >(LUMA_PLAYER_INPUT_NONE)                            ? "input"
                                     : input == static_cast< u32 >(LUMA_PLAYER_INPUT_PAD) ? (pInit->pad != 1 ? "pad" : nullptr)
                                     : pInit->pad != 0                                                            ? "pad"
                                     : nullptr;
                if (pWrong == nullptr && !finite3(pInit->pos)) {
                    pWrong = "pos";
                }
                if (pWrong == nullptr && !finite3(pInit->rot)) {
                    pWrong = "rot";
                }
                if (pWrong != nullptr) {
                    report(pMod, pWhere, 101u, pWrong, nullptr, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if (!sceneWithPlayer()) {
                    return LUMA_E_STATE;
                }
                Extra* pSlot = nullptr;
                for (Extra& rExtra : sExtras) {
                    if (rExtra.mod == nullptr) {
                        pSlot = &rExtra;
                        break;
                    }
                }
                if (pSlot == nullptr) {
                    char most[16];
                    nebula_snprintf(most, sizeof(most), "%u", static_cast< u32 >(LUMA_PLAYER_MOST_EXTRA));
                    report(pMod, pWhere, 104u, most, nullptr, nullptr);
                    return LUMA_E_LIMIT;
                }
                const bool pad = input == static_cast< u32 >(LUMA_PLAYER_INPUT_PAD);
                const Vec3f pos(pInit->pos[0], pInit->pos[1], pInit->pos[2]);
                // A placement's turn, as MarioActor::init takes it.
                const Vec3f rot(MR::repeat(pInit->rot[0], 0.0f, 360.0f), MR::repeat(pInit->rot[1], 0.0f, 360.0f),
                                MR::repeat(pInit->rot[2], 0.0f, 360.0f));
                MarioActor* pActor = nullptr;
                if (sEndedCount != 0) {
                    // One this scene ended stands again at the new home, as a death brings it back (M-030).
                    pActor = sEnded[--sEndedCount];
                    pActor->mInputChannel = pad ? PLAYER_2 : -1;
                    pActor->mExtraHome = pos;
                    pActor->mExtraHomeRotate = rot;
                    (void)pActor->respawnExtra();
                    pActor->appear();
                    pActor->mHidden = false;
                } else {
                    AllLiveActorGroup* const pActors = MR::getAllLiveActorGroup();
                    // Actors registered and not yet given a placement's system info belong to a placement being made:
                    // ours then get its, as its own objects do. Otherwise ours are taken as given none (no view group).
                    const bool pending = pActors->mActorNum < pActors->getObjNum();
                    {
                        const NebulaArena::CurrentScope scope(Arenas::scene());
                        const InMainStage inMainStage;
                        pActor = new MarioActor("LumaExtraPlayer", true);
                        pActor->mInputChannel = pad ? PLAYER_2 : -1;
                        pActor->mExtraHome = pos;
                        pActor->mExtraHomeRotate = rot;
                        pActor->init2(pos, rot, 1);
                        pActor->initAfterPlacement();
                    }
                    if (!pending) {
                        pActors->mActorNum = pActors->getObjNum();
                    }
                }
                if (pad) {
                    MR::takeCoStar(true);
                }
                *pSlot = Extra{pMod, pActor, pad, ++sMade};
                sLive++;
                (void)luma_value_out(sKernel, pMod, pOut, LumaActor(pActor));
                return LUMA_OK;
            }

            int32_t svcRemove(const LumaMod* pMod, LumaActor player) {
                const char* const pWhere = "player.remove";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Extra* const pExtra = player != nullptr ? extraOf(pMod, player) : nullptr;
                if (pExtra == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                    return LUMA_E_HANDLE;
                }
                pExtra->actor->endExtra();
                forget(*pExtra, true);
                return LUMA_OK;
            }

            // A player standing in the scene: the game's own or a standing extra one.
            MarioActor* standingPlayer(LumaActor player) {
                if (player == nullptr) {
                    return nullptr;
                }
                if (MR::isExistSceneObj(SceneObj_MarioHolder) && MarioAccess::getScenePlayerActor() == player) {
                    return static_cast< MarioActor* >(player);
                }
                for (const Extra& rExtra : sExtras) {
                    if (rExtra.mod != nullptr && rExtra.actor == player) {
                        return rExtra.actor;
                    }
                }
                return nullptr;
            }

            int32_t svcSetDrawn(const LumaMod* pMod, LumaActor player, uint32_t parts) {
                const char* const pWhere = "player.set_drawn";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                MarioActor* const pActor = standingPlayer(player);
                if (pActor == nullptr) {
                    report(pMod, pWhere, 101u, "player", nullptr, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                if ((parts & ~LUMA_PLAYER_DRAWN_ALL) != 0) {
                    report(pMod, pWhere, 101u, "parts", nullptr, nullptr);
                    return LUMA_E_ARGUMENT;
                }
                u8 hidden = 0;
                if ((parts & LUMA_PLAYER_DRAWN_BODY) == 0) {
                    hidden |= kModHiddenBody;
                }
                if ((parts & LUMA_PLAYER_DRAWN_SHADOW) == 0) {
                    hidden |= kModHiddenShadow;
                }
                pActor->mModHidden = static_cast< u8 >((pActor->mModHidden & kModHiddenAttached) | hidden);
                Drawn* pSlot = nullptr;
                for (Drawn& rDrawn : sDrawn) {
                    if (rDrawn.mod != nullptr && rDrawn.actor == pActor) {
                        pSlot = &rDrawn;
                        break;
                    }
                }
                if (hidden == 0) {
                    if (pSlot != nullptr) {
                        *pSlot = Drawn{};
                        sDrawnLive--;
                    }
                    return LUMA_OK;
                }
                if (pSlot == nullptr) {
                    for (Drawn& rDrawn : sDrawn) {
                        if (rDrawn.mod == nullptr) {
                            pSlot = &rDrawn;
                            sDrawnLive++;
                            break;
                        }
                    }
                }
                if (pSlot != nullptr) {  // one slot a player, and no more players than slots
                    pSlot->mod = pMod;
                    pSlot->actor = pActor;
                    pSlot->hidden = hidden;
                }
                return LUMA_OK;
            }

            // The mod's extra player and its slot; reported when it is none.
            Extra* ownExtra(const LumaMod* pMod, LumaActor player, const char* pWhere) {
                Extra* const pExtra = player != nullptr ? extraOf(pMod, player) : nullptr;
                if (pExtra == nullptr) {
                    report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                }
                return pExtra;
            }

            // A struct of the mod's of at least *pOut's size, copied.
            template < typename T >
            bool takeStruct(const LumaMod* pMod, const T* pGiven, T* pOut) {
                u32 size = 0;
                return luma_struct_size(sKernel, pMod, pGiven, &size) == LUMA_OK && size >= sizeof(T) &&
                       luma_struct_in(sKernel, pMod, pGiven, sizeof(T), pOut) == LUMA_OK;
            }

            int32_t refuse(const LumaMod* pMod, const char* pWhere, const char* pArgument) {
                report(pMod, pWhere, 101u, pArgument, nullptr, nullptr);
                return LUMA_E_ARGUMENT;
            }

            int32_t svcSetInput(const LumaMod* pMod, LumaActor player, const LumaPlayerInputState* pGiven) {
                const char* const pWhere = "player.set_input";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Extra* const pExtra = ownExtra(pMod, player, pWhere);
                if (pExtra == nullptr) {
                    return LUMA_E_HANDLE;
                }
                if (pExtra->pad) {
                    return refuse(pMod, pWhere, "player");
                }
                LumaPlayerInputState state{};
                if (pGiven != nullptr) {
                    if (!takeStruct(pMod, pGiven, &state)) {
                        return refuse(pMod, pWhere, "state");
                    }
                    if ((state.buttons & ~static_cast< u32 >(LUMA_PLAYER_BUTTON_ALL)) != 0) {
                        return refuse(pMod, pWhere, "buttons");
                    }
                    if ((state.flags & ~LUMA_PLAYER_STICK_WORLD) != 0) {
                        return refuse(pMod, pWhere, "flags");
                    }
                    if (!std::isfinite(state.stick[0]) || !std::isfinite(state.stick[1])) {
                        return refuse(pMod, pWhere, "stick");
                    }
                    if (!finite3(state.direction)) {
                        return refuse(pMod, pWhere, "direction");
                    }
                }
                const u32 slot = static_cast< u32 >(pExtra - sExtras);
                Pad& rPad = sPads[slot];
                if (rPad.input == nullptr) {
                    if (pGiven == nullptr) {
                        return LUMA_OK;
                    }
                    const NebulaArena::CurrentScope scope(Arenas::scene());
                    rPad.reader = new PlayerInputReader();
                    rPad.input = new PlayerInput(cVirtualChannel + static_cast< s32 >(slot), rPad.reader);
                }
                if (!rPad.driven) {
                    rPad.driven = true;
                    sDriven++;
                    rPad.buttons = 0;
                    rPad.spins = 0;
                    pExtra->actor->mInputChannel = cVirtualChannel + static_cast< s32 >(slot);
                }
                if ((state.buttons & ~rPad.buttons & LUMA_PLAYER_BUTTON_SPIN) != 0) {
                    rPad.spins++;
                }
                rPad.buttons = state.buttons;
                rPad.world = (state.flags & LUMA_PLAYER_STICK_WORLD) != 0;
                for (u32 i = 0; i < 2; i++) {
                    rPad.stick[i] = state.stick[i] < -1.0f ? -1.0f : state.stick[i] > 1.0f ? 1.0f : state.stick[i];
                }
                for (u32 i = 0; i < 3; i++) {
                    rPad.direction[i] = state.direction[i];
                }
                return LUMA_OK;
            }

            int32_t svcSetRespawn(const LumaMod* pMod, LumaActor player, const LumaPlayerRespawn* pGiven) {
                const char* const pWhere = "player.set_respawn";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Extra* const pExtra = ownExtra(pMod, player, pWhere);
                if (pExtra == nullptr) {
                    return LUMA_E_HANDLE;
                }
                LumaPlayerRespawn at;
                if (!takeStruct(pMod, pGiven, &at) || !finite3(at.pos) || !finite3(at.rot)) {
                    return refuse(pMod, pWhere, "at");
                }
                pExtra->actor->mExtraHome.set(at.pos[0], at.pos[1], at.pos[2]);
                pExtra->actor->mExtraHomeRotate.set(MR::repeat(at.rot[0], 0.0f, 360.0f), MR::repeat(at.rot[1], 0.0f, 360.0f),
                                                    MR::repeat(at.rot[2], 0.0f, 360.0f));
                return LUMA_OK;
            }

            int32_t svcSetTuning(const LumaMod* pMod, LumaActor player, const LumaPlayerTuning* pGiven) {
                const char* const pWhere = "player.set_tuning";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                MarioActor* const pActor = standingPlayer(player);
                if (pActor == nullptr) {
                    return refuse(pMod, pWhere, "player");
                }
                LumaPlayerTuning tuning{};
                if (pGiven != nullptr && !takeStruct(pMod, pGiven, &tuning)) {
                    return refuse(pMod, pWhere, "tuning");
                }
                if (tuning.count > LUMA_PLAYER_TUNING_MOST) {
                    char most[16];
                    nebula_snprintf(most, sizeof(most), "%u", static_cast< u32 >(LUMA_PLAYER_TUNING_MOST));
                    report(pMod, pWhere, 104u, most, nullptr, nullptr);
                    return LUMA_E_LIMIT;
                }
                Tuned* pSlot = nullptr;
                for (Tuned& rTuned : sTuned) {
                    if (rTuned.mod != nullptr && rTuned.actor == pActor) {
                        if (rTuned.mod != pMod) {
                            return LUMA_E_BUSY;
                        }
                        pSlot = &rTuned;
                    }
                }
                if (tuning.count == 0) {
                    if (pSlot != nullptr) {
                        dropTuned(*pSlot, true);
                    }
                    return LUMA_OK;
                }
                // Every number checked before any is changed. File scope, not on the stack.
                static LumaPlayerConstant sConstants[LUMA_PLAYER_TUNING_MOST];
                static char sNames[LUMA_PLAYER_TUNING_MOST][64];
                if (tuning.constants == nullptr ||
                    sKernel->copy_in(pMod, sConstants, tuning.constants, tuning.count * sizeof(LumaPlayerConstant)) != LUMA_OK) {
                    return refuse(pMod, pWhere, "constants");
                }
                for (u32 i = 0; i < tuning.count; i++) {
                    uint64_t length = 0;
                    if (sConstants[i].name == nullptr ||
                        sKernel->copy_text(pMod, sConstants[i].name, sNames[i], sizeof(sNames[i]), &length) != LUMA_OK ||
                        length >= sizeof(sNames[i])) {
                        return refuse(pMod, pWhere, "name");
                    }
                    if (!std::isfinite(sConstants[i].value)) {
                        return refuse(pMod, pWhere, "value");
                    }
                    if (!::hasMarioConstant(sNames[i], static_cast< s32 >(sConstants[i].index))) {
                        report(pMod, pWhere, 101u, sNames[i], nullptr, nullptr);
                        return LUMA_E_NOT_FOUND;
                    }
                }
                if (pSlot == nullptr) {
                    for (Tuned& rTuned : sTuned) {
                        if (rTuned.mod == nullptr) {
                            pSlot = &rTuned;
                            sTunedLive++;
                            break;
                        }
                    }
                }
                if (pSlot == nullptr) {  // one slot a player, and no more players than slots
                    return LUMA_E_LIMIT;
                }
                pSlot->mod = pMod;
                pSlot->actor = pActor;
                ::copyMarioTables(&pSlot->first, &pSlot->second);
                for (u32 i = 0; i < tuning.count; i++) {
                    ::tuneMarioTables(&pSlot->first, &pSlot->second, sNames[i], static_cast< s32 >(sConstants[i].index),
                                      sConstants[i].value);
                }
                pActor->mConst->useTables(&pSlot->first, &pSlot->second);
                return LUMA_OK;
            }

            int32_t svcSetPvp(const LumaMod* pMod, uint32_t flags) {
                const char* const pWhere = "player.set_pvp";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if ((flags & ~static_cast< u32 >(LUMA_PLAYER_PVP_ALL)) != 0) {
                    return refuse(pMod, pWhere, "flags");
                }
                Pvp* pSlot = nullptr;
                for (Pvp& rAsk : sPvpAsks) {
                    if (rAsk.mod == pMod) {
                        pSlot = &rAsk;
                        break;
                    }
                    if (rAsk.mod == nullptr && pSlot == nullptr) {
                        pSlot = &rAsk;
                    }
                }
                if (pSlot == nullptr) {
                    return LUMA_E_LIMIT;
                }
                pSlot->mod = flags != 0 ? pMod : nullptr;
                pSlot->flags = flags;
                pvpChanged();
                return LUMA_OK;
            }

            const LumaPlayerService cTable = {
                {sizeof(LumaPlayerService), LUMA_PLAYER_MAJOR, LUMA_PLAYER_MINOR},
                svcMake,
                svcRemove,
                svcSetDrawn,
                svcSetInput,
                svcSetRespawn,
                svcSetTuning,
                svcSetPvp,
            };

            // ---- The provider ----

            // The mod's stop (or its taking out): its extra players go as remove takes them.
            void modGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                // Its players drawn whole again (before its extra ones go: they are still standing here).
                for (Drawn& rDrawn : sDrawn) {
                    if (rDrawn.mod == pMod) {
                        if (standingPlayer(rDrawn.actor) != nullptr) {
                            rDrawn.actor->mModHidden &= kModHiddenAttached;
                        }
                        rDrawn = Drawn{};
                        sDrawnLive--;
                    }
                }
                for (Extra& rExtra : sExtras) {
                    if (rExtra.mod == pMod) {
                        rExtra.actor->endExtra();
                        forget(rExtra, true);
                    }
                }
                for (Tuned& rTuned : sTuned) {
                    if (rTuned.mod == pMod) {
                        dropTuned(rTuned, standingPlayer(rTuned.actor) != nullptr);
                    }
                }
                for (Pvp& rAsk : sPvpAsks) {
                    if (rAsk.mod == pMod) {
                        rAsk = Pvp{};
                    }
                }
                pvpChanged();
            }

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_PLAYER_NAME,
                &cTable.base,
                nullptr,
                nullptr,
                0,
                nullptr,
                nullptr,
                modGone,
                nullptr,
                registered,
            };
        }  // namespace

        // ---- svc.state (LumaState.cpp) ----

        void stateMark(void** pActors, u32* pCount, u64* pMade) {
            *pMade = sMade;
            u32 count = 0;
            for (const Extra& rExtra : sExtras) {
                if (rExtra.mod != nullptr) {
                    pActors[count++] = rExtra.actor;
                }
            }
            *pCount = count;
        }

        namespace {
            // What a standing extra player's memory holds of the mods' asks, kept over a restore (stateRewinding reads
            // it, stateRewound sets it again).
            struct Kept {
                Vec3f home;  // set_respawn's
                Vec3f turn;
                bool driven;  // set_input's controller, as the mod last said
                Pad pad;
            };
            Kept sKept[LUMA_PLAYER_MOST_EXTRA];
        }  // namespace

        // Before the game's memory is put back: extra players made since the mark leave.
        void stateRewinding(u64 made) {
            for (u32 i = 0; i < LUMA_PLAYER_MOST_EXTRA; i++) {
                Extra& rExtra = sExtras[i];
                if (rExtra.mod != nullptr && rExtra.made > made) {
                    rExtra.actor->endExtra();
                    forget(rExtra, true);
                }
                if (rExtra.mod != nullptr) {
                    sKept[i] = {rExtra.actor->mExtraHome, rExtra.actor->mExtraHomeRotate, sPads[i].driven, sPads[i]};
                } else {
                    sKept[i].driven = false;
                }
            }
        }

        namespace {
            // set_drawn's asks on one standing player, as the table has them now.
            void drawnAgain(MarioActor* pActor) {
                u8 hidden = 0;
                for (const Drawn& rDrawn : sDrawn) {
                    if (rDrawn.mod != nullptr && rDrawn.actor == pActor) {
                        hidden = rDrawn.hidden;
                    }
                }
                pActor->mModHidden = static_cast< u8 >((pActor->mModHidden & kModHiddenAttached) | hidden);
            }
            // set_tuning's tables on one standing player as the table has them now, else the game's own.
            void tunedAgain(MarioActor* pActor) {
                Tuned* pOwn = nullptr;
                for (Tuned& rTuned : sTuned) {
                    if (rTuned.mod != nullptr && rTuned.actor == pActor) {
                        pOwn = &rTuned;
                    }
                }
                pActor->mConst->useTables(pOwn != nullptr ? &pOwn->first : nullptr, pOwn != nullptr ? &pOwn->second : nullptr);
            }
        }  // namespace

        // After: a player removed since stands in the memory again; it is ended again. What the mods ask of the players
        // now (set_drawn, the second controller of a player) is set again: the memory held the capture's.
        void stateRewound(void* const* pActors, u32 count) {
            for (u32 i = 0; i < count; i++) {
                bool now = false;
                for (const Extra& rExtra : sExtras) {
                    now = now || (rExtra.mod != nullptr && rExtra.actor == pActors[i]);
                }
                for (u32 k = 0; !now && k < sEndedCount; k++) {
                    if (sEnded[k] == pActors[i]) {
                        sEnded[k]->endExtra();
                        now = true;
                    }
                }
            }
            if (MR::isExistSceneObj(SceneObj_MarioHolder)) {
                if (MarioActor* const pPlayer = MarioAccess::getScenePlayerActor()) {
                    drawnAgain(pPlayer);
                    tunedAgain(pPlayer);
                }
            }
            for (u32 i = 0; i < LUMA_PLAYER_MOST_EXTRA; i++) {
                const Extra& rExtra = sExtras[i];
                if (rExtra.mod == nullptr) {
                    continue;
                }
                tunedAgain(rExtra.actor);
                rExtra.actor->mExtraHome = sKept[i].home;
                rExtra.actor->mExtraHomeRotate = sKept[i].turn;
                // A controller made since the capture went with its memory (released): one is made anew.
                Pad& rPad = sPads[i];
                if (sKept[i].driven) {
                    if (rPad.input == nullptr) {
                        const NebulaArena::CurrentScope scope(Arenas::scene());
                        rPad = sKept[i].pad;
                        rPad.driven = false;  // counted below: released() took it out of sDriven
                        rPad.reader = new PlayerInputReader();
                        rPad.input = new PlayerInput(cVirtualChannel + static_cast< s32 >(i), rPad.reader);
                    }
                    if (!rPad.driven) {
                        rPad.driven = true;
                        sDriven++;
                    }
                    rExtra.actor->mInputChannel = cVirtualChannel + static_cast< s32 >(i);
                } else {
                    dropPad(i);
                    rExtra.actor->mInputChannel = rExtra.pad ? PLAYER_2 : -1;
                }
            }
            for (u32 i = 0; i < LUMA_PLAYER_MOST_EXTRA; i++) {
                MR::takeCoStar(false);
            }
            for (const Extra& rExtra : sExtras) {
                if (rExtra.mod != nullptr) {
                    drawnAgain(rExtra.actor);
                    if (rExtra.pad) {
                        MR::takeCoStar(true);
                    }
                }
            }
        }

        void released(const void* pStart, const void* pEnd) {
            if (sDrawnLive != 0) {
                for (Drawn& rDrawn : sDrawn) {
                    const char* const pAt = static_cast< const char* >(static_cast< const void* >(rDrawn.actor));
                    if (rDrawn.mod != nullptr && pAt >= static_cast< const char* >(pStart) &&
                        pAt < static_cast< const char* >(pEnd)) {
                        rDrawn = Drawn{};
                        sDrawnLive--;
                    }
                }
            }
            const auto inside = [pStart, pEnd](const MarioActor* pActor) {
                const char* const pAt = static_cast< const char* >(static_cast< const void* >(pActor));
                return pAt >= static_cast< const char* >(pStart) && pAt < static_cast< const char* >(pEnd);
            };
            // Tuned players and mods' controllers whose memory goes.
            if (sTunedLive != 0) {
                for (Tuned& rTuned : sTuned) {
                    if (rTuned.mod != nullptr && inside(rTuned.actor)) {
                        dropTuned(rTuned, false);
                    }
                }
            }
            for (u32 i = 0; i < LUMA_PLAYER_MOST_EXTRA; i++) {
                const char* const pAt = static_cast< const char* >(static_cast< const void* >(sPads[i].input));
                if (pAt != nullptr && pAt >= static_cast< const char* >(pStart) && pAt < static_cast< const char* >(pEnd)) {
                    dropPad(i);
                    sPads[i] = Pad{};
                }
            }
            // The ended players go with their scene's memory.
            for (u32 i = 0; i < sEndedCount;) {
                if (inside(sEnded[i])) {
                    sEnded[i] = sEnded[--sEndedCount];
                } else {
                    i++;
                }
            }
            if (sLive == 0) {
                return;
            }
            for (Extra& rExtra : sExtras) {
                if (rExtra.mod != nullptr && inside(rExtra.actor)) {
                    forget(rExtra, false);
                }
            }
        }

        u32 count() { return sLive; }

        PlayerInput* virtualInput(s32 channel) {
            const u32 slot = static_cast< u32 >(channel - cVirtualChannel);
            return slot < LUMA_PLAYER_MOST_EXTRA ? sPads[slot].input : nullptr;
        }

        void updateInputs() {
            if (sDriven == 0) {
                return;
            }
            for (Pad& rPad : sPads) {
                if (!rPad.driven) {
                    continue;
                }
                const u32 asked = rPad.buttons;
                const u32 hold = ((asked & LUMA_PLAYER_BUTTON_JUMP) != 0 ? NEBULA_BUTTON_A : 0u) |
                                 ((asked & LUMA_PLAYER_BUTTON_CROUCH) != 0 ? NEBULA_BUTTON_Z : 0u) |
                                 ((asked & LUMA_PLAYER_BUTTON_FIRE) != 0 ? NEBULA_BUTTON_B : 0u) |
                                 ((asked & LUMA_PLAYER_BUTTON_CAMERA) != 0 ? NEBULA_BUTTON_C : 0u);
                f32 x = rPad.stick[0];
                f32 y = rPad.stick[1];
                const s32 slot = static_cast< s32 >(&rPad - sPads);
                if (rPad.world) {
                    // The stick that goes there, as the camera sees it on the player's own ground.
                    x = y = 0.0f;
                    if (sExtras[slot].mod != nullptr && MR::isExistSceneObj(SceneObj_CameraContext)) {
                        const Vec3f up = -sExtras[slot].actor->mGravity;
                        Vec3f right = MR::getCamXdir();
                        right -= up * right.dot(up);
                        if (!MR::isNearZero(right)) {
                            MR::normalize(&right);
                            Vec3f forward;
                            forward = Vec3f(up.y * right.z - up.z * right.y, up.z * right.x - up.x * right.z, up.x * right.y - up.y * right.x);
                            Vec3f direction(rPad.direction[0], rPad.direction[1], rPad.direction[2]);
                            direction -= up * direction.dot(up);
                            const f32 length = std::sqrt(direction.dot(direction));
                            if (length > 1.0f) {
                                direction *= 1.0f / length;
                            }
                            x = direction.dot(right);
                            y = direction.dot(forward);
                        }
                    }
                }
                rPad.reader->inject(hold, x, y, rPad.spins);
                rPad.spins = 0;
                rPad.input->updateVirtual();
            }
        }

        namespace {
            // The players standing and seen: the game's own first, then the extras.
            u32 gather(MarioActor** ppOut) {
                u32 count = 0;
                if (MR::isExistSceneObj(SceneObj_MarioHolder)) {
                    if (MarioActor* const pPlayer = MarioAccess::getScenePlayerActor()) {
                        ppOut[count++] = pPlayer;
                    }
                }
                for (const Extra& rExtra : sExtras) {
                    if (rExtra.mod != nullptr && !MR::isDead(rExtra.actor)) {
                        ppOut[count++] = rExtra.actor;
                    }
                }
                return count;
            }

            const f32 cBodyRadius = 60.0f;   // the player's own (MarioConstTable::mBinderRadius)
            const f32 cBodyHeight = 160.0f;
            const f32 cSpinReach = 180.0f;
            const f32 cBounceSpeed = 30.0f;
        }  // namespace

        void stageFrame() {
            if (sPvp == 0) {
                return;
            }
            MarioActor* players[1 + LUMA_PLAYER_MOST_EXTRA];
            const u32 count = gather(players);
            const MarioActor* const pOwn = count != 0 ? MarioAccess::getScenePlayerActor() : nullptr;
            for (u32 i = 0; i < count; i++) {
                MarioActor* const pA = players[i];
                if (!pA->isPunching()) {
                    sHit[i] = 0;
                }
                for (u32 j = 0; j < count; j++) {
                    MarioActor* const pB = players[j];
                    // A player an object carries (a ride, a launch star) is that object's.
                    if (i == j || pA->mInRush || pB->mInRush) {
                        continue;
                    }
                    const Vec3f up = -pB->mGravity;
                    Vec3f apart = pA->mPosition - pB->mPosition;
                    const f32 height = apart.dot(up);
                    apart -= up * height;
                    const f32 distance = std::sqrt(apart.dot(apart));
                    if ((sPvp & LUMA_PLAYER_PVP_FRIENDLY_FIRE) != 0 && pA->isPunching() && (sHit[i] & 1u << j) == 0 &&
                        distance < cSpinReach && height > -cBodyHeight && height < cBodyHeight) {
                        sHit[i] |= 1u << j;
                        const MarioAccess::ActingPlayer acting(pB != pOwn ? pB : nullptr);
                        MR::sendMsgEnemyAttack(pB->getSensor("body"), pA->getSensor("body"));
                    }
                    if ((sPvp & LUMA_PLAYER_PVP_BOUNCE) != 0 && distance < cBodyRadius * 1.5f && height > cBodyHeight * 0.5f &&
                        height < cBodyHeight * 1.25f && pA->mVelocity.dot(up) < -1.0f) {
                        const MarioAccess::ActingPlayer acting(pA != pOwn ? pA : nullptr);
                        MarioAccess::forceJump(up * cBounceSpeed, 0);
                        continue;
                    }
                    // Half the overlap each: the other takes its half when it is A.
                    if ((sPvp & LUMA_PLAYER_PVP_PUSH) != 0 && distance < cBodyRadius * 2.0f && height > -cBodyHeight * 0.75f &&
                        height < cBodyHeight * 0.75f) {
                        Vec3f away = apart;
                        if (distance < 1.0f) {
                            // In one spot: along the camera's side, one each way.
                            away = MR::getCamXdir() * (i < j ? -1.0f : 1.0f);
                        }
                        MR::normalize(&away);
                        pA->getMario()->push(away * ((cBodyRadius * 2.0f - distance) * 0.5f));
                    }
                }
            }
        }

        MarioActor* at(u32 index) {
            for (const Extra& rExtra : sExtras) {
                if (rExtra.mod != nullptr && index-- == 0) {
                    return rExtra.actor;
                }
            }
            return nullptr;
        }

        MarioActor* heldBy(const NameObj* pObj) {
            if (sLive == 0 || pObj == nullptr) {
                return nullptr;
            }
            for (const Extra& rExtra : sExtras) {
                if (rExtra.mod != nullptr && rExtra.actor->mInRush && rExtra.actor->mRushSensor != nullptr &&
                    static_cast< const NameObj* >(rExtra.actor->mRushSensor->mHost) == pObj) {
                    return rExtra.actor;
                }
            }
            return nullptr;
        }

        const LumaServiceProvider* provider() { return &cProvider; }
    }
}
