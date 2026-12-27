#include "Game/System/LumaSaveSession.hpp"

#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/LumaSave.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/SaveDataHandleSequence.hpp"
#include "Game/System/SaveDataHandler.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <luma_save.h>
#include <luma_services.h>
#include <nebula_game_api.h>
#include <nebula_module.h>
#include <string.h>

// The session service. The player's save is safe by where requests go, which the host decides (galaxy/session_saves.h);
// this half only asks for that, at a moment when no request is on its way: nothing here writes a file.

namespace luma {
    namespace save {
        namespace {
            const LumaServiceKernel* sKernel = nullptr;
            // The mod that holds the session, null when none is wanted.
            const LumaMod* sOwner = nullptr;
            bool sIn = false;       // the save in memory is a session's (the host's requests go to memory)
            bool sLeaving = false;  // the player's save is being read again
            bool sWanted = false;   // a reset is wanted (sOwner: to enter or change; else to leave)
            bool sTaken = false;    // the reset runs

            // The save the next reset enters with: sSeedSize 0 is an empty one, sSeedPending false leaves the memory's.
            u8* sSeed = nullptr;
            u32 sSeedRoom = 0;
            u32 sSeedSize = 0;
            bool sSeedPending = false;

            const char cName[] = "Nebula.sav";

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg) {
                const char* args[1] = {pArg};
                sKernel->report(pMod, pWhere, code, args, pArg != nullptr ? 1u : 0u);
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

            u32 askHost(u32 mode) {
                return nebula_host()->save_session(nebula_host()->user, mode);
            }

            // The game's save sequence once it has read the save, else null.
            SaveDataHandleSequence* sequence() {
                GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                if (pSystem == nullptr || pSystem->mSequenceDirector == nullptr) {
                    return nullptr;
                }
                SaveDataHandleSequence* const pSequence = pSystem->mSequenceDirector->mSaveDataHandleSequence;
                return pSequence != nullptr && pSequence->mSaveDataHandler != nullptr ? pSequence : nullptr;
            }

            bool seedRoom(u32 size) {
                if (size > sSeedRoom) {
                    u8* const pRoom = new (Arenas::permanent(), 0) u8[size];
                    if (pRoom == nullptr) {
                        return false;
                    }
                    delete[] sSeed;
                    sSeed = pRoom;
                    sSeedRoom = size;
                }
                return true;
            }

            void wantReset() {
                sWanted = true;
            }

            void leave() {
                if (sOwner == nullptr) {
                    return;
                }
                sOwner = nullptr;
                sSeedPending = false;
                sSeedSize = 0;
                wantReset();
            }

            s32 stateOf(const LumaMod* pMod) {
                if (pMod != sOwner) {
                    return sOwner == nullptr && (sIn || sLeaving) ? LUMA_SAVE_SESSION_ENDING : LUMA_SAVE_SESSION_OFF;
                }
                return sIn && !sWanted && !sTaken ? LUMA_SAVE_SESSION_ON : LUMA_SAVE_SESSION_STARTING;
            }

            int32_t svcBegin(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "save.session.begin"); status != LUMA_OK) {
                    return status;
                }
                // Not while another session is, or one is still being left.
                if (sOwner != nullptr || sIn || sLeaving || sTaken) {
                    return LUMA_E_BUSY;
                }
                if (askHost(NEBULA_SAVE_SESSION_OFF) == 0) {
                    return LUMA_E_BUSY;  // a benchmark runs
                }
                sOwner = pMod;
                sSeedPending = false;
                sSeedSize = 0;
                wantReset();
                return LUMA_OK;
            }

            // The bytes as a Nebula.sav in sSeed. LUMA_OK, or the status.
            s32 takeSeed(const LumaMod* pMod, const void* pBytes, u32 size) {
                SaveDataHandleSequence* const pSequence = sequence();
                if (pSequence == nullptr || pSequence->getPreLoadState() == 0 || !pSequence->mSaveDataHandler->isIdle()) {
                    return LUMA_E_BUSY;
                }
                u8* const pCopy = new u8[size];
                if (pCopy == nullptr) {
                    return LUMA_E_MEMORY;
                }
                if (sKernel->copy_in(pMod, pCopy, pBytes, size) != LUMA_OK) {
                    delete[] pCopy;
                    report(pMod, "save.session.seed", 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                SaveDataHandler* const pHandler = pSequence->mSaveDataHandler;
                u8* pSave = nullptr;
                u32 length = 0;
                const u8* pParts[SaveFileId::Kind_Num];
                u32 sizes[SaveFileId::Kind_Num];
                const bool made = SaveDataHandler::splitExport(pCopy, size, pParts, sizes)
                                      ? pHandler->makeSaveOfExport(1, pParts, sizes, &pSave, &length)
                                      : pHandler->convertSave(pCopy, size, &pSave, &length);
                delete[] pCopy;
                if (!made) {
                    return LUMA_E_FORMAT;
                }
                const bool room = seedRoom(length);
                if (room) {
                    memcpy(sSeed, pSave, length);
                    sSeedSize = length;
                }
                delete[] pSave;
                return room ? LUMA_OK : LUMA_E_MEMORY;
            }

            int32_t replaceSave(const LumaMod* pMod, const void* pBytes, uint64_t size) {
                if (sOwner != pMod) {
                    return LUMA_E_ABSENT;
                }
                if (sTaken) {
                    return LUMA_E_BUSY;
                }
                if (size != 0) {
                    if (const s32 status = takeSeed(pMod, pBytes, static_cast< u32 >(size)); status != LUMA_OK) {
                        return status;
                    }
                } else {
                    sSeedSize = 0;
                }
                sSeedPending = true;
                wantReset();
                return LUMA_OK;
            }

            int32_t svcSeed(const LumaMod* pMod, const void* pBytes, uint64_t size) {
                const char* const pWhere = "save.session.seed";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (pBytes == nullptr && size != 0) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                if (size > LUMA_SAVE_SESSION_SEED_MOST) {
                    char text[16];
                    nebula_snprintf(text, sizeof(text), "%u", LUMA_SAVE_SESSION_SEED_MOST);
                    report(pMod, pWhere, 104u, text);
                    return LUMA_E_LIMIT;
                }
                return replaceSave(pMod, pBytes, size);
            }

            int32_t svcClear(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "save.session.clear"); status != LUMA_OK) {
                    return status;
                }
                return replaceSave(pMod, nullptr, 0);
            }

