#include "Game/System/LumaState.hpp"

#include "Game/System/LumaAnim.hpp"
#include "Game/System/LumaContentFx.hpp"
#include "Game/System/LumaContentModel.hpp"
#include "Game/System/LumaDrawInst.hpp"
#include "Game/System/LumaGameMore.hpp"
#include "Game/System/LumaMii.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaNumbers.hpp"
#include "Game/System/LumaPlayer.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/LumaWeak.hpp"
#include "Game/System/NebulaCheckpoint.hpp"
#include "Game/System/NebulaState.hpp"
#include <luma_player.h>
#include <luma_services.h>
#include <luma_state.h>
#include <nebula_module.h>
#include <cstring>

namespace luma {
    namespace state {
        namespace {
            // The service's block: 860-879.
            const u32 cLimitCode = 860u;

            static_assert(NebulaState::Why_Fine == static_cast< s32 >(LUMA_STATE_WHY_NONE) &&
                          NebulaState::Why_Empty == static_cast< s32 >(LUMA_STATE_WHY_EMPTY) &&
                          NebulaState::Why_Saved == static_cast< s32 >(LUMA_STATE_WHY_SAVED));
            static_assert(NebulaCheckpointBytes::cBytes == LUMA_STATE_EXPORT_BYTES);

            enum Asked : u32 { Asked_Nothing = 0, Asked_Capture, Asked_Restore };

            // What the mods had when a state was taken. The world goes back, what the mods ask for now stays asked: what
            // they made since ends, what they had is set again as they last asked (stateRewound), what they ended since
            // stays ended.
            struct Marks {
                u64 fx;
                u64 models;
                u64 screens;
                u64 plays;
                u64 heads;
                u64 overrides;
                u64 weak;  // the newest LumaCore.weak reference
                u64 colliders;
                void* players[LUMA_PLAYER_MOST_EXTRA];
                u32 playerCount;
                u64 playersMade;
            };

            struct Slot {
                LumaEventNode node;  // first: deliver casts back
                NebulaState::Snapshot* snapshot;  // null: the slot is free
                const LumaMod* mod;
                u32 number;  // the mod's slot
                u32 generation;
                Asked asked;
                u32 order;  // asked before those with a higher one
                LumaEventFn fn;
                void* user;
                u32 why;
                Marks marks;
                // The answer on its way.
                u32 eventKind;
                s32 eventStatus;
                u32 eventWhy;
                LumaEventFn eventFn;
                void* eventUser;
            };

            const LumaServiceKernel* sKernel = nullptr;
            Slot sSlots[NebulaState::cSnapshotsMost];
            u32 sWaiting;
            u32 sOrder;

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0) {
                const char* args[1] = {pArg0};
                sKernel->report(pMod, pWhere, code, args, pArg0 != nullptr ? 1u : 0u);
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
                    report(pMod, pWhere, 100u, nullptr);
                    return LUMA_E_THREAD;
                }
                return LUMA_OK;
            }

            LumaHandle handleOf(const Slot& rSlot) {
                return (static_cast< LumaHandle >(rSlot.generation) << 8) | static_cast< LumaHandle >(&rSlot - sSlots + 1);
            }

            Slot* slotOf(const LumaMod* pMod, LumaHandle handle) {
                const u32 index = static_cast< u32 >(handle & 0xFF);
                if (index == 0 || index > NebulaState::cSnapshotsMost) {
                    return nullptr;
                }
                Slot& rSlot = sSlots[index - 1];
                return rSlot.snapshot != nullptr && rSlot.mod == pMod && handleOf(rSlot) == handle ? &rSlot : nullptr;
            }

            // LUMA_OK, or the status a call refused for `why` returns.
            s32 statusOf(NebulaState::Why why) {
                switch (why) {
                case NebulaState::Why_Fine:
                    return LUMA_OK;
                case NebulaState::Why_Absent:
                    return LUMA_E_ABSENT;
                case NebulaState::Why_Memory:
                    return LUMA_E_MEMORY;
                case NebulaState::Why_Scene:
                case NebulaState::Why_Saved:
                case NebulaState::Why_Files:
                case NebulaState::Why_Arenas:
                case NebulaState::Why_Empty:
                    return LUMA_E_STATE;
                default:
                    return LUMA_E_BUSY;
                }
            }

