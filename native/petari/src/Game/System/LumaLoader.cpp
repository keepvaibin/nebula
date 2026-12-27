#include "Game/System/NebulaArena.hpp"
#include "Game/System/LumaLoader.hpp"
#include "Game/System/LumaNeeds.hpp"

#include "Game/NameObj/NameObj.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaHook.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaServices.hpp"
#include "Game/System/LumaTypes.hpp"
#include "Game/System/LumaClasses.hpp"
#include "Game/System/LumaMake.hpp"
#include "Game/System/LumaGuard.hpp"
#include "Game/System/LumaGrowTable.hpp"
#include "Game/System/LumaNumbers.hpp"
#include "Game/System/LumaWeak.hpp"
#include "Game/System/LumaText.hpp"
#include "Game/System/NebulaText.hpp"
#include <luma_host.h>
#include <luma_modlog.h>
#include <nebula_format.h>
#include <nebula_game_api.h>
#include <nebula_mod_id.h>
#include <nebula_module.h>
#include <stddef.h>
#include <stdlib.h>

namespace luma {
    // `count` zeroed items of `size` bytes from the module's malloc (it has no calloc); null when there is no memory or
    // the size does not fit.
    static void* zeroed(size_t count, size_t size) {
        if (size != 0 && count > static_cast<size_t>(-1) / size) {
            return nullptr;
        }
        const size_t bytes = count * size;
        unsigned char* const p = static_cast<unsigned char*>(::malloc(bytes != 0 ? bytes : 1));
        if (p != nullptr) {
            for (size_t i = 0; i < bytes; i++) {
                p[i] = 0;
            }
        }
        return p;
    }

    // One block a mod took with core->alloc, just before the bytes it gives. `free` reads it only after finding the
    // pointer in the mod's own set; the check word is a second check.
    // A block alloc gave a mod: its bytes, with kGuardBytes of guard on either side that the mod must not write (an
    // index -1, or one past the end, lands there and not on malloc's own records). What the kernel knows of the block
    // (where malloc's memory starts, its size) is in the mod's BlockSet, never in memory the mod can reach.
    const u32 kGuardBytes = 16;
    const uintptr_t kBlockCheck = static_cast<uintptr_t>(0x4C554D41424C4B21ull);

    // The guard's bytes for the block at `at`: a pattern of the address, so a block's guard is not another's.
    u8 guardByte(uintptr_t at, u32 i) { return static_cast<u8>(((at ^ kBlockCheck) >> ((i & 7u) * 8u)) ^ (i * 0x3Bu)); }

    void putGuards(uintptr_t at, u64 size) {
        u8* const pBefore = reinterpret_cast<u8*>(at) - kGuardBytes;
        u8* const pAfter = reinterpret_cast<u8*>(at) + size;
        for (u32 i = 0; i < kGuardBytes; i++) {
            pBefore[i] = guardByte(at, i);
            pAfter[i] = guardByte(at, i + kGuardBytes);
        }
    }

    // Which guard the mod wrote over: 0 none, 1 the one before its bytes, 2 the one after (1 when both).
    u32 guardWritten(uintptr_t at, u64 size) {
        const u8* const pBefore = reinterpret_cast<const u8*>(at) - kGuardBytes;
        const u8* const pAfter = reinterpret_cast<const u8*>(at) + size;
        for (u32 i = 0; i < kGuardBytes; i++) {
            if (pBefore[i] != guardByte(at, i)) {
                return 1;
            }
        }
        for (u32 i = 0; i < kGuardBytes; i++) {
            if (pAfter[i] != guardByte(at, i + kGuardBytes)) {
                return 2;
            }
        }
        return 0;
    }

    // One thing a mod's code reported: its place and code, its args the first time, how often.
    const u32 kReportArgs = 8;
    const u32 kReportsKept = 256;
    struct Report {
        char* file;  // copied
        u32 line;
        u32 code;
        char* args[kReportArgs];  // copied; past kReportArgs, `cut`
        u32 argCount;
        bool cut;
        u64 count;
        const luma::modlog::Entry* entry;  // its entry in the mod log, counted with it; null: not kept
    };

    // One block alloc gave a mod: the address it gave, what malloc gave, the size the mod asked for.
    struct BlockSlot {
        uintptr_t at;  // 0: an empty slot; 1: a taken-out one
        void* start;
        u64 size;
    };

    // The blocks alloc gave one mod, by address: open addressing, kept at most half full.
    struct BlockSet {
        BlockSlot* slots;
        u32 capacity;  // a power of two, or 0
        u32 used;      // live and taken-out slots

        static u32 hash(uintptr_t p, u32 capacity) {
            return static_cast<u32>(((p >> 4) * static_cast<uintptr_t>(0x9E3779B97F4A7C15ull)) >> 32) & (capacity - 1);
        }

        bool add(const BlockSlot& rBlock) {
            if ((used + 1) * 2 > capacity) {
                const u32 grown = capacity == 0 ? 64u : capacity * 2u;
                BlockSlot* const pSlots = static_cast<BlockSlot*>(zeroed(grown, sizeof(BlockSlot)));
                if (pSlots == nullptr) {
                    return false;
                }
                u32 live = 0;
                for (u32 i = 0; i < capacity; i++) {
                    if (slots[i].at > 1) {
                        u32 at = hash(slots[i].at, grown);
                        while (pSlots[at].at != 0) {
                            at = (at + 1) & (grown - 1);
                        }
                        pSlots[at] = slots[i];
                        live++;
                    }
                }
                ::free(slots);
                slots = pSlots;
                capacity = grown;
                used = live;
            }
            u32 at = hash(rBlock.at, capacity);
            while (slots[at].at > 1) {
                at = (at + 1) & (capacity - 1);
            }
            if (slots[at].at == 0) {
                used++;
            }
            slots[at] = rBlock;
            return true;
        }

        // Taken out when there (*pBlock what it was); false when this set never held it.
        bool remove(uintptr_t p, BlockSlot* pBlock) {
            if (capacity == 0) {
                return false;
            }
            for (u32 at = hash(p, capacity), n = 0; n < capacity && slots[at].at != 0; at = (at + 1) & (capacity - 1), n++) {
                if (slots[at].at == p) {
                    *pBlock = slots[at];
                    slots[at] = BlockSlot{1, nullptr, 0};
                    return true;
                }
            }
            return false;
        }
    };
}

struct LumaMod {
    const LumaModInfo* info;
    char name[NEBULA_MOD_ID_BYTES];  // the mod's session id (nebula_mod_id.h), never cut
    char file[128];  // its library's file name
    s32 order;
    // Its memory (core->alloc), counted for the Mods screen and freed after its grace. `lock` guards the set.
    luma::BlockSet blocks;
    u64 bytes;
    u32 blockCount;
    u32 lock;
    bool saidMemoryMost;  // alloc refused past LUMA_MEMORY_MOST, said once; under `lock`
    // Its library, closed by the kernel.
    void* library;
    LumaCloseLibrary close;
    bool begun;      // its begin ran (so finish runs; T-2: a mod refused before begin runs no terminator)
    u32 grace;       // the grace mark of its end, then of its finish
    LumaMod* nextGone;  // in sGone, then in sDead
    // What its code reported, for the Mods page and the mod log; under `lock`. Past kReportsKept, counted.
    luma::Report* reports;
    u32 reportCount;
    u64 reportsPast;
    // The permissions the player granted it, copied.
    char** granted;
    u32 grantedCount;
    // The mods it imported functions from (kind 6), each once, in bind order: told `dependent_gone` when it goes.
    LumaMod** uses;
    u32 useCount;
    // Every mod it needs, directly or through others, sorted (LumaNeeds.hpp): made when its imports are bound.
    LumaMod** needsAll;
    u32 needsAllCount;
    // How it ended (reload.md 3, the takeout.<id> fact) and where its code is now (keep and kept, reload.md 4).
    bool takenOut;      // taken out while the game runs (luma_take_out_request)
    bool startRefused;  // its start answered non-zero
    bool stopped;       // its stop ran
    bool inStop;        // inside its stop: keep answers
    bool inStart;       // inside its start: kept answers
    bool going;         // its hooks, classes and numbers were taken out: its stop and finish add none (they would stay)
    u32 startedAt;      // its place in the start order, from 1 (a mod starts after every mod it uses)
    // The guard: its library's image, and 1 once a fault was caught in its code (atomic): none of its code
    // runs again, its stop and finish included.
    uintptr_t codeBase;
    uintptr_t codeBegin;
    uintptr_t codeEnd;
    u32 faulted;
    u32 wroteOver;  // 1 once it wrote over a guard of its memory (wroteOver; atomic): said once
    u32 costSlot;  // its code-time slot (LumaGuard.cpp): 0 none, else index + 1
    // Between luma_begin_mod and luma_start_begun (or luma_drop_begun): bound and begun, not started. `hostId` and
    // `hostFile` are the host's strings, copied whole, for a refusal of its start.
    bool waiting;
    char* hostId;
    char* hostFile;
    // What its layers call answered (luma.h LumaModInfo.layers): each name with its NUL. Null: no call or no name.
    char* chosen;
    u64 chosenBytes;
};

namespace luma {
    static_assert(sizeof(LumaFunction) == sizeof(Function) && sizeof(LumaCall) == sizeof(Call), "luma.h and luma_hook.h name the same things");
    static_assert(offsetof(LumaCall, ran) == offsetof(Call, ran) && offsetof(LumaCall, chain) == offsetof(Call, chain),
                  "luma.h and LumaHook.hpp lay a call out alike");
    static_assert(LUMA_BEFORE == Hook_Before && LUMA_AFTER == Hook_After && LUMA_WRAP == Hook_Wrap && LUMA_REPLACE == Hook_Replace,
                  "luma.h and LumaHook.hpp number the hook kinds alike");

    namespace {
        // luma.h's LumaModInfo before begin and finish: a mod built so far still binds; it has neither.
        const u32 cInfoLeast = static_cast<u32>(offsetof(LumaModInfo, begin));
        // The mods on: as many as memory holds (N-3008). Entries never move (modAt reads them on any thread); a begin
        // reserves its place in both lists and the take-out list first, so a start never runs out.
        GrowTable<LumaMod*> sMods;
        u32 sModCount = 0;
        // Begun and not started yet (luma_begin_mod): later mods bind to their exports.
        GrowTable<LumaMod*> sWaiting;
        u32 sWaitingCount = 0;
        // Mods taken out (or refused after their code ran) whose grace has not ended.
        LumaMod* sGone = nullptr;
        // Finished mods whose own record waits for a second grace: modAt (any thread, a fault's handler and call_mod)
        // may have read one from sGone just before it was unlinked.
        LumaMod* sDead = nullptr;
        u32 sStartedCount = 0;

        // Take-out requests (reload.md 2): any thread queues a mod's id under sTakeLock; the game thread takes them all
        // at a frame's start. No request, no cost: sTakeCount is 0 and the frame's check is one load. The queue grows.
        const u32 cIdBytes = NEBULA_MOD_ID_BYTES;  // LumaMod::name's size
        typedef char TakeId[cIdBytes];
        TakeId* sTakeQueue = nullptr;  // under sTakeLock
        u32 sTakeRoom = 0;
        u32 sTakeCount = 0;
        u32 sTakeLock = 0;
        // takeOutRequested's own lists (game thread only): the ids taken from the queue, and the mods each takes out
        // (room for every mod on: a begin grows it).
        TakeId* sTakeIds = nullptr;
        u32 sTakeIdsRoom = 0;
        LumaMod** sTakeOut = nullptr;
        u32 sTakeOutRoom = 0;
        // The host, told each mod's id as it is taken out (luma_set_taken_out); null: nobody.
        LumaTakenOut sTakenOut = nullptr;
        // The game's end (N-2020): asked from any thread (sQuitAsked, release), run on the game thread (sQuitDone,
        // release, once). sQuitting while quitMods takes the mods out: unloadMod writes each one's fact.
        u32 sQuitAsked = 0;
        u32 sQuitDone = 0;
        bool sQuitting = false;

        // What a mod's stop kept for its next load this session (keep and kept, reload.md 4): one entry a mod id, the
        // bytes copied. An entry goes when its bytes are read (after the start that read them) or kept as nothing.
        struct Kept {
            char id[cIdBytes];  // empty: a free entry
            unsigned char* pBytes;
            u32 size;
            bool read;  // given by kept during the start under way
        };
        GrowTable<Kept> sKept;  // game thread; an entry is used again once free
        const u32 cKeepMost = 1u << 20;

        const LumaFunction* asPublic(const Function* pFunction) { return reinterpret_cast<const LumaFunction*>(pFunction); }
        const Function* asRow(const LumaFunction* pFunction) { return reinterpret_cast<const Function*>(pFunction); }

        void copyText(char* pDst, u32 size, const char* pSrc) {
            u32 i = 0;
            for (; i + 1 < size && pSrc[i] != 0; i++) {
                pDst[i] = pSrc[i];
            }
            // Never half a UTF-8 character at the end.
            if (pSrc[i] != 0) {
                while (i > 0 && (static_cast<unsigned char>(pSrc[i]) & 0xC0u) == 0x80u) {
                    i--;
                }
            }
            if (size != 0) {
                pDst[i] = 0;
            }
        }

        // A refusal as the validator says it: the code, the place, then the rule's parameters.
        struct Refuse {
            LumaRefusal* refusal;
            const char* id;    // as the host gave them, whole
            const char* file;

            void start(u16 code) {
                if (refusal == nullptr) {
                    return;
                }
                refusal->code = code;
                refusal->count = 0;
                put("mod", 'T', id);
                put("file", 'T', file);
            }

            // `kind` 'T' a literal, 'P' a phrase id. The value is copied whole and kept for the session: the
            // mod's library, where a name it asked for lives, is closed before the Mods page shows it.
            void put(const char* pName, char kind, const char* pValue) {
                if (refusal == nullptr) {
                    return;
                }
                if (refusal->count == LUMA_REFUSAL_MOST) {
                    NEBULA_PANIC("LumaCore: a refusal with more than %d parameters", LUMA_REFUSAL_MOST);
                }
                const char* const pText = pValue != nullptr ? pValue : "";
                size_t length = 0;
                while (pText[length] != 0) {
                    length++;
                }
                char* const pKept = static_cast<char*>(::malloc(length + 3));
                if (pKept == nullptr) {
                    NEBULA_PANIC("LumaCore: no memory to keep a refusal's words");
                }
                pKept[0] = kind;
                pKept[1] = ':';
                for (size_t i = 0; i <= length; i++) {
                    pKept[2 + i] = pText[i];
                }
                refusal->values[refusal->count] = pKept;
                refusal->names[refusal->count++] = pName;
            }

