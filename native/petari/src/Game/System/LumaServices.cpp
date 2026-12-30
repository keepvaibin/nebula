#include "Game/System/LumaServices.hpp"
#include "Game/System/LumaGrowTable.hpp"

#include "Game/System/LumaGuard.hpp"
#include "Game/System/LumaHook.hpp"
#include "Game/System/LumaContentFx.hpp"
#include "Game/System/LumaContentModel.hpp"
#include "Game/System/LumaMii.hpp"
#include "Game/System/LumaAnim.hpp"
#include "Game/System/LumaGame.hpp"
#include "Game/System/LumaInspect.hpp"
#include "Game/System/LumaPlayer.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/LumaDrawLight.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaMovie.hpp"
#include "Game/System/LumaDrawInst.hpp"
#include "Game/System/LumaDrawNative.hpp"
#include "Game/System/LumaDrawPost.hpp"
#include "Game/System/LumaDrawView.hpp"
#include "Game/System/LumaViewport.hpp"
#include "Game/System/LumaDisplay.hpp"
#include "Game/System/LumaXr.hpp"
#include "Game/System/LumaEvents.hpp"
#include "Game/System/LumaLoader.hpp"
#include "Game/System/LumaSave.hpp"
// achievements
#include "Game/System/LumaAchievements.hpp"
#include "Game/System/LumaTime.hpp"
#include "Game/System/LumaModLog.hpp"
// state
#include "Game/System/LumaState.hpp"
#include <luma.h>
#include <luma_capture.h>
#include <luma_draw_native.h>
#include <luma_fs.h>
#include <luma_input.h>
#include <luma_net.h>
#include <luma_save.h>
#include <luma_service_provider.h>
#include <luma_services.h>
#include <luma_system.h>
#include <nebula_format.h>
#include <nebula_game_api.h>
#include <nebula_module.h>
#include <stddef.h>
#include <stdlib.h>

// The service registry, its catalog and the services' event queue (docs/modding/reference/services/calling-services.md).
//
// Threads. Registration happens on the game thread before the first mod begins, and is read-only after. A mod's record
// is written on the game thread (begin, gone, end); other threads read it only to post an event or ask a fact, which a
// provider does only between the mod's begin and its gone (luma_service_provider.h). Each mod's queue is a lock-free
// stack: posts push from any thread, the frame's start takes the whole stack with one exchange.

namespace luma {
    namespace services {
        namespace {
            // The catalog: every service the game defines (services/registry.md 9). A row is added with the code of its
            // service once that service is defined; none is yet.
            const CatalogRow cCatalog[] = {
                {"time", 1, 0, nullptr, "services-time"},
                {"events", 1, 1, nullptr, "services-events"},
                {"system", 1, 3, nullptr, "services-system"},
                {"system.clipboard", 1, 0, LUMA_SYSTEM_CLIPBOARD_PERMISSION, "services-system"},
                {"system.links", 1, 0, LUMA_SYSTEM_LINKS_PERMISSION, "services-system"},
                {"mods", 1, 4, nullptr, "services-mods"},
                {"mods.ids", 1, 0, nullptr, "services-mods"},
                {"mods.install", 1, 1, nullptr, "services-mods"},
                {"content.fx", 1, 0, nullptr, "effects"},
                {"content.model", 1, 3, nullptr, "models"},
                {"mii", 1, 3, nullptr, "services-mii"},
                {"ui", 1, 5, nullptr, "ui"},
                {"draw.light", 1, 1, nullptr, "draw"},
                {"draw", 1, 2, nullptr, "draw"},
                {"movie", 1, 0, nullptr, "movies"},
                {"draw.inst", 1, 1, nullptr, "draw"},
                {"draw.view", 1, 5, nullptr, "draw"},
                {"draw.post", 1, 1, nullptr, "draw"},
                // svc.viewport
                {"viewport", 1, 1, nullptr, "services-viewport"},
                // svc.display
                {"display", 1, 0, nullptr, "services-display"},
                // svc.xr
                {"xr", 1, 0, nullptr, "services-xr"},
                {"draw.native", 1, 1, LUMA_DRAW_NATIVE_PERMISSION, "draw"},
                {"anim", 1, 2, nullptr, "animation"},
                {"player", 1, 2, nullptr, "services-player"},
                {"save", 1, 1, nullptr, "services-save"},
                {"save.global", 1, 0, nullptr, "services-save"},
                {"save.game", 1, 0, LUMA_SAVE_GAME_PERMISSION, "services-save"},
                // save.session
                {"save.session", 1, 0, nullptr, "services-save"},
                // achievements
                {"achievements", 1, 0, nullptr, "services-achievements"},
                {"fs", 1, 0, nullptr, "services-fs"},
                {"fs.exchange", 1, 0, LUMA_FS_EXCHANGE_PERMISSION, "services-fs"},
                {"net.local", 1, 5, LUMA_NET_LOCAL_PERMISSION, "services-net"},
                {"net.internet", 1, 5, LUMA_NET_INTERNET_PERMISSION, "services-net"},
                {"presence", 1, 0, nullptr, "services-presence"},
                {"assets", 1, 2, nullptr, "services-assets"},
                {"input", 1, 6, nullptr, "services-input"},
                {"input.inject", 1, 0, LUMA_INPUT_INJECT_PERMISSION, "services-input"},
                {"input.dev", 1, 0, LUMA_INPUT_DEV_PERMISSION, "services-input"},
                {"audio", 1, 2, nullptr, "services-audio"},
                {"audio.microphone", 1, 1, LUMA_AUDIO_MICROPHONE_PERMISSION, "services-audio"},
                {"capture.camera", 1, 0, LUMA_CAPTURE_CAMERA_PERMISSION, "services-audio"},
                {"inspect", 1, 1, nullptr, "services-inspect"},
                {"game", 1, 2, nullptr, "services-game"},
                // state
                {"state", 1, 0, nullptr, "services-state"},
                {nullptr, 0, 0, nullptr, nullptr},
            };

            // Registered services: the catalog's, the module's and the host's, and a host extension's "test." ones, as
            // many as are given. They are kept in chunks that never move, the first one static: any thread reads an
            // entry below the count it loaded with acquire while the game thread adds more (N-3008).
            const u32 kChunkEntries = 64;
            struct Entry {
                const LumaServiceProvider* provider;
                const char* permission;  // the catalog's, or a test service's own; null: none
                u16 major;
                u16 minor;
            };
            struct Chunk {
                Entry entries[kChunkEntries];
                Chunk* next;  // stored with release before the count that reaches it; loaded with acquire
            };
            Chunk sFirstChunk;
            Chunk* sLastChunk = &sFirstChunk;  // game thread
            u32 sEntryCount = 0;  // written on the game thread before sSealed, with release; read with acquire
            // Deterministic mode's providers with a frame_start (game thread), called at each frame's start; grows.
            const LumaServiceProvider** sFrameStarts = nullptr;
            u32 sFrameStartCount = 0;
            u32 sFrameStartRoom = 0;