            // The mod's slot `number`, or null when it holds nothing.
            Slot* slotAt(const LumaMod* pMod, u32 number) {
                for (Slot& rSlot : sSlots) {
                    if (rSlot.snapshot != nullptr && rSlot.mod == pMod && rSlot.number == number) {
                        return &rSlot;
                    }
                }
                return nullptr;
            }

            // A free place with a snapshot, for the mod's slot `number`; null and reported at the limit.
            Slot* take(const LumaMod* pMod, u32 number, const char* pWhere) {
                Slot* pFree = nullptr;
                for (Slot& rSlot : sSlots) {
                    if (rSlot.snapshot == nullptr) {
                        pFree = &rSlot;
                        break;
                    }
                }
                NebulaState::Snapshot* const pSnapshot = pFree != nullptr ? NebulaState::create() : nullptr;
                if (pSnapshot == nullptr) {
                    report(pMod, pWhere, cLimitCode, nullptr);
                    return nullptr;
                }
                const u32 generation = pFree->generation + 1;
                const LumaEventNode node = pFree->node;  // queued or not, as the kernel knows it
                *pFree = Slot();
                pFree->node = node;
                pFree->number = number;
                pFree->generation = generation;
                pFree->snapshot = pSnapshot;
                pFree->mod = pMod;
                return pFree;
            }

            void drop(Slot& rSlot) {
                if (rSlot.asked != Asked_Nothing) {
                    sWaiting--;
                }
                rSlot.asked = Asked_Nothing;
                rSlot.eventFn = nullptr;
                NebulaState::destroy(rSlot.snapshot);
                rSlot.snapshot = nullptr;
            }

            void deliver(LumaEventNode* pNode) {
                Slot& rSlot = *reinterpret_cast< Slot* >(pNode);
                if (rSlot.snapshot == nullptr || rSlot.eventFn == nullptr) {
                    return;  // released since
                }
                LumaEvent event = {};
                event.size = sizeof(event);
                event.kind = rSlot.eventKind;
                event.status = rSlot.eventStatus;
                event.value = rSlot.eventWhy;
                event.handle = handleOf(rSlot);
                const LumaEventFn fn = rSlot.eventFn;
                void* const pUser = rSlot.eventUser;
                rSlot.eventFn = nullptr;
                (void)sKernel->call(pNode->mod, LUMA_STATE_NAME, fn, pUser, &event);
            }

            void dropped(LumaEventNode*) {
            }

            void fact(const char* pKey, const Slot& rSlot, NebulaState::Why why) {
                if (!luma::modlog::facts()) {
                    return;
                }
                char stage[96];
                luma::modlog::jsonString(stage, sizeof(stage), NebulaState::stageName(rSlot.snapshot));
                char json[256];
                nebula_snprintf(json, sizeof(json), "{\"state\":%llu,\"why\":%d,\"bytes\":%llu,\"stage\":%s}",
                                static_cast< unsigned long long >(handleOf(rSlot)), static_cast< int >(why),
                                static_cast< unsigned long long >(NebulaState::bytes(rSlot.snapshot)), stage);
                luma::modlog::fact(pKey, json);
            }

            void markMods(Marks* pMarks) {
                pMarks->fx = luma::content::fx::stateMark();
                pMarks->models = luma::content::model::stateMark();
                pMarks->screens = luma::ui::stateMark();
                pMarks->plays = luma::anim::stateMark();
                pMarks->heads = luma::mii::stateMark();
                pMarks->overrides = luma::draw::inst::stateMark();
                pMarks->weak = luma::weak::stateMark();
                pMarks->colliders = luma::game::stateMark();
                luma::player::stateMark(pMarks->players, &pMarks->playerCount, &pMarks->playersMade);
            }

            // What the mods changed in the game's own objects and could not undo from a copy of them is off while the
            // memory is copied: the snapshot holds the game's values, and stateRewound sets what is asked then.
            void stateLift() {
                luma::draw::inst::stateLift();
                luma::content::model::stateLift();
                luma::ui::stateLift();
            }