            void number(const char* pName, s64 value) {
                char text[24];
                nebula_snprintf(text, sizeof(text), "%lld", static_cast<long long>(value));
                put(pName, 'T', text);
            }
        };

        void apiLog(const LumaMod* pMod, const char* pText) { nebula_log("[mod %s] %s\n", pMod != nullptr ? pMod->name : "?", pText); }

        const LumaFunction* apiFunction(const char* pName, const char* pSignature) {
            return pName != nullptr ? asPublic(findFunction(pName, pSignature, nullptr)) : nullptr;
        }

        const LumaFunction* apiFunctionAt(u32 index) { return asPublic(functionAt(index)); }

        // A mod being taken out (its stop, its finish, or a start it refused) adds nothing the kernel keeps for it: its
        // hooks, classes and numbers were already taken out, and what it added now would outlive its library. Said.
        bool refusedWhileGoing(const LumaMod* pMod, const char* pWhat) {
            if (pMod == nullptr || !pMod->going) {
                return false;
            }
            nebula_log("[mod %s] %s refused: the mod is being taken out, and nothing it adds now would go with it\n", pMod->name, pWhat);
            return true;
        }

        s32 apiHook(const LumaMod* pConstMod, const LumaFunction* pFunction, u32 kind, LumaHook pHook, void* pUser) {
            LumaMod* const pMod = const_cast<LumaMod*>(pConstMod);
            if (pMod == nullptr || refusedWhileGoing(pMod, "hook")) {
                return HookResult_Refused;
            }
            const HookResult result =
                addHook(asRow(pFunction), static_cast<HookKind>(kind), reinterpret_cast<HookCallback>(pHook), pUser, pMod, pMod->order);
            return result;
        }

        void apiProceed(LumaCall* pCall) { proceed(reinterpret_cast<Call*>(pCall)); }

        // A class's number (objects 10, O-3): its record's index among the record rows sorted by name; -1 when none.
        // A mod's class (classes.md) by its name when no record has it.
        s32 apiClassOf(const char* pClass) {
            const s32 number = classNumber(findType(pClass));
            return number >= 0 ? number : luma::classes::numberOf(pClass);
        }

        // Any record the game defines (docs/modding/reference/lumascript/the-game-by-name.md), by its name or an alias's.
        s32 apiSizeOf(const char* pType) {
            const TypeRow* const pRow = findType(pType);
            return pRow != nullptr ? static_cast<s32>(pRow->size) : -1;
        }

        // As kind 1 binds it: through the record's bases, a bit-field's position in bits; with a type, only that type.
        s32 apiField(const char* pType, const char* pField, const char* pTypeText) {
            const FieldBind bind = findField(pType, pField, pTypeText);
            return bind.found && (pTypeText == nullptr || bind.sameType) ? bind.value : -1;
        }

        // as_class's answer without a report (it has no mod): 1 when the object's own class is that class or derives
        // from it by one path.
        s32 apiIsA(const void* pObject, s32 number) {
            if (luma::classes::isModNumber(number)) {
                return luma::classes::asModClass(pObject, number) != nullptr ? 1 : 0;
            }
            bool ambiguous = false;
            return asClass(pObject, classAt(number), &ambiguous) != nullptr ? 1 : 0;
        }

        // The host's finder (luma_set_service_finder): the harness's extension services, which need no permission.
        LumaServiceFinder sServiceFinder = nullptr;

        // A service and the permission it needs (null: none), or null: the registry's first (services/registry.md 12e),
        // then the host's finder.
        const void* findService(const char* pName, u32 major, u32 minor, const char** ppPermission) {
            *ppPermission = nullptr;
            if (const void* const pTable = luma::services::find(pName, major, minor, ppPermission)) {
                return pTable;
            }
            return pName != nullptr && sServiceFinder != nullptr ? sServiceFinder(pName, major, minor, ppPermission) : nullptr;
        }

        const void* apiService(const LumaMod* pConstMod, const char* pName, u32 major, u32 minor);

        s32 apiGameThread() { return onGameThread() ? 1 : 0; }

        s32 apiUnhook(const LumaMod* pMod, const LumaFunction* pFunction, u32 kind, LumaHook pHook, void* pUser) {
            if (pMod == nullptr || pFunction == nullptr || kind >= Hook_KindCount) {
                return -1;
            }
            return removeHook(asRow(pFunction), static_cast<HookKind>(kind), reinterpret_cast<HookCallback>(pHook), pUser, pMod);
        }