            // Entry `index`, below a count loaded with acquire (any thread) or on the game thread.
            Entry& entryAt(u32 index) {
                Chunk* pChunk = &sFirstChunk;
                for (; index >= kChunkEntries; index -= kChunkEntries) {
                    pChunk = __atomic_load_n(&pChunk->next, __ATOMIC_ACQUIRE);
                }
                return pChunk->entries[index];
            }
            bool sSealed = false; // a mod began: no more registrations (game thread)
            bool sOpened = false; // luma_services_open ran: the module's own are registered (game thread)

            // A provider as far as v1 defines it: everything up to mod_end.
            const u32 kProviderLeast = static_cast<u32>(offsetof(LumaServiceProvider, mod_end) + sizeof(void (*)(void*, const LumaMod*)));

            // One mod, from its begin to its end, as many as memory holds (N-3008). Slots are reused only after an end; a
            // mod taken out waits for its grace in its slot.
            // A mod's id and its 0: luma.md 2 allows 3 to 64 characters.
            const u32 kIdBytes = 64u + 1u;
            struct Record {
                const LumaMod* mod;  // null: a free slot. Stored with release on the game thread; loaded with acquire
                char id[kIdBytes];
                s32 order;
                char** granted;
                u32 grantedCount;
                u32 gone;              // 1 after its gone; atomic
                LumaEventNode* head;   // posted and not taken, newest first; atomic
                LumaEventNode* first;  // taken and not yet delivered, oldest first (game thread)
                LumaEventNode* last;
                u32 carried;           // nodes in first..last (game thread)
                u32 slot;              // its own index in sRecords
            };
            luma::GrowTable<Record> sRecords;  // reserved on the game thread; entries never move
            u32 sRecordHigh = 0;  // slots below it may be in use; atomic

            // The live records by list order, top first (game thread). Gone ones leave it. Grows.
            Record** sByOrder = nullptr;
            // frameStart's copy of sByOrder (game thread; a frame's start never runs inside another).
            Record** sDeliverOrder = nullptr;
            u32 sByOrderCount = 0;
            u32 sByOrderRoom = 0;

            u32 sPosted = 0;   // 1 when a node was posted since the frame's start took the stacks, or nodes are carried; atomic
            u32 sCarried = 0;  // nodes taken but kept for a later frame, all mods (game thread)
            void (*sTimePost)() = nullptr;     // time's due timers, before the events; null while no mod has a timer
            void (*sFrameHandler)() = nullptr;  // time's frame handlers, after them; null while no mod has one
            void (*sSaveWork)() = nullptr;      // save.global's writes, a FORGET's save; null while there is none
            void (*sSaveWake)() = nullptr;      // wakeSaveHook's, taken at the frame's start; atomic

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

            bool startsWith(const char* pText, const char* pStart) {
                if (pText == nullptr) {
                    return false;
                }
                for (; *pStart != 0; pStart++, pText++) {
                    if (*pText != *pStart) {
                        return false;
                    }
                }
                return true;
            }

            // Parts of [a-z][a-z0-9]* joined by '.', at most 31 bytes (services/registry.md 2).
            bool validName(const char* pName) {
                u32 length = 0;
                bool partStart = true;
                for (const char* p = pName; *p != 0; p++, length++) {
                    const char c = *p;
                    if (partStart) {
                        if (c < 'a' || c > 'z') {
                            return false;
                        }
                        partStart = false;
                    } else if (c == '.') {
                        partStart = true;
                    } else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) {
                        return false;
                    }
                }
                return length != 0 && length <= 31 && !partStart;
            }

            // A service's block of report codes (services/registry.md 11), by the name's first part. False: none.
            struct RowBlock {
                const char* service;
                u16 first;
                u16 last;
            };
            const RowBlock cRowBlocks[] = {
                {"time", 120, 139},    {"system", 140, 159},  {"mods", 160, 179},  {"save", 180, 199},
                {"fs", 200, 249},      {"net", 250, 299},     {"input", 300, 349}, {"audio", 350, 399},
                {"capture", 400, 419}, {"assets", 420, 469},  {"draw", 470, 569},  {"ui", 570, 619},
                // Content at run time (services/registry.md 11: 620 to 699, shared by the content services; pages
                // references.md 6, effects, models, animation, movies 6).
                {"content", 620, 699}, {"anim", 620, 699},    {"movie", 620, 699},
                {"inspect", 700, 719}, {"game", 720, 739},
                // state
                {"state", 860, 879},
            };
            bool rowBlock(const char* pName, u32* pFirst, u32* pLast) {
                for (u32 i = 0; i < sizeof(cRowBlocks) / sizeof(cRowBlocks[0]); i++) {
                    const char* pService = cRowBlocks[i].service;
                    const char* p = pName;
                    while (*pService != 0 && *p == *pService) {
                        pService++;
                        p++;
                    }
                    if (*pService == 0 && (*p == 0 || *p == '.')) {
                        *pFirst = cRowBlocks[i].first;
                        *pLast = cRowBlocks[i].last;
                        return true;
                    }
                }
                return false;
            }

            // A copy from the module's malloc; the game stops when there is no memory (as the loader does).
            char* keepText(const char* pText) {
                const char* const pFrom = pText != nullptr ? pText : "";
                size_t length = 0;
                while (pFrom[length] != 0) {
                    length++;
                }
                char* const pKept = static_cast<char*>(::malloc(length + 1));
                if (pKept == nullptr) {
                    NEBULA_PANIC("LumaCore: no memory to keep a mod's permissions");
                }
                for (size_t i = 0; i <= length; i++) {
                    pKept[i] = pFrom[i];
                }
                return pKept;
            }

            const CatalogRow* catalogRow(const char* pName, u16 major) {
                for (const CatalogRow* pRow = cCatalog; pRow->name != nullptr; pRow++) {
                    if (pRow->major == major && sameText(pRow->name, pName)) {
                        return pRow;
                    }
                }
                return nullptr;
            }

            Record* recordOf(const LumaMod* pMod) {
                if (pMod == nullptr) {
                    return nullptr;
                }
                const u32 high = __atomic_load_n(&sRecordHigh, __ATOMIC_ACQUIRE);
                for (u32 i = 0; i < high; i++) {
                    if (__atomic_load_n(&sRecords.at(i).mod, __ATOMIC_ACQUIRE) == pMod) {
                        return &sRecords.at(i);
                    }
                }
                return nullptr;
            }

            bool isGone(const Record* pRecord) { return __atomic_load_n(&pRecord->gone, __ATOMIC_ACQUIRE) != 0; }

            // A guarded call's needs, with no text made and no record list scanned per call (M-129). Game thread: the
            // providers call mods' functions only there (kernelCall, kernelCallWords).
            //
            // The mod's record: the slot it was last found in, by a hash of its pointer, used when the slot still holds
            // it (a mod has one record: modBegin refuses a second, so the slot is the one recordOf finds).
            const u32 kRecordCacheSize = 64u;
            u32 sRecordCache[kRecordCacheSize];  // slot + 1; 0: none
            u32 sRecordScans = 0;                // lookups the cache did not answer

            const Record* recordForCall(const LumaMod* pMod) {
                const uintptr_t key = reinterpret_cast<uintptr_t>(pMod);
                const u32 line = static_cast<u32>((key >> 4) ^ (key >> 12)) & (kRecordCacheSize - 1u);
                const u32 cached = sRecordCache[line];
                if (cached != 0u && __atomic_load_n(&sRecords.at(cached - 1u).mod, __ATOMIC_ACQUIRE) == pMod) {
                    return &sRecords.at(cached - 1u);
                }
                sRecordScans++;
                const Record* const pRecord = recordOf(pMod);
                if (pRecord != nullptr) {
                    sRecordCache[line] = pRecord->slot + 1u;
                }
                return pRecord;
            }