            void stateLay() {
                luma::ui::stateLay();
                luma::content::model::stateLay();
                luma::draw::inst::stateLay();
            }

            NebulaState::Why captureWorld(Slot& rSlot) {
                stateLift();
                const NebulaState::Why why = NebulaState::capture(rSlot.snapshot);
                stateLay();
                return why;
            }

            NebulaState::Why restoreWorld(Slot& rSlot) {
                const NebulaState::Why why = NebulaState::whyNotRestore(rSlot.snapshot);
                if (why != NebulaState::Why_Fine || NebulaState::isCheckpoint(rSlot.snapshot)) {
                    return why != NebulaState::Why_Fine ? why : NebulaState::restore(rSlot.snapshot);
                }
                const Marks& rMarks = rSlot.marks;
                // Plays on attached models first, then the models and screens they belong to.
                luma::anim::stateRewinding(rMarks.plays);
                luma::draw::inst::stateRewinding(rMarks.overrides);
                luma::mii::stateRewinding(rMarks.heads);
                luma::content::fx::stateRewinding(rMarks.fx);
                luma::content::model::stateRewinding(rMarks.models);
                luma::ui::stateRewinding(rMarks.screens);
                luma::player::stateRewinding(rMarks.playersMade);
                luma::game::stateRewinding(rMarks.colliders);
                // A reference made since the capture may name a block that is another object's again after the restore.
                luma::weak::stateRewinding(rMarks.weak);
                stateLift();
                const NebulaState::Why done = NebulaState::restore(rSlot.snapshot);
                luma::content::fx::stateRewound();
                luma::content::model::stateRewound();
                luma::ui::stateRewound();
                luma::player::stateRewound(rMarks.players, rMarks.playerCount);
                luma::numbers::stateRewound();
                luma::game::stateRewound();
                stateLay();
                return done;
            }

            // ---- Calls ----