        void lockMod(LumaMod* pMod) {
            while (__atomic_exchange_n(&pMod->lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
                __asm__ volatile("yield");
#endif
            }
        }

        void unlockMod(LumaMod* pMod) { __atomic_store_n(&pMod->lock, 0u, __ATOMIC_RELEASE); }

        // The take-out queue's lock (any thread; held for a few copies only).
        void lockTakes() {
            while (__atomic_exchange_n(&sTakeLock, 1u, __ATOMIC_ACQUIRE) != 0u) {
#if defined(__x86_64__) || defined(__i386__)
                __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
                __asm__ volatile("yield");
#endif
            }
        }

        void unlockTakes() { __atomic_store_n(&sTakeLock, 0u, __ATOMIC_RELEASE); }

        bool sameText(const char* pA, const char* pB) {
            if (pA == nullptr || pB == nullptr) {
                return pA == pB;
            }
            while (*pA != 0 && *pA == *pB) {
                pA++;
                pB++;
            }
            return *pA == *pB;
        }

        char* keepText(const char* pText) {
            const char* const pFrom = pText != nullptr ? pText : "";
            size_t length = 0;
            while (pFrom[length] != 0) {
                length++;
            }
            char* const pKept = static_cast<char*>(::malloc(length + 1));
            if (pKept == nullptr) {
                NEBULA_PANIC("LumaCore: no memory to keep a mod's report");
            }
            for (size_t i = 0; i <= length; i++) {
                pKept[i] = pFrom[i];
            }
            return pKept;
        }

        void dropReport(Report* pReport) {
            ::free(pReport->file);
            for (u32 i = 0; i < pReport->argCount; i++) {
                ::free(pReport->args[i]);
            }
        }

        // The kernel's and luma.h's own codes: the row and the names of its args in order. {mod} the kernel fills.
        struct OwnRow {
            u32 code;
            const char* id;
            const char* names[4];
        };
        const OwnRow cOwnRows[] = {
            {LUMA_REPORT_OUT_OF_MEMORY, "Hook.OutOfMemory", {"size", nullptr}},
            {2, "Hook.NoResult", {"found", nullptr}},
            {3, "Hook.SkipRefused", {"found", nullptr}},
            {4, "Hook.ServiceNotGranted", {"service", "permission"}},
            {5, "Object.NoRow", {"found", nullptr}},
            {6, "Object.NotReadable", {"where", nullptr}},
            {7, "Object.Ambiguous", {"where", "found"}},
            {8, "Call.NotNow", {"found", "need"}},
        };
        const u32 kCodeNoResult = 2;
        const u32 kCodeSkipRefused = 3;
        const u32 kCodeNotGranted = 4;
        const u32 kCodeObjectNoRow = 5;
        const u32 kCodeObjectNotReadable = 6;
        const u32 kCodeObjectAmbiguous = 7;
        const u32 kCodeNotNow = 8;

        // The row a code says, into pId, and the names of its args (null: positional); false when the code is no row
        // (a bug in the reporting runtime). 100 to 899 are the services' (services/registry.md 12d).
        bool rowOf(u32 code, char* pId, u32 size, const char* const** pppNames) {
            *pppNames = nullptr;
            for (u32 i = 0; i < sizeof(cOwnRows) / sizeof(cOwnRows[0]); i++) {
                if (cOwnRows[i].code == code) {
                    *pppNames = cOwnRows[i].names;
                    copyText(pId, size, cOwnRows[i].id);
                    return true;
                }
            }
            if (code >= 100u && code <= 899u) {
                return luma::services::rowOf(code, pId, size, pppNames);
            }
            if (code >= 900u && code <= 9999u) {
                nebula_snprintf(pId, size, "Script.S%04u", code);
                return true;
            }
            return false;
        }

        // UTF-8 of one UTF-16 unit or pair, appended within `size`.
        u32 putUnit(char* pDst, u32 at, u32 size, u32 c) {
            char bytes[4];
            u32 n = 0;
            if (c < 0x80u) {
                bytes[n++] = static_cast<char>(c);
            } else if (c < 0x800u) {
                bytes[n++] = static_cast<char>(0xC0u | (c >> 6));
                bytes[n++] = static_cast<char>(0x80u | (c & 0x3Fu));
            } else if (c < 0x10000u) {
                bytes[n++] = static_cast<char>(0xE0u | (c >> 12));
                bytes[n++] = static_cast<char>(0x80u | ((c >> 6) & 0x3Fu));
                bytes[n++] = static_cast<char>(0x80u | (c & 0x3Fu));
            } else {
                bytes[n++] = static_cast<char>(0xF0u | (c >> 18));
                bytes[n++] = static_cast<char>(0x80u | ((c >> 12) & 0x3Fu));
                bytes[n++] = static_cast<char>(0x80u | ((c >> 6) & 0x3Fu));
                bytes[n++] = static_cast<char>(0x80u | (c & 0x3Fu));
            }
            if (at + n >= size) {
                return at;
            }
            for (u32 i = 0; i < n; i++) {
                pDst[at++] = bytes[i];
            }
            pDst[at] = 0;
            return at;
        }

        u32 putText(char* pDst, u32 at, u32 size, const char* pText) {
            for (; pText != nullptr && *pText != 0 && at + 1 < size; pText++) {
                pDst[at++] = *pText;
            }
            pDst[at] = 0;
            return at;
        }

        // The report's English words for the game's log: the row's {names} filled, a missing one left as {name}; with no
        // such row (its table not built yet, or a bad code), the row's id or the code and every arg, so nothing is lost.
        void englishOf(char* pDst, u32 size, const LumaMod* pMod, const Report& rReport) {
            pDst[0] = 0;
            char id[32];
            const char* const* pNames = nullptr;
            const bool known = rowOf(rReport.code, id, sizeof(id), &pNames);
            const char16_t* const pTemplate = known ? NebulaText::english(id) : nullptr;
            u32 at = 0;
            if (pTemplate == nullptr) {
                if (known) {
                    at = putText(pDst, at, size, id);
                } else {
                    char code[48];
                    nebula_snprintf(code, sizeof(code), "report code %u is no row (a bug in the mod's runtime)", rReport.code);
                    at = putText(pDst, at, size, code);
                }
                for (u32 i = 0; i < rReport.argCount; i++) {
                    at = putText(pDst, at, size, i == 0 ? ": " : ", ");
                    at = putText(pDst, at, size, rReport.args[i]);
                }
                if (rReport.cut) {
                    at = putText(pDst, at, size, ", ...");
                }
                return;
            }
            for (const char16_t* pAt = pTemplate; *pAt != 0;) {
                if (*pAt == u'{') {
                    char name[24];
                    u32 n = 0;
                    const char16_t* pEnd = pAt + 1;
                    while (*pEnd != 0 && *pEnd != u'}' && n + 1 < sizeof(name) && *pEnd < 0x80) {
                        name[n++] = static_cast<char>(*pEnd++);
                    }
                    name[n] = 0;
                    if (*pEnd == u'}') {
                        const char* pValue = nullptr;
                        if (sameText(name, "mod")) {
                            pValue = pMod->name;
                        } else {
                            for (u32 i = 0; i < rReport.argCount && pValue == nullptr; i++) {
                                char positional[12];
                                nebula_snprintf(positional, sizeof(positional), "%u", i);
                                const char* const pName = pNames != nullptr ? (i < 4 ? pNames[i] : nullptr) : positional;
                                if (pName != nullptr && sameText(name, pName)) {
                                    pValue = rReport.args[i];
                                }
                            }
                        }
                        if (pValue != nullptr) {
                            at = putText(pDst, at, size, pValue);
                            pAt = pEnd + 1;
                            continue;
                        }
                    }
                }
                u32 c = *pAt++;
                if (c >= 0xD800u && c < 0xDC00u && *pAt >= 0xDC00u && *pAt < 0xE000u) {
                    c = 0x10000u + ((c - 0xD800u) << 10) + (static_cast<u32>(*pAt++) - 0xDC00u);
                }
                at = putUnit(pDst, at, size, c);
            }
            if (rReport.cut) {
                putText(pDst, at, size, " (...)");
            }
        }

        void logReport(const LumaMod* pMod, const Report& rReport, u64 seen) {
            char text[768];
            englishOf(text, sizeof(text), pMod, rReport);
            char times[40] = "";
            if (seen > 1) {
                nebula_snprintf(times, sizeof(times), " (seen %llu times)", static_cast<unsigned long long>(seen));
            }
            if (rReport.line != 0) {
                nebula_log("[mod %s] %s:%u: %s%s\n", pMod->name, rReport.file, rReport.line, text, times);
            } else {
                nebula_log("[mod %s] %s%s\n", pMod->name, text, times);
            }
        }

        // The report as an entry of the mod log (the kernel's step 1): source CODE, an error, its
        // row's words; the log keeps its own limits. Returns the entry kept for this key, or null. Any thread.
        const luma::modlog::Entry* toModLog(const LumaMod* pMod, const char* pFile, u32 line, u32 code, const char* const* ppArgs,
                                            u32 argCount) {
            static const char* const cPositional[LUMA_MODLOG_ARGS] = {"0", "1", "2", "3", "4", "5", "6", "7"};
            char id[32];
            const char* const* pNames = nullptr;
            const bool known = rowOf(code, id, sizeof(id), &pNames);
            LumaModLogEntry entry = {};
            entry.size = sizeof(entry);
            entry.source = LUMA_MODLOG_CODE;
            entry.level = LUMA_MODLOG_ERROR;
            entry.code = code;
            entry.mod = pMod->name;
            entry.file = pFile;
            entry.line = line;
            entry.count = argCount < LUMA_MODLOG_ARGS ? argCount : LUMA_MODLOG_ARGS;
            for (u32 i = 0; i < entry.count; i++) {
                entry.names[i] = pNames != nullptr ? (i < 4 ? pNames[i] : nullptr) : cPositional[i];
                entry.values[i] = ppArgs != nullptr && ppArgs[i] != nullptr ? ppArgs[i] : "";
            }
            return luma::modlog::add(entry, known ? id : nullptr);
        }

        // The arguments' part of a report's key (mod-log.md 2): the same mistake again is a repeat; another mistake at
        // the same place ("wrong flags" after "wrong path", both from assets.find) is a report of its own.
        bool sameArgs(const Report& rReport, const char* const* ppArgs, u32 argCount) {
            if ((argCount < kReportArgs ? argCount : kReportArgs) != rReport.argCount || (argCount > kReportArgs) != rReport.cut) {
                return false;
            }
            for (u32 i = 0; i < rReport.argCount; i++) {
                const char* const pGiven = ppArgs != nullptr && ppArgs[i] != nullptr ? ppArgs[i] : "";
                if (!sameText(rReport.args[i] != nullptr ? rReport.args[i] : "", pGiven)) {
                    return false;
                }
            }
            return true;
        }

        bool powerOfTen(u64 n) {
            while (n >= 10u && n % 10u == 0) {
                n /= 10u;
            }
            return n == 1u;
        }

        // One report of a mod: a new (file, line, code) is kept and said; a repeat is counted and said again at
        // 10, 100, 1000... Past kReportsKept kept ones, counted as one more, said the same way.
        void record(LumaMod* pMod, const char* pFile, u32 line, u32 code, const char* const* ppArgs, u32 argCount) {
            const char* const pPlace = pFile != nullptr ? pFile : "";
            for (int pass = 0; pass < 2; pass++) {
                lockMod(pMod);
                for (u32 i = 0; i < pMod->reportCount; i++) {
                    Report& rReport = pMod->reports[i];
                    if (rReport.code == code && rReport.line == line && sameText(rReport.file, pPlace) &&
                        sameArgs(rReport, ppArgs, argCount)) {
                        const u64 seen = ++rReport.count;
                        const luma::modlog::Entry* const pEntry = rReport.entry;
                        unlockMod(pMod);
                        luma::modlog::counted(pEntry, seen < 0xFFFFFFFFull ? static_cast<u32>(seen) : 0xFFFFFFFFu);
                        if (powerOfTen(seen)) {
                            logReport(pMod, rReport, seen);
                        }
                        return;
                    }
                }
                if (pMod->reportCount == kReportsKept) {
                    const u64 past = ++pMod->reportsPast;
                    unlockMod(pMod);
                    (void)toModLog(pMod, pPlace, line, code, ppArgs, argCount);  // the log counts what it keeps itself
                    if (powerOfTen(past)) {
                        nebula_log("[mod %s] %llu reports more than the Mods page keeps (%u); counted, not kept\n", pMod->name,
                                   static_cast<unsigned long long>(past), kReportsKept);
                    }
                    return;
                }
                unlockMod(pMod);
                if (pass == 1) {
                    break;
                }
                // Copied outside the lock; another thread may have kept the same one meanwhile (the second pass).
                Report made = {};
                made.file = keepText(pPlace);
                made.line = line;
                made.code = code;
                made.argCount = argCount < kReportArgs ? argCount : kReportArgs;
                made.cut = argCount > kReportArgs;
                for (u32 i = 0; i < made.argCount; i++) {
                    made.args[i] = keepText(ppArgs != nullptr ? ppArgs[i] : nullptr);
                }
                made.count = 1;
                made.entry = toModLog(pMod, pPlace, line, code, ppArgs, argCount);
                lockMod(pMod);
                bool kept = false;
                for (u32 i = 0; i < pMod->reportCount && !kept; i++) {
                    Report& rReport = pMod->reports[i];
                    if (rReport.code == code && rReport.line == line && sameText(rReport.file, pPlace) &&
                        sameArgs(rReport, ppArgs, argCount)) {
                        rReport.count++;
                        luma::modlog::counted(rReport.entry, rReport.count < 0xFFFFFFFFull ? static_cast<u32>(rReport.count) : 0xFFFFFFFFu);
                        kept = true;
                    }
                }
                if (!kept && pMod->reportCount < kReportsKept) {
                    if (pMod->reports == nullptr) {
                        pMod->reports = static_cast<Report*>(zeroed(kReportsKept, sizeof(Report)));
                        if (pMod->reports == nullptr) {
                            unlockMod(pMod);
                            NEBULA_PANIC("LumaCore: no memory for %s's reports", pMod->name);
                        }
                    }
                    pMod->reports[pMod->reportCount++] = made;
                    unlockMod(pMod);
                    logReport(pMod, made, 1);
                    return;
                }
                unlockMod(pMod);
                dropReport(&made);
                if (!kept) {
                    continue;  // the list filled meanwhile: counted past it
                }
                return;
            }
            // The list filled between the passes.
            lockMod(pMod);
            const u64 past = ++pMod->reportsPast;
            unlockMod(pMod);
            if (powerOfTen(past)) {
                nebula_log("[mod %s] %llu reports more than the Mods page keeps (%u); counted, not kept\n", pMod->name,
                           static_cast<unsigned long long>(past), kReportsKept);
            }
        }

        void apiReport(const LumaMod* pConstMod, const char* pFile, u32 line, u32 code, const char* const* ppArgs, u32 argCount) {
            LumaMod* const pMod = const_cast<LumaMod*>(pConstMod);
            if (pMod == nullptr) {
                nebula_log("LumaCore: report(%u) without its mod; it cannot be kept\n", code);
                return;
            }
            record(pMod, pFile, line, code, ppArgs, argCount);
        }

        // Objects (docs/modding/reference/lumascript/compiled-form.md). What a call was given, read once: 0, or own_class's -1
        // (null), -2 (its class has no row: reported with the type_info's name) or -3 (not a game object the kernel can
        // read: reported with the call's name). A report's place is the call's name, so each is kept once a mod and
        // repeats are counted.
        s32 readObject(const LumaMod* pMod, const void* pObject, const char* pWhere, OwnClass* pOwn) {
            *pOwn = ownClass(pObject);
            if (pObject == nullptr) {
                return -1;
            }
            if (pOwn->typeInfo == nullptr) {
                const char* const args[1] = {pWhere};
                apiReport(pMod, pWhere, 0, kCodeObjectNotReadable, args, 1);
                return -3;
            }
            if (pOwn->type == nullptr) {
                char name[128];
                copyTypeInfoName(pOwn->typeInfo, name, sizeof(name));
                const char* const args[1] = {name};
                apiReport(pMod, pWhere, 0, kCodeObjectNoRow, args, 1);
                return -2;
            }
            return 0;
        }

        void reportAmbiguous(const LumaMod* pMod, const char* pWhere, const TypeRow* pClass) {
            const char* const args[2] = {pWhere, pClass->name};
            apiReport(pMod, pWhere, 0, kCodeObjectAmbiguous, args, 2);
        }

        s32 apiOwnClass(const LumaMod* pMod, const void* pObject) {
            OwnClass own;
            const s32 state = readObject(pMod, pObject, "own_class", &own);
            if (state != 0) {
                return state;
            }
            // One of a mod's classes (classes.md): that class is the most derived.
            const s32 modClass = luma::classes::classOfObject(pObject);
            return modClass >= 0 ? modClass : classNumber(own.type);
        }

        const void* apiAsClass(const LumaMod* pMod, const void* pObject, s32 number) {
            if (luma::classes::isModNumber(number)) {
                return luma::classes::asModClass(pObject, number);
            }
            const TypeRow* const pTarget = classAt(number);
            OwnClass own;
            if (pTarget == nullptr || readObject(pMod, pObject, "as_class", &own) != 0) {
                return nullptr;
            }
            bool ambiguous = false;
            const void* const pSubobject = asClass(own, pTarget, &ambiguous);
            if (ambiguous) {
                reportAmbiguous(pMod, "as_class", pTarget);
            }
            return pSubobject;
        }

        // The virtual call (invoke takes args[0] as the object seen as the declaring class; `hooked` null: it is not
        // one function, and hook refuses it).
        const LumaFunction* apiMethod(const char* pName, const char* pSignature) { return asPublic(findMethod(pName, pSignature)); }

        // The function row of the declaration the object's own class runs: the row of the overrider's own name and
        // signature, null when it has none (inline in a header, implicit).
        const LumaFunction* apiOverrider(const LumaMod* pMod, const void* pObject, const char* pName, const char* pSignature) {
            const MethodRow* const pVirtual = findMethodRow(pName, pSignature);
            OwnClass own;
            if (pVirtual == nullptr || readObject(pMod, pObject, "overrider", &own) != 0) {
                return nullptr;
            }
            bool ambiguous = false;
            const MethodRow* const pRow = overrider(own, pObject, pVirtual, &ambiguous);
            if (ambiguous) {
                reportAmbiguous(pMod, "overrider", findType(pVirtual->record));
            }
            return pRow != nullptr ? asPublic(findFunction(pRow->function->name, pRow->function->signature, nullptr)) : nullptr;
        }

        // method() with the object adjusted to the declaring class: 0 called; -1 no such virtual; -2 not of that class
        // (no row, or ambiguous: reported); -3 not readable or null (reported).
        s32 apiCallMethod(const LumaMod* pMod, const void* pObject, const char* pName, const char* pSignature, void** ppArgs,
                          void* pResult) {
            const MethodRow* const pVirtual = findMethodRow(pName, pSignature);
            // Null args: only for a virtual with no parameters ("()" or "() const"); args[0] is then the kernel's own.
            void* pOwnArgs[1] = {nullptr};
            const bool noParams = pVirtual != nullptr && pVirtual->params[0] == '(' && pVirtual->params[1] == ')';
            if (pVirtual == nullptr || (ppArgs == nullptr && !noParams)) {
                return -1;
            }
            if (ppArgs == nullptr) {
                ppArgs = pOwnArgs;
            }
            // A result to put somewhere: a function with one is not called with none (it would write through null).
            const char* const pRowSignature = pVirtual->function->signature;
            if (pResult == nullptr && !(pRowSignature[0] == 'v' && pRowSignature[1] == 'o' && pRowSignature[2] == 'i' &&
                                        pRowSignature[3] == 'd' && pRowSignature[4] == '(')) {
                return -1;
            }
            OwnClass own;
            const s32 state = readObject(pMod, pObject, "call_method", &own);
            if (state == -1) {
                const char* const args[1] = {"call_method"};
                apiReport(pMod, "call_method", 0, kCodeObjectNotReadable, args, 1);
                return -3;
            }
            if (state != 0) {
                return state;
            }
            const TypeRow* const pDeclaring = findType(pVirtual->record);
            bool ambiguous = false;
            const void* const pSubobject = asClass(own, pDeclaring, &ambiguous);
            if (ambiguous) {
                reportAmbiguous(pMod, "call_method", pDeclaring);
            }
            if (pSubobject == nullptr) {
                return -2;
            }
            ppArgs[0] = const_cast<void*>(pSubobject);
            pVirtual->function->invoke(ppArgs, pResult);
            return 0;
        }

        bool grants(const LumaMod* pMod, const char* pPermission) {
            for (u32 i = 0; i < pMod->grantedCount; i++) {
                if (sameText(pMod->granted[i], pPermission)) {
                    return true;
                }
            }
            return false;
        }

        // A mod wrote over a guard of a block of its memory (1 before its bytes, 2 after them): said once a mod, in the log
        // and the mod log (the Mods screen), and the mod is off as after a fault the guard caught: its code does not
        // run again this session, and it is taken out at the next frame's start (once more is nothing).
        void wroteOver(LumaMod* pMod, u32 written) {
            if (__atomic_exchange_n(&pMod->wroteOver, 1u, __ATOMIC_ACQ_REL) != 0u) {
                return;
            }
            __atomic_store_n(modFaulted(pMod), 1u, __ATOMIC_RELEASE);
            nebula_log("[mod %s] MEMORY: it wrote %s a block of its memory. It is off until the next start; what it was "
                       "changing may be half done.\n",
                       pMod->name, written == 1 ? "in front of" : "past the end of");
            LumaModLogEntry entry = {};
            entry.size = sizeof(entry);
            entry.source = LUMA_MODLOG_GUARD;
            entry.level = LUMA_MODLOG_ERROR;
            entry.mod = pMod->name;
            luma::modlog::add(entry, written == 1 ? "Memory.WrittenBefore" : "Memory.WrittenAfter");
            if (!pMod->going) {
                requestTakeOut(pMod->name);
            }
        }

        // luma.h's types: uint64_t is unsigned long on LP64 Android and Linux, which u64 (unsigned long long) is not.
        // An alloc past LUMA_MEMORY_MOST: said once per mod; the mod gets null.
        void refuseMemoryMost(LumaMod* pMod, u64 size) {
            lockMod(pMod);
            const bool said = pMod->saidMemoryMost;
            pMod->saidMemoryMost = true;
            const u64 held = pMod->bytes;
            unlockMod(pMod);
            if (!said) {
                nebula_log("[mod %s] alloc(%llu): it holds %llu MiB and a mod may hold at most %llu MiB; it gave nothing (said once)\n",
                           pMod->name, static_cast<unsigned long long>(size), static_cast<unsigned long long>(held >> 20),
                           static_cast<unsigned long long>(LUMA_MEMORY_MOST >> 20));
            }
        }

        void* apiAlloc(const LumaMod* pConstMod, uint64_t size, uint64_t align) {
            LumaMod* const pMod = const_cast<LumaMod*>(pConstMod);
            if (pMod == nullptr) {
                return nullptr;
            }
            // Arguments no mod means to give: said, never silent. Alignments up to 65536 (C++'s alignas).
            if (size == 0 || align == 0 || (align & (align - 1)) != 0 || align > 65536u || size > (static_cast<u64>(1) << 40)) {
                nebula_log("[mod %s] alloc(%llu, %llu): the size must be 1 to 2^40 and the alignment a power of two up to 65536; "
                           "it gave nothing\n",
                           pMod->name, static_cast<unsigned long long>(size), static_cast<unsigned long long>(align));
                return nullptr;
            }
            // At most LUMA_MEMORY_MOST held at once (luma.h): looked at before the malloc, so a mod asking for more than
            // it may hold is not given it even for a moment, and again as the block is counted.
            lockMod(pMod);
            const bool room = size <= LUMA_MEMORY_MOST - (pMod->bytes < LUMA_MEMORY_MOST ? pMod->bytes : LUMA_MEMORY_MOST);
            unlockMod(pMod);
            if (!room) {
                refuseMemoryMost(pMod, size);
                return nullptr;
            }
            const u64 total = kGuardBytes + size + kGuardBytes + align - 1;
            void* const pStart = ::malloc(static_cast<size_t>(total));
            if (pStart == nullptr) {
                return nullptr;
            }
            // The bytes start at the first `align` boundary with room for the guard before them.
            const uintptr_t at = (reinterpret_cast<uintptr_t>(pStart) + kGuardBytes + align - 1) & ~static_cast<uintptr_t>(align - 1);
            putGuards(at, size);
            lockMod(pMod);
            const bool fits = size <= LUMA_MEMORY_MOST - (pMod->bytes < LUMA_MEMORY_MOST ? pMod->bytes : LUMA_MEMORY_MOST);
            const bool kept = fits && pMod->blocks.add(BlockSlot{at, pStart, size});
            if (kept) {
                pMod->bytes += size;
                pMod->blockCount++;
            }
            unlockMod(pMod);
            if (!kept) {
                ::free(pStart);
                if (!fits) {
                    refuseMemoryMost(pMod, size);
                }
                return nullptr;
            }
            return reinterpret_cast<void*>(at);
        }

        void apiFree(const LumaMod* pConstMod, void* p) {
            LumaMod* const pMod = const_cast<LumaMod*>(pConstMod);
            if (pMod == nullptr || p == nullptr) {
                return;
            }
            // Nothing is read through `p` until the mod's own set has it.
            lockMod(pMod);
            BlockSlot block = {};
            const bool held = pMod->blocks.remove(reinterpret_cast<uintptr_t>(p), &block);
            if (held) {
                pMod->bytes -= block.size;
                pMod->blockCount--;
            }
            unlockMod(pMod);
            if (!held) {
                nebula_log("[mod %s] free(%p): not a block alloc gave this mod (another mod's, freed already, or never "
                           "from alloc); nothing was freed\n",
                           pMod->name, p);
                return;
            }
            const u32 written = guardWritten(block.at, block.size);
            if (written != 0) {
                wroteOver(pMod, written);
            }
            ::free(block.start);
        }

        // What freeAll found and freed.
        struct Held {
            u32 blocks;
            u64 bytes;
        };

        // Everything a mod still holds, after its grace, counted (reload.md 3): every block is counted before any is
        // freed, and the count must be the mod's own (the set is the kernel's memory, which no mod writes). A guard a
        // mod wrote over is said, once.
        Held freeAll(LumaMod* pMod) {
            BlockSet& rSet = pMod->blocks;
            Held held = {0, 0};
            u32 written = 0;
            for (u32 i = 0; i < rSet.capacity; i++) {
                if (rSet.slots[i].at > 1) {
                    held.blocks++;
                    held.bytes += rSet.slots[i].size;
                    if (written == 0) {
                        written = guardWritten(rSet.slots[i].at, rSet.slots[i].size);
                    }
                }
            }
            if (written != 0) {
                wroteOver(pMod, written);
            }
            if (held.blocks != pMod->blockCount || held.bytes != pMod->bytes) {
                NEBULA_PANIC("LumaCore: %s's memory count is wrong: %u blocks and %llu bytes kept, %u and %llu found", pMod->name,
                             pMod->blockCount, static_cast<unsigned long long>(pMod->bytes), held.blocks,
                             static_cast<unsigned long long>(held.bytes));
            }
            for (u32 i = 0; i < rSet.capacity; i++) {
                if (rSet.slots[i].at > 1) {
                    ::free(rSet.slots[i].start);
                }
            }
            ::free(rSet.slots);
            rSet = BlockSet{};
            pMod->bytes = 0;
            pMod->blockCount = 0;
            return held;
        }

        // Places for one more mod in every list a mod is on (sMods, sWaiting, sTakeOut), made before it begins.
        bool roomForOneMore() {
            const u32 n = sModCount + sWaitingCount + 1u;
            if (n == 0u || !sMods.reserveTo(n) || !sWaiting.reserveTo(n)) {
                return false;
            }
            if (sTakeOutRoom < n) {
                const u32 room = n < 16u ? 16u : n * 2u;
                LumaMod** const pGrown = static_cast<LumaMod**>(::realloc(sTakeOut, sizeof(LumaMod*) * room));
                if (pGrown == nullptr) {
                    return false;
                }
                sTakeOut = pGrown;
                sTakeOutRoom = room;
            }
            return true;
        }

        // The kept entry for a mod id, or null.
        Kept* keptOf(const char* pId) {
            for (u32 i = 0; i < sKept.reserved(); i++) {
                if (sKept.at(i).id[0] != 0 && sameText(sKept.at(i).id, pId)) {
                    return &sKept.at(i);
                }
            }
            return nullptr;
        }

        void dropKept(Kept* pEntry) {
            ::free(pEntry->pBytes);
            pEntry->pBytes = nullptr;
            pEntry->size = 0;
            pEntry->read = false;
            pEntry->id[0] = 0;
        }

        // In stop only (reload.md 4): a copy of the bytes for the mod's next load this session; the last call wins.
        int32_t apiKeep(const LumaMod* pConstMod, const void* pBytes, uint32_t size) {
            if (!onGameThread()) {
                return -3;
            }
            if (pConstMod == nullptr || !pConstMod->inStop || size > cKeepMost || (pBytes == nullptr && size != 0)) {
                return -1;
            }
            Kept* pEntry = keptOf(pConstMod->name);
            if (pEntry == nullptr) {
                for (u32 i = 0; i < sKept.reserved() && pEntry == nullptr; i++) {
                    if (sKept.at(i).id[0] == 0) {
                        pEntry = &sKept.at(i);
                    }
                }
                if (pEntry == nullptr) {
                    pEntry = sKept.reserve(sKept.reserved());
                }
                if (pEntry == nullptr) {
                    nebula_log("[mod %s] keep: no memory for one more mod's kept bytes; nothing was kept\n", pConstMod->name);
                    return -1;
                }
            }
            unsigned char* pCopy = nullptr;
            if (size != 0) {
                pCopy = static_cast<unsigned char*>(::malloc(size));
                if (pCopy == nullptr) {
                    nebula_log("[mod %s] keep: no memory for %u bytes; nothing was kept\n", pConstMod->name, size);
                    return -1;
                }
                const unsigned char* const pFrom = static_cast<const unsigned char*>(pBytes);
                for (u32 i = 0; i < size; i++) {
                    pCopy[i] = pFrom[i];
                }
            }
            dropKept(pEntry);
            if (size == 0) {
                return 0;  // kept as nothing: the next start's kept gives null
            }
            copyText(pEntry->id, sizeof(pEntry->id), pConstMod->name);
            pEntry->pBytes = pCopy;
            pEntry->size = size;
            return 0;
        }

        // In start only: what the mod's previous load kept, valid until start returns.
        const void* apiKept(const LumaMod* pConstMod, uint32_t* pSize) {
            if (pSize != nullptr) {
                *pSize = 0;
            }
            if (pConstMod == nullptr || !pConstMod->inStart || !onGameThread()) {
                return nullptr;
            }
            Kept* const pEntry = keptOf(pConstMod->name);
            if (pEntry == nullptr) {
                return nullptr;
            }
            pEntry->read = true;
            if (pSize != nullptr) {
                *pSize = pEntry->size;
            }
            return pEntry->pBytes;
        }

        const void* apiService(const LumaMod* pConstMod, const char* pName, u32 major, u32 minor) {
            const char* pPermission = nullptr;
            const void* const pTable = findService(pName, major, minor, &pPermission);
            if (pTable == nullptr || pPermission == nullptr) {
                return pTable;
            }
            LumaMod* const pMod = const_cast<LumaMod*>(pConstMod);
            if (pMod == nullptr) {
                nebula_log("LumaCore: service(%s) without its mod: refused, as the permission %s cannot be checked\n", pName, pPermission);
                return nullptr;
            }
            if (!grants(pMod, pPermission)) {
                const char* const args[2] = {pName, pPermission};
                record(pMod, pName, 0, kCodeNotGranted, args, 2);
                return nullptr;
            }
            return pTable;
        }

        // A hook's result that the kernel had to mend, said through report: once per (function, mod), then counted.
        void mended(const Function* pFunction, const void* pOwner, u32 code) {
            if (pOwner == nullptr) {
                nebula_log("LumaCore: a hook with no mod on %s %s (code %u)\n", pFunction->name, pFunction->signature, code);
                return;
            }
            char found[256];
            nebula_snprintf(found, sizeof(found), "%s %s", pFunction->name, pFunction->signature);
            const char* const args[1] = {found};
            record(const_cast<LumaMod*>(static_cast<const LumaMod*>(pOwner)), found, 0, code, args, 1);
        }

        void skipRefused(const Function* pFunction, const void* pOwner) { mended(pFunction, pOwner, kCodeSkipRefused); }

        void noResult(const Function* pFunction, const void* pOwner) { mended(pFunction, pOwner, kCodeNoResult); }

        // A mod's call of a game function not made: a scene object it needs is not there now (luma_hook.h present,
        // which checks only calls made while a mod's code runs on this thread). Said for that mod (once per function
        // and need, then counted).
        void notNow(const Function* pFunction, const char* pNeed) {
            LumaMod* const pMod = luma::guard::current();
            if (pMod == nullptr) {
                return;
            }
            char found[256];
            nebula_snprintf(found, sizeof(found), "%s %s", pFunction->name, pFunction->signature);
            const char* const args[2] = {found, pNeed};
            record(pMod, found, 0, kCodeNotNow, args, 2);
        }

        // Classes (docs/modding/reference/lumascript/defining-classes.md).
        s32 apiDefineClass(const LumaMod* pMod, const LumaClassDef* pDef) {
            return refusedWhileGoing(pMod, "define_class") ? -1 : luma::classes::define(pMod, pDef);
        }

        void* apiClassData(const LumaMod*, const void* pObject, s32 number) { return luma::classes::data(pObject, number); }

        // Numbers (docs/modding/reference/lumascript/types.md).
        void* apiNumber(const LumaMod* pMod, const char* pName, const char* pSignature, u32 place, u32* pKind) {
            return luma::numbers::find(pMod, pName, pSignature, place, pKind);
        }

        s32 apiSetNumber(const LumaMod* pMod, const char* pName, const char* pSignature, u32 place, f64 value) {
            return refusedWhileGoing(pMod, "set_number") ? -1 : luma::numbers::set(pMod, pName, pSignature, place, value);
        }

        s32 apiTable(const LumaMod* pMod, const char* pName, LumaTable* pOut) {
            return luma::numbers::table(pMod, pName, pOut);
        }

        s32 apiSetTable(const LumaMod* pMod, const char* pName, u32 offset, const void* pBytes, u32 size) {
            return refusedWhileGoing(pMod, "set_table") ? -1 : luma::numbers::setTable(pMod, pName, offset, pBytes, size);
        }

        // Objects made by name (classes.md, "make").
        s32 apiMake(const LumaMod* pMod, const char* pName, u32 count, const LumaMakePlace* pPlace, u32 flags, void** ppObjects) {
            return luma::make::make(pMod, pName, count, pPlace, flags, ppObjects);
        }

        s32 apiAliasClass(const LumaMod* pMod, const char* pName, const char* pClass, const s32* pArgs) {
            return refusedWhileGoing(pMod, "alias_class") ? -1 : luma::classes::alias(pMod, pName, pClass, pArgs);
        }

        // Placements (classes.md, "placement").
        s32 apiPlacementOf(const LumaMod* pMod, const void* pObject, LumaPlacement* pOut) {
            return luma::make::placementOf(pMod, pObject, pOut);
        }

        void* apiPlacedAt(const LumaMod* pMod, const LumaPlacement* pPlace) { return luma::make::placedAt(pMod, pPlace); }

        // Gravity classes (classes.md, "gravity").
        // A game function's needs, and the sets handlers prove (docs/plan/M2-NEEDS-PROOF.md): read on the game thread
        // only, where the scene's objects come and go.
        s32 apiCanCall(const LumaFunction* pFunction) {
            return luma::onGameThread() && luma::canCall(asRow(pFunction)) ? 1 : 0;
        }

        s32 apiHolds(const char* pSet) {
            if (!luma::onGameThread()) {
                return luma::holds(pSet, false) < 0 ? -1 : 0;
            }
            return luma::holds(pSet);
        }

        void* apiMakeGravity(const LumaMod* pMod, const char* pClass, const LumaGravityPlace* pPlace) {
            return refusedWhileGoing(pMod, "make_gravity") ? nullptr : luma::classes::makeGravity(pMod, pClass, pPlace);
        }

        const LumaCore sCore = {
            sizeof(LumaCore), LUMA_API, apiLog, apiFunction, apiFunctionAt, apiHook, apiProceed, apiField, apiSizeOf, apiClassOf, apiIsA, apiService,
            apiGameThread, apiUnhook, apiAlloc, apiFree, apiReport, apiOwnClass, apiAsClass, apiMethod, apiOverrider, apiCallMethod,
            apiKeep, apiKept, apiDefineClass, apiClassData, apiNumber, apiSetNumber, apiTable, apiSetTable, apiMake,
            apiAliasClass, apiPlacementOf, apiPlacedAt, apiMakeGravity, luma::guard::callMod, apiCanCall, apiHolds,
            luma::weak::make, luma::weak::get, luma::text::runs, luma::text::write,
        };

        // One import: its function (functions and hooks) or number (fields, sizes, classes). False: the game has none,
        // or (a field) not of the type the import names.
        bool resolve(const LumaImport& rImport, const Function** ppFunction, s32* pNumber) {
            *ppFunction = nullptr;
            *pNumber = -1;
            switch (rImport.kind) {
            case LUMA_IMPORT_FUNCTION:
            case LUMA_IMPORT_HOOK:
                *ppFunction = findFunction(rImport.name, rImport.signature, nullptr);
                return *ppFunction != nullptr;
            case LUMA_IMPORT_METHOD:
                *ppFunction = findMethod(rImport.name, rImport.signature);
                return *ppFunction != nullptr;
            case LUMA_IMPORT_FIELD: {
                const FieldBind bind = findField(rImport.name, rImport.signature);
                if (!bind.found || (rImport.signature != nullptr && !bind.sameType)) {
                    return false;
                }
                *pNumber = bind.value;
                return true;
            }
            case LUMA_IMPORT_SIZE:
                *pNumber = apiSizeOf(rImport.name);
                return *pNumber >= 0;
            case LUMA_IMPORT_SERVICE:
            case LUMA_IMPORT_GLOBAL:
                return false;  // their own passes
            default:
                *pNumber = apiClassOf(rImport.name);
                return *pNumber >= 0;
            }
        }

        // The validator's phrase for a name the game lacks (L505's `kind`).
        const char* missingKind(const LumaImport& rImport) {
            switch (rImport.kind) {
            case LUMA_IMPORT_FUNCTION:
            case LUMA_IMPORT_HOOK:
                return rImport.signature != nullptr ? "Name.FunctionSig" : "Name.Function";
            case LUMA_IMPORT_FIELD:
                return rImport.signature != nullptr ? "Name.FieldSig" : "Name.Field";
            case LUMA_IMPORT_SERVICE:
                return "Name.Service";
            case LUMA_IMPORT_MOD_FUNCTION:
                return "Name.ModFunction";
            case LUMA_IMPORT_GLOBAL:
                return rImport.signature != nullptr ? "Name.GlobalSig" : "Name.Global";
            case LUMA_IMPORT_SIZE:
                return "Name.Type";
            case LUMA_IMPORT_METHOD:
                return "Name.Method";
            default:
                return "Name.Class";
            }
        }

        // L505's `has` (validator revision 5): the signatures of `count` rows from `first` (by signature in byte order,
        // as their table keeps them), each quoted, joined by ", ". The caller frees it.
        char* signatureList(const Function* (*pAt)(u32), u32 first, u32 count) {
            size_t length = 1;
            for (u32 i = 0; i < count; i++) {
                for (const char* p = pAt(first + i)->signature; *p != 0; p++) {
                    length++;
                }
                length += 4;  // two quotation marks, ", "
            }
            char* const pText = static_cast<char*>(::malloc(length));
            if (pText == nullptr) {
                NEBULA_PANIC("LumaCore: no memory to list a name's signatures");
            }
            size_t at = 0;
            const char* pLast = nullptr;
            for (u32 i = 0; i < count; i++) {
                const char* const pSignature = pAt(first + i)->signature;
                if (pLast != nullptr && sameText(pLast, pSignature)) {
                    continue;
                }
                if (pLast != nullptr) {
                    pText[at++] = ',';
                    pText[at++] = ' ';
                }
                pText[at++] = '"';
                for (const char* p = pSignature; *p != 0; p++) {
                    pText[at++] = *p;
                }
                pText[at++] = '"';
                pLast = pSignature;
            }
            pText[at] = 0;
            return pText;
        }

        // The reason a name is unbound, after kind, found and sig (docs/modding/reference/lumascript/the-game-by-name.md): its id, and the
        // names it holds when it holds any.
        void putWhy(Refuse& rRefuse, const char* pWhy, const char* pWhat) {
            rRefuse.put("why", 'P', pWhy);
            if (pWhat != nullptr) {
                rRefuse.put("what", 'T', pWhat);
            }
        }

        bool covers(const LumaModInfo* pInfo, size_t end) { return pInfo->size >= end; }

        // The mod's LumaScript runtime layout, 0 when it has none or its LumaModInfo is older than the field.
        u32 runtimeLayout(const LumaModInfo* pInfo) {
            return covers(pInfo, offsetof(LumaModInfo, runtime_layout) + sizeof(pInfo->runtime_layout)) ? pInfo->runtime_layout : 0u;
        }

        // Two LumaScript runtimes of different layouts pass text and lists the other reads wrongly: a mod built with
        // one never calls a mod built with the other. 0 on either side is no runtime, or one older than the number.
        bool layoutsDiffer(const LumaModInfo* pInfo, const LumaMod* pOwner) {
            const u32 own = runtimeLayout(pInfo);
            const u32 owner = pOwner != nullptr ? runtimeLayout(pOwner->info) : 0u;
            return own != 0 && owner != 0 && own != owner;
        }

        // pB is the first `length` bytes of pA, whole.
        bool sameUpTo(const char* pA, u32 length, const char* pB) {
            for (u32 i = 0; i < length; i++) {
                if (pA[i] != pB[i] || pB[i] == 0) {
                    return false;
                }
            }
            return pB[length] == 0;
        }

        // Whether a mod loaded as `pName` is the mod `pId` (`length` bytes) names: its own id, or a modpack's member,
        // loaded as "<pack>+<member>", by its member id (MODQA-037: a pack that carries LumaKit gives LumaKit).
        bool namesMod(const char* pId, u32 length, const char* pName, bool member) {
            const char* const pContent = nebula_mod_content_id(pName);
            return member ? pContent != pName && sameUpTo(pId, length, pContent) : sameUpTo(pId, length, pName);
        }

        // A loaded mod by id, started or begun and waiting for its start; null when none is. A mod of that very name
        // first, then a pack's member of that id (the mods list keeps one copy of an id on).
        LumaMod* loadedMod(const char* pId, u32 length) {
            for (u32 pass = 0; pass < 2; pass++) {
                for (u32 i = 0; i < sModCount; i++) {
                    if (namesMod(pId, length, sMods.at(i)->name, pass == 1)) {
                        return sMods.at(i);
                    }
                }
                for (u32 i = 0; i < sWaitingCount; i++) {
                    if (namesMod(pId, length, sWaiting.at(i)->name, pass == 1)) {
                        return sWaiting.at(i);
                    }
                }
            }
            return nullptr;
        }

        // A kind 6 import's mod and export: "<mod id>/<export name>". The export by name; *pSameSig whether its
        // signature is the import's. Null: no such mod loaded, or it exports no such name.
        const LumaExport* modExport(const LumaImport& rImport, LumaMod** ppOwner, bool* pSameSig) {
            *ppOwner = nullptr;
            *pSameSig = false;
            u32 slash = 0;
            while (rImport.name[slash] != 0 && rImport.name[slash] != '/') {
                slash++;
            }
            if (rImport.name[slash] != '/' || slash == 0) {
                return nullptr;
            }
            LumaMod* const pOwner = loadedMod(rImport.name, slash);
            if (pOwner == nullptr) {
                return nullptr;
            }
            const LumaModInfo* const pInfo = pOwner->info;
            if (!covers(pInfo, offsetof(LumaModInfo, export_count) + sizeof(pInfo->export_count)) || pInfo->exports == nullptr) {
                return nullptr;
            }
            const char* const pName = rImport.name + slash + 1;
            for (u32 i = 0; i < pInfo->export_count; i++) {
                const LumaExport& rExport = pInfo->exports[i];
                if (rExport.name != nullptr && sameText(pName, rExport.name)) {
                    *ppOwner = pOwner;
                    *pSameSig = rExport.signature != nullptr && rImport.signature != nullptr && sameText(rImport.signature, rExport.signature);
                    return &rExport;
                }
            }
            return nullptr;
        }

        // The mods `pMod` imported from are told it is going: after its stop, before its grace, the last
        // bound first, on the game thread.
        void tellDependentGone(LumaMod* pMod) {
            for (u32 i = pMod->useCount; i > 0; i--) {
                LumaMod* const pOwner = pMod->uses[i - 1];
                const LumaModInfo* const pInfo = pOwner->info;
                if (covers(pInfo, offsetof(LumaModInfo, dependent_gone) + sizeof(pInfo->dependent_gone)) && pInfo->dependent_gone != nullptr) {
                    luma::guard::run(pOwner, LUMA_GUARD_STOP, "dependent_gone", reinterpret_cast<const void*>(pInfo->dependent_gone), reinterpret_cast<uintptr_t>(pMod), 0, 0, 0,
                                     nullptr);
                }
            }
        }

        // A service import's version (services/registry.md 2, validator revision 5): "<major>.<minor>", each a decimal
        // number from 0 to 65535 with no leading zero, nothing else; false when it is not that.
        bool versionOf(const char* pText, u32* pMajor, u32* pMinor) {
            u32 parts[2] = {0, 0};
            u32 digits[2] = {0, 0};
            u32 part = 0;
            for (const char* p = pText; p != nullptr && *p != 0; p++) {
                if (*p >= '0' && *p <= '9') {
                    if (digits[part] == 1 && parts[part] == 0) {
                        return false;  // a leading zero
                    }
                    parts[part] = parts[part] * 10u + static_cast<u32>(*p - '0');
                    digits[part]++;
                    if (parts[part] > 65535u) {
                        return false;
                    }
                } else if (*p == '.' && part == 0 && digits[0] != 0) {
                    part = 1;
                } else {
                    return false;
                }
            }
            *pMajor = parts[0];
            *pMinor = parts[1];
            return part == 1 && digits[1] != 0;
        }

        // A service name (services/registry.md 2): parts [a-z][a-z0-9]* joined by '.', at most 31 bytes.
        bool serviceNameOk(const char* pName) {
            u32 length = 0;
            bool partStart = true;
            for (const char* p = pName; *p != 0; p++, length++) {
                const char c = *p;
                if (length == 31) {
                    return false;
                }
                if (c == '.') {
                    if (partStart) {
                        return false;  // an empty part
                    }
                    partStart = true;
                } else if (c >= 'a' && c <= 'z') {
                    partStart = false;
                } else if (c < '0' || c > '9' || partStart) {
                    return false;  // not a letter or digit, or a part that does not start with a letter
                }
            }
            return length != 0 && !partStart;
        }

        // After the grace: the mod's destructors, its memory, its library. A mod taken out or ended after a refused
        // start says what it still held, and the harness gets takeout.<id> once its library is closed (reload.md 3).
        void finishMod(LumaMod* pMod) {
            const LumaModInfo* const pInfo = pMod->info;
            bool finished = pMod->begun && covers(pInfo, offsetof(LumaModInfo, finish) + sizeof(pInfo->finish)) && pInfo->finish != nullptr;
            if (finished) {
                finished = luma::guard::run(pMod, LUMA_GUARD_STOP, "finish", reinterpret_cast<const void*>(pInfo->finish), 0, 0, 0, 0, nullptr);
            }
            luma::services::modEnd(pMod);
            const Held held = freeAll(pMod);
            if (pMod->library != nullptr && pMod->close != nullptr) {
                pMod->close(pMod->library);
                forgetVtables();
            }
            luma::classes::modFinished(pMod);
            if (pMod->takenOut || pMod->startRefused) {
                if (held.blocks != 0) {
                    nebula_log("[mod %s] held %u blocks (%llu bytes) when it ended; the game freed them\n", pMod->name, held.blocks,
                               static_cast<unsigned long long>(held.bytes));
                }
                char key[cIdBytes + 16];
                nebula_snprintf(key, sizeof(key), "takeout.%s", pMod->name);
                char value[128];
                nebula_snprintf(value, sizeof(value), "{\"blocks\": %u, \"bytes\": %llu, \"stopped\": %s, \"finished\": %s}", held.blocks,
                                static_cast<unsigned long long>(held.bytes), pMod->stopped ? "true" : "false", finished ? "true" : "false");
                luma::modlog::fact(key, value);
            }
            for (u32 i = 0; i < pMod->reportCount; i++) {
                dropReport(&pMod->reports[i]);
            }
            ::free(pMod->reports);
            for (u32 i = 0; i < pMod->grantedCount; i++) {
                ::free(pMod->granted[i]);
            }
            ::free(pMod->granted);
            ::free(pMod->uses);
            ::free(pMod->needsAll);
            ::free(pMod->hostId);
            ::free(pMod->hostFile);
            ::free(pMod->chosen);
            pMod->grace = graceMark();
            pMod->nextGone = sDead;
            sDead = pMod;
        }

        // Every mod waits for the grace: its code may still run on another thread through a hook, an override of its
        // class (slotCall) or a library's call of a function it gave (call_mod), each counted as a list's reader is.
        void endMod(LumaMod* pMod) {
            luma::guard::modEnd(pMod);
            pMod->grace = graceMark();
            pMod->nextGone = sGone;
            sGone = pMod;
        }

        bool wraps(u32 kind) { return kind == LUMA_WRAP || kind == LUMA_REPLACE; }
    }

