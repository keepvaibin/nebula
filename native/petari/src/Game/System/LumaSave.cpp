#include "Game/System/NebulaArena.hpp"
#include "Game/System/ModGalaxyChunk.hpp"
#include "Game/System/LumaSave.hpp"
#include "Game/System/LumaGrowTable.hpp"
#include "Game/System/NebulaHost.hpp"

#include "Game/System/GameDataFunction.hpp"
#include "Game/System/GameDataHolder.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaSaveChunk.hpp"
#include "Game/System/LumaServices.hpp"
#include "Game/System/LumaTime.hpp"
#include "Game/System/GameSequenceDirector.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/SaveDataHandleSequence.hpp"
#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/SaveFileSummary.hpp"
#include "Game/System/SaveRequest.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"
#include <luma_modlog.h>
#include <luma_save.h>
#include <luma_service_provider.h>
#include <luma_services_facts.h>
#include <nebula_game_api.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <nebula_module.h>
#include <stddef.h>

// The save service (docs/modding/reference/services/save.md). Game thread only: the values live in the loaded file's
// GameDataHolder, which the game's save sequence reads on the same thread. No mod, no cost: nothing here runs; the
// chunk is 16 bytes in each file (item 10).

namespace luma {
    namespace save {
        namespace {
            const LumaServiceKernel* sKernel = nullptr;
            // A file was picked on the file-select screen this session (the title's own stage ends it again).
            bool sLoaded = false;

            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg) {
                const char* args[1] = {pArg};
                sKernel->report(pMod, pWhere, code, args, pArg != nullptr ? 1u : 0u);
            }

            void reportLimit(const LumaMod* pMod, const char* pWhere, u32 limit) {
                char text[16];
                nebula_snprintf(text, sizeof(text), "%u", limit);
                report(pMod, pWhere, 104u, text);
            }

            // The mod known and live, on the game thread (services/registry.md 4). LUMA_OK, or the status to return.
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

            // A key by the rule (item 4). A key kept for a mod ("<mod id>/<name>", item 5) is the user files' only: a
            // global file is not read at a FORGET, so save.global takes names alone.
            // A value on its way between a mod and the files (get, set, global.get, global.set): the mod's memory is
            // read and written only through the kernel (M-029). Game thread.
            u8 sValueBytes[LumaSaveChunk::cValueMost];

            bool checkKey(const LumaMod* pMod, const char* pWhere, const char* pKey, bool keptFor = true) {
                if (LumaSaveChunk::isValidKey(pKey)) {
                    bool slash = false;
                    for (const char* p = pKey; *p != '\0'; p++) {
                        slash = slash || *p == '/';
                    }
                    if (keptFor || !slash) {
                        return true;
                    }
                }
                report(pMod, pWhere, 101u, "key");
                return false;
            }

            // A value read into sValueBytes (length its whole size, room what was read of it) into the mod's buf: its
            // length, or a wrong buf when buf cannot take what was read.
            s64 giveValue(const LumaMod* pMod, const char* pWhere, void* pBuf, s64 length, u32 room) {
                const u64 read = static_cast< u64 >(length) < room ? static_cast< u64 >(length) : room;
                if (read != 0 && sKernel->copy_out(pMod, pBuf, sValueBytes, read) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                return length;
            }

            // The loaded file's game data, or null at the title and the file select (item 1: LUMA_E_ABSENT).
            GameDataHolder* loadedHolder() {
                if (!sLoaded || MR::isStageFileSelect()) {
                    return nullptr;
                }
                return GameDataFunction::getCurrentGameDataHolder();
            }

            int64_t svcGet(const LumaMod* pMod, const char* pKeyGiven, void* pBuf, uint64_t size) {
                const char* const pWhere = "save.get";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's key through the kernel (M-029): a longer one than a key can be is a wrong key, as before.
                char key[LUMA_SAVE_KEY_MOST + 2];
                const char* const pKey = pKeyGiven != nullptr ? key : nullptr;
                if (pKeyGiven != nullptr && luma_text_in(sKernel, pMod, pKeyGiven, key) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "key");
                    return LUMA_E_ARGUMENT;
                }
                if (!checkKey(pMod, pWhere, pKey)) {
                    return LUMA_E_ARGUMENT;
                }
                if (pBuf == nullptr && size != 0) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                GameDataHolder* const pHolder = loadedHolder();
                if (pHolder == nullptr || pHolder->getLumaChunk()->isNewer()) {
                    return LUMA_E_ABSENT;  // also a later version's values, kept unread (LumaSaveChunk::isNewer)
                }
                const u32 room = size < LumaSaveChunk::cValueMost ? static_cast< u32 >(size) : LumaSaveChunk::cValueMost;
                const s64 length = pHolder->getLumaChunk()->get(sKernel->mod_id(pMod), pKey, room != 0 ? sValueBytes : nullptr, room);
                return length >= 0 ? giveValue(pMod, pWhere, pBuf, length, room) : LUMA_E_NOT_FOUND;
            }