            // Arguments of capture and restore common to both, then the slot asked.
            s32 askable(const LumaMod* pMod, const char* pWhere, LumaEventFn fn) {
                if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast< const void* >(fn)) != 1) {
                    report(pMod, pWhere, 101u, "fn");
                    return LUMA_E_ARGUMENT;
                }
                return LUMA_OK;
            }

            void ask(Slot& rSlot, Asked asked, LumaEventFn fn, void* pUser) {
                rSlot.asked = asked;
                rSlot.order = ++sOrder;
                rSlot.fn = fn;
                rSlot.user = pUser;
                sWaiting++;
            }

            int32_t svcCapture(const LumaMod* pMod, uint32_t number, LumaEventFn fn, void* pUser, LumaState* pOut) {
                const char* const pWhere = "state.capture";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (const s32 status = askable(pMod, pWhere, fn); status != LUMA_OK) {
                    return status;
                }
                if (number >= LUMA_STATE_SLOTS) {
                    report(pMod, pWhere, 101u, "slot");
                    return LUMA_E_ARGUMENT;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "out");
                    return LUMA_E_ARGUMENT;
                }
                Slot* pSlot = slotAt(pMod, number);
                if (pSlot != nullptr && pSlot->asked != Asked_Nothing) {
                    return LUMA_E_BUSY;
                }
                const NebulaState::Why why = NebulaState::whyNotCapture();
                if (why != NebulaState::Why_Fine) {
                    if (pSlot != nullptr) {
                        pSlot->why = why;
                    }
                    return statusOf(why);
                }
                if (pSlot == nullptr) {
                    pSlot = take(pMod, number, pWhere);
                    if (pSlot == nullptr) {
                        return LUMA_E_LIMIT;
                    }
                }
                ask(*pSlot, Asked_Capture, fn, pUser);
                (void)luma_value_out(sKernel, pMod, pOut, static_cast< LumaState >(handleOf(*pSlot)));
                return LUMA_OK;
            }

            int32_t svcRestore(const LumaMod* pMod, LumaState state, LumaEventFn fn, void* pUser) {
                const char* const pWhere = "state.restore";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (const s32 status = askable(pMod, pWhere, fn); status != LUMA_OK) {
                    return status;
                }
                Slot* const pSlot = slotOf(pMod, state);
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (pSlot->asked != Asked_Nothing) {
                    return LUMA_E_BUSY;
                }
                const NebulaState::Why why = NebulaState::whyNotRestore(pSlot->snapshot);
                if (why != NebulaState::Why_Fine) {
                    pSlot->why = why;
                    fact("state.refused", *pSlot, why);
                    return statusOf(why);
                }
                ask(*pSlot, Asked_Restore, fn, pUser);
                return LUMA_OK;
            }

            int32_t svcRelease(const LumaMod* pMod, LumaState state) {
                const char* const pWhere = "state.release";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Slot* const pSlot = slotOf(pMod, state);
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                drop(*pSlot);
                return LUMA_OK;
            }

            int32_t whyOut(const LumaMod* pMod, const char* pWhere, uint32_t* pWhy, NebulaState::Why why) {
                if (luma_value_out(sKernel, pMod, pWhy, static_cast< u32 >(why)) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "why");
                    return LUMA_E_ARGUMENT;
                }
                return LUMA_OK;
            }

            int32_t svcCheckCapture(const LumaMod* pMod, uint32_t* pWhy) {
                const char* const pWhere = "state.check_capture";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                return whyOut(pMod, pWhere, pWhy, NebulaState::whyNotCapture());
            }

            int32_t svcCheckRestore(const LumaMod* pMod, LumaState state, uint32_t* pWhy) {
                const char* const pWhere = "state.check_restore";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Slot* const pSlot = slotOf(pMod, state);
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                return whyOut(pMod, pWhere, pWhy, NebulaState::whyNotRestore(pSlot->snapshot));
            }

            int32_t svcInfo(const LumaMod* pMod, LumaState state, LumaStateInfo* pInfo) {
                const char* const pWhere = "state.info";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Slot* const pSlot = slotOf(pMod, state);
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                u32 size = 0;
                if (luma_struct_size(sKernel, pMod, pInfo, &size) != LUMA_OK || size < 16u) {
                    report(pMod, pWhere, 101u, "info");
                    return LUMA_E_ARGUMENT;
                }
                LumaStateInfo info = {};
                info.kind = NebulaState::isCheckpoint(pSlot->snapshot) ? LUMA_STATE_KIND_CHECKPOINT
                            : NebulaState::holds(pSlot->snapshot)      ? LUMA_STATE_KIND_WORLD
                                                                       : LUMA_STATE_KIND_NONE;
                info.why = pSlot->why;
                info.pending = pSlot->asked != Asked_Nothing ? 1u : 0u;
                info.bytes = NebulaState::bytes(pSlot->snapshot);
                info.scenario = NebulaState::scenario(pSlot->snapshot);
                const char* const pStage = NebulaState::stageName(pSlot->snapshot);
                for (u32 i = 0; pStage[i] != '\0' && i + 1 < sizeof(info.stage); i++) {
                    info.stage[i] = pStage[i];
                }
                if (luma_struct_out(sKernel, pMod, pInfo, size, info) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "info");
                    return LUMA_E_ARGUMENT;
                }
                return LUMA_OK;
            }

            int32_t svcExport(const LumaMod* pMod, LumaState state, void* pOut, uint64_t size, uint64_t* pLength) {
                const char* const pWhere = "state.export_bytes";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                Slot* const pSlot = slotOf(pMod, state);
                if (pSlot == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                NebulaCheckpoint point;
                if (!NebulaState::checkpoint(pSlot->snapshot, &point)) {
                    return LUMA_E_STATE;
                }
                if (luma_value_out(sKernel, pMod, pLength, static_cast< uint64_t >(NebulaCheckpointBytes::cBytes)) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "length");
                    return LUMA_E_ARGUMENT;
                }
                if (pOut == nullptr && size != 0) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                if (size < NebulaCheckpointBytes::cBytes) {
                    return LUMA_E_TOO_LARGE;
                }
                u8 bytes[NebulaCheckpointBytes::cBytes];
                NebulaCheckpointBytes::write(point, bytes);
                if (sKernel->copy_out(pMod, pOut, bytes, sizeof(bytes)) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "out");
                    return LUMA_E_ARGUMENT;
                }
                return LUMA_OK;
            }

            int32_t svcImport(const LumaMod* pMod, uint32_t number, const void* pBytes, uint64_t length, LumaState* pOut) {
                const char* const pWhere = "state.import_bytes";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "out");
                    return LUMA_E_ARGUMENT;
                }
                if (length != NebulaCheckpointBytes::cBytes) {
                    return LUMA_E_FORMAT;
                }
                u8 bytes[NebulaCheckpointBytes::cBytes];
                if (pBytes == nullptr || sKernel->copy_in(pMod, bytes, pBytes, sizeof(bytes)) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "bytes");
                    return LUMA_E_ARGUMENT;
                }
                NebulaCheckpoint point;
                if (!NebulaCheckpointBytes::read(bytes, length, &point)) {
                    return LUMA_E_FORMAT;
                }
                if (number >= LUMA_STATE_SLOTS) {
                    report(pMod, pWhere, 101u, "slot");
                    return LUMA_E_ARGUMENT;
                }
                Slot* pSlot = slotAt(pMod, number);
                if (pSlot != nullptr && pSlot->asked != Asked_Nothing) {
                    return LUMA_E_BUSY;
                }
                if (pSlot == nullptr) {
                    pSlot = take(pMod, number, pWhere);
                    if (pSlot == nullptr) {
                        return LUMA_E_LIMIT;
                    }
                }
                NebulaState::setCheckpoint(pSlot->snapshot, point);
                (void)luma_value_out(sKernel, pMod, pOut, static_cast< LumaState >(handleOf(*pSlot)));
                return LUMA_OK;
            }

            const LumaServiceRow cRows[] = {
                {cLimitCode, "State.Limit", {"where", nullptr, nullptr, nullptr}},
            };

            const LumaStateService cTable = {
                {sizeof(LumaStateService), LUMA_STATE_MAJOR, LUMA_STATE_MINOR},
                svcCapture,
                svcRestore,
                svcRelease,
                svcCheckCapture,
                svcCheckRestore,
                svcInfo,
                svcExport,
                svcImport,
            };

            // ---- The provider ----

            void modGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                for (Slot& rSlot : sSlots) {
                    if (rSlot.snapshot != nullptr && rSlot.mod == pMod) {
                        drop(rSlot);
                    }
                }
            }

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_STATE_NAME,
                &cTable.base,
                nullptr,
                cRows,
                sizeof(cRows) / sizeof(cRows[0]),
                nullptr,
                nullptr,
                modGone,
                nullptr,
                registered,
            };
        }  // namespace

        void frameBoundary() {
            while (sWaiting != 0) {
                Slot* pNext = nullptr;
                for (Slot& rSlot : sSlots) {
                    if (rSlot.asked != Asked_Nothing && (pNext == nullptr || rSlot.order < pNext->order)) {
                        pNext = &rSlot;
                    }
                }
                if (pNext == nullptr) {
                    sWaiting = 0;
                    break;
                }
                Slot& rSlot = *pNext;
                const Asked asked = rSlot.asked;
                rSlot.asked = Asked_Nothing;
                sWaiting--;
                const NebulaState::Why why =
                    asked == Asked_Capture ? captureWorld(rSlot) : restoreWorld(rSlot);
                if (asked == Asked_Capture && why == NebulaState::Why_Fine) {
                    markMods(&rSlot.marks);
                }
                rSlot.why = why;
                fact(asked == Asked_Capture ? "state.capture" : "state.restore", rSlot, why);
                if (rSlot.fn == nullptr) {
                    continue;
                }
                rSlot.eventKind = asked == Asked_Capture ? LUMA_STATE_EVENT_CAPTURED : LUMA_STATE_EVENT_RESTORED;
                rSlot.eventStatus = statusOf(why);
                rSlot.eventWhy = why;
                rSlot.eventFn = rSlot.fn;
                rSlot.eventUser = rSlot.user;
                rSlot.node.mod = rSlot.mod;
                rSlot.node.deliver = deliver;
                rSlot.node.drop = dropped;
                (void)sKernel->post(&rSlot.node);
            }
        }

        const LumaServiceProvider* provider() {
            return &cProvider;
        }
    }  // namespace state
}  // namespace luma