    const LumaCore* core() { return &sCore; }

    const char* modId(const LumaMod* pMod) { return pMod->name; }
    const char* modFile(const LumaMod* pMod) { return pMod->file; }
    void modCode(const LumaMod* pMod, uintptr_t* pBase, uintptr_t* pBegin, uintptr_t* pEnd) {
        *pBase = pMod->codeBase;
        *pBegin = pMod->codeBegin;
        *pEnd = pMod->codeEnd;
    }
    u32* modFaulted(LumaMod* pMod) { return &pMod->faulted; }
    u32* modCostSlot(LumaMod* pMod) { return &pMod->costSlot; }
    const LumaModInfo* modInfo(const LumaMod* pMod) { return pMod->info; }

    // Reads only (the guard's need walk may run in a fault handler that does not resume): the running mods, the waiting
    // ones and the ones in their grace, whose code can still be on a stack.
    LumaMod* modAt(uintptr_t pc) {
        for (u32 i = 0; i < sModCount; i++) {
            if (pc >= sMods.at(i)->codeBegin && pc < sMods.at(i)->codeEnd) {
                return sMods.at(i);
            }
        }
        for (u32 i = 0; i < sWaitingCount; i++) {
            if (pc >= sWaiting.at(i)->codeBegin && pc < sWaiting.at(i)->codeEnd) {
                return sWaiting.at(i);
            }
        }
        for (LumaMod* pMod = sGone; pMod != nullptr; pMod = pMod->nextGone) {
            if (pc >= pMod->codeBegin && pc < pMod->codeEnd) {
                return pMod;
            }
        }
        return nullptr;
    }