            // What the guard names a fault in the call by (services/registry.md 6.1): "<service> event <kind>", made
            // once for each service and kind and kept for the session (a guard frame holds the pointer while the call
            // runs). Found by the service's text as well as its pointer: a provider's name may be another's once it
            // is gone. A full neighbourhood makes the text in the caller's buffer, as before.
            const u32 kWhereCount = 256u;
            const u32 kWhereProbes = 8u;
            struct Where {
                const char* service;  // null: free
                u32 kind;
                char text[96];
            };
            Where sWhere[kWhereCount];
            u32 sWhereTexts = 0;  // texts made, kept or not

            bool whereNames(const Where& rWhere, const char* pService) {
                u32 i = 0;
                while (pService[i] != 0 && rWhere.text[i] == pService[i]) {
                    i++;
                }
                // The whole name and then the " event " the text goes on with, or the text cut at its size.
                return (pService[i] == 0 && rWhere.text[i] == ' ') || (i == sizeof(rWhere.text) - 1u && rWhere.text[i] == 0);
            }

            const char* whereOf(const char* pService, u32 kind, char* pScratch, u32 scratchSize) {
                const uintptr_t key = reinterpret_cast<uintptr_t>(pService) ^ (static_cast<uintptr_t>(kind) * 0x9E3779B1u);
                u32 line = static_cast<u32>((key >> 3) ^ (key >> 13)) & (kWhereCount - 1u);
                for (u32 probe = 0; probe < kWhereProbes; probe++, line = (line + 1u) & (kWhereCount - 1u)) {
                    Where& rWhere = sWhere[line];
                    if (rWhere.service == nullptr) {
                        sWhereTexts++;
                        nebula_snprintf(rWhere.text, sizeof(rWhere.text), "%s event %u", pService, kind);
                        rWhere.kind = kind;
                        rWhere.service = pService;
                        return rWhere.text;
                    }
                    if (rWhere.service == pService && rWhere.kind == kind && whereNames(rWhere, pService)) {
                        return rWhere.text;
                    }
                }
                sWhereTexts++;
                nebula_snprintf(pScratch, scratchSize, "%s event %u", pService, kind);
                return pScratch;
            }

            // In a harness run, once: what the first 1000 guarded calls cost in texts made and records scanned.
            u32 sGuardedCalls = 0;
            const u32 kCallsTold = 1000u;

            void countGuardedCall() {
                if (sGuardedCalls > kCallsTold) {
                    return;
                }
                if (++sGuardedCalls == kCallsTold && luma::modlog::facts()) {
                    char json[120];
                    nebula_snprintf(json, sizeof(json), "{\"calls\": %u, \"texts_made\": %u, \"record_scans\": %u}", kCallsTold,
                                    sWhereTexts, sRecordScans);
                    luma::modlog::fact("kernel.service_calls", json);
                }
            }

            // The registry's own rows (services/registry.md 11).
            struct OwnRow {
                u32 code;
                const char* id;
                const char* names[4];
            };
            const OwnRow cOwnRows[] = {
                {100, "Service.Thread", {"where", nullptr, nullptr, nullptr}},
                {101, "Service.Argument", {"where", "argument", nullptr, nullptr}},
                {102, "Service.Handle", {"where", nullptr, nullptr, nullptr}},
                {103, "Service.StructSize", {"where", "struct", "found", "expected"}},
                {104, "Service.Limit", {"where", "count", nullptr, nullptr}},
            };

            bool powerOfTen(u64 n) {
                while (n >= 10u && n % 10u == 0) {
                    n /= 10u;
                }
                return n == 1u;
            }

            // A caller's bug said once a place and counted (said again at 10, 100, 1000...), so a bad call every frame
            // does not fill the log (services/registry.md 4.1). Any thread: slots are claimed by compare-and-swap on
            // the place's key and never freed.
            struct Said {
                u64 key;  // 0: free
                u64 count;
            };
            const u32 kMostSaid = 64u;
            Said sSaid[kMostSaid];
            u64 sSaidPast = 0;

            u64 saidKey(const char* pWhere, const char* pWhat) {
                u64 hash = 14695981039346656037ull;
                const char* const ppParts[2] = {pWhere, pWhat};
                for (const char* pPart : ppParts) {
                    for (const char* p = pPart; p != nullptr && *p != 0; p++) {
                        hash = (hash ^ static_cast<unsigned char>(*p)) * 1099511628211ull;
                    }
                    hash = hash * 1099511628211ull;  // a 0 byte between the parts
                }
                return hash | 1u;
            }

            void sayCounted(const char* pWhere, const char* pWhat) {
                const char* const pPlace = pWhere != nullptr ? pWhere : "a service";
                const u64 key = saidKey(pPlace, pWhat);
                for (u32 i = 0; i < kMostSaid; i++) {
                    u64 held = __atomic_load_n(&sSaid[i].key, __ATOMIC_ACQUIRE);
                    if (held == 0) {
                        u64 expected = 0;
                        held = __atomic_compare_exchange_n(&sSaid[i].key, &expected, key, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE) ? key : expected;
                    }
                    if (held == key) {
                        const u64 count = __atomic_add_fetch(&sSaid[i].count, 1u, __ATOMIC_RELAXED);
                        if (powerOfTen(count)) {
                            nebula_log("LumaCore: %s: %s (%llu times)\n", pPlace, pWhat, static_cast<unsigned long long>(count));
                        }
                        return;
                    }
                }
                const u64 past = __atomic_add_fetch(&sSaidPast, 1u, __ATOMIC_RELAXED);
                if (powerOfTen(past)) {
                    nebula_log("LumaCore: %s: %s (and %llu more lines of %u kinds kept, counted together)\n", pPlace, pWhat,
                               static_cast<unsigned long long>(past), kMostSaid);
                }
            }

            // The kernel's half for providers (luma_service_provider.h).
            void kernelUnknownMod(const char* pWhere) {
                sayCounted(pWhere, "called with no mod, or one the game does not know (a bug in the caller); LUMA_E_ARGUMENT");
            }

            const char* kernelModId(const LumaMod* pMod) {
                const Record* const pRecord = recordOf(pMod);
                return pRecord != nullptr ? pRecord->id : nullptr;
            }

            s32 kernelModOrder(const LumaMod* pMod) {
                const Record* const pRecord = recordOf(pMod);
                return pRecord != nullptr ? pRecord->order : -1;
            }

            s32 kernelGranted(const LumaMod* pMod, const char* pPermission) {
                const Record* const pRecord = recordOf(pMod);
                if (pRecord == nullptr || pPermission == nullptr) {
                    return 0;
                }
                for (u32 i = 0; i < pRecord->grantedCount; i++) {
                    if (sameText(pRecord->granted[i], pPermission)) {
                        return 1;
                    }
                }
                return 0;
            }

            s32 kernelModLive(const LumaMod* pMod) {
                const Record* const pRecord = recordOf(pMod);
                return pRecord != nullptr && !isGone(pRecord) ? 1 : 0;
            }