            int64_t svcExport(const LumaMod* pMod, void* pBuf, uint64_t size) {
                const char* const pWhere = "save.session.export_save";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (pBuf == nullptr && size != 0) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                SaveDataHandleSequence* const pSequence = sequence();
                if (stateOf(pMod) != LUMA_SAVE_SESSION_ON || pSequence == nullptr) {
                    return LUMA_E_ABSENT;
                }
                u8* pSave = nullptr;
                u32 length = 0;
                if (!pSequence->mSaveDataHandler->makeSave(&pSave, &length)) {
                    return LUMA_E_MEMORY;
                }
                const u64 given = length < size ? length : size;
                const bool wrote = given == 0 || sKernel->copy_out(pMod, pBuf, pSave, given) == LUMA_OK;
                delete[] pSave;
                if (!wrote) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                return length;
            }

            int32_t svcEnd(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "save.session.end"); status != LUMA_OK) {
                    return status;
                }
                if (sOwner != pMod) {
                    return LUMA_E_ABSENT;
                }
                leave();
                return LUMA_OK;
            }

            int64_t svcState(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "save.session.state"); status != LUMA_OK) {
                    return status;
                }
                return stateOf(pMod);
            }

            void sessionRegistered(void*, const LumaServiceKernel* pKernel) {
                sKernel = pKernel;
            }

            void sessionGone(void*, const LumaMod* pMod) {
                if (sOwner == pMod) {
                    leave();
                }
            }

            const LumaSaveSessionService cTable = {
                {sizeof(LumaSaveSessionService), LUMA_SAVE_SESSION_MAJOR, LUMA_SAVE_SESSION_MINOR},
                svcBegin,
                svcSeed,
                svcExport,
                svcClear,
                svcEnd,
                svcState,
            };

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_SAVE_SESSION_NAME,
                &cTable.base,
                nullptr,
                nullptr,
                0,
                nullptr,
                nullptr,
                sessionGone,
                nullptr,
                sessionRegistered,
            };
        }  // namespace

        bool sessionOn() {
            return sIn || sLeaving;  // left, but the game's data is the session's until the player's save is read
        }

        const LumaServiceProvider* sessionProvider() {
            return &cProvider;
        }

        bool sessionChanging() {
            return sOwner != nullptr || sIn || sLeaving || sTaken || sWanted;
        }

        bool takeSessionReset() {
            if (!sWanted || sTaken) {
                return false;
            }
            sWanted = false;
            sTaken = true;
            return true;
        }

        bool sessionReady() {
            SaveDataHandleSequence* const pSequence = sTaken ? sequence() : nullptr;
            return pSequence == nullptr || pSequence->mSaveDataHandler->isIdle();
        }

        void applySession() {
            if (!sTaken) {
                return;
            }
            if (sOwner == nullptr) {
                if (sIn) {
                    // The player's save is read next; nothing is written until it has been (sessionRead).
                    (void)askHost(NEBULA_SAVE_SESSION_RESTORING);
                    sIn = false;
                    sLeaving = true;
                }
                return;
            }
            if (!sIn) {
                if (askHost(NEBULA_SAVE_SESSION_MEMORY) == 0) {
                    nebula_log("save: no session: a benchmark runs\n");
                    sOwner = nullptr;
                    sSeedPending = false;
                    return;
                }
                sIn = true;
                nebula_log("save: a session save is on; Nebula.sav stays as it is\n");
            }
            if (sSeedPending) {
                // Answered at once: the host keeps a session's files in memory.
                s32 status = NEBULA_SAVE_PENDING;
                NebulaSaveRequest request = {};
                request.op = sSeedSize != 0 ? NEBULA_SAVE_WRITE : NEBULA_SAVE_DELETE;
                request.name = cName;
                request.buffer = sSeed;
                request.size = sSeedSize;
                request.status = &status;
                nebula_host()->save_request(nebula_host()->user, &request);
                sSeedPending = false;
            }
            fileUnloaded();
        }

        void sessionRead() {
            if (!sTaken) {
                return;
            }
            sTaken = false;
            if (sLeaving) {
                (void)askHost(NEBULA_SAVE_SESSION_OFF);
                sLeaving = false;
                fileUnloaded();
                nebula_log("save: the session save is over; the player's save is read again\n");
            }
        }
    }  // namespace save
}  // namespace luma