    bool modUses(const LumaMod* pUser, const LumaMod* pUsed) {
        for (u32 i = 0; pUser != nullptr && i < pUser->useCount; i++) {
            if (pUser->uses[i] == pUsed) {
                return true;
            }
        }
        return false;
    }

    // By the set made at its bind (LumaNeeds.hpp): a binary search, whatever the shape of the need graph.
    bool modUsesThrough(const LumaMod* pUser, const LumaMod* pUsed) {
        return pUser != nullptr && luma::needs::has(pUser->needsAll, pUser->needsAllCount, pUsed);
    }

    const char* modExportAt(const LumaMod* pMod, uintptr_t function) {
        const LumaModInfo* const pInfo = pMod->info;
        for (u32 i = 0; function != 0 && pInfo != nullptr && pInfo->exports != nullptr && i < pInfo->export_count; i++) {
            if (reinterpret_cast<uintptr_t>(pInfo->exports[i].address) == function && pInfo->exports[i].name != nullptr) {
                return pInfo->exports[i].name;
            }
        }
        return "";
    }

    void frame() {
        luma::guard::frameEnd();
        reclaim(sGone != nullptr || sDead != nullptr);
        for (LumaMod** ppAt = &sDead; *ppAt != nullptr;) {
            LumaMod* const pMod = *ppAt;
            if (graceOver(pMod->grace)) {
                *ppAt = pMod->nextGone;
                delete pMod;
            } else {
                ppAt = &pMod->nextGone;
            }
        }
        for (LumaMod** ppAt = &sGone; *ppAt != nullptr;) {
            LumaMod* const pMod = *ppAt;
            if (graceOver(pMod->grace)) {
                *ppAt = pMod->nextGone;
                finishMod(pMod);
            } else {
                ppAt = &pMod->nextGone;
            }
        }
    }