            int32_t svcSet(const LumaMod* pMod, const char* pKeyGiven, const void* pValueGiven, uint64_t bytes) {
                const char* const pWhere = "save.set";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's key through the kernel (M-029): a longer one than a key can be is a wrong key, as before.
                char key[LUMA_SAVE_KEY_MOST + 2];
                const char* const pKey = pKeyGiven != nullptr ? key : nullptr;
                if (pKeyGiven != nullptr && luma_text_in(sKernel, pMod, pKeyGiven, key) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "key");
                    return LUMA_E_ARGUMENT;
                }
                // Its value copied (at most a value's bytes; more is the limit, below).
                const void* const pValue = pValueGiven != nullptr ? sValueBytes : nullptr;
                if (pValueGiven != nullptr && bytes <= LumaSaveChunk::cValueMost &&
                    sKernel->copy_in(pMod, sValueBytes, pValueGiven, bytes) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "value");
                    return LUMA_E_ARGUMENT;
                }
                if (!checkKey(pMod, pWhere, pKey)) {
                    return LUMA_E_ARGUMENT;
                }
                if (pValue == nullptr && bytes != 0) {
                    report(pMod, pWhere, 101u, "value");
                    return LUMA_E_ARGUMENT;
                }
                GameDataHolder* const pHolder = loadedHolder();
                if (pHolder == nullptr || pHolder->getLumaChunk()->isNewer()) {
                    return LUMA_E_ABSENT;
                }
                if (bytes > LumaSaveChunk::cValueMost) {
                    reportLimit(pMod, pWhere, LumaSaveChunk::cValueMost);
                    return LUMA_E_LIMIT;
                }
                switch (pHolder->getLumaChunk()->set(sKernel->mod_id(pMod), pKey, pValue, static_cast< u32 >(bytes))) {
                case LumaSaveChunk::Result_Ok:
                    return LUMA_OK;
                case LumaSaveChunk::Result_Limit:
                    reportLimit(pMod, pWhere, LumaSaveChunk::cModMost);
                    return LUMA_E_LIMIT;
                case LumaSaveChunk::Result_ChunkFull:
                    reportLimit(pMod, pWhere, LumaSaveChunk::cFileMost);
                    return LUMA_E_LIMIT;
                default:
                    return LUMA_E_MEMORY;
                }
            }

            int32_t svcRemove(const LumaMod* pMod, const char* pKeyGiven) {
                const char* const pWhere = "save.remove";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's key through the kernel (M-029): a longer one than a key can be is a wrong key, as before.
                char key[LUMA_SAVE_KEY_MOST + 2];
                const char* const pKey = pKeyGiven != nullptr ? key : nullptr;
                if (pKeyGiven != nullptr && luma_text_in(sKernel, pMod, pKeyGiven, key) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "key");
                    return LUMA_E_ARGUMENT;
                }
                if (!checkKey(pMod, pWhere, pKey)) {
                    return LUMA_E_ARGUMENT;
                }
                GameDataHolder* const pHolder = loadedHolder();
                if (pHolder == nullptr || pHolder->getLumaChunk()->isNewer()) {
                    return LUMA_E_ABSENT;
                }
                return pHolder->getLumaChunk()->remove(sKernel->mod_id(pMod), pKey) == LumaSaveChunk::Result_Ok ? LUMA_OK
                                                                                                                 : LUMA_E_NOT_FOUND;
            }

            int32_t svcFile(const LumaMod* pMod, uint32_t* pNumber, LumaSaveCharacter* pCharacter) {
                const char* const pWhere = "save.file";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                const bool numberReady = luma_out_ready(sKernel, pMod, pNumber) == LUMA_OK;
                if (!numberReady || luma_out_ready(sKernel, pMod, pCharacter) != LUMA_OK) {
                    report(pMod, pWhere, 101u, !numberReady ? "number" : "character");
                    return LUMA_E_ARGUMENT;
                }
                const GameDataHolder* const pHolder = loadedHolder();
                if (pHolder == nullptr) {
                    return LUMA_E_ABSENT;
                }
                const SaveFileId file = pHolder->getFileId();
                (void)luma_value_out(sKernel, pMod, pNumber, static_cast< uint32_t >(file.mUser));
                (void)luma_value_out(sKernel, pMod, pCharacter,
                                     file.mKind == SaveFileId::Kind_Mario ? LUMA_SAVE_MARIO : LUMA_SAVE_LUIGI);
                return LUMA_OK;
            }

            const LumaSaveService cTable = {
                {sizeof(LumaSaveService), LUMA_SAVE_MAJOR, LUMA_SAVE_MINOR},
                svcGet,
                svcSet,
                svcRemove,
                svcFile,
            };

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            // The chunk's own rows (said by LumaSaveChunk through the mod log, about a file, not reported by a mod).
            const LumaServiceRow cRows[] = {
                {180, "Save.ChunkBroken", {"file", nullptr, nullptr, nullptr}},
                {184, "Save.ChunkTooBig", {"file", nullptr, nullptr, nullptr}},
            };

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_SAVE_NAME,
                &cTable.base,
                nullptr,
                cRows,
                sizeof(cRows) / sizeof(cRows[0]),
                nullptr,
                nullptr,
                nullptr,
                nullptr,
                registered,
            };

            // ---- save.global (item 7): one mod's values across files, in <save root>/<code>/luma/<id>.bin ----
            // The file holds the chunk's data form for that one mod (u16 version, u16 mods 0 or 1, its block), at most
            // 1 MiB. Read through the host's save service as the mod begins, so its first call seldom waits; written whole
            // (atomically, by the host) at the start of the frame after a change, at most one write a mod in flight.

            const u32 cFirstRead = 4096;    // most global files fit; a longer one is read again at its length
            const u32 cCodeGlobalBroken = 185;  // Save.GlobalBroken
            const u32 cCodeGlobalWriteFailed = 186;  // Save.GlobalWriteFailed
            const u32 cRetryFirst = 60;     // frames before a refused write is tried again, doubling to cRetryMost
            const u32 cRetryMost = 3600;
            u32 sFrame = 0;                 // frames the save hook ran (the retries' clock)

            struct GlobalStore {
                GlobalStore() :
                    mNext(nullptr), mMod(nullptr), mValues(nullptr, LUMA_SAVE_GLOBAL_MOST, LUMA_SAVE_GLOBAL_MOST),
                    mBuffer(nullptr), mCapacity(0), mLength(0), mLoaded(0), mWaited(false), mWriting(false), mDirty(false),
                    mSettingAside(false), mBackoff(0), mWaitUntil(0) {
                    mId[0] = '\0';
                    mName[0] = '\0';
                    mBrokenName[0] = '\0';
                }
                ~GlobalStore() { delete[] mBuffer; }

                GlobalStore* mNext;
                const LumaMod* mMod;    // null once the mod ended: the store stays until its request is done
                char mId[LumaSaveChunk::cIdMost + 1];
                char mName[5 + LumaSaveChunk::cIdMost + 5];  // "luma/<id>.bin", held by mRequest while it runs
                char mBrokenName[5 + LumaSaveChunk::cIdMost + 12];  // "luma/<id>.bin.broken", likewise
                LumaSaveChunk mValues;
                SaveRequest mRequest;
                u8* mBuffer;            // the running read's or write's bytes
                u32 mCapacity;
                u32 mLength;            // the read's file length (the host's)
                s32 mLoaded;            // 0 reading, 1 the values are here, < 0 the status every call answers
                bool mWaited;           // a call waited its cWaitNs for the read or the broken file's copy (M-078)
                bool mWriting;
                bool mDirty;            // changed since the last write began
                bool mSettingAside;     // the running write is the broken file's copy (setAside)
                u32 mBackoff;           // frames of the last wait after a refused write; 0 after a write that worked
                u32 mWaitUntil;         // sFrame from which a refused write is tried again
            };
            GlobalStore* sStores = nullptr;

            GlobalStore* storeOf(const LumaMod* pMod) {
                for (GlobalStore* pStore = sStores; pStore != nullptr; pStore = pStore->mNext) {
                    if (pStore->mMod == pMod) {
                        return pStore;
                    }
                }
                return nullptr;
            }

            // An Error about the mod's global file; the place is the file (the rows have no arguments).
            void sayGlobal(const GlobalStore* pStore, u32 code, const char* pRow, const char* pFile) {
                LumaModLogEntry entry = {};
                entry.size = sizeof(entry);
                entry.source = LUMA_MODLOG_CODE;
                entry.level = LUMA_MODLOG_ERROR;
                entry.code = code;
                entry.mod = pStore->mId;
                entry.file = pFile;
                entry.count = 0;
                luma::modlog::add(entry, pRow);
            }

            void saveFrame();

            bool startRead(GlobalStore* pStore, u32 capacity) {
                delete[] pStore->mBuffer;
                const NebulaArena::CurrentScope kept(NebulaArena::kept());  // svc.state
                pStore->mBuffer = new u8[capacity];
                if (pStore->mBuffer == nullptr) {
                    pStore->mCapacity = 0;
                    return false;
                }
                pStore->mCapacity = capacity;
                pStore->mLength = 0;
                pStore->mRequest.setReadSeq(pStore->mName, pStore->mBuffer, capacity, &pStore->mLength);
                pStore->mRequest.start();
                return true;
            }

            // The longest the game thread waits for the host's file thread (M-078): a drive that does not answer (asleep,
            // a network share, a write the system holds) never stops a frame for longer. A local drive answers well
            // inside it, so a mod's first call still finds its values.
            const u64 cWaitNs = 50ull * 1000ull * 1000ull;

            // True when the store's request is done, waited for at most cWaitNs. The host stores the status from its own
            // thread (an acquire load each time round).
            bool waitFor(const GlobalStore* pStore) {
                if (pStore->mRequest.isDone()) {
                    return true;
                }
                const NebulaHostServices* const pHost = nebula_host();
                const u64 until = pHost->clock_ns(pHost->user) + cWaitNs;
                while (!pStore->mRequest.isDone()) {
                    if (pHost->clock_ns(pHost->user) >= until) {
                        return false;
                    }
#if defined(__x86_64__) || defined(__i386__)
                    __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
                    __asm__ volatile("yield");
#endif
                }
                return true;
            }

            // A call's wait: the first one waits up to cWaitNs, later ones only look (a drive that did not answer then
            // stops no later frame). True when the request is done.
            bool waitOnce(GlobalStore* pStore) {
                if (pStore->mWaited) {
                    return pStore->mRequest.isDone();
                }
                pStore->mWaited = true;
                return waitFor(pStore);
            }

            // A file that does not parse: its bytes are written to luma/<id>.bin.broken first (said, naming it; an older
            // copy there is replaced), and luma/<id>.bin is written over only once that copy is down. The values start
            // empty. The read's buffer is the copy's until it is done.
            void setAside(GlobalStore* pStore) {
                sayGlobal(pStore, cCodeGlobalBroken, "Save.GlobalBroken", pStore->mBrokenName);
                pStore->mRequest.setWriteSeq(pStore->mBrokenName, pStore->mBuffer, pStore->mLength);
                pStore->mRequest.start();
                pStore->mWriting = true;
                pStore->mSettingAside = true;
                pStore->mLoaded = 1;
                luma::services::setSaveHook(saveFrame);
            }

            // Game thread: the read begun at the mod's begin, finished and kept. False: still running (waitOnce).
            bool finishRead(GlobalStore* pStore) {
                for (;;) {
                    if (!waitOnce(pStore)) {
                        return false;
                    }
                    const SaveRequest::Result result = pStore->mRequest.getResult();
                    if (result == SaveRequest::Result_Done) {
                        const LumaSaveChunk::Result parsed = pStore->mValues.parse(pStore->mBuffer, pStore->mLength);
                        if (parsed == LumaSaveChunk::Result_NotFound) {
                            setAside(pStore);
                            return true;  // read; the buffer is the copy's now
                        }
                        pStore->mLoaded = parsed == LumaSaveChunk::Result_Memory ? LUMA_E_MEMORY : 1;
                    } else if (result == SaveRequest::Result_NoFile) {
                        pStore->mLoaded = 1;
                    } else if (result == SaveRequest::Result_Corrupted) {
                        // Longer than the buffer: read again at the length the host gave, up to the 1 MiB a file holds.
                        if (pStore->mLength > pStore->mCapacity && pStore->mLength <= LUMA_SAVE_GLOBAL_MOST) {
                            if (startRead(pStore, pStore->mLength)) {
                                pStore->mWaited = false;  // a new read: its own wait
                                continue;
                            }
                            pStore->mLoaded = LUMA_E_MEMORY;
                        } else {
                            // Past the 1 MiB this game writes (a later version's, or no global file at all): never
                            // written over; every call answers LUMA_E_ABSENT.
                            sayGlobal(pStore, cCodeGlobalBroken, "Save.GlobalBroken", pStore->mName);
                            pStore->mLoaded = LUMA_E_ABSENT;
                        }
                    } else {
                        // The file system refused: no values, and nothing is written over the file.
                        pStore->mLoaded = LUMA_E_IO;
                    }
                    break;
                }
                delete[] pStore->mBuffer;
                pStore->mBuffer = nullptr;
                pStore->mCapacity = 0;
                return true;
            }

            void writeDone(GlobalStore* pStore);

            // The mod's store with its values here, or the status to return.
            s32 readyStore(const LumaMod* pMod, GlobalStore** ppStore) {
                GlobalStore* const pStore = storeOf(pMod);
                if (pStore == nullptr) {
                    return LUMA_E_MEMORY;  // no memory for it at the mod's begin
                }
                if (pStore->mLoaded == 0 && !finishRead(pStore)) {
                    return LUMA_E_BUSY;  // the file is still being read (an answer: the header)
                }
                if (pStore->mSettingAside) {
                    // The broken file's copy is still being written: a value set now would be answered OK and then
                    // dropped if the copy were refused, so the copy is waited for here (as the read is).
                    if (!waitOnce(pStore)) {
                        return LUMA_E_BUSY;
                    }
                    writeDone(pStore);
                }
                *ppStore = pStore;
                if (pStore->mLoaded > 0 && pStore->mValues.isNewer()) {
                    return LUMA_E_ABSENT;  // a later version's file: kept, never written (no change reaches it)
                }
                return pStore->mLoaded < 0 ? pStore->mLoaded : LUMA_OK;
            }

            // The whole file to the host. No memory now: stays changed, tried again next frame.
            void startWrite(GlobalStore* pStore) {
                const u32 size = pStore->mValues.getDataSize();
                const NebulaArena::CurrentScope kept(NebulaArena::kept());  // svc.state
                u8* const pBytes = new u8[size];
                if (pBytes == nullptr) {
                    return;
                }
                (void)pStore->mValues.serialize(pBytes, size);  // exactly its size: never short
                delete[] pStore->mBuffer;
                pStore->mBuffer = pBytes;
                pStore->mRequest.setWriteSeq(pStore->mName, pBytes, size);
                pStore->mRequest.start();
                pStore->mWriting = true;
                pStore->mDirty = false;
            }

            // A write the host finished. Refused (a full disk, a locked file): the values stay here and are written whole
            // again after a wait doubling from 1 s to 1 min, said once for each run of refusals. The broken file's copy
            // refused: luma/<id>.bin is never written over this session (every call answers LUMA_E_IO).
            void writeDone(GlobalStore* pStore) {
                const bool written = pStore->mRequest.getResult() == SaveRequest::Result_Done;
                pStore->mWriting = false;
                delete[] pStore->mBuffer;
                pStore->mBuffer = nullptr;
                pStore->mCapacity = 0;
                if (pStore->mSettingAside) {
                    pStore->mSettingAside = false;
                    if (!written) {
                        pStore->mLoaded = LUMA_E_IO;
                        pStore->mDirty = false;
                    }
                    return;
                }
                if (written) {
                    pStore->mBackoff = 0;
                    return;
                }
                if (pStore->mBackoff == 0) {
                    sayGlobal(pStore, cCodeGlobalWriteFailed, "Save.GlobalWriteFailed", pStore->mName);
                }
                pStore->mBackoff = pStore->mBackoff == 0 ? cRetryFirst
                                   : pStore->mBackoff >= cRetryMost / 2 ? cRetryMost
                                                                        : pStore->mBackoff * 2;
                pStore->mWaitUntil = sFrame + pStore->mBackoff;
                pStore->mDirty = true;
            }

            // The frame's start while a store has work: a finished write let go, a changed store written (a refused
            // one once its wait is over), an ended mod's store freed once its request is done. False: none has work.
            bool globalsWork() {
                sFrame++;
                bool more = false;
                for (GlobalStore** ppStore = &sStores; *ppStore != nullptr;) {
                    GlobalStore* const pStore = *ppStore;
                    if (pStore->mWriting && pStore->mRequest.isDone()) {
                        writeDone(pStore);
                    }
                    if (pStore->mDirty && !pStore->mWriting && static_cast< s32 >(sFrame - pStore->mWaitUntil) >= 0) {
                        startWrite(pStore);
                    }
                    if (pStore->mMod == nullptr && !pStore->mDirty && pStore->mRequest.isDone()) {
                        *ppStore = pStore->mNext;
                        delete pStore;
                        continue;
                    }
                    more = more || pStore->mWriting || pStore->mDirty || pStore->mMod == nullptr;
                    ppStore = &pStore->mNext;
                }
                return more;
            }

            bool forgetWork();
            bool offerWork();

            // The save hook (LumaServices::setSaveHook, wakeSaveHook): save.global's stores, a FORGET's files and
            // save.game's replacement. Unhooked when none has work.
            void saveFrame() {
                const bool globals = globalsWork();
                const bool forgets = forgetWork();
                const bool offers = offerWork();
                if (!globals && !forgets && !offers) {
                    luma::services::setSaveHook(nullptr);
                }
            }

            void changed(GlobalStore* pStore) {
                pStore->mDirty = true;
                luma::services::setSaveHook(saveFrame);
            }

            int64_t svcGlobalGet(const LumaMod* pMod, const char* pKeyGiven, void* pBuf, uint64_t size) {
                const char* const pWhere = "save.global.get";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's key through the kernel (M-029): a longer one than a key can be is a wrong key, as before.
                char key[LUMA_SAVE_KEY_MOST + 2];
                const char* const pKey = pKeyGiven != nullptr ? key : nullptr;
                if (pKeyGiven != nullptr && luma_text_in(sKernel, pMod, pKeyGiven, key) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "key");
                    return LUMA_E_ARGUMENT;
                }
                if (!checkKey(pMod, pWhere, pKey, false)) {
                    return LUMA_E_ARGUMENT;
                }
                if (pBuf == nullptr && size != 0) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                GlobalStore* pStore = nullptr;
                if (const s32 status = readyStore(pMod, &pStore); status != LUMA_OK) {
                    return status;
                }
                const u32 room = size < LumaSaveChunk::cValueMost ? static_cast< u32 >(size) : LumaSaveChunk::cValueMost;
                const s64 length = pStore->mValues.get(pStore->mId, pKey, room != 0 ? sValueBytes : nullptr, room);
                return length >= 0 ? giveValue(pMod, pWhere, pBuf, length, room) : LUMA_E_NOT_FOUND;
            }

            int32_t svcGlobalSet(const LumaMod* pMod, const char* pKeyGiven, const void* pValueGiven, uint64_t bytes) {
                const char* const pWhere = "save.global.set";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's key through the kernel (M-029): a longer one than a key can be is a wrong key, as before.
                char key[LUMA_SAVE_KEY_MOST + 2];
                const char* const pKey = pKeyGiven != nullptr ? key : nullptr;
                if (pKeyGiven != nullptr && luma_text_in(sKernel, pMod, pKeyGiven, key) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "key");
                    return LUMA_E_ARGUMENT;
                }
                // Its value copied (at most a value's bytes; more is the limit, below).
                const void* const pValue = pValueGiven != nullptr ? sValueBytes : nullptr;
                if (pValueGiven != nullptr && bytes <= LumaSaveChunk::cValueMost &&
                    sKernel->copy_in(pMod, sValueBytes, pValueGiven, bytes) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "value");
                    return LUMA_E_ARGUMENT;
                }
                if (!checkKey(pMod, pWhere, pKey, false)) {
                    return LUMA_E_ARGUMENT;
                }
                if (pValue == nullptr && bytes != 0) {
                    report(pMod, pWhere, 101u, "value");
                    return LUMA_E_ARGUMENT;
                }
                if (bytes > LumaSaveChunk::cValueMost) {
                    reportLimit(pMod, pWhere, LumaSaveChunk::cValueMost);
                    return LUMA_E_LIMIT;
                }
                GlobalStore* pStore = nullptr;
                if (const s32 status = readyStore(pMod, &pStore); status != LUMA_OK) {
                    return status;
                }
                switch (pStore->mValues.set(pStore->mId, pKey, pValue, static_cast< u32 >(bytes))) {
                case LumaSaveChunk::Result_Ok:
                    changed(pStore);
                    return LUMA_OK;
                case LumaSaveChunk::Result_Limit:
                case LumaSaveChunk::Result_ChunkFull:
                    reportLimit(pMod, pWhere, LUMA_SAVE_GLOBAL_MOST);
                    return LUMA_E_LIMIT;
                default:
                    return LUMA_E_MEMORY;
                }
            }

            int32_t svcGlobalRemove(const LumaMod* pMod, const char* pKeyGiven) {
                const char* const pWhere = "save.global.remove";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's key through the kernel (M-029): a longer one than a key can be is a wrong key, as before.
                char key[LUMA_SAVE_KEY_MOST + 2];
                const char* const pKey = pKeyGiven != nullptr ? key : nullptr;
                if (pKeyGiven != nullptr && luma_text_in(sKernel, pMod, pKeyGiven, key) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "key");
                    return LUMA_E_ARGUMENT;
                }
                if (!checkKey(pMod, pWhere, pKey, false)) {
                    return LUMA_E_ARGUMENT;
                }
                GlobalStore* pStore = nullptr;
                if (const s32 status = readyStore(pMod, &pStore); status != LUMA_OK) {
                    return status;
                }
                if (pStore->mValues.remove(pStore->mId, pKey) != LumaSaveChunk::Result_Ok) {
                    return LUMA_E_NOT_FOUND;
                }
                changed(pStore);
                return LUMA_OK;
            }

            const LumaSaveGlobalService cGlobalTable = {
                {sizeof(LumaSaveGlobalService), LUMA_SAVE_GLOBAL_MAJOR, LUMA_SAVE_GLOBAL_MINOR},
                svcGlobalGet,
                svcGlobalSet,
                svcGlobalRemove,
            };

            // Game thread, before the mod's begin: its file's read starts (no memory: every call answers LUMA_E_MEMORY).
            void globalBegin(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                const char* const pId = sKernel->mod_id(pMod);
                if (pId == nullptr) {
                    return;
                }
                const NebulaArena::CurrentScope kept(NebulaArena::kept());  // svc.state
                GlobalStore* const pStore = new GlobalStore;
                if (pStore == nullptr) {
                    return;
                }
                nebula_snprintf(pStore->mId, sizeof(pStore->mId), "%s", pId);
                nebula_snprintf(pStore->mName, sizeof(pStore->mName), "luma/%s.bin", pStore->mId);
                nebula_snprintf(pStore->mBrokenName, sizeof(pStore->mBrokenName), "luma/%s.bin.broken", pStore->mId);
                pStore->mMod = pMod;
                if (!startRead(pStore, cFirstRead)) {
                    pStore->mLoaded = LUMA_E_MEMORY;
                }
                pStore->mNext = sStores;
                sStores = pStore;
            }

            // After the mod's stop: a change not yet written begins now (the game may end before another frame).
            void globalGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                GlobalStore* const pStore = storeOf(pMod);
                if (pStore == nullptr || !pStore->mDirty) {
                    return;
                }
                if (pStore->mWriting) {
                    if (!waitFor(pStore)) {
                        // The last change is written when this write is done (globalsWork), not waited for here
                        // (M-078): the store stays until then, as an ended mod's does.
                        pStore->mWaitUntil = sFrame;
                        luma::services::setSaveHook(saveFrame);
                        return;
                    }
                    writeDone(pStore);
                }
                if (pStore->mDirty) {
                    startWrite(pStore);  // a refused write's wait is not kept: the game may end before it is over
                }
                luma::services::setSaveHook(saveFrame);
            }

            // Before the mod's memory goes: its store leaves the mod; freed at once, or by frameWork once its request
            // is done (the host holds the bytes until then).
            void globalEnd(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                GlobalStore* const pStore = storeOf(pMod);
                if (pStore == nullptr) {
                    return;
                }
                pStore->mMod = nullptr;
                luma::services::setSaveHook(saveFrame);
            }

            const LumaServiceRow cGlobalRows[] = {
                {185, "Save.GlobalBroken", {nullptr, nullptr, nullptr, nullptr}},
                {186, "Save.GlobalWriteFailed", {nullptr, nullptr, nullptr, nullptr}},
            };

            const LumaServiceProvider cGlobalProvider = {
                sizeof(LumaServiceProvider),
                LUMA_SAVE_GLOBAL_NAME,
                &cGlobalTable.base,
                nullptr,
                cGlobalRows,
                sizeof(cGlobalRows) / sizeof(cGlobalRows[0]),
                nullptr,
                globalBegin,
                globalGone,
                globalEnd,
                nullptr,
            };
        }  // namespace

        // ---- The REMOVED MODS line's half (item 5; luma_service_provider.h luma_save_kept, luma_save_forget) ----
        namespace {
            // Per game-data file in memory (6 users, Mario and Luigi): the mods with values in its chunk. Written on
            // the game thread, read by the host from any thread, both under sKeptLock.
            const u32 cKeptFiles = 12;
            struct KeptRow {
                char mId[LumaSaveChunk::cIdMost + 1];
                u32 mBytes;
            };
            struct KeptFile {
                KeptRow* mRows;
                u32 mCount;
            };
            KeptFile sKeptFiles[cKeptFiles] = {};
            // The ids forgotten this session, as many as memory holds (N-3008): written under sKeptLock (any thread),
            // never changed once counted, so the game thread reads those below a count it took under the lock.
            typedef char ForgetId[LumaSaveChunk::cIdMost + 1];
            luma::GrowTable<ForgetId> sForgetting;
            u32 sForgettingCount = 0;
            u32 sForgetApplied = 0;  // of them, applied by forgetWork (game thread)
            char sKeptLock = 0;

            void lockKept() {
                while (__atomic_test_and_set(&sKeptLock, __ATOMIC_ACQUIRE)) {
#if defined(__x86_64__) || defined(__i386__)
                    __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
                    __asm__ volatile("yield");
#endif
                }
            }

            void unlockKept() {
                __atomic_clear(&sKeptLock, __ATOMIC_RELEASE);
            }

            bool sameId(const char* pA, const char* pB) {
                for (u32 i = 0;; i++) {
                    if (pA[i] != pB[i]) {
                        return false;
                    }
                    if (pA[i] == '\0') {
                        return true;
                    }
                }
            }

            // Under sKeptLock.
            bool isForgotten(const char* pId) {
                for (u32 i = 0; i < sForgettingCount; i++) {
                    if (sameId(sForgetting.at(i), pId)) {
                        return true;
                    }
                }
                return false;
            }

            // A mod id's characters and length as the chunk keeps them (a-z 0-9 - ., 1 to 64).
            bool isIdText(const char* pId) {
                if (pId == nullptr) {
                    return false;
                }
                u32 length = 0;
                for (; pId[length] != '\0'; length++) {
                    const char c = pId[length];
                    if (length >= LumaSaveChunk::cIdMost || !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.')) {
                        return false;
                    }
                }
                return length != 0;
            }

            struct RowsFill {
                KeptRow* mRows;
                u32 mCount;
            };

            // The frame's start after a FORGET (woken from the host's thread): the new ids out of the files in memory at
            // once, the stored ones and the loaded file's values, and when a stored file held values of one, the files
            // written by the quiet save, so a FORGET holds with no save of the player's. Waits while a sequence runs and
            // until the start's read (none read: no stored file has values). False: nothing more to do.
            bool forgetWork() {
                lockKept();
                const u32 count = sForgettingCount;
                unlockKept();
                if (count == sForgetApplied) {
                    return false;
                }
                // Waited for (true: the hook stays) until the game's save sequence is made and its start's read is
                // over. The read always ends: BootScene::exeMountGameData starts it on the one way past the system
                // archive, and exePreLoad leaves state 0 for 1 (read) or 2 (nothing readable) on every path.
                GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                if (pSystem == nullptr || pSystem->mSequenceDirector == nullptr) {
                    return true;
                }
                SaveDataHandleSequence* const pSequence = pSystem->mSequenceDirector->mSaveDataHandleSequence;
                if (pSequence == nullptr || pSequence->mSaveDataHandler == nullptr || pSequence->getPreLoadState() == 0 ||
                    pSequence->isActive()) {
                    return true;
                }
                bool held = false;
                GameDataHolder* const pHolder = loadedHolder();
                for (u32 i = sForgetApplied; i < count; i++) {
                    held = pSequence->mSaveDataHandler->forgetLumaMod(sForgetting.at(i)) || held;
                    if (pHolder != nullptr) {
                        (void)pHolder->forgetModGalaxies(sForgetting.at(i));
                        pHolder->getLumaChunk()->forgetMod(sForgetting.at(i));
                    }
                }
                sForgetApplied = count;
                if (held) {
                    (void)pSequence->startQuietSave();  // false: saves are off; the files in memory are without them
                }
                return false;
            }
        }  // namespace

        void fileStored(u32 index, const u8* pFile, u32 size) {
            if (index >= cKeptFiles) {
                return;
            }
            KeptRow* pRows = nullptr;
            u32 count = 0;
            u32 sizeAt = 0;
            u32 dataAt = 0;
            u32 dataSize = 0;
            // A file without mods' values may still hold a mod's galaxy.
            LumaSaveChunk values(nullptr);
            if (!LumaSaveChunk::findInFile(pFile, size, &sizeAt, &dataAt, &dataSize) ||
                values.parse(pFile + dataAt, dataSize) != LumaSaveChunk::Result_Ok) {
                values.initializeData();
            }
            // A row per mod with values, and per value another mod keeps for a mod ("<id>/" keys): the
            // REMOVED MODS line lists a mod whose only data is what a library keeps for it, and luma_save_kept
            // adds its rows up by id.
            const auto counted = [](void* pUser, const char*, u32, u32) { (*static_cast< u32* >(pUser))++; };
            values.forEachMod(counted, &count);
            values.forEachFor(counted, &count);
            ModGalaxyChunk::forEachOwned(pFile, size, counted, &count);
            const NebulaArena::CurrentScope kept(NebulaArena::kept());  // svc.state
            pRows = count != 0 ? new KeptRow[count] : nullptr;
            if (pRows != nullptr) {
                RowsFill fill = {pRows, 0};
                const auto filled = [](void* pUser, const char* pId, u32 idLength, u32 bytes) {
                    RowsFill& rFill = *static_cast< RowsFill* >(pUser);
                    KeptRow& rRow = rFill.mRows[rFill.mCount++];
                    for (u32 i = 0; i < idLength; i++) {
                        rRow.mId[i] = pId[i];
                    }
                    rRow.mId[idLength] = '\0';
                    rRow.mBytes = bytes;
                };
                values.forEachMod(filled, &fill);
                values.forEachFor(filled, &fill);
                ModGalaxyChunk::forEachOwned(pFile, size, filled, &fill);
            } else {
                count = 0;  // no memory: this file's mods are not counted until it is stored again
            }
            lockKept();
            KeptRow* const pOld = sKeptFiles[index].mRows;
            sKeptFiles[index].mRows = pRows;
            sKeptFiles[index].mCount = count;
            unlockKept();
            delete[] pOld;
        }

        void applyForgets(SaveDataHandler* pHandler, GameDataHolder* pHolder) {
            lockKept();
            const u32 count = sForgettingCount;
            unlockKept();
            // A forgotten mod is a removed one: it cannot come back this session, so its id stays forgotten to the end.
            for (u32 i = 0; i < count; i++) {
                pHandler->forgetLumaMod(sForgetting.at(i));
                if (pHolder != nullptr) {
                    (void)pHolder->forgetModGalaxies(sForgetting.at(i));
                    pHolder->getLumaChunk()->forgetMod(sForgetting.at(i));
                }
            }
        }

        // ---- save.game (item 8): the game's own file out (export_file, take) and in (offer) ----
        namespace {
            const u32 cExportsOpen = 4;   // one mod's open export requests (all mods': as many as memory holds, M-079)
            const u32 cUserFiles = 6;
            const u32 cCodeExported = 181;  // Save.Exported

            struct ExportRequest {
                LumaEventNode mNode;  // first: deliver and drop are given the request through it
                LumaHandle mHandle;   // 0: a free slot
                u32 mFile;
                LumaEventFn mFn;
                void* mUser;
                const u8* mBytes;  // inside its EXPORT event's call only, else null
                u32 mLength;
                bool mTaken;
                bool mCancelled;  // no event: freed at its delivery or drop (the kernel may still hold the node)
            };
            // Every mod's requests, a slot each, reused once freed. The kernel holds a posted request's node by its
            // address, so a slot never moves as the table grows (luma::GrowTable). Game thread only.
            GrowTable<ExportRequest> sExports;
            u32 sExportCount = 0;  // slots made
            LumaHandle sLastExport = 0;

            void sayExported(const LumaMod* pMod, u32 file) {
                char text[4];
                nebula_snprintf(text, sizeof(text), "%u", file);
                LumaModLogEntry entry = {};
                entry.size = sizeof(entry);
                entry.source = LUMA_MODLOG_CODE;
                entry.level = LUMA_MODLOG_NOTE;
                entry.code = cCodeExported;
                entry.mod = sKernel->mod_id(pMod);
                entry.file = "";
                entry.names[0] = "file";
                entry.values[0] = text;
                entry.count = 1;
                entry.row = "Save.Exported";  // a Note from the module's code names its row (else kept as an Error)
                if (entry.mod != nullptr) {
                    luma::modlog::add(entry, "Save.Exported");
                }
            }

            // The game's save sequence once the boot has read the user files into memory (BootScene::exeMountGameData
            // starts the read on the one way past the system archive; exePreLoad leaves state 0 on every path), else
            // null: before it the handler is not made (M-076) or the files in memory are all empty (M-077).
            SaveDataHandleSequence* filesRead() {
                GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
                if (pSystem == nullptr || pSystem->mSequenceDirector == nullptr) {
                    return nullptr;
                }
                SaveDataHandleSequence* const pSequence = pSystem->mSequenceDirector->mSaveDataHandleSequence;
                if (pSequence == nullptr || pSequence->mSaveDataHandler == nullptr || pSequence->getPreLoadState() == 0) {
                    return nullptr;
                }
                return pSequence;
            }

            void freeExport(ExportRequest* pRequest) {
                pRequest->mHandle = 0;
                pRequest->mFn = nullptr;
                pRequest->mUser = nullptr;
                pRequest->mBytes = nullptr;
                pRequest->mLength = 0;
                pRequest->mCancelled = false;
            }

            // The frame's start after the request, or during the boot the first one after the game read the user files
            // (posted again each frame until then): the file as the game would write it now, given in the event's call,
            // then freed with the request.
            void exportDeliver(LumaEventNode* pNode) {
                ExportRequest* const pRequest = reinterpret_cast< ExportRequest* >(pNode);
                if (pRequest->mCancelled) {
                    freeExport(pRequest);
                    return;
                }
                SaveDataHandleSequence* const pSequence = filesRead();
                if (pSequence == nullptr) {
                    if (sKernel->post(pNode) != LUMA_OK) {
                        freeExport(pRequest);  // the mod is gone: no event
                    }
                    return;
                }
                const UserFile* pLoaded = pSequence->getCurrentUserFile();
                if (loadedHolder() == nullptr || pLoaded->mGameDataHolder != loadedHolder() ||
                    pLoaded->mGameDataHolder->getFileId().mUser != static_cast< s32 >(pRequest->mFile)) {
                    pLoaded = nullptr;
                }
                u8* pBytes = nullptr;
                u32 length = 0;
                const SaveDataHandler::ExportResult result =
                    pSequence->mSaveDataHandler->makeExport(static_cast< int >(pRequest->mFile), pLoaded, &pBytes, &length);
                LumaEvent event = {};
                event.size = sizeof(event);
                event.kind = LUMA_SAVE_GAME_EVENT_EXPORT;
                event.handle = pRequest->mHandle;
                event.status = result == SaveDataHandler::Export_Ok      ? LUMA_OK
                               : result == SaveDataHandler::Export_Empty ? LUMA_E_NOT_FOUND
                                                                         : LUMA_E_MEMORY;
                event.value = length;
                pRequest->mBytes = pBytes;
                pRequest->mLength = length;
                pRequest->mTaken = false;
                if (result == SaveDataHandler::Export_Ok) {
                    sayExported(pNode->mod, pRequest->mFile);
                }
                (void)sKernel->call(pNode->mod, LUMA_SAVE_GAME_NAME, pRequest->mFn, pRequest->mUser, &event);
                delete[] pBytes;
                freeExport(pRequest);
            }

            void exportDrop(LumaEventNode* pNode) {
                freeExport(reinterpret_cast< ExportRequest* >(pNode));
            }

            // The mod's open request `handle` (not cancelled), or null.
            ExportRequest* openExport(const LumaMod* pMod, LumaHandle handle) {
                if (handle == 0) {
                    return nullptr;
                }
                for (u32 i = 0; i < sExportCount; i++) {
                    ExportRequest& rRequest = sExports.at(i);
                    if (rRequest.mHandle == handle && rRequest.mNode.mod == pMod && !rRequest.mCancelled) {
                        return &rRequest;
                    }
                }
                return nullptr;
            }

            int32_t svcExport(const LumaMod* pMod, uint32_t file, LumaEventFn fn, void* pUser, LumaHandle* pOut) {
                const char* const pWhere = "save.game.export_file";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (file < 1 || file > cUserFiles) {
                    report(pMod, pWhere, 101u, "file");
                    return LUMA_E_ARGUMENT;
                }
                // The mod's function and out through the kernel (M-029).
                const char* const pUnusable =
                    fn == nullptr || sKernel->mod_code(pMod, reinterpret_cast<const void*>(fn)) != 1 ? "fn"
                    : luma_out_ready(sKernel, pMod, pOut) != LUMA_OK                                ? "out"
                                                                                                    : nullptr;
                if (pUnusable != nullptr) {
                    report(pMod, pWhere, 101u, pUnusable);
                    return LUMA_E_ARGUMENT;
                }
                u32 open = 0;
                ExportRequest* pFree = nullptr;
                for (u32 i = 0; i < sExportCount; i++) {
                    ExportRequest& rRequest = sExports.at(i);
                    if (rRequest.mHandle == 0) {
                        if (pFree == nullptr) {
                            pFree = &rRequest;
                        }
                    } else if (rRequest.mNode.mod == pMod && !rRequest.mCancelled) {
                        open++;
                    }
                }
                if (open >= cExportsOpen) {
                    reportLimit(pMod, pWhere, cExportsOpen);
                    return LUMA_E_LIMIT;
                }
                if (pFree == nullptr) {
                    pFree = sExports.reserve(sExportCount);
                    if (pFree == nullptr) {
                        return LUMA_E_MEMORY;  // an answer (the header)
                    }
                    sExportCount++;
                }
                if (++sLastExport == 0) {
                    ++sLastExport;
                }
                pFree->mNode = {};
                pFree->mNode.mod = pMod;
                pFree->mNode.deliver = exportDeliver;
                pFree->mNode.drop = exportDrop;
                pFree->mHandle = sLastExport;
                pFree->mFile = file;
                pFree->mFn = fn;
                pFree->mUser = pUser;
                pFree->mBytes = nullptr;
                pFree->mLength = 0;
                pFree->mTaken = false;
                pFree->mCancelled = false;
                const s32 posted = sKernel->post(&pFree->mNode);
                if (posted != LUMA_OK) {
                    freeExport(pFree);
                    return posted;
                }
                (void)luma_value_out(sKernel, pMod, pOut, pFree->mHandle);
                return LUMA_PENDING;
            }

            int64_t svcTake(const LumaMod* pMod, LumaHandle handle, void* pBuf, uint64_t size) {
                const char* const pWhere = "save.game.take";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                ExportRequest* const pRequest = openExport(pMod, handle);
                if (pRequest == nullptr || pRequest->mBytes == nullptr || pRequest->mTaken) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                if (pBuf == nullptr && size != 0) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;
                }
                const u32 copied = size < pRequest->mLength ? static_cast< u32 >(size) : pRequest->mLength;
                if (copied != 0 && sKernel->copy_out(pMod, pBuf, pRequest->mBytes, copied) != LUMA_OK) {
                    report(pMod, pWhere, 101u, "buf");
                    return LUMA_E_ARGUMENT;  // not taken: a right buf may take it still
                }
                pRequest->mTaken = true;
                return pRequest->mLength;
            }

            // A file in the mod's data folder: relative, parts split by '/', none empty, "." or "..", no '\' or ':'.
            bool isDataPath(const char* pPath) {
                if (pPath == nullptr || pPath[0] == '\0' || pPath[0] == '/') {
                    return false;
                }
                const char* pPart = pPath;
                for (const char* p = pPath;; p++) {
                    if (*p == '\\' || *p == ':') {
                        return false;
                    }
                    if (*p == '/' || *p == '\0') {
                        const u32 length = static_cast< u32 >(p - pPart);
                        if (length == 0 || (length == 1 && pPart[0] == '.') ||
                            (length == 2 && pPart[0] == '.' && pPart[1] == '.')) {
                            return false;
                        }
                        if (*p == '\0') {
                            return true;
                        }
                        pPart = p + 1;
                    }
                }
            }

            // ---- offer: one at a time across mods. Asked (the screen is up), then on REPLACE kept (the old file's bytes
            // to luma/replaced), then replaced (in memory, written by a quiet save), then its event. ----
            const u32 cOfferMost = 4u << 20;  // two game data files of 1 MiB of mods' values each, and room
            const u32 cCodeOffered = 182;     // Save.Offered
            const u32 cCodeReplaced = 183;    // Save.Replaced
            const LumaServicesFacts* sFacts = nullptr;  // the host's, once before the first mod; game thread

            enum OfferStage {
                Offer_None,      // free
                Offer_Asked,     // the screen is up: the answer comes through offerAnswer
                Offer_Keeping,   // REPLACE: the old file's copy is being written
                Offer_Replacing, // waiting for the game's save sequence to be free
                Offer_Posted,    // the event is with the kernel: freed by deliver or drop
            };

            struct OfferRequest {
                LumaEventNode mNode;  // first: deliver and drop are given the request through it
                LumaHandle mHandle;
                OfferStage mStage;
                bool mClosed;  // cancelled, or the mod stopped: no event; a REPLACE already given still goes through
                LumaEventFn mFn;
                void* mUser;
                char mAsker[LumaSaveChunk::cIdMost + 1];
                u8* mBytes;  // the offered file, whole; the parts point into it
                const u8* mParts[SaveFileId::Kind_Num];
                u32 mSizes[SaveFileId::Kind_Num];
                u32 mFile;    // the user file picked
                s32 mStatus;  // the event's
                u8* mOld;     // the replaced file's bytes while their copy is written
                char mKeepName[48];  // "luma/replaced/<date>-file<n>.bin", held by mKeep while it runs
                SaveRequest mKeep;
            };
            OfferRequest* sOffer = nullptr;  // made at the first offer; never freed (mKeep may be the host's)
            UserFile* sOfferRead = nullptr;  // the files' reading for the screen; made at the first offer

            void sayFileNote(const LumaMod* pMod, const char* pId, u32 code, const char* pRow, u32 file) {
                char text[4];
                nebula_snprintf(text, sizeof(text), "%u", file);
                LumaModLogEntry entry = {};
                entry.size = sizeof(entry);
                entry.source = LUMA_MODLOG_CODE;
                entry.level = LUMA_MODLOG_NOTE;
                entry.code = code;
                entry.mod = pMod != nullptr ? sKernel->mod_id(pMod) : nullptr;
                if (entry.mod == nullptr) {
                    entry.mod = pId;  // the mod stopped since: its id as the request kept it
                }
                entry.file = "";
                entry.names[0] = "file";
                entry.values[0] = text;
                entry.count = 1;
                entry.row = pRow;
                luma::modlog::add(entry, pRow);
            }

            void offerFree() {
                delete[] sOffer->mBytes;
                delete[] sOffer->mOld;
                sOffer->mBytes = nullptr;
                sOffer->mOld = nullptr;
                sOffer->mHandle = 0;
                sOffer->mStage = Offer_None;
                sOffer->mClosed = false;
                sOffer->mFn = nullptr;
                sOffer->mUser = nullptr;
            }

            void offerDeliver(LumaEventNode* pNode) {
                // The request is closed before its event is given: the mod may make its next offer from the event.
                OfferRequest* const pRequest = reinterpret_cast< OfferRequest* >(pNode);
                const bool closed = pRequest->mClosed;
                const LumaMod* const pMod = pNode->mod;
                const LumaEventFn fn = pRequest->mFn;
                void* const pUser = pRequest->mUser;
                LumaEvent event = {};
                event.size = sizeof(event);
                event.kind = LUMA_SAVE_GAME_EVENT_OFFER;
                event.handle = pRequest->mHandle;
                event.status = pRequest->mStatus;
                event.value = pRequest->mStatus == LUMA_OK ? pRequest->mFile : 0u;
                offerFree();
                if (!closed) {
                    (void)sKernel->call(pMod, LUMA_SAVE_GAME_NAME, fn, pUser, &event);
                }
            }

            void offerDrop(LumaEventNode*) {
                offerFree();
            }

            // The request's end: its event at the next frame's start, or nothing when it was closed.
            void offerPost(s32 status) {
                sOffer->mStatus = status;
                if (sOffer->mClosed || sKernel->post(&sOffer->mNode) != LUMA_OK) {
                    offerFree();
                    return;
                }
                sOffer->mStage = Offer_Posted;
            }

            // A file's last save (the config's, local seconds from 2000) as Unix seconds UTC: the local clock's offset
            // from the host's UTC clock now, to the quarter hour (a save made across a summer-time change is an hour
            // off). 0: never saved, or no UTC clock.
            int64_t unixSaved(NebulaCalendar::SaveTime saved) {
                if (saved <= 0 || sFacts == nullptr || sFacts->utc_ns == nullptr) {
                    return 0;
                }
                const int64_t cFrom1970 = 946684800;  // 2000-01-01 00:00 in Unix seconds
                const int64_t utc = sFacts->utc_ns() / 1000000000;
                int64_t offset = NebulaCalendar::now() + cFrom1970 - utc;
                offset = (offset >= 0 ? offset + 450 : offset - 450) / 900 * 900;
                return saved + cFrom1970 - offset;
            }

            // One file as the screen shows it, from its parts as Nebula.sav holds them (user `user`, 1 to 6). False:
            // the config or the last character's game data does not load (a broken file).
            bool readFile(int user, const u8* const ppParts[], const u32 pSizes[], LumaOfferFile* pOut) {
                *pOut = {};
                SaveFileSummary summary;
                if (!readSaveFileSummary(sOfferRead, user, ppParts, pSizes, &summary)) {
                    return false;
                }
                if (summary.mExists) {
                    pOut->exists = 1;
                    pOut->saved = unixSaved(summary.mSaved);
                    pOut->luigi = summary.mLuigi ? 1u : 0u;
                    pOut->stars = summary.mStars;
                }
                return true;
            }

            // The loaded user file (1 to 6) and its game data, or 0 at the title and the file select.
            int loadedUser(GameDataHolder** ppHolder) {
                GameDataHolder* const pHolder = loadedHolder();
                *ppHolder = pHolder;
                return pHolder != nullptr ? pHolder->getFileId().mUser : 0;
            }

            // The screen's facts: the offered file (false: broken) and the six in memory, the loaded one as played now.
            bool offerFacts(SaveDataHandler* pHandler, LumaOfferFacts* pFacts) {
                *pFacts = {};
                if (!readFile(1, sOffer->mParts, sOffer->mSizes, &pFacts->offered) || pFacts->offered.exists == 0) {
                    return false;  // an empty file offered is not a game file either
                }
                // The other character's game data, when it has some, must load too: it is written whole.
                const SaveFileId::Kind other =
                    pFacts->offered.luigi != 0 ? SaveFileId::Kind_Mario : SaveFileId::Kind_Luigi;
                if (sOffer->mSizes[other] != 0) {
                    sOfferRead->resetAllData();
                    sOfferRead->loadFromGameDataBinary({other, 1}, sOffer->mParts[other], sOffer->mSizes[other]);
                    if (sOfferRead->mIsGameDataCorrupted) {
                        return false;
                    }
                }
                GameDataHolder* pLoaded = nullptr;
                const int loaded = loadedUser(&pLoaded);
                for (u32 n = 1; n <= cUserFiles; n++) {
                    LumaOfferFile& rFile = pFacts->files[n - 1];
                    if (static_cast< int >(n) == loaded) {
                        rFile.exists = 1;
                        rFile.in_play = 1;
                        rFile.luigi = pLoaded->isDataMario() ? 0u : 1u;
                        rFile.stars = static_cast< u32 >(pLoaded->calcCurrentPowerStarNum());
                        rFile.saved = unixSaved(SingletonHolder< GameSystem >::get()
                                                    ->mSequenceDirector->mSaveDataHandleSequence->getCurrentUserFile()
                                                    ->getLastModified());
                        continue;
                    }
                    const u8* parts[SaveFileId::Kind_Num];
                    u32 sizes[SaveFileId::Kind_Num];
                    for (u32 kind = 0; kind < SaveFileId::Kind_Num; kind++) {
                        parts[kind] = pHandler->getFile({static_cast< SaveFileId::Kind >(kind), static_cast< s32 >(n)},
                                                        &sizes[kind]);
                    }
                    if (!readFile(static_cast< int >(n), parts, sizes, &rFile)) {
                        rFile = {};  // a file in memory that does not load shows as empty (the game's own file
                        rFile.exists = 1;  // select shows it as broken): pickable, nothing summed
                    }
                }
                return true;
            }

            // The offer screen's answer (the host's, at a frame's start). `pContext` is the request's handle: an answer
            // to a request closed since (cancel, the mod gone) finds another handle or none, and is dropped.
            void offerAnswer(void* pContext, int32_t status, uint32_t file) {
                if (sOffer == nullptr || sOffer->mStage != Offer_Asked ||
                    sOffer->mHandle != static_cast< LumaHandle >(reinterpret_cast< uintptr_t >(pContext))) {
                    return;
                }
                if (status != LUMA_OK || file < 1 || file > cUserFiles) {
                    offerPost(LUMA_E_DENIED);
                    return;
                }
                sOffer->mFile = file;
                sayFileNote(sOffer->mNode.mod, sOffer->mAsker, cCodeOffered, "Save.Offered", file);
                // The old file's bytes first (J-SV5): as an export of it reads them (it is not the loaded one).
                SaveDataHandler* const pHandler =
                    SingletonHolder< GameSystem >::get()->mSequenceDirector->mSaveDataHandleSequence->mSaveDataHandler;
                u32 length = 0;
                const SaveDataHandler::ExportResult made = pHandler->makeExport(static_cast< int >(file), nullptr, &sOffer->mOld, &length);
                if (made == SaveDataHandler::Export_Memory) {
                    offerPost(LUMA_E_MEMORY);
                    return;
                }
                if (made == SaveDataHandler::Export_Ok) {
                    const NebulaCalendar::Date date = NebulaCalendar::toDate(NebulaCalendar::now());
                    nebula_snprintf(sOffer->mKeepName, sizeof(sOffer->mKeepName),
                                    "luma/replaced/%04d-%02d-%02d-%02d%02d%02d-file%u.bin", date.mYear, date.mMonth,
                                    date.mDay, date.mHour, date.mMinute, date.mSecond, file);
                    sOffer->mKeep.setWriteSeq(sOffer->mKeepName, sOffer->mOld, length);
                    sOffer->mKeep.start();
                    sOffer->mStage = Offer_Keeping;
                } else {
                    sOffer->mStage = Offer_Replacing;  // an empty file: nothing to keep
                }
                luma::services::setSaveHook(saveFrame);
            }

            // The save hook's part: the kept copy waited for, then the replacement once the game's save sequence is
            // free. True while there is work.
            bool offerWork() {
                if (sOffer == nullptr) {
                    return false;
                }
                if (sOffer->mStage == Offer_Keeping) {
                    if (!sOffer->mKeep.isDone()) {
                        return true;
                    }
                    delete[] sOffer->mOld;
                    sOffer->mOld = nullptr;
                    if (sOffer->mKeep.getResult() != SaveRequest::Result_Done) {
                        nebula_log("LumaCore save: the old file %u could not be kept (%d); it was not replaced\n",
                                   sOffer->mFile, static_cast< int >(sOffer->mKeep.getResult()));
                        offerPost(LUMA_E_IO);
                        return false;
                    }
                    nebula_log("LumaCore save: file %u kept as %s before %s's file replaces it\n", sOffer->mFile,
                               sOffer->mKeepName, sOffer->mAsker);
                    sOffer->mStage = Offer_Replacing;
                }
                if (sOffer->mStage != Offer_Replacing) {
                    return false;
                }
                // As a FORGET's save waits (forgetWork): the sequence made, its start's read over, no sequence running,
                // no request with the host. requestSaveSaveData init()s the one SaveRequest: never under the sequence.
                SaveDataHandleSequence* const pSequence =
                    SingletonHolder< GameSystem >::get()->mSequenceDirector->mSaveDataHandleSequence;
                SaveDataHandler* const pHandler = pSequence->mSaveDataHandler;
                if (pSequence->getPreLoadState() == 0 || pSequence->isActive() || !pHandler->isDone()) {
                    return true;
                }
                if (pSequence->isQuietSaveOff()) {
                    offerPost(LUMA_E_IO);  // saves are off: a file replaced now would never be written
                    return false;
                }
                GameDataHolder* pLoaded = nullptr;
                if (loadedUser(&pLoaded) == static_cast< int >(sOffer->mFile)) {
                    offerPost(LUMA_E_DENIED);  // loaded since the answer: never replaced under the player
                    return false;
                }
                pHandler->replaceUserFile(static_cast< int >(sOffer->mFile), sOffer->mParts, sOffer->mSizes);
                (void)pSequence->startQuietSave();  // checked above: it starts
                sayFileNote(sOffer->mNode.mod, sOffer->mAsker, cCodeReplaced, "Save.Replaced", sOffer->mFile);
                offerPost(LUMA_OK);
                return false;
            }

            int32_t svcOffer(const LumaMod* pMod, const char* pPathGiven, LumaEventFn fn, void* pUser, LumaHandle* pOut) {
                const char* const pWhere = "save.game.offer";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                // The mod's path through the kernel (M-029).
                char path[1024];
                const char* const pPath = pPathGiven != nullptr ? path : nullptr;
                if ((pPathGiven != nullptr && luma_text_in(sKernel, pMod, pPathGiven, path) != LUMA_OK) || !isDataPath(pPath)) {
                    report(pMod, pWhere, 101u, "path");
                    return LUMA_E_ARGUMENT;
                }
                // The mod's function and out through the kernel (M-029).
                const char* const pUnusable =
                    fn == nullptr || sKernel->mod_code(pMod, reinterpret_cast<const void*>(fn)) != 1 ? "fn"
                    : luma_out_ready(sKernel, pMod, pOut) != LUMA_OK                                ? "out"
                                                                                                    : nullptr;
                if (pUnusable != nullptr) {
                    report(pMod, pWhere, 101u, pUnusable);
                    return LUMA_E_ARGUMENT;
                }
                const LumaServicesFacts* const pFacts = sFacts;
                if (pFacts == nullptr || pFacts->size < offsetof(LumaServicesFacts, close_offer) + sizeof(pFacts->close_offer) ||
                    pFacts->data_file == nullptr || pFacts->ask_offer == nullptr || pFacts->close_offer == nullptr) {
                    return LUMA_E_ABSENT;  // a host without the offer's half
                }
                // Before the boot read the user files the screen would show them all empty: not now (M-077).
                SaveDataHandleSequence* const pSequence = filesRead();
                if (pSequence == nullptr) {
                    return LUMA_E_BUSY;
                }
                SaveDataHandler* const pHandler = pSequence->mSaveDataHandler;
                // Not while a session save is (save.session): the offer replaces one of the player's files.
                if (sessionChanging() || (sOffer != nullptr && sOffer->mStage != Offer_None) || luma::time::isWorldHeld() ||
                    (MR::isExistSceneObj(SceneObj_DemoDirector) && MR::isDemoActive())) {
                    return LUMA_E_BUSY;
                }
                const char* const pId = sKernel->mod_id(pMod);
                u32 length = 0;
                s32 found = pFacts->data_file(pId, pPath, nullptr, 0, &length);
                if (found == LUMA_E_IO) {
                    return LUMA_E_IO;
                }
                if (found != LUMA_OK) {
                    return LUMA_E_NOT_FOUND;  // none, a folder, or through a link: no file there for the mod
                }
                if (sOffer == nullptr) {
                    const NebulaArena::CurrentScope kept(NebulaArena::kept());  // svc.state
                    sOffer = new OfferRequest();
                    sOfferRead = sOffer != nullptr ? new UserFile() : nullptr;
                    if (sOffer == nullptr || sOfferRead == nullptr) {
                        delete sOffer;
                        sOffer = nullptr;
                        return LUMA_E_MEMORY;
                    }
                    sOffer->mBytes = nullptr;
                    sOffer->mOld = nullptr;
                    sOffer->mStage = Offer_None;
                }
                if (++sLastExport == 0) {  // one count for both kinds of request: a handle names one
                    ++sLastExport;
                }
                OfferRequest& rOffer = *sOffer;
                rOffer.mNode = {};
                rOffer.mNode.mod = pMod;
                rOffer.mNode.deliver = offerDeliver;
                rOffer.mNode.drop = offerDrop;
                rOffer.mHandle = sLastExport;
                rOffer.mClosed = false;
                rOffer.mFn = fn;
                rOffer.mUser = pUser;
                rOffer.mFile = 0;
                rOffer.mStatus = LUMA_OK;
                nebula_snprintf(rOffer.mAsker, sizeof(rOffer.mAsker), "%s", pId);
                // A file past the room is not a game file: its event says so, as a broken one's does.
                bool good = length <= cOfferMost;
                if (good) {
                    const NebulaArena::CurrentScope kept(NebulaArena::kept());  // svc.state
                    rOffer.mBytes = new u8[length != 0 ? length : 1];
                    if (rOffer.mBytes == nullptr) {
                        rOffer.mHandle = 0;
                        return LUMA_E_MEMORY;
                    }
                    u32 read = 0;
                    found = pFacts->data_file(pId, pPath, rOffer.mBytes, length, &read);
                    if (found != LUMA_OK || read != length) {
                        offerFree();
                        return found == LUMA_E_NOT_FOUND ? LUMA_E_NOT_FOUND : LUMA_E_IO;  // gone or changed meanwhile
                    }
                    good = SaveDataHandler::splitExport(rOffer.mBytes, length, rOffer.mParts, rOffer.mSizes);
                }
                LumaOfferFacts facts;
                good = good && offerFacts(pHandler, &facts);
                rOffer.mStage = Offer_Asked;
                (void)luma_value_out(sKernel, pMod, pOut, rOffer.mHandle);
                if (!good) {
                    offerPost(LUMA_E_FORMAT);  // never shown (item 8)
                    return LUMA_PENDING;
                }
                const s32 asked = pFacts->ask_offer(&facts, pId, offerAnswer,
                                                    reinterpret_cast< void* >(static_cast< uintptr_t >(rOffer.mHandle)));
                if (asked != LUMA_PENDING) {
                    offerFree();
                    (void)luma_value_out(sKernel, pMod, pOut, LumaHandle(0));
                    return asked == LUMA_E_BUSY ? LUMA_E_BUSY : LUMA_E_ABSENT;  // a screen is up; no menu in this host
                }
                return LUMA_PENDING;
            }

            // Cancel or the mod's stop: the screen closes as no; after REPLACE the replacement still goes; no event.
            void offerClose(const LumaMod* pMod) {
                if (sOffer == nullptr || sOffer->mStage == Offer_None || sOffer->mNode.mod != pMod || sOffer->mClosed) {
                    return;
                }
                sOffer->mClosed = true;
                if (sOffer->mStage == Offer_Asked) {
                    sFacts->close_offer(sOffer->mAsker);
                    offerFree();
                }
            }

            int32_t svcCancel(const LumaMod* pMod, LumaHandle handle) {
                const char* const pWhere = "save.game.cancel";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (handle != 0 && sOffer != nullptr && sOffer->mStage != Offer_None && sOffer->mHandle == handle &&
                    sOffer->mNode.mod == pMod && !sOffer->mClosed) {
                    offerClose(pMod);
                    return LUMA_OK;
                }
                ExportRequest* const pRequest = openExport(pMod, handle);
                if (pRequest == nullptr) {
                    report(pMod, pWhere, 102u, nullptr);
                    return LUMA_E_HANDLE;
                }
                // Queued: freed at its delivery, with no event. Inside its own call: freed when the call returns.
                pRequest->mCancelled = true;
                return LUMA_OK;
            }

            const LumaSaveGameService cGameTable = {
                {sizeof(LumaSaveGameService), LUMA_SAVE_GAME_MAJOR, LUMA_SAVE_GAME_MINOR},
                svcExport,
                svcTake,
                svcOffer,
                svcCancel,
            };

            // After the mod's stop: nothing more for it (a queued request is dropped by the kernel, or freed at delivery).
            void gameGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                for (u32 i = 0; i < sExportCount; i++) {
                    ExportRequest& rRequest = sExports.at(i);
                    if (rRequest.mHandle != 0 && rRequest.mNode.mod == pMod) {
                        rRequest.mCancelled = true;
                    }
                }
                offerClose(pMod);
            }

            const LumaServiceRow cGameRows[] = {
                {181, "Save.Exported", {"file", nullptr, nullptr, nullptr}},
                {182, "Save.Offered", {"file", nullptr, nullptr, nullptr}},
                {183, "Save.Replaced", {"file", nullptr, nullptr, nullptr}},
            };

            const LumaServiceProvider cGameProvider = {
                sizeof(LumaServiceProvider),
                LUMA_SAVE_GAME_NAME,
                &cGameTable.base,
                nullptr,
                cGameRows,
                sizeof(cGameRows) / sizeof(cGameRows[0]),
                nullptr,
                nullptr,
                gameGone,
                nullptr,
                nullptr,
            };
        }  // namespace

        void fileLoaded() {
            sLoaded = true;
        }

        void fileUnloaded() {
            sLoaded = false;
        }

        const UserFile* loadedFile() {
            return loadedHolder() == nullptr
                       ? nullptr
                       : SingletonHolder< GameSystem >::get()->mSequenceDirector->mSaveDataHandleSequence->getCurrentUserFile();
        }

        void setFacts(const LumaServicesFacts* pFacts) {
            sFacts = pFacts;
        }

        const LumaServiceProvider* provider() {
            return &cProvider;
        }

        const LumaServiceProvider* globalProvider() {
            return &cGlobalProvider;
        }

        const LumaServiceProvider* gameProvider() {
            return &cGameProvider;
        }
    }
}