            s32 kernelGameThread() { return onGameThread() ? 1 : 0; }

            void kernelReport(const LumaMod* pMod, const char* pWhere, u32 code, const char* const* ppArgs, u32 argCount) {
                if (pMod == nullptr) {
                    sayCounted(pWhere, "a report without its mod (a provider bug); not kept");
                    return;
                }
                // Every service row names {where} first (services/registry.md 11): the kernel puts the place there, so
                // no provider can leave it out and shift the rest. LumaCore.report keeps it under (file, line, code):
                // the place is "<service>.<function>", line 0; it keeps at most 8 arguments.
                const char* const pPlace = pWhere != nullptr ? pWhere : "";
                const char* ppAll[8] = {pPlace};
                u32 count = 1;
                for (u32 i = 0; ppArgs != nullptr && i < argCount && count < 8u; i++) {
                    ppAll[count++] = ppArgs[i];
                }
                core()->report(pMod, pPlace, 0, code, ppAll, count);
            }

            int32_t kernelPost(LumaEventNode* pNode) {
                if (pNode == nullptr || pNode->mod == nullptr || pNode->deliver == nullptr) {
                    sayCounted("LumaServiceKernel.post", pNode == nullptr ? "a post with no node (a provider bug)"
                                                         : (pNode->mod == nullptr ? "a post with no mod (a provider bug)"
                                                                                  : "a post with no deliver (a provider bug)"));
                    return LUMA_E_ARGUMENT;
                }
                Record* const pRecord = recordOf(pNode->mod);
                if (pRecord == nullptr || isGone(pRecord)) {
                    return LUMA_E_CANCELLED;
                }
                // Queued already: its deliver will see what arrived meanwhile.
                u32 idle = 0;
                if (!__atomic_compare_exchange_n(&pNode->state, &idle, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                    return LUMA_OK;
                }
                LumaEventNode* pHead = __atomic_load_n(&pRecord->head, __ATOMIC_RELAXED);
                do {
                    pNode->next = pHead;
                } while (!__atomic_compare_exchange_n(&pRecord->head, &pHead, pNode, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
                // After the push: a frame's start that cleared the flag before this store sees the flag set again.
                __atomic_store_n(&sPosted, 1u, __ATOMIC_RELEASE);
                return LUMA_OK;
            }

            // fn(a0, a1), the mod's own function, called by the guard with no frame between (the provider has checked
            // the thread and the arguments).
            int32_t callGuarded(const LumaMod* pMod, const char* pService, u32 kind, const void* fn, uintptr_t a0, uintptr_t a1) {
                const Record* const pRecord = recordForCall(pMod);
                if (pRecord == nullptr || isGone(pRecord)) {
                    return LUMA_E_CANCELLED;
                }
                // Through the guard: a fault in fn is the mod's, caught there and named "<service> event <kind>"
                // in the mod log (services/registry.md 6.1, J S-7). A mod off after a fault is not called.
                char scratch[96];
                const char* const pWhere = whereOf(pService != nullptr ? pService : "a service", kind, scratch, sizeof(scratch));
                countGuardedCall();
                if (!guard::run(const_cast<LumaMod*>(pMod), LUMA_GUARD_EVENT, pWhere, fn, a0, a1, 0, 0, nullptr)) {
                    return LUMA_E_CANCELLED;
                }
                return LUMA_OK;
            }

            int32_t kernelCall(const LumaMod* pMod, const char* pService, LumaEventFn fn, void* pUser, const LumaEvent* pEvent) {
                if (!onGameThread()) {
                    sayCounted(pService, "called a mod's event function off the game thread (a provider bug); not called");
                    return LUMA_E_THREAD;
                }
                if (fn == nullptr || pEvent == nullptr) {
                    sayCounted(pService, fn == nullptr ? "called a mod's event function with no function; not called"
                                                       : "called a mod's event function with no event (a provider bug); not called");
                    return LUMA_E_ARGUMENT;
                }
                return callGuarded(pMod, pService, pEvent->kind, reinterpret_cast<const void*>(fn), reinterpret_cast<uintptr_t>(pUser),
                                   reinterpret_cast<uintptr_t>(pEvent));
            }

            int32_t kernelCallWords(const LumaMod* pMod, const char* pService, uint32_t kind, const void* fn, uintptr_t a0, uintptr_t a1) {
                if (!onGameThread()) {
                    sayCounted(pService, "called a mod's function off the game thread (a provider bug); not called");
                    return LUMA_E_THREAD;
                }
                if (fn == nullptr) {
                    sayCounted(pService, "called a mod's function with no function; not called");
                    return LUMA_E_ARGUMENT;
                }
                return callGuarded(pMod, pService, kind, fn, a0, a1);
            }

            int32_t kernelCopyIn(const LumaMod* pMod, void* pDest, const void* pSource, uint64_t size) {
                (void)pMod;
                if (size == 0) {
                    return LUMA_OK;
                }
                const uintptr_t at = reinterpret_cast<uintptr_t>(pSource);
                if (pDest == nullptr || pSource == nullptr || at + size < at) {
                    return LUMA_E_ARGUMENT;
                }
                return guard::probe(pDest, pSource, static_cast<uintptr_t>(size)) ? LUMA_OK : LUMA_E_ARGUMENT;
            }

            int32_t kernelCopyOut(const LumaMod* pMod, void* pDest, const void* pSource, uint64_t size) {
                (void)pMod;
                if (size == 0) {
                    return LUMA_OK;
                }
                const uintptr_t at = reinterpret_cast<uintptr_t>(pDest);
                if (pDest == nullptr || pSource == nullptr || at + size < at) {
                    return LUMA_E_ARGUMENT;
                }
                return guard::probe(pDest, pSource, static_cast<uintptr_t>(size)) ? LUMA_OK : LUMA_E_ARGUMENT;
            }

            // In pieces that end at a page's end: a text whose 0 comes just before an unmapped page reads whole.
            int32_t kernelCopyText(const LumaMod* pMod, const char* pText, char* pOut, uint64_t cap, uint64_t* pLength) {
                (void)pMod;
                if (pLength != nullptr) {
                    *pLength = 0;
                }
                if (pText == nullptr || pOut == nullptr || cap == 0) {
                    return LUMA_E_ARGUMENT;
                }
                const uint64_t kPage = 4096u;
                uint64_t done = 0;
                while (done + 1u < cap) {
                    const uintptr_t at = reinterpret_cast<uintptr_t>(pText) + static_cast<uintptr_t>(done);
                    uint64_t piece = kPage - (at & (kPage - 1u));
                    if (piece > cap - 1u - done) {
                        piece = cap - 1u - done;
                    }
                    if (!guard::probe(pOut + done, pText + done, static_cast<uintptr_t>(piece))) {
                        pOut[0] = 0;
                        return LUMA_E_ARGUMENT;
                    }
                    for (uint64_t i = 0; i < piece; i++) {
                        if (pOut[done + i] == 0) {
                            if (pLength != nullptr) {
                                *pLength = done + i;
                            }
                            return LUMA_OK;
                        }
                    }
                    done += piece;
                }
                pOut[cap - 1u] = 0;
                if (pLength != nullptr) {
                    *pLength = cap - 1u;
                }
                return LUMA_E_TOO_LARGE;
            }

            int32_t kernelModCode(const LumaMod* pMod, const void* fn) {
                if (pMod == nullptr || fn == nullptr) {
                    return 0;
                }
                // Its own code first: during its start a mod is in none of the lists modAt reads.
                const uintptr_t at = reinterpret_cast<uintptr_t>(fn);
                uintptr_t base = 0;
                uintptr_t begin = 0;
                uintptr_t end = 0;
                modCode(pMod, &base, &begin, &end);
                if (at >= begin && at < end) {
                    return 1;
                }
                const LumaMod* const pOwner = modAt(at);
                return pOwner != nullptr && modUsesThrough(pMod, pOwner) ? 1 : 0;
            }

            void* kernelAlloc(const LumaMod* pMod, uint64_t size, uint64_t align) { return core()->alloc(pMod, size, align); }

            void kernelFree(const LumaMod* pMod, void* p) { core()->free(pMod, p); }

            const LumaServiceKernel sKernel = {
                sizeof(LumaServiceKernel), kernelModId, kernelModOrder, kernelGranted, kernelModLive, kernelGameThread,
                kernelReport,              kernelPost,  kernelCall,     kernelAlloc,   kernelFree,       kernelUnknownMod,
                kernelCallWords,           kernelCopyIn, kernelCopyOut, kernelCopyText, kernelModCode,
            };

            // Every node of the mod's stack and carried list goes to its drop: the mod is gone (game thread).
            void dropAll(Record* pRecord) {
                LumaEventNode* pCarried = pRecord->first;
                sCarried -= pRecord->carried;
                pRecord->first = nullptr;
                pRecord->last = nullptr;
                pRecord->carried = 0;
                LumaEventNode* pStack = __atomic_exchange_n(&pRecord->head, static_cast<LumaEventNode*>(nullptr), __ATOMIC_ACQUIRE);
                // Carried first, then the stack in post order: the order they would have been delivered in.
                LumaEventNode* pOrdered = nullptr;
                while (pStack != nullptr) {
                    LumaEventNode* const pNext = pStack->next;
                    pStack->next = pOrdered;
                    pOrdered = pStack;
                    pStack = pNext;
                }
                for (int list = 0; list < 2; list++) {
                    LumaEventNode* pNode = list == 0 ? pCarried : pOrdered;
                    while (pNode != nullptr) {
                        LumaEventNode* const pNext = pNode->next;
                        pNode->next = nullptr;
                        __atomic_store_n(&pNode->state, 0u, __ATOMIC_RELEASE);
                        if (pNode->drop != nullptr) {
                            pNode->drop(pNode);
                        }
                        pNode = pNext;
                    }
                }
            }

            // One mod's events this frame: what was posted is taken (post order) behind what was carried, then up to
            // LUMA_EVENTS_PER_FRAME nodes are delivered (a deliver may make several calls, as its service's contract
            // states); the rest stay carried, in order (game thread).
            void deliverMod(Record* pRecord) {
                LumaEventNode* pStack = __atomic_exchange_n(&pRecord->head, static_cast<LumaEventNode*>(nullptr), __ATOMIC_ACQUIRE);
                LumaEventNode* pOrdered = nullptr;
                LumaEventNode* pOrderedLast = pStack;  // the newest becomes the last
                u32 taken = 0;
                while (pStack != nullptr) {
                    LumaEventNode* const pNext = pStack->next;
                    pStack->next = pOrdered;
                    pOrdered = pStack;
                    pStack = pNext;
                    taken++;
                }
                if (pOrdered != nullptr) {
                    if (pRecord->last != nullptr) {
                        pRecord->last->next = pOrdered;
                    } else {
                        pRecord->first = pOrdered;
                    }
                    pRecord->last = pOrderedLast;
                    pRecord->carried += taken;
                    sCarried += taken;
                }
                for (u32 given = 0; given < LUMA_EVENTS_PER_FRAME && pRecord->first != nullptr; given++) {
                    // Taken out while one of its events ran (the guard): its gone dropped the rest.
                    if (isGone(pRecord)) {
                        return;
                    }
                    LumaEventNode* const pNode = pRecord->first;
                    pRecord->first = pNode->next;
                    if (pRecord->first == nullptr) {
                        pRecord->last = nullptr;
                    }
                    pRecord->carried--;
                    sCarried--;
                    pNode->next = nullptr;
                    // Idle before deliver: a post from here on (another thread's, or deliver's own) queues it again.
                    __atomic_store_n(&pNode->state, 0u, __ATOMIC_RELEASE);
                    pNode->deliver(pNode);
                }
            }

            void removeFromOrder(const Record* pRecord) {
                for (u32 i = 0; i < sByOrderCount; i++) {
                    if (sByOrder[i] == pRecord) {
                        for (u32 j = i + 1; j < sByOrderCount; j++) {
                            sByOrder[j - 1] = sByOrder[j];
                        }
                        sByOrderCount--;
                        return;
                    }
                }
            }

            void freeGranted(Record* pRecord) {
                for (u32 i = 0; i < pRecord->grantedCount; i++) {
                    ::free(pRecord->granted[i]);
                }
                ::free(pRecord->granted);
                pRecord->granted = nullptr;
                pRecord->grantedCount = 0;
            }

            // Every catalogued service has a table on every platform (services/registry.md 1, item 3): checked once,
            // when the first mod begins, after the module's and the host's registrations.
            void checkCatalogComplete() {
                for (const CatalogRow* pRow = cCatalog; pRow->name != nullptr; pRow++) {
                    bool found = false;
                    for (u32 i = 0; i < sEntryCount && !found; i++) {
                        found = entryAt(i).major == pRow->major && sameText(entryAt(i).provider->name, pRow->name);
                    }
                    if (!found) {
                        NEBULA_PANIC("LumaCore: the service %s %u.%u has no provider in this build (%s)", pRow->name, pRow->major, pRow->minor,
                                     pRow->contract);
                    }
                }
            }

            s32 provide(const LumaServiceProvider* pProvider) {
                if (!onGameThread()) {
                    NEBULA_PANIC("LumaCore: a service was provided off the game thread");
                }
                // luma_services_open first: the module's own services are registered before the host's, so mod_gone
                // reaches them last (section 8's reverse order).
                if (!sOpened) {
                    NEBULA_PANIC("LumaCore: a service was provided before luma_services_open");
                }
                const char* const pName = pProvider != nullptr && pProvider->name != nullptr ? pProvider->name : "(no name)";
                if (pProvider == nullptr || pProvider->size < kProviderLeast || pProvider->name == nullptr || pProvider->table == nullptr) {
                    NEBULA_PANIC("LumaCore: the provider of service %s is incomplete", pName);
                }
                if (sSealed) {
                    NEBULA_PANIC("LumaCore: the service %s was provided after the first mod loaded", pName);
                }
                if (!validName(pName)) {
                    NEBULA_PANIC("LumaCore: \"%s\" is not a service name", pName);
                }
                const LumaServiceTable* const pTable = pProvider->table;
                if (pTable->size < sizeof(LumaServiceTable)) {
                    NEBULA_PANIC("LumaCore: the table of service %s is %u bytes", pName, pTable->size);
                }
                const bool test = startsWith(pName, "test.");
                const CatalogRow* const pRow = test ? nullptr : catalogRow(pName, pTable->major);
                if (!test && pRow == nullptr) {
                    NEBULA_PANIC("LumaCore: the service %s %u.%u is not in the services catalog", pName, pTable->major, pTable->minor);
                }
                if (pRow != nullptr && pRow->minor != pTable->minor) {
                    NEBULA_PANIC("LumaCore: the service %s has a %u.%u table; the catalog says %u.%u", pName, pTable->major, pTable->minor, pRow->major,
                                 pRow->minor);
                }
                if (test && pProvider->permission != nullptr && !startsWith(pProvider->permission, "test.")) {
                    NEBULA_PANIC("LumaCore: the test service %s asks for the permission %s, which is not a test one", pName, pProvider->permission);
                }
                for (u32 i = 0; i < sEntryCount; i++) {
                    if (entryAt(i).major == pTable->major && sameText(entryAt(i).provider->name, pName)) {
                        NEBULA_PANIC("LumaCore: the service %s %u was provided twice", pName, pTable->major);
                    }
                }
                if (pProvider->row_count != 0 && pProvider->rows == nullptr) {
                    NEBULA_PANIC("LumaCore: the service %s gives %u rows and no table of them", pName, pProvider->row_count);
                }
                if (test && pProvider->row_count != 0) {
                    NEBULA_PANIC("LumaCore: the test service %s gives report rows; test services report through 100 to 104 only", pName);
                }
                u32 blockFirst = 0;
                u32 blockLast = 0;
                if (pProvider->row_count != 0 && !rowBlock(pName, &blockFirst, &blockLast)) {
                    NEBULA_PANIC("LumaCore: the service %s gives report rows and has no code block (services-registry 11)", pName);
                }
                for (u32 r = 0; r < pProvider->row_count; r++) {
                    const LumaServiceRow& rRow = pProvider->rows[r];
                    if (rRow.code < blockFirst || rRow.code > blockLast || rRow.id == nullptr) {
                        NEBULA_PANIC("LumaCore: the service %s's report row %u has code %u; its block is %u to %u", pName, r, rRow.code,
                                     blockFirst, blockLast);
                    }
                    const char* const* ppNames = nullptr;
                    char id[64];
                    // A code names one row. Sibling services of one definition give the same row under the same code
                    // (net.local and net.internet: 251 Net.CertificateRefused, 252 Net.RedirectRefused); a code given
                    // again with another id is a fault of the build.
                    if (rowOf(rRow.code, id, sizeof(id), &ppNames) && !sameText(id, rRow.id)) {
                        NEBULA_PANIC("LumaCore: the service %s's report code %u is %s's already", pName, rRow.code, id);
                    }
                    for (u32 s = 0; s < r; s++) {
                        if (pProvider->rows[s].code == rRow.code) {
                            NEBULA_PANIC("LumaCore: the service %s gives report code %u twice", pName, rRow.code);
                        }
                    }
                }
                if (sEntryCount != 0 && sEntryCount % kChunkEntries == 0) {
                    Chunk* const pChunk = static_cast<Chunk*>(::calloc(1, sizeof(Chunk)));
                    if (pChunk == nullptr) {
                        NEBULA_PANIC("LumaCore: no memory for the service %s", pName);
                    }
                    __atomic_store_n(&sLastChunk->next, pChunk, __ATOMIC_RELEASE);
                    sLastChunk = pChunk;
                }
                Entry& rEntry = entryAt(sEntryCount);
                rEntry.provider = pProvider;
                rEntry.permission = pRow != nullptr ? pRow->permission : pProvider->permission;
                rEntry.major = pTable->major;
                rEntry.minor = pTable->minor;
                __atomic_store_n(&sEntryCount, sEntryCount + 1, __ATOMIC_RELEASE);
                // `registered` is past the least size: read only when the provider's size covers it.
                if (pProvider->size >= offsetof(LumaServiceProvider, registered) + sizeof(pProvider->registered) &&
                    pProvider->registered != nullptr) {
                    pProvider->registered(pProvider->user, &sKernel);
                }
                // frame_start likewise, and only in deterministic mode (the host's test_frame_step): never in play.
                if (pProvider->size >= offsetof(LumaServiceProvider, frame_start) + sizeof(pProvider->frame_start) &&
                    pProvider->frame_start != nullptr && nebula_host()->test_frame_step != nullptr) {
                    if (sFrameStartCount == sFrameStartRoom) {
                        const u32 room = sFrameStartRoom == 0 ? 8u : sFrameStartRoom * 2u;
                        void* const pGrown = ::realloc(sFrameStarts, room * sizeof(*sFrameStarts));
                        if (pGrown == nullptr) {
                            NEBULA_PANIC("LumaCore: no memory for the service %s", pName);
                        }
                        sFrameStarts = static_cast<const LumaServiceProvider**>(pGrown);
                        sFrameStartRoom = room;
                    }
                    sFrameStarts[sFrameStartCount++] = pProvider;
                }
                return 0;
            }
        }

        const CatalogRow* catalogAt(u32 index) {
            const u32 count = static_cast<u32>(sizeof(cCatalog) / sizeof(cCatalog[0])) - 1u;
            return index < count ? &cCatalog[index] : nullptr;
        }

        // The permissions a mod may ask for (luma.md revision 3, services/registry.md 5.1): the closed list the
        // validator checks a manifest against (crates/luma-validate rules/manifest.rs PERMISSIONS). Most are the name
        // of the one service that needs them; `native` (draw.native, and a mod's extra libraries) and
        // `input.devices` (input.dev) are not.
        const char* const cPermissions[] = {
            "native",       "fs.exchange",      "net.local",      "net.internet",     "input.inject", "input.devices",
            "audio.microphone", "capture.camera", "system.clipboard", "system.links", "save.game",
            "inspect.progress",
        };

        bool knownPermission(const char* pName) {
            for (const char* pOne : cPermissions) {
                if (sameText(pOne, pName)) {
                    return true;
                }
            }
            return false;
        }

        void provideOwn() {
            // The catalog's own check (services/registry.md 9): names by section 2's grammar, one row per name and
            // major, a permission of the format's list. The resolution rule against the headers' member names is the
            // crates' mirror test (it reads the headers). A bad catalog is a build fault: the game stops naming it.
            for (const CatalogRow* pRow = cCatalog; pRow->name != nullptr; pRow++) {
                if (!validName(pRow->name)) {
                    NEBULA_PANIC("LumaCore: the catalog's service \"%s\" is not a service name", pRow->name);
                }
                if (pRow->permission != nullptr && !knownPermission(pRow->permission)) {
                    NEBULA_PANIC("LumaCore: the catalog's service %s needs the permission %s, which is not one a mod may ask for",
                                 pRow->name, pRow->permission);
                }
                for (const CatalogRow* pOther = cCatalog; pOther != pRow; pOther++) {
                    if (pOther->major == pRow->major && sameText(pOther->name, pRow->name)) {
                        NEBULA_PANIC("LumaCore: the catalog lists the service %s %u twice", pRow->name, pRow->major);
                    }
                }
            }
            // The module's own services, each once it is defined: time (services/time.md), content.fx (effects),
            // content.model (models).
            (void)provide(luma::time::provider());
            (void)provide(luma::events::provider());
            (void)provide(luma::content::fx::provider());
            (void)provide(luma::content::model::provider());
            (void)provide(luma::mii::provider());
            (void)provide(luma::ui::provider());
            (void)provide(luma::draw::light::provider());
            (void)provide(luma::draw::provider());
            (void)provide(luma::movie::provider());
            // state
            (void)provide(luma::state::provider());
            (void)provide(luma::draw::inst::provider());
            (void)provide(luma::draw::view::provider());
            // svc.viewport
            (void)provide(luma::viewport::provider());
            (void)provide(luma::display::provider());
            // svc.xr
            (void)provide(luma::xr::provider());
            (void)provide(luma::draw::post::provider());
            (void)provide(luma::draw::native::provider());
            (void)provide(luma::anim::provider());
            (void)provide(luma::player::provider());
            (void)provide(luma::inspect::provider());
            (void)provide(luma::game::provider());
            (void)provide(luma::save::provider());
            (void)provide(luma::save::globalProvider());
            (void)provide(luma::save::gameProvider());
            // save.session
            (void)provide(luma::save::sessionProvider());
            // achievements
            (void)provide(luma::achievements::provider());
        }

        const void* find(const char* pName, u32 major, u32 minor, const char** ppPermission) {
            if (ppPermission != nullptr) {
                *ppPermission = nullptr;
            }
            if (pName == nullptr) {
                return nullptr;
            }
            const u32 count = __atomic_load_n(&sEntryCount, __ATOMIC_ACQUIRE);
            for (u32 i = 0; i < count; i++) {
                const Entry& rEntry = entryAt(i);
                if (rEntry.major == major && rEntry.minor >= minor && sameText(rEntry.provider->name, pName)) {
                    if (ppPermission != nullptr) {
                        *ppPermission = rEntry.permission;
                    }
                    return rEntry.provider->table;
                }
            }
            return nullptr;
        }

        void modBegin(const LumaMod* pMod, const char* pId, s32 order, const char* const* ppGranted, u32 grantedCount) {
            if (!onGameThread()) {
                NEBULA_PANIC("LumaCore: a mod's services began off the game thread");
            }
            if (pMod == nullptr) {
                NEBULA_PANIC("LumaCore: a mod's services began with no mod");
            }
            if (!sSealed) {
                sSealed = true;
                checkCatalogComplete();
            }
            if (recordOf(pMod) != nullptr) {
                NEBULA_PANIC("LumaCore: %s's services began twice", pId != nullptr ? pId : "a mod");
            }
            u32 slot = 0;
            const u32 high = __atomic_load_n(&sRecordHigh, __ATOMIC_RELAXED);
            while (slot < high && sRecords.at(slot).mod != nullptr) {
                slot++;
            }
            if (sRecords.reserve(slot) == nullptr) {
                NEBULA_PANIC("LumaCore: no memory to begin %s's services", pId != nullptr ? pId : "a mod");
            }
            if (sByOrderCount == sByOrderRoom) {
                const u32 room = sByOrderRoom == 0u ? 16u : sByOrderRoom * 2u;
                Record** const pOrder = static_cast<Record**>(::realloc(sByOrder, room * sizeof(Record*)));
                if (pOrder != nullptr) {
                    sByOrder = pOrder;
                }
                Record** const pDeliver = pOrder != nullptr ? static_cast<Record**>(::realloc(sDeliverOrder, room * sizeof(Record*))) : nullptr;
                if (pDeliver == nullptr) {
                    NEBULA_PANIC("LumaCore: no memory to begin %s's services", pId != nullptr ? pId : "a mod");
                }
                sDeliverOrder = pDeliver;
                sByOrderRoom = room;
            }
            Record& rRecord = sRecords.at(slot);
            rRecord.slot = slot;
            nebula_snprintf(rRecord.id, sizeof(rRecord.id), "%s", pId != nullptr ? pId : "");
            rRecord.order = order;
            rRecord.granted = nullptr;
            rRecord.grantedCount = 0;
            if (ppGranted != nullptr && grantedCount != 0) {
                rRecord.granted = static_cast<char**>(::malloc(grantedCount * sizeof(char*)));
                if (rRecord.granted == nullptr) {
                    NEBULA_PANIC("LumaCore: no memory to keep %s's permissions", rRecord.id);
                }
                for (u32 i = 0; i < grantedCount; i++) {
                    rRecord.granted[i] = keepText(ppGranted[i]);
                }
                rRecord.grantedCount = grantedCount;
            }
            __atomic_store_n(&rRecord.gone, 0u, __ATOMIC_RELAXED);
            __atomic_store_n(&rRecord.head, static_cast<LumaEventNode*>(nullptr), __ATOMIC_RELAXED);
            rRecord.first = nullptr;
            rRecord.last = nullptr;
            rRecord.carried = 0;
            // Published last: another thread that finds the mod sees its record whole.
            __atomic_store_n(&rRecord.mod, pMod, __ATOMIC_RELEASE);
            if (slot == high) {
                __atomic_store_n(&sRecordHigh, high + 1, __ATOMIC_RELEASE);
            }
            // In list order; a mod of equal order goes after those already there.
            u32 at = sByOrderCount;
            while (at > 0 && sByOrder[at - 1]->order > order) {
                sByOrder[at] = sByOrder[at - 1];
                at--;
            }
            sByOrder[at] = &rRecord;
            sByOrderCount++;
            for (u32 i = 0; i < sEntryCount; i++) {
                const LumaServiceProvider* const pProvider = entryAt(i).provider;
                if (pProvider->mod_begin != nullptr) {
                    pProvider->mod_begin(pProvider->user, pMod);
                }
            }
        }

        void modGone(const LumaMod* pMod) {
            if (!onGameThread()) {
                NEBULA_PANIC("LumaCore: a mod's services were ended off the game thread");
            }
            Record* const pRecord = recordOf(pMod);
            if (pRecord == nullptr || isGone(pRecord)) {
                return;  // refused before its services began, or gone already
            }
            __atomic_store_n(&pRecord->gone, 1u, __ATOMIC_RELEASE);
            removeFromOrder(pRecord);
            // The last registered first, so a service built on another is told before the one it uses.
            for (u32 i = sEntryCount; i-- > 0;) {
                const LumaServiceProvider* const pProvider = entryAt(i).provider;
                if (pProvider->mod_gone != nullptr) {
                    pProvider->mod_gone(pProvider->user, pMod);
                }
            }
            dropAll(pRecord);
        }

        void modEnd(const LumaMod* pMod) {
            if (!onGameThread()) {
                NEBULA_PANIC("LumaCore: a mod's services were finished off the game thread");
            }
            Record* const pRecord = recordOf(pMod);
            if (pRecord == nullptr) {
                return;  // refused before its services began
            }
            if (!isGone(pRecord)) {
                modGone(pMod);
            }
            // A post that raced the providers' mod_gone.
            dropAll(pRecord);
            for (u32 i = sEntryCount; i-- > 0;) {
                const LumaServiceProvider* const pProvider = entryAt(i).provider;
                if (pProvider->mod_end != nullptr) {
                    pProvider->mod_end(pProvider->user, pMod);
                }
            }
            // Nothing can be posted after the providers' mod_gone and the drop above: a node here is a provider that broke
            // that promise, and the slot's next begin would lose it.
            if (__atomic_load_n(&pRecord->head, __ATOMIC_ACQUIRE) != nullptr) {
                NEBULA_PANIC("LumaCore: a service posted an event for the mod %s after its services were told it is gone", pRecord->id);
            }
            // The address first (release), so no lookup finds the record; then what it holds is freed (section 8).
            __atomic_store_n(&pRecord->mod, static_cast<const LumaMod*>(nullptr), __ATOMIC_RELEASE);
            freeGranted(pRecord);
            pRecord->id[0] = 0;
            pRecord->order = -1;
        }

        bool rowOf(u32 code, char* pId, u32 size, const char* const** pppNames) {
            *pppNames = nullptr;
            for (u32 i = 0; i < sizeof(cOwnRows) / sizeof(cOwnRows[0]); i++) {
                if (cOwnRows[i].code == code) {
                    nebula_snprintf(pId, size, "%s", cOwnRows[i].id);
                    *pppNames = cOwnRows[i].names;
                    return true;
                }
            }
            const u32 count = __atomic_load_n(&sEntryCount, __ATOMIC_ACQUIRE);
            for (u32 i = 0; i < count; i++) {
                const LumaServiceProvider* const pProvider = entryAt(i).provider;
                for (u32 r = 0; r < pProvider->row_count; r++) {
                    if (pProvider->rows[r].code == code) {
                        nebula_snprintf(pId, size, "%s", pProvider->rows[r].id);
                        *pppNames = pProvider->rows[r].names;
                        return true;
                    }
                }
            }
            return false;
        }

        void frameStart() {
            // Deterministic mode only (none registered otherwise): what the process sent itself is posted first.
            for (u32 i = 0; i < sFrameStartCount; i++) {
                sFrameStarts[i]->frame_start(sFrameStarts[i]->user);
            }
            // One relaxed load a frame while nobody woke it (a FORGET is the host's, from any thread).
            if (__atomic_load_n(&sSaveWake, __ATOMIC_RELAXED) != nullptr) {
                sSaveWork = __atomic_exchange_n(&sSaveWake, nullptr, __ATOMIC_ACQUIRE);
            }
            if (sSaveWork != nullptr) {
                sSaveWork();
            }
            if (sTimePost != nullptr) {
                sTimePost();
            }
            // sPosted alone: it stays 1 while nodes are carried to a later frame (set again below).
            if (__atomic_load_n(&sPosted, __ATOMIC_ACQUIRE) != 0) {
                (void)__atomic_exchange_n(&sPosted, 0u, __ATOMIC_ACQ_REL);
                // A copy of the order: a mod taken out while its events run (the guard) leaves the list meanwhile.
                const u32 count = sByOrderCount;
                for (u32 i = 0; i < count; i++) {
                    sDeliverOrder[i] = sByOrder[i];
                }
                for (u32 i = 0; i < count; i++) {
                    if (!isGone(sDeliverOrder[i])) {
                        deliverMod(sDeliverOrder[i]);
                    }
                }
                if (sCarried != 0) {
                    __atomic_store_n(&sPosted, 1u, __ATOMIC_RELEASE);
                }
            }
            if (sFrameHandler != nullptr) {
                sFrameHandler();
            }
        }

        void setTimeHooks(void (*pPost)(), void (*pAfter)()) {
            if (!onGameThread()) {
                NEBULA_PANIC("LumaCore: the time hooks were set off the game thread");
            }
            sTimePost = pPost;
            sFrameHandler = pAfter;
        }

        void setSaveHook(void (*pWork)()) {
            if (!onGameThread()) {
                NEBULA_PANIC("LumaCore: the save hook was set off the game thread");
            }
            sSaveWork = pWork;
        }

        void wakeSaveHook(void (*pWork)()) {
            __atomic_store_n(&sSaveWake, pWork, __ATOMIC_RELEASE);
        }

        const LumaServiceKernel* kernel() { return &sKernel; }

        const LumaServiceKernel* open() {
            if (!onGameThread()) {
                NEBULA_PANIC("LumaCore: the services were opened off the game thread");
            }
            if (!sOpened) {
                sOpened = true;
                provideOwn();
            }
            return &sKernel;
        }
    }
}

extern "C" {
NEBULA_GAME_API int32_t luma_provide_service(const LumaServiceProvider* provider) {
    return luma::services::provide(provider);
}

NEBULA_GAME_API const LumaServiceKernel* luma_services_open(void) {
    return luma::services::open();
}

// The catalog as JSON (luma_service_provider.h): the rows in services/registry.md 9's order, read only, so any thread
// and no attach.
NEBULA_GAME_API void luma_services_describe(LumaServicesDescribeWrite write, void* user) {
    using luma::services::CatalogRow;
    if (write == nullptr) {
        return;
    }
    const CatalogRow* rows[64];
    u32 count = 0;
    for (const CatalogRow* pRow = luma::services::catalogAt(0); pRow != nullptr; pRow = luma::services::catalogAt(count)) {
        if (count == sizeof(rows) / sizeof(rows[0])) {
            NEBULA_PANIC("LumaCore: the services catalog has more than %u rows to describe", count);
        }
        rows[count++] = pRow;
    }
    // By name in byte order, then major: an insertion sort of a few dozen rows.
    const auto before = [](const CatalogRow* a, const CatalogRow* b) {
        const unsigned char* pA = reinterpret_cast<const unsigned char*>(a->name);
        const unsigned char* pB = reinterpret_cast<const unsigned char*>(b->name);
        while (*pA != 0 && *pA == *pB) {
            pA++;
            pB++;
        }
        return *pA != *pB ? *pA < *pB : a->major < b->major;
    };
    for (u32 i = 1; i < count; i++) {
        const CatalogRow* const pRow = rows[i];
        u32 j = i;
        for (; j > 0 && before(pRow, rows[j - 1]); j--) {
            rows[j] = rows[j - 1];
        }
        rows[j] = pRow;
    }
    const auto text = [&](const char* pText) {
        u32 length = 0;
        while (pText[length] != 0) {
            length++;
        }
        write(user, pText, length);
    };
    const auto number = [&](u32 value) {
        char digits[12];
        u32 at = sizeof(digits);
        do {
            digits[--at] = static_cast<char>('0' + value % 10u);
            value /= 10u;
        } while (value != 0);
        write(user, digits + at, static_cast<uint32_t>(sizeof(digits) - at));
    };
    // Names and permissions are of services/registry.md 2's grammar ([a-z0-9.]): nothing in them needs escaping.
    text("{\"services\": [");
    for (u32 i = 0; i < count; i++) {
        text(i == 0 ? "\n {\"name\": \"" : ",\n {\"name\": \"");
        text(rows[i]->name);
        text("\", \"major\": ");
        number(rows[i]->major);
        text(", \"minor\": ");
        number(rows[i]->minor);
        if (rows[i]->permission == nullptr) {
            text(", \"permission\": null}");
        } else {
            text(", \"permission\": \"");
            text(rows[i]->permission);
            text("\"}");
        }
    }
    text("\n]}\n");
}
}