    // Binds and begins a mod; `asked`: then its layers call. Null: refused (and ended).
    LumaMod* beginOne(const LumaModInfo* pInfo, const char* pId, const char* pFile, s32 order, void* pLibrary, LumaCloseLibrary close,
                      const char* const* pGranted, u32 grantedCount, LumaRefusal* pRefusal, bool asked);

    namespace {
        // After the mod's code ran (its begin, its layers call or its start) and it will not run: the hooks its code added
        // itself go, the mods it imported from are told, and it ends after the grace.
        void endBegun(LumaMod* pMod) {
            pMod->going = true;
            removeHooks(pMod);
            luma::classes::modGone(pMod);
            luma::numbers::modGone(pMod);
            tellDependentGone(pMod);
            luma::services::modGone(pMod);
            luma::text::modGone(pMod);
            // A begun mod may have bound to this one's exports: it never started, so this one has nothing of it to drop,
            // and it must not be told about it later, when this one's library is closed (a mod that needs this one is
            // dropped before its start).
            for (u32 w = 0; w < sWaitingCount; w++) {
                LumaMod* const pOther = sWaiting.at(w);
                u32 kept = 0;
                for (u32 k = 0; k < pOther->useCount; k++) {
                    if (pOther->uses[k] != pMod) {
                        pOther->uses[kept++] = pOther->uses[k];
                    }
                }
                pOther->useCount = kept;
                pOther->needsAllCount = luma::needs::drop(pOther->needsAll, pOther->needsAllCount, pMod);
            }
            endMod(pMod);
        }

        // Every mod pMod needs, directly or through others: its `uses` and each one's set (each was bound before it).
        // Fixed from here: a mod a waiting one needs that goes takes it out of the set (dropMod drops the waiting one).
        void closeNeeds(LumaMod* pMod) {
            u32 room = pMod->useCount;
            for (u32 i = 0; i < pMod->useCount; i++) {
                room += pMod->uses[i]->needsAllCount;
            }
            if (room == 0) {
                return;
            }
            LumaMod** const pAll = static_cast<LumaMod**>(zeroed(room, sizeof(LumaMod*)));
            if (pAll == nullptr) {
                NEBULA_PANIC("LumaCore: no memory to keep which mods %s needs", pMod->name);
            }
            pMod->needsAllCount = luma::needs::close(
                pMod->uses, pMod->useCount,
                [](LumaMod* pUse, LumaMod* const** ppSet, u32* pCount) {
                    *ppSet = pUse->needsAll;
                    *pCount = pUse->needsAllCount;
                },
                pAll, room);
            pMod->needsAll = pAll;
        }

        // A begun mod that waits for its start and will replace `pFunction` (its hooks are published only at its start):
        // a lower mod's replace of the same function is refused at its begin, as against a published one (section 1).
        const LumaMod* waitingReplacer(const Function* pFunction) {
            for (u32 w = 0; w < sWaitingCount; w++) {
                const LumaModInfo* const pInfo = sWaiting.at(w)->info;
                for (u32 i = 0; i < pInfo->import_count; i++) {
                    const LumaImport& rImport = pInfo->imports[i];
                    if (rImport.kind != LUMA_IMPORT_HOOK || rImport.hook_kind != LUMA_REPLACE) {
                        continue;
                    }
                    const Function* pOther = nullptr;
                    s32 number = -1;
                    if (resolve(rImport, &pOther, &number) && pOther == pFunction) {
                        return sWaiting.at(w);
                    }
                }
            }
            return nullptr;
        }

        // A listed replace of pMod whose function another mod replaces by now: a mod that began after it hooks from its
        // own start. Says so in `refuse` (L805, as at begin).
        bool replacedSince(const LumaMod* pMod, Refuse* pRefuse) {
            const LumaModInfo* const pInfo = pMod->info;
            for (u32 i = 0; i < pInfo->import_count; i++) {
                const LumaImport& rImport = pInfo->imports[i];
                const Function* pFunction = nullptr;
                s32 number = -1;
                if (rImport.kind != LUMA_IMPORT_HOOK || rImport.hook_kind != LUMA_REPLACE || !resolve(rImport, &pFunction, &number)) {
                    continue;
                }
                const void* const pHolder = replacedBy(pFunction);
                if (pHolder == nullptr || pHolder == pMod) {
                    continue;
                }
                pRefuse->start(805);
                pRefuse->put("found", 'T', rImport.name);
                pRefuse->put("sig", 'T', pFunction->signature);
                pRefuse->put("other", 'T', static_cast<const LumaMod*>(pHolder)->name);
                return true;
            }
            return false;
        }

        // A waiting mod by its info; `take` takes it off the waiting list.
        LumaMod* waitingMod(const LumaModInfo* pInfo, bool take) {
            for (u32 i = 0; i < sWaitingCount; i++) {
                LumaMod* const pMod = sWaiting.at(i);
                if (pMod->info != pInfo) {
                    continue;
                }
                if (take) {
                    for (u32 j = i + 1; j < sWaitingCount; j++) {
                        sWaiting.at(j - 1) = sWaiting.at(j);
                    }
                    sWaitingCount--;
                    pMod->waiting = false;
                }
                return pMod;
            }
            return nullptr;
        }

        // Its layers call (luma.h LumaModInfo.layers): asked for the bytes, then for the names, again while the answer
        // grows between the two calls. False: the guard caught a fault in it.
        bool askLayers(LumaMod* pMod) {
            const LumaModInfo* const pInfo = pMod->info;
            if (!covers(pInfo, offsetof(LumaModInfo, layers) + sizeof(pInfo->layers)) || pInfo->layers == nullptr || luma::guard::faulted(pMod)) {
                return true;
            }
            u64 size = 0;
            char* pBuffer = nullptr;
            for (u32 tries = 0; tries < 4; tries++) {
                u64 result = 0;
                if (!luma::guard::run(pMod, LUMA_GUARD_START, "layers", reinterpret_cast<const void*>(pInfo->layers), reinterpret_cast<uintptr_t>(&sCore),
                                      reinterpret_cast<uintptr_t>(pMod), reinterpret_cast<uintptr_t>(pBuffer), size, &result)) {
                    ::free(pBuffer);
                    return false;
                }
                const s64 needed = static_cast<s64>(result);
                if (needed <= 0) {
                    ::free(pBuffer);
                    return true;  // no name chosen
                }
                if (pBuffer != nullptr && static_cast<u64>(needed) <= size) {
                    // Names end with their NUL: a last byte that is not one is cut there.
                    pBuffer[needed - 1] = 0;
                    pMod->chosen = pBuffer;
                    pMod->chosenBytes = static_cast<u64>(needed);
                    return true;
                }
                ::free(pBuffer);
                size = static_cast<u64>(needed);
                pBuffer = size <= (u64(1) << 20) ? static_cast<char*>(::malloc(static_cast<size_t>(size))) : nullptr;
                if (pBuffer == nullptr) {
                    nebula_log("[mod %s] its layers call asked for %llu bytes; no layer is chosen\n", pMod->name, static_cast<unsigned long long>(size));
                    return true;
                }
            }
            ::free(pBuffer);
            nebula_log("[mod %s] its layers call gave a longer answer each time it was asked; no layer is chosen\n", pMod->name);
            return true;
        }
    }

    bool beginMod(const LumaModInfo* pInfo, const char* pId, const char* pFile, s32 order, void* pLibrary, LumaCloseLibrary close,
                  const char* const* pGranted, u32 grantedCount, LumaRefusal* pRefusal) {
        return beginOne(pInfo, pId, pFile, order, pLibrary, close, pGranted, grantedCount, pRefusal, true) != nullptr;
    }

    bool loadMod(const LumaModInfo* pInfo, const char* pId, const char* pFile, s32 order, void* pLibrary, LumaCloseLibrary close,
                 const char* const* pGranted, u32 grantedCount, LumaRefusal* pRefusal) {
        // A reload: content does not change while the game runs, so its layers call is not asked.
        return beginOne(pInfo, pId, pFile, order, pLibrary, close, pGranted, grantedCount, pRefusal, false) != nullptr &&
               startMod(pInfo, pRefusal);
    }