extern "C" {
NEBULA_GAME_API void luma_save_kept(LumaSaveKeptFn fn, void* user) {
    using namespace luma::save;
    if (fn == nullptr) {
        return;
    }
    // The pairs copied under the lock, fn called after it: room for every row (a file stored meanwhile may add some:
    // counted again until the room holds).
    KeptRow* pOut = nullptr;
    u32 room = 0;
    u32 out = 0;
    for (;;) {
        lockKept();
        u32 rows = 0;
        for (u32 f = 0; f < cKeptFiles; f++) {
            rows += sKeptFiles[f].mCount;
        }
        if (rows <= room) {
            break;  // still locked: the copy below
        }
        unlockKept();
        delete[] pOut;
        pOut = new KeptRow[rows];
        room = pOut != nullptr ? rows : 0;
        if (pOut == nullptr) {
            return;  // no memory: nothing given this time
        }
    }
    for (u32 f = 0; f < cKeptFiles; f++) {
        for (u32 r = 0; r < sKeptFiles[f].mCount; r++) {
            const char* const pId = sKeptFiles[f].mRows[r].mId;
            // Each id once, at its first file, with its bytes over every file.
            bool earlier = false;
            for (u32 g = 0; g <= f && !earlier; g++) {
                for (u32 s = 0; s < (g < f ? sKeptFiles[g].mCount : r); s++) {
                    if (sameId(sKeptFiles[g].mRows[s].mId, pId)) {
                        earlier = true;
                        break;
                    }
                }
            }
            if (earlier || isForgotten(pId)) {
                continue;
            }
            u32 bytes = 0;  // at most 12 files of 256 KiB
            for (u32 g = f; g < cKeptFiles; g++) {
                for (u32 s = 0; s < sKeptFiles[g].mCount; s++) {
                    if (sameId(sKeptFiles[g].mRows[s].mId, pId)) {
                        bytes += sKeptFiles[g].mRows[s].mBytes;
                    }
                }
            }
            nebula_snprintf(pOut[out].mId, sizeof(pOut[out].mId), "%s", pId);
            pOut[out].mBytes = bytes;
            out++;
        }
    }
    unlockKept();
    for (u32 i = 0; i < out; i++) {
        fn(user, pOut[i].mId, pOut[i].mBytes);
    }
    delete[] pOut;
}

NEBULA_GAME_API void luma_save_forget(const char* id) {
    using namespace luma::save;
    if (!isIdText(id)) {
        return;
    }
    lockKept();
    const bool known = isForgotten(id);
    ForgetId* const pRoom = known ? nullptr : sForgetting.reserve(sForgettingCount);
    if (pRoom != nullptr) {
        nebula_snprintf(*pRoom, sizeof(*pRoom), "%s", id);
        sForgettingCount++;
    }
    unlockKept();
    if (!known && pRoom == nullptr) {
        nebula_log("LumaCore save: no memory to forget %s (FORGET it after a restart)\n", id);
    } else if (!known) {
        luma::services::wakeSaveHook(saveFrame);
    }
}
}