    LumaMod* beginOne(const LumaModInfo* pInfo, const char* pId, const char* pFile, s32 order, void* pLibrary, LumaCloseLibrary close,
                      const char* const* pGranted, u32 grantedCount, LumaRefusal* pRefusal, bool asked) {
        if (pRefusal != nullptr) {
            pRefusal->code = 0;
            pRefusal->count = 0;
        }
        if (!onGameThread()) {
            NEBULA_PANIC("a LumaCore mod was loaded off the game thread");
        }
        // The type and function rows are sorted here, before any mod's code runs, so later lookups from any thread only
        // read.
        prepareTypes();
        (void)functionCount();
        gSkipRefused = skipRefused;
        gNoResult = noResult;
        gNotNow = notNow;
        LumaMod* pNew;
        {
            const NebulaArena::CurrentScope kept(NebulaArena::kept());  // svc.state: never put back with the world
            pNew = new LumaMod();
        }
        LumaMod* const pMod = pNew;
        copyText(pMod->name, sizeof(pMod->name), pId != nullptr ? pId : "");
        copyText(pMod->file, sizeof(pMod->file), pFile != nullptr ? pFile : "");
        pMod->info = pInfo;
        pMod->order = order;
        pMod->library = pLibrary;
        pMod->close = close;
        luma::guard::codeRange(pLibrary, &pMod->codeBase, &pMod->codeBegin, &pMod->codeEnd);
        luma::guard::modBegin(pMod);
        if (pGranted != nullptr && grantedCount != 0) {
            pMod->granted = static_cast<char**>(zeroed(grantedCount, sizeof(char*)));
            if (pMod->granted == nullptr) {
                NEBULA_PANIC("LumaCore: no memory to keep %s's permissions", pMod->name);
            }
            for (u32 i = 0; i < grantedCount; i++) {
                pMod->granted[i] = keepText(pGranted[i]);
            }
            pMod->grantedCount = grantedCount;
        }
        Refuse refuse = {pRefusal, pId, pFile};

        // Each refusal is the first one found, with the validator's code and parameters.
        bool refused = true;
        if (pInfo == nullptr) {
            refuse.start(512);
            refuse.put("why", 'P', "Lib.InfoUnreadable");
        } else if (pInfo->api == 0) {
            refuse.start(512);
            refuse.put("why", 'P', "Lib.NotLumaH");
        } else if (pInfo->api > LUMA_API) {
            refuse.start(508);
            refuse.number("found", pInfo->api);
            refuse.number("expected", LUMA_API);
        } else if (pInfo->size < cInfoLeast) {
            refuse.start(512);
            refuse.put("why", 'P', "Lib.InfoTooSmall");
        } else if (pInfo->import_count != 0 && pInfo->imports == nullptr) {
            refuse.start(512);
            refuse.put("why", 'P', "Lib.ImportsUnreadable");
        } else if (!roomForOneMore()) {
            refuse.start(500);
            refuse.put("why", 'P', "Lib.NoMemory");
        } else {
            refused = false;
        }

        // Pass 1, every name; pass 2, every hook as `hook` would take it. Nothing is bound yet.
        for (u32 i = 0; !refused && i < pInfo->import_count; i++) {
            const LumaImport& rImport = pInfo->imports[i];
            if (rImport.name == nullptr || rImport.name[0] == 0 || rImport.kind > LUMA_IMPORT_METHOD ||
                (rImport.kind == LUMA_IMPORT_HOOK && (rImport.hook == nullptr || rImport.hook_kind >= Hook_KindCount))) {
                refuse.start(512);
                refuse.put("why", 'P', "Lib.ImportRowBad");
                refuse.number("row", i);
                refused = true;
                break;
            }
            // A service: absent or older is L505 (Name.Service); not granted is L506.
            if (rImport.kind == LUMA_IMPORT_SERVICE) {
                u32 major = 0;
                u32 minor = 0;
                // Registry 2's grammar, whatever the flags: as the validator says it (L505, `sig` as found).
                if (!serviceNameOk(rImport.name) || !versionOf(rImport.signature, &major, &minor)) {
                    refuse.start(505);
                    refuse.put("kind", 'P', "Name.Service");
                    refuse.put("found", 'T', rImport.name);
                    refuse.put("sig", 'T', rImport.signature != nullptr ? rImport.signature : "");
                    refused = true;
                    break;
                }
                const char* pPermission = nullptr;
                const void* const pTable = findService(rImport.name, major, minor, &pPermission);
                if ((rImport.flags & LUMA_OPTIONAL) != 0) {
                    continue;
                }
                if (pTable == nullptr) {
                    refuse.start(505);
                    refuse.put("kind", 'P', "Name.Service");
                    refuse.put("found", 'T', rImport.name);
                    refuse.put("sig", 'T', rImport.signature);
                    refused = true;
                    break;
                }
                if (pPermission != nullptr && !grants(pMod, pPermission)) {
                    refuse.start(506);
                    refuse.put("service", 'T', rImport.name);
                    refuse.put("permission", 'T', pPermission);
                    refused = true;
                    break;
                }
                continue;
            }
            // Another mod's function: that mod loaded (its needs come first), the export by name, then by
            // signature; L505 Name.ModFunction or Name.FunctionSig.
            if (rImport.kind == LUMA_IMPORT_MOD_FUNCTION) {
                LumaMod* pOwner = nullptr;
                bool sameSig = false;
                const LumaExport* const pExport = modExport(rImport, &pOwner, &sameSig);
                // Another runtime layout is said by name before the signature (whose text differs for the same reason):
                // L513 names both mods' numbers. An optional one stays null.
                if (pExport != nullptr && layoutsDiffer(pInfo, pOwner) && (rImport.flags & LUMA_OPTIONAL) == 0) {
                    char own[16];
                    char owner[16];
                    nebula_snprintf(own, sizeof(own), "%u", runtimeLayout(pInfo));
                    nebula_snprintf(owner, sizeof(owner), "%u", runtimeLayout(pOwner->info));
                    refuse.start(513);
                    refuse.put("version", 'T', own);
                    refuse.put("other", 'T', pOwner->name);
                    refuse.put("value", 'T', owner);
                    refuse.put("name", 'T', pExport->name);
                    refused = true;
                    break;
                }
                if ((pExport != nullptr && sameSig) || (rImport.flags & LUMA_OPTIONAL) != 0) {
                    continue;
                }
                refuse.start(505);
                refuse.put("kind", 'P', pExport == nullptr ? "Name.ModFunction" : "Name.FunctionSig");
                refuse.put("found", 'T', rImport.name);
                refuse.put("sig", 'T', rImport.signature != nullptr ? rImport.signature : "");
                refused = true;
                break;
            }
            // A global (types 1.2): by name, then its type text. L505 as the validator gives it: one the generator
            // left out is Name.GlobalUnbound with its reason; else Name.Global, or Name.GlobalSig with a signature.
            if (rImport.kind == LUMA_IMPORT_GLOBAL) {
                const GlobalRow* const pGlobal = findGlobal(rImport.name);
                const bool same = pGlobal != nullptr && (rImport.signature == nullptr || sameText(rImport.signature, pGlobal->type));
                if (same || (rImport.flags & LUMA_OPTIONAL) != 0) {
                    continue;
                }
                const LeftRow* const pLeft = pGlobal == nullptr ? leftOut(rImport.kind, rImport.name) : nullptr;
                refuse.start(505);
                refuse.put("kind", 'P', pLeft != nullptr ? "Name.GlobalUnbound" : missingKind(rImport));
                refuse.put("found", 'T', rImport.name);
                refuse.put("sig", 'T', rImport.signature != nullptr ? rImport.signature : "");
                if (pLeft != nullptr) {
                    putWhy(refuse, pLeft->why, pLeft->what);
                }
                refused = true;
                break;
            }
            const Function* pFunction = nullptr;
            s32 number = -1;
            if (!resolve(rImport, &pFunction, &number)) {
                if ((rImport.flags & LUMA_OPTIONAL) != 0) {
                    continue;
                }
                refuse.start(505);
                if (rImport.kind == LUMA_IMPORT_FIELD) {
                    // One of another type is Name.FieldSig. A name some base has twice, or through a virtual
                    // base, is Name.FieldUnbound with the kernel's own reason and names (the build's comparison
                    // proves them the generator's); any other name the generator left out, with its reason. Else
                    // Name.Field, or Name.FieldSig with a signature.
                    const FieldBind bind = findField(rImport.name, rImport.signature);
                    const LeftRow* const pLeft = !bind.found && bind.why == FieldBind::kNone ? leftOut(rImport.kind, rImport.name) : nullptr;
                    refuse.put("kind", 'P', bind.found ? "Name.FieldSig"
                                            : bind.why != FieldBind::kNone || pLeft != nullptr ? "Name.FieldUnbound"
                                                                                               : missingKind(rImport));
                    refuse.put("found", 'T', rImport.name);
                    refuse.put("sig", 'T', rImport.signature != nullptr ? rImport.signature : "");
                    if (bind.why != FieldBind::kNone) {
                        putWhy(refuse, bind.why == FieldBind::kAmbiguous ? "LeftOut.Ambiguous" : "LeftOut.VirtualBase", bind.whyNames);
                    } else if (pLeft != nullptr) {
                        putWhy(refuse, pLeft->why, pLeft->what);
                    }
                } else if (rImport.kind == LUMA_IMPORT_SIZE) {
                    // A record by its name or an alias's: Name.Type, or Name.TypeUnbound with the generator's reason.
                    const LeftRow* const pLeft = leftOut(rImport.kind, rImport.name);
                    refuse.put("kind", 'P', pLeft != nullptr ? "Name.TypeUnbound" : "Name.Type");
                    refuse.put("found", 'T', rImport.name);
                    refuse.put("sig", 'T', rImport.signature);
                    if (pLeft != nullptr) {
                        putWhy(refuse, pLeft->why, pLeft->what);
                    }
                } else if (rImport.kind == LUMA_IMPORT_FUNCTION || rImport.kind == LUMA_IMPORT_HOOK || rImport.kind == LUMA_IMPORT_METHOD) {
                    // The name is the game's under other signatures (or several, none asked): Name.FunctionSigHas,
                    // Name.FunctionMany or Name.MethodHas with `has` listing them (validator revision 5). Else
                    // Name.Function, Name.FunctionSig or Name.Method.
                    const bool method = rImport.kind == LUMA_IMPORT_METHOD;
                    u32 first = 0;
                    const u32 count = method ? methodsNamed(rImport.name, &first) : functionsNamed(rImport.name, &first);
                    refuse.put("kind", 'P', count == 0                     ? missingKind(rImport)
                                            : method                       ? "Name.MethodHas"
                                            : rImport.signature != nullptr ? "Name.FunctionSigHas"
                                                                           : "Name.FunctionMany");
                    refuse.put("found", 'T', rImport.name);
                    refuse.put("sig", 'T', rImport.signature);
                    if (count != 0) {
                        char* const pHas = signatureList(method ? methodAt : functionAt, first, count);
                        refuse.put("has", 'T', pHas);
                        ::free(pHas);
                    }
                } else {
                    refuse.put("kind", 'P', missingKind(rImport));
                    refuse.put("found", 'T', rImport.name);
                    refuse.put("sig", 'T', rImport.signature);
                }
                refused = true;
                break;
            }
            if (rImport.kind == LUMA_IMPORT_FUNCTION && isTell(pFunction)) {
                // docs/modding/reference/lumascript/compiled-form.md: a call goes through the row's invoke, which a
                // constructor, a destructor or a function with `...` has none of.
                refuse.start(512);
                refuse.put("why", 'P', "Lib.CallTell");
                refuse.put("found", 'T', rImport.name);
                refused = true;
                break;
            }
            if (rImport.kind == LUMA_IMPORT_HOOK && isUnhookable(pFunction)) {
                refuse.start(512);
                refuse.put("why", 'P', "Hook.Constexpr");
                refuse.put("found", 'T', rImport.name);
                refused = true;
                break;
            }
            if (rImport.kind == LUMA_IMPORT_HOOK && rImport.hook_kind != LUMA_BEFORE && isVariadic(pFunction)) {
                refuse.start(512);
                refuse.put("why", 'P', "Hook.Variadic");
                refuse.put("found", 'T', rImport.name);
                refused = true;
                break;
            }
            if (rImport.kind != LUMA_IMPORT_HOOK || !wraps(rImport.hook_kind)) {
                continue;
            }
            if (isTell(pFunction)) {
                refuse.start(512);
                refuse.put("why", 'P', "Lib.HookOnConstructor");
                refuse.put("found", 'T', rImport.name);
                refused = true;
            } else if (resultKind(pFunction) == kFixed) {
                refuse.start(512);
                refuse.put("why", 'P', "Hook.NoDefaultResult");
                refuse.put("found", 'T', rImport.name);
                refused = true;
            } else if (rImport.hook_kind == LUMA_REPLACE) {
                const void* pHolder = replacedBy(pFunction);
                if (pHolder == nullptr) {
                    pHolder = waitingReplacer(pFunction);
                }
                if (pHolder != nullptr) {
                    refuse.start(805);
                    refuse.put("found", 'T', rImport.name);
                    refuse.put("sig", 'T', pFunction->signature);
                    refuse.put("other", 'T', static_cast<const LumaMod*>(pHolder)->name);
                    refused = true;
                }
            }
        }
        if (refused) {
            // None of its code ran: the library closes now.
            finishMod(pMod);
            return nullptr;
        }

        // Pass 3: the slots, then its begin and start; its rows' hooks are published only after start agrees.
        for (u32 i = 0; i < pInfo->import_count; i++) {
            const LumaImport& rImport = pInfo->imports[i];
            if (rImport.kind == LUMA_IMPORT_HOOK || rImport.slot == nullptr) {
                continue;
            }
            if (rImport.kind == LUMA_IMPORT_SERVICE) {
                // Pass 1 checked it; an optional one the player may not use, or the game lacks, stays null.
                u32 major = 0;
                u32 minor = 0;
                const char* pPermission = nullptr;
                const void* pTable = versionOf(rImport.signature, &major, &minor) ? findService(rImport.name, major, minor, &pPermission) : nullptr;
                if (pTable != nullptr && pPermission != nullptr && !grants(pMod, pPermission)) {
                    pTable = nullptr;
                }
                *static_cast<const void**>(rImport.slot) = pTable;
                continue;
            }
            if (rImport.kind == LUMA_IMPORT_MOD_FUNCTION) {
                // Pass 1 checked it; an optional one the needed mod lacks stays null. Its mod is kept, once, to be told.
                LumaMod* pOwner = nullptr;
                bool sameSig = false;
                const LumaExport* const pExport = modExport(rImport, &pOwner, &sameSig);
                const bool bound = pExport != nullptr && sameSig && !layoutsDiffer(pInfo, pOwner);
                *static_cast<const void**>(rImport.slot) = bound ? pExport->address : nullptr;
                if (bound) {
                    bool known = false;
                    for (u32 k = 0; k < pMod->useCount && !known; k++) {
                        known = pMod->uses[k] == pOwner;
                    }
                    if (!known) {
                        if (pMod->uses == nullptr) {
                            pMod->uses = static_cast<LumaMod**>(zeroed(pInfo->import_count, sizeof(LumaMod*)));
                            if (pMod->uses == nullptr) {
                                NEBULA_PANIC("LumaCore: no memory to keep which mods %s uses", pMod->name);
                            }
                        }
                        pMod->uses[pMod->useCount++] = pOwner;
                    }
                }
                continue;
            }
            if (rImport.kind == LUMA_IMPORT_GLOBAL) {
                // Pass 1 checked it; an optional one the game lacks, or of another type, stays null.
                const GlobalRow* const pGlobal = findGlobal(rImport.name);
                const bool same = pGlobal != nullptr && (rImport.signature == nullptr || sameText(rImport.signature, pGlobal->type));
                *static_cast<void**>(rImport.slot) = same ? pGlobal->address : nullptr;
                continue;
            }
            const Function* pFunction = nullptr;
            s32 number = -1;
            const bool found = resolve(rImport, &pFunction, &number);
            if (rImport.kind == LUMA_IMPORT_FUNCTION || rImport.kind == LUMA_IMPORT_METHOD) {
                *static_cast<const LumaFunction**>(rImport.slot) = asPublic(pFunction);
            } else {
                *static_cast<s32*>(rImport.slot) = found ? number : -1;
            }
        }
        closeNeeds(pMod);
        luma::guard::measureForHarness();
        luma::services::modBegin(pMod, pMod->name, order, pMod->granted, pMod->grantedCount);
        if (covers(pInfo, offsetof(LumaModInfo, begin) + sizeof(pInfo->begin)) && pInfo->begin != nullptr) {
            pMod->begun = true;
            // A fault in its begin (a global constructor) refuses it as a fault in its start does: none of its code
            // runs again, so it must not be listed as on.
            if (!luma::guard::run(pMod, LUMA_GUARD_START, "begin", reinterpret_cast<const void*>(pInfo->begin), reinterpret_cast<uintptr_t>(&sCore),
                                  reinterpret_cast<uintptr_t>(pMod), 0, 0, nullptr)) {
                pMod->startRefused = true;
                refuse.start(512);
                refuse.put("why", 'P', "Lib.StartFaulted");
                endBegun(pMod);
                return nullptr;
            }
        }
        pMod->hostId = keepText(pId);
        pMod->hostFile = keepText(pFile);
        // A fault in its layers call refuses it as a fault in its start does (the guard's line names "layers").
        if (asked && !askLayers(pMod)) {
            pMod->startRefused = true;
            refuse.start(512);
            refuse.put("why", 'P', "Lib.StartFaulted");
            endBegun(pMod);
            return nullptr;
        }
        pMod->waiting = true;
        sWaiting.at(sWaitingCount++) = pMod;
        return pMod;
    }

    const char* chosenLayers(const LumaModInfo* pInfo, u64* pBytes) {
        LumaMod* pMod = waitingMod(pInfo, false);
        for (u32 i = 0; i < sModCount && pMod == nullptr; i++) {
            if (sMods.at(i)->info == pInfo) {
                pMod = sMods.at(i);
            }
        }
        *pBytes = pMod != nullptr ? pMod->chosenBytes : 0;
        return pMod != nullptr ? pMod->chosen : nullptr;
    }

    void dropMod(const LumaModInfo* pInfo) {
        if (!onGameThread()) {
            NEBULA_PANIC("a LumaCore mod was dropped off the game thread");
        }
        LumaMod* const pMod = waitingMod(pInfo, true);
        if (pMod == nullptr) {
            return;
        }
        nebula_log("[mod %s] begun and not started: a mod it needs did not start\n", pMod->name);
        pMod->startRefused = true;
        endBegun(pMod);
    }

    bool startMod(const LumaModInfo* pInfo, LumaRefusal* pRefusal) {
        if (pRefusal != nullptr) {
            pRefusal->code = 0;
            pRefusal->count = 0;
        }
        if (!onGameThread()) {
            NEBULA_PANIC("a LumaCore mod was started off the game thread");
        }
        LumaMod* const pMod = waitingMod(pInfo, true);
        if (pMod == nullptr) {
            NEBULA_PANIC("LumaCore: a mod was started that was not begun");
        }
        Refuse refuse = {pRefusal, pMod->hostId, pMod->hostFile};
        const s32 order = pMod->order;
        // Before its own code: the mods started since its begin may have taken a function it replaces.
        if (replacedSince(pMod, &refuse)) {
            pMod->startRefused = true;
            endBegun(pMod);
            return false;
        }
        if (pInfo->start != nullptr) {
            pMod->inStart = true;
            u64 result = 0;
            const bool started = luma::guard::run(pMod, LUMA_GUARD_START, "start", reinterpret_cast<const void*>(pInfo->start), reinterpret_cast<uintptr_t>(&sCore), reinterpret_cast<uintptr_t>(pMod), 0, 0,
                                                  &result);
            const int32_t answer = static_cast<int32_t>(static_cast<uint32_t>(result));
            pMod->inStart = false;
            // Kept bytes it read are gone now (reload.md 4).
            if (Kept* const pKept = keptOf(pMod->name)) {
                if (pKept->read) {
                    dropKept(pKept);
                }
            }
            if (!started || answer != 0) {
                pMod->startRefused = true;
                refuse.start(512);
                if (!started) {
                    // The guard caught a fault in its begin or start (said in the mod log, GUARD).
                    refuse.put("why", 'P', "Lib.StartFaulted");
                } else {
                    refuse.put("why", 'P', "Lib.StartRefused");
                    refuse.number("found", answer);
                }
                endBegun(pMod);
                return false;
            }
            // And its start may have called a mod that takes one.
            if (replacedSince(pMod, &refuse)) {
                pMod->startRefused = true;
                endBegun(pMod);
                return false;
            }
        }
        for (u32 i = 0; i < pInfo->import_count; i++) {
            const LumaImport& rImport = pInfo->imports[i];
            if (rImport.kind != LUMA_IMPORT_HOOK) {
                continue;
            }
            const Function* pFunction = nullptr;
            s32 number = -1;
            if (!resolve(rImport, &pFunction, &number)) {
                continue;  // optional (pass 1)
            }
            const HookResult result = addHook(pFunction, static_cast<HookKind>(rImport.hook_kind), reinterpret_cast<HookCallback>(rImport.hook),
                                              rImport.user, pMod, order);
            if (result != HookResult_Added) {
                // Pass 2 and replacedSince took every condition `hook` checks, on this thread, with no mod's code between.
                NEBULA_PANIC("LumaCore: %s's hook on %s was refused after it was checked (%d)", pMod->name, rImport.name, static_cast<int>(result));
            }
        }
        pMod->startedAt = ++sStartedCount;
        sMods.at(sModCount++) = pMod;
        return true;
    }

    void unloadMod(const LumaModInfo* pInfo) {
        for (u32 i = 0; i < sModCount; i++) {
            if (sMods.at(i)->info != pInfo) {
                continue;
            }
            LumaMod* const pMod = sMods.at(i);
            // A mod another loaded mod imports from goes after it (the host stops the dependents first); taken
            // out before, the other would call into a closed library.
            for (u32 j = 0; j < sModCount; j++) {
                for (u32 k = 0; k < sMods.at(j)->useCount; k++) {
                    if (sMods.at(j)->uses[k] == pMod) {
                        NEBULA_PANIC("LumaCore: %s was taken out while %s, which uses it, is on", pMod->name, sMods.at(j)->name);
                    }
                }
            }
            sMods.at(i) = sMods.at(--sModCount);
            // Unbind, its stop, the mods it imported from told, then after the grace its destructors, memory and
            // library.
            pMod->going = true;
            removeHooks(pMod);
            luma::classes::modGone(pMod);
            luma::numbers::modGone(pMod);
            if (pInfo->stop != nullptr && !luma::guard::faulted(pMod)) {
                pMod->inStop = true;
                pMod->stopped = luma::guard::run(pMod, LUMA_GUARD_STOP, "stop", reinterpret_cast<const void*>(pInfo->stop), 0, 0, 0, 0, nullptr);
                pMod->inStop = false;
            }
            if (sQuitting) {
                char key[cIdBytes + 16];
                nebula_snprintf(key, sizeof(key), "quit.%s", pMod->name);
                luma::modlog::fact(key, pMod->stopped ? "{\"stopped\": true}" : "{\"stopped\": false}");
            }
            tellDependentGone(pMod);
            luma::services::modGone(pMod);
            luma::text::modGone(pMod);  // after its stop, which may give the game texts
            endMod(pMod);
            frame();
            return;
        }
    }

    void quitMods() {
        if (!onGameThread()) {
            NEBULA_PANIC("LumaCore: the mods were stopped for the game's end off the game thread");
        }
        if (__atomic_load_n(&sQuitDone, __ATOMIC_ACQUIRE) != 0u) {
            return;
        }
        sQuitting = true;
        // The last started first: a mod starts after every mod it uses, so each goes before what it uses (unloadMod
        // stops the game when one goes before a mod that uses it).
        while (sModCount != 0) {
            u32 last = 0;
            for (u32 i = 1; i < sModCount; i++) {
                if (sMods.at(i)->startedAt > sMods.at(last)->startedAt) {
                    last = i;
                }
            }
            nebula_log("[mod %s] stopped: the game is ending\n", sMods.at(last)->name);
            unloadMod(sMods.at(last)->info);
        }
        sQuitting = false;
        __atomic_store_n(&sQuitDone, 1u, __ATOMIC_RELEASE);
    }

    bool requestQuit() {
        if (onGameThread()) {
            quitMods();
            return true;
        }
        if (__atomic_load_n(&sQuitDone, __ATOMIC_ACQUIRE) != 0u) {
            return true;
        }
        __atomic_store_n(&sQuitAsked, 1u, __ATOMIC_RELEASE);
        return false;
    }

    bool requestTakeOut(const char* pId) {
        u32 length = 0;
        while (pId != nullptr && length < cIdBytes && pId[length] != 0) {
            length++;
        }
        if (length == 0 || length >= cIdBytes) {
            nebula_log("LumaCore: a take-out request for %s, which is no mod's id; nothing was queued\n", pId == nullptr ? "no mod" : "an id over 129 bytes");
            return false;
        }
        lockTakes();
        const u32 count = __atomic_load_n(&sTakeCount, __ATOMIC_RELAXED);
        for (u32 i = 0; i < count; i++) {
            if (sameText(sTakeQueue[i], pId)) {
                unlockTakes();
                return true;  // one request
            }
        }
        if (count == sTakeRoom) {
            const u32 room = sTakeRoom == 0u ? 16u : sTakeRoom * 2u;
            TakeId* const pGrown = room > sTakeRoom ? static_cast<TakeId*>(::realloc(sTakeQueue, sizeof(TakeId) * room)) : nullptr;
            if (pGrown == nullptr) {
                unlockTakes();
                nebula_log("[mod %s] take-out not queued: no memory for one more request\n", pId);
                return false;
            }
            sTakeQueue = pGrown;
            sTakeRoom = room;
        }
        copyText(sTakeQueue[count], cIdBytes, pId);
        __atomic_store_n(&sTakeCount, count + 1u, __ATOMIC_RELEASE);
        unlockTakes();
        return true;
    }

    bool modGone(const char* pId) {
        if (pId == nullptr) {
            return true;
        }
        for (u32 i = 0; i < sModCount; i++) {
            if (sameText(sMods.at(i)->name, pId)) {
                return false;
            }
        }
        for (u32 i = 0; i < sWaitingCount; i++) {
            if (sameText(sWaiting.at(i)->name, pId)) {
                return false;
            }
        }
        for (const LumaMod* pMod = sGone; pMod != nullptr; pMod = pMod->nextGone) {
            if (sameText(pMod->name, pId)) {
                return false;
            }
        }
        return true;
    }

    void takeOutRequested() {
        if (__atomic_load_n(&sQuitAsked, __ATOMIC_ACQUIRE) != 0u) {
            quitMods();
            return;
        }
        if (__atomic_load_n(&sTakeCount, __ATOMIC_ACQUIRE) == 0u) {
            return;
        }
        if (!onGameThread()) {
            NEBULA_PANIC("LumaCore: take-out requests were taken off the game thread");
        }
        lockTakes();
        u32 count = __atomic_load_n(&sTakeCount, __ATOMIC_RELAXED);
        if (count > sTakeIdsRoom) {
            TakeId* const pGrown = static_cast<TakeId*>(::realloc(sTakeIds, sizeof(TakeId) * sTakeRoom));
            if (pGrown != nullptr) {
                sTakeIds = pGrown;
                sTakeIdsRoom = sTakeRoom;
            }
        }
        // No memory to take them all: those that fit now, the rest at the next frame.
        const u32 taken = count < sTakeIdsRoom ? count : sTakeIdsRoom;
        for (u32 i = 0; i < taken; i++) {
            copyText(sTakeIds[i], cIdBytes, sTakeQueue[i]);
        }
        for (u32 i = taken; i < count; i++) {
            copyText(sTakeQueue[i - taken], cIdBytes, sTakeQueue[i]);
        }
        __atomic_store_n(&sTakeCount, count - taken, __ATOMIC_RELEASE);
        unlockTakes();
        count = taken;
        TakeId* const ids = sTakeIds;

        for (u32 r = 0; r < count; r++) {
            LumaMod* pMod = nullptr;
            for (u32 i = 0; i < sModCount && pMod == nullptr; i++) {
                if (sameText(sMods.at(i)->name, ids[r])) {
                    pMod = sMods.at(i);
                }
            }
            if (pMod == nullptr) {
                nebula_log("[mod %s] take-out asked while it is not running (refused, never started, or taken out already); nothing "
                           "was done\n",
                           ids[r]);
                continue;
            }
            // It and every mod that uses it, through `uses`, transitively (reload.md 2).
            LumaMod** const out = sTakeOut;
            u32 outCount = 0;
            out[outCount++] = pMod;
            for (bool grew = true; grew;) {
                grew = false;
                for (u32 j = 0; j < sModCount; j++) {
                    LumaMod* const pOther = sMods.at(j);
                    bool listed = false;
                    for (u32 k = 0; k < outCount && !listed; k++) {
                        listed = out[k] == pOther;
                    }
                    if (listed) {
                        continue;
                    }
                    bool uses = false;
                    for (u32 u = 0; u < pOther->useCount && !uses; u++) {
                        for (u32 k = 0; k < outCount && !uses; k++) {
                            uses = pOther->uses[u] == out[k];
                        }
                    }
                    if (uses) {
                        out[outCount++] = pOther;
                        grew = true;
                    }
                }
            }
            // The last started first: a mod starts after every mod it uses, so each goes before what it uses.
            for (u32 i = 1; i < outCount; i++) {
                LumaMod* const pAt = out[i];
                u32 j = i;
                for (; j > 0 && out[j - 1]->startedAt < pAt->startedAt; j--) {
                    out[j] = out[j - 1];
                }
                out[j] = pAt;
            }
            for (u32 i = 0; i < outCount; i++) {
                // unloadMod ends it (after the grace): nothing of it is read here after.
                char name[cIdBytes];
                copyText(name, sizeof(name), out[i]->name);
                const LumaModInfo* const pInfo = out[i]->info;
                out[i]->takenOut = true;
                nebula_log("[mod %s] taken out while the game runs%s\n", name, out[i] == pMod ? "" : " (it uses a mod taken out)");
                unloadMod(pInfo);
                if (sTakenOut != nullptr) {
                    sTakenOut(name);
                }
            }
        }
    }
}

extern "C" {
NEBULA_GAME_API int32_t luma_load_mod(const LumaModInfo* info, const char* mod_id, const char* file, int32_t order, void* library,
                                      LumaCloseLibrary close, const char* const* granted, uint32_t granted_count, LumaRefusal* refusal) {
    return luma::loadMod(info, mod_id, file, order, library, close, granted, granted_count, refusal) ? 1 : 0;
}

NEBULA_GAME_API int32_t luma_begin_mod(const LumaModInfo* info, const char* mod_id, const char* file, int32_t order, void* library,
                                       LumaCloseLibrary close, const char* const* granted, uint32_t granted_count, LumaRefusal* refusal) {
    return luma::beginMod(info, mod_id, file, order, library, close, granted, granted_count, refusal) ? 1 : 0;
}

NEBULA_GAME_API const char* luma_mod_layers(const LumaModInfo* info, uint64_t* bytes) {
    u64 kept = 0;
    const char* const names = luma::chosenLayers(info, &kept);
    if (bytes != nullptr) {
        *bytes = kept;
    }
    return names;
}

NEBULA_GAME_API int32_t luma_start_begun(const LumaModInfo* info, LumaRefusal* refusal) {
    return luma::startMod(info, refusal) ? 1 : 0;
}

NEBULA_GAME_API void luma_drop_begun(const LumaModInfo* info) {
    luma::dropMod(info);
}

NEBULA_GAME_API void luma_unload_mod(const LumaModInfo* info) {
    luma::unloadMod(info);
}

NEBULA_GAME_API const LumaCore* luma_core(void) {
    return luma::core();
}

NEBULA_GAME_API void luma_set_service_finder(LumaServiceFinder finder) {
    luma::sServiceFinder = finder;
}

NEBULA_GAME_API int32_t luma_take_out_request(const char* mod_id) {
    return luma::requestTakeOut(mod_id) ? 1 : 0;
}

NEBULA_GAME_API int32_t luma_quit_request(void) {
    return luma::requestQuit() ? 1 : 0;
}

NEBULA_GAME_API void luma_set_taken_out(LumaTakenOut taken_out) {
    luma::sTakenOut = taken_out;
}

NEBULA_GAME_API int32_t luma_mod_gone(const char* mod_id) {
    if (!luma::onGameThread()) {
        NEBULA_PANIC("LumaCore: luma_mod_gone was called off the game thread");
    }
    return luma::modGone(mod_id) ? 1 : 0;
}
}
