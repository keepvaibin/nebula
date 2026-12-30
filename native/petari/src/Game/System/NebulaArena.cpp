#include "Game/Render/RenderTexture.hpp"
#include "Game/System/NebulaArena.hpp"

#include "Game/Util/SharedSpin.hpp"
#include <new>
#include <stdlib.h>
#include <string.h>

#include <nebula_game_api.h>

extern "C" const NebulaHostServices* nebula_host(void);

#include "Game/System/GameAssets.hpp"
#include "Game/System/LumaContentFx.hpp"
#include "Game/System/LumaContentModel.hpp"
#include "Game/System/LumaMii.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaWeak.hpp"
#include "Game/System/LumaDrawInst.hpp"
#include "Game/System/LumaDrawView.hpp"
#include "Game/System/LumaViewport.hpp"
#include "Game/System/LumaDisplay.hpp"
#include "Game/System/LumaAnim.hpp"
#include "Game/System/LumaPlayer.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/LumaCore.hpp"

#ifdef NEBULA_ASAN_HEAPS
// AddressSanitizer test builds: what no block holds is poisoned, so overflows and uses after free inside an arena are reported.
#include <sanitizer/asan_interface.h>
#define POISON_BLOCK(p, n) __asan_poison_memory_region((p), (size_t)(n))
#define UNPOISON_BLOCK(p, n) __asan_unpoison_memory_region((p), (size_t)(n))
#else
#define POISON_BLOCK(p, n)
#define UNPOISON_BLOCK(p, n)
#endif

NebulaArena* NebulaArena::sCurrent;
NebulaArena* NebulaArena::sRoot;

namespace {
    NebulaArena* sKept;
}  // namespace

namespace {
    // The arenas have no lock while only the game thread allocates and frees (NebulaArena.hpp). Two threads inside the
    // global new or delete at once would corrupt a free list without a sign; this flag makes the overlap a stop that
    // says so (P-012). Plain stores: no cost a lock or an atomic would add to every allocation. The thread
    // sanitizer's build reports the same overlap as a race on it.
    volatile bool sArenaBusy = false;
    // While the frame list's category runs are recorded on the workers (shareBetweenThreads, G3.6 part 2c-3) a draw may
    // allocate (a material's first form state): each allocation and free then takes this lock. The game thread
    // works in that pass too, and nothing else allocates meanwhile.
    SharedSpin sArenaSpin;

    struct ArenaUse {
        const SharedSpin::Held mHeld;
        ArenaUse() : mHeld(sArenaSpin) {
            if (sArenaBusy) {
                sArenaBusy = false;
                NEBULA_PANIC("the game's memory was used by two threads at once (only the game thread allocates)");
            }
            sArenaBusy = true;
        }
        ~ArenaUse() {
            sArenaBusy = false;
        }
    };
    // A stop inside new or delete clears the flag first: a test that traps the stop jumps past ~ArenaUse.
#define ARENA_PANIC(...) (sArenaBusy = false, NEBULA_PANIC(__VA_ARGS__))
}  // namespace

namespace {
    // Addresses each arena has to itself, not memory: only what it uses is committed.
    const u64 cSpan = 1ull << 32;
    const u64 cCommitStep = 1ull << 20;
    // The largest block: a size past it is a bad count (a corrupt file's length, a wrapped sum), and cut to 32 bits or
    // rounded to a class it would become a small block that the caller then writes past.
    const u64 cMaxBlock = 0x7FFFFF00ull;

    u32 blockSize(u64 size) {
        if (size > cMaxBlock) {
            ARENA_PANIC("an allocation of %llu bytes", static_cast< unsigned long long >(size));
        }
        return static_cast< u32 >(size);
    }

    // Before each block: its class, and how far back its start lies.
    struct alignas(16) Header {
        u32 mClass;
        u32 mBack;
    };

    // Sizes up to 1 KB in steps of 16 (64 classes), then four to each doubling.
    u32 classOf(u32 bytes, u32* pRounded) {
        if (bytes <= 1024) {
            const u32 index = (bytes + 15) / 16;
            *pRounded = index * 16;
            return index - 1;
        }

        u32 shift = 10;
        while ((bytes - 1) >> (shift + 1)) {
            shift++;
        }
        const u32 step = 1u << (shift - 2);
        const u32 quarter = ((bytes - 1) >> (shift - 2)) - 3;
        *pRounded = (quarter + 4) * step;
        return 64 + (shift - 10) * 4 + quarter;
    }

    u32 sizeOfClass(u32 index) {
        if (index < 64) {
            return (index + 1) * 16;
        }

        const u32 shift = 10 + (index - 64) / 4;
        return ((index - 64) % 4 + 4) * (1u << (shift - 2));
    }

    // Every arena, for findFromRoot, sorted by where its span starts: none lies in another, so the one that can hold an
    // address is the last that starts at or before it, found by halving (P-013: every construction and delete asks).
    NebulaArena** sArenas;
    s32 sArenaCount;
    s32 sArenaMax;

    // The number of arenas that start at or before the address.
    s32 countStartingBy(const void* pData) {
        s32 low = 0;
        s32 high = sArenaCount;
        while (low < high) {
            const s32 middle = low + (high - low) / 2;
            if (static_cast< const void* >(sArenas[middle]->getStartAddr()) <= pData) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        return low;
    }

    void addToList(NebulaArena* pArena) {
        if (sArenaCount == sArenaMax) {
            const s32 max = sArenaMax != 0 ? sArenaMax * 2 : 64;
            NebulaArena** const pGrown = static_cast< NebulaArena** >(realloc(sArenas, sizeof(NebulaArena*) * max));
            if (pGrown == nullptr) {
                ARENA_PANIC("out of memory for the list of arenas (%d)", max);
            }
            sArenas = pGrown;
            sArenaMax = max;
        }
        const s32 place = countStartingBy(pArena->getStartAddr());
        memmove(&sArenas[place + 1], &sArenas[place], sizeof(NebulaArena*) * (sArenaCount - place));
        sArenas[place] = pArena;
        sArenaCount++;
    }

    void removeFromList(NebulaArena* pArena) {
        const s32 place = countStartingBy(pArena->getStartAddr()) - 1;
        if (place >= 0 && sArenas[place] == pArena) {
            sArenaCount--;
            memmove(&sArenas[place], &sArenas[place + 1], sizeof(NebulaArena*) * (sArenaCount - place));
        }
    }
}  // namespace

ArenaOwned::ArenaOwned() : mArena(NebulaArena::findFromRoot(this)) {
    if (mArena != nullptr) {
        mArena->mOwned.append(this);
    }
}

ArenaOwned::~ArenaOwned() {
    if (mArena != nullptr) {
        mArena->mOwned.remove(this);
    }
}

NebulaArena::NebulaArena() {
    const NebulaHostServices* const host = nebula_host();
    mStart = static_cast< u8* >(host->memory_reserve(host->user, cSpan));
    if (mStart == nullptr) {
        ARENA_PANIC("no addresses left for an arena");
    }
    mEnd = mStart + cSpan;
    mNext = mStart;
    mCommitted = mStart;
    mLive = 0;
    mName = nullptr;
    memset(mLiveBlocks, 0, sizeof(mLiveBlocks));
    memset(mMadeBlocks, 0, sizeof(mMadeBlocks));
    memset(mFree, 0, sizeof(mFree));
    mParent = nullptr;
    mFirstChild = nullptr;
    mNextSibling = nullptr;
}

NebulaArena::~NebulaArena() {
    const NebulaHostServices* const host = nebula_host();
    UNPOISON_BLOCK(mStart, mCommitted - mStart);
    host->memory_release(host->user, mStart, cSpan);
}

NebulaArena* NebulaArena::create(NebulaArena* pParent) {
    void* const pMemory = malloc(sizeof(NebulaArena));
    if (pMemory == nullptr) {
        ARENA_PANIC("out of memory for an arena");
    }

    NebulaArena* const pArena = new (pMemory) NebulaArena();
    addToList(pArena);

    if (pParent == nullptr) {
        sRoot = pArena;
        sCurrent = pArena;
        return pArena;
    }

    pArena->mParent = pParent;
    NebulaArena** ppLast = &pParent->mFirstChild;
    while (*ppLast != nullptr) {
        ppLast = &(*ppLast)->mNextSibling;
    }
    *ppLast = pArena;
    return pArena;
}

void NebulaArena::releaseRange(const void* pStart, const void* pEnd) {
    // The mods' weak references to objects in it read null from here (LumaCore.weak), whatever a hook below does.
    luma::weak::released(pStart, pEnd);
    // Mods that keep objects forget those in it, before any of them or its memory goes.
    lumacore::released(pStart, pEnd);
    // The mods' effects on actors in it (content.fx): ended, never touched again.
    luma::content::fx::released(pStart, pEnd);
    // The mods' attached models made in it or on actors in it (content.model): ended, never touched again.
    luma::content::model::released(pStart, pEnd);
    luma::mii::released(pStart, pEnd);
    // The mods' overrides of actors in it (draw.inst): ended, never touched again.
    luma::draw::inst::released(pStart, pEnd);
    luma::draw::released(pStart, pEnd);  // draw.mesh's models made in it
    luma::draw::view::released(pStart, pEnd);  // views stop following actors in it
    luma::viewport::released(pStart, pEnd);   // svc.viewport's views likewise
    luma::display::released(pStart, pEnd);    // svc.display's cameras likewise
    // The mods' screens made in it (ui): ended, never touched again.
    luma::ui::released(pStart, pEnd);
    luma::anim::released(pStart, pEnd);
    // The mods' extra players made in it (player): forgotten.
    luma::player::released(pStart, pEnd);
}

NebulaArena* NebulaArena::kept() {
    if (sKept == nullptr) {
        sKept = create(sRoot);
        sKept->setName("kept");
        sOutside = sKept;
    }
    return sKept;
}

void NebulaArena::destroy(NebulaArena* pArena) {
    releaseRange(pArena->mStart, pArena->mEnd);
    if (pArena == sKept) {
        sKept = nullptr;
        sOutside = nullptr;
    }

    // Its objects first: one that owns a child arena destroys it itself.
    pArena->destroyOwned();

    while (pArena->mFirstChild != nullptr) {
        destroy(pArena->mFirstChild);
    }

    // The textures and file views it holds go with it (its models and meshes went with its objects).
    RenderTexture::forget(reinterpret_cast< uintptr_t >(pArena->mStart), reinterpret_cast< uintptr_t >(pArena->mNext));
    GameAssets::unloadArena(pArena);

    removeFromList(pArena);
    if (pArena->mParent != nullptr) {
        NebulaArena** ppLink = &pArena->mParent->mFirstChild;
        while (*ppLink != pArena) {
            ppLink = &(*ppLink)->mNextSibling;
        }
        *ppLink = pArena->mNextSibling;
    }
    NebulaArena* const pNext = sRoot->mFirstChild;

    if (sCurrent == pArena) {
        sCurrent = pNext != nullptr ? pNext : sRoot;
    }

    pArena->~NebulaArena();
    ::free(pArena);
}

namespace {
    // The bytes of a snapshot, out of an arena or back into one, with their poison (address-sanitizer builds). The
    // sanitizer checks memcpy whatever this file is built with, so each poisoned stretch is opened for its copy.
    void copyWithPoison(u8* pTo, u8* pFrom, size_t bytes) {
#ifdef NEBULA_ASAN_HEAPS
        UNPOISON_BLOCK(pTo, bytes);
        u8* const pEnd = pFrom + bytes;
        for (u8* pAt = pFrom; pAt < pEnd;) {
            u8* pBad = static_cast< u8* >(__asan_region_is_poisoned(pAt, static_cast< size_t >(pEnd - pAt)));
            if (pBad == nullptr) {
                pBad = pEnd;
            }
            memcpy(pTo + (pAt - pFrom), pAt, static_cast< size_t >(pBad - pAt));
            u8* pGood = pBad;
            while (pGood < pEnd && __asan_address_is_poisoned(pGood)) {
                pGood++;
            }
            const size_t poisoned = static_cast< size_t >(pGood - pBad);
            if (poisoned != 0) {
                UNPOISON_BLOCK(pBad, poisoned);
                memcpy(pTo + (pBad - pFrom), pBad, poisoned);
                POISON_BLOCK(pBad, poisoned);
                POISON_BLOCK(pTo + (pBad - pFrom), poisoned);
            }
            pAt = pGood;
        }
#else
        memcpy(pTo, pFrom, bytes);
#endif
    }
}  // namespace

void NebulaArena::commitTo(u8* pEnd) {
    if (pEnd > mEnd) {
        ARENA_PANIC("an arena used all of its %llu bytes of addresses", static_cast< unsigned long long >(cSpan));
    }

    const u64 bytes = (static_cast< u64 >(pEnd - mCommitted) + cCommitStep - 1) & ~(cCommitStep - 1);
    const NebulaHostServices* const host = nebula_host();
    if (!host->memory_commit(host->user, mCommitted, bytes)) {
        ARENA_PANIC("out of memory: %llu bytes more for an arena", static_cast< unsigned long long >(bytes));
    }
    POISON_BLOCK(mCommitted, bytes);
    mCommitted += bytes;
}

void* NebulaArena::takeBlock(u32 bytes) {
    u32 rounded;
    const u32 index = classOf(bytes, &rounded);

    if (mFree[index] != nullptr) {
        void* const pBlock = mFree[index];
        mFree[index] = *static_cast< void** >(pBlock);
        UNPOISON_BLOCK(pBlock, rounded);
        // As memory new from the host is: what a field left unset reads must not depend on what lay here before.
        memset(pBlock, 0, rounded);
        return pBlock;
    }

    u8* const pBlock = mNext;
    if (pBlock + rounded > mCommitted) {
        commitTo(pBlock + rounded);
    }
    mNext = pBlock + rounded;
    mMadeBlocks[index]++;
    UNPOISON_BLOCK(pBlock, rounded);
    return pBlock;
}

namespace {
    // The blocks handed out while a snapshot is held (markBorn): open addressing by the block's address, its own memory
    // from the C runtime, never an arena's. Writers hold the arena's lock as alloc does.
    struct Born {
        u8* mBlock;  // null: empty
        u32 mMark;   // the newest snapshot's mark when it was handed out
        u32 mClass;
    };
    Born* sBorn = nullptr;
    u32 sBornRoom = 0;  // a power of two, or 0
    u32 sBornCount = 0;
    u32 sBornMark = 0;  // 0: nothing is noted
    bool sBornLost = false;

    Born* bornCell(Born* pCells, u32 room, const u8* pBlock) {
        u32 at = static_cast< u32 >(((reinterpret_cast< uintptr_t >(pBlock) >> 4) * 0x9E3779B97F4A7C15ull) >> 32) & (room - 1);
        while (pCells[at].mBlock != nullptr && pCells[at].mBlock != pBlock) {
            at = (at + 1) & (room - 1);
        }
        return &pCells[at];
    }

    void noteBorn(u8* pBlock, u32 index) {
        if ((sBornCount + 1) * 2 > sBornRoom) {
            const u32 room = sBornRoom == 0 ? 1024u : sBornRoom * 2;
            Born* const pCells = static_cast< Born* >(::calloc(room, sizeof(Born)));
            if (pCells == nullptr) {
                sBornLost = true;
                return;
            }
            for (u32 i = 0; i < sBornRoom; i++) {
                if (sBorn[i].mBlock != nullptr) {
                    *bornCell(pCells, room, sBorn[i].mBlock) = sBorn[i];
                }
            }
            ::free(sBorn);
            sBorn = pCells;
            sBornRoom = room;
        }
        Born* const pCell = bornCell(sBorn, sBornRoom, pBlock);
        sBornCount += pCell->mBlock == nullptr ? 1u : 0u;
        *pCell = {pBlock, sBornMark, index};
    }

    // By address (shell sort: the game module has no C library's qsort).
    void sortBorn(Born* pList, u32 count) {
        u32 gap = 1;
        while (gap < count / 3) {
            gap = gap * 3 + 1;
        }
        for (; gap != 0; gap /= 3) {
            for (u32 i = gap; i < count; i++) {
                const Born one = pList[i];
                u32 at = i;
                for (; at >= gap && one.mBlock < pList[at - gap].mBlock; at -= gap) {
                    pList[at] = pList[at - gap];
                }
                pList[at] = one;
            }
        }
    }

    void (*sRewindHolder)(const void*, const void*);

    // Memory about to be put back by a snapshot: every holder forgets it, and the mods' own classes' objects in it go
    // (a destroyed arena's go with their scene instead).
    void releaseForRewind(const u8* pStart, const u8* pEnd) {
        NebulaArena::releaseRange(pStart, pEnd);
        if (sRewindHolder != nullptr) {
            sRewindHolder(pStart, pEnd);
        }
    }
}  // namespace

void NebulaArena::setRewindHolder(void (*forget)(const void*, const void*)) {
    sRewindHolder = forget;
}

u32 NebulaArena::markBorn() {
    return ++sBornMark;
}

void NebulaArena::endBorn() {
    ::free(sBorn);
    sBorn = nullptr;
    sBornRoom = sBornCount = sBornMark = 0;
    sBornLost = false;
}

bool NebulaArena::bornLost() {
    return sBornLost;
}

void NebulaArena::releaseBorn(u32 mark, u64 handed) const {
    const u8* const pLimit = mStart + handed;
    const auto born = [this, mark, pLimit](const Born& rBorn) {
        return rBorn.mBlock != nullptr && rBorn.mMark >= mark && rBorn.mBlock >= mStart && rBorn.mBlock < pLimit;
    };
    u32 count = 0;
    for (u32 i = 0; i < sBornRoom; i++) {
        count += born(sBorn[i]) ? 1u : 0u;
    }
    if (count == 0) {
        return;
    }
    // Neighbours as one range: each holder looks at all it holds once a range.
    Born* const pList = static_cast< Born* >(::malloc(count * sizeof(Born)));
    u32 at = 0;
    for (u32 i = 0; i < sBornRoom; i++) {
        if (born(sBorn[i])) {
            if (pList != nullptr) {
                pList[at++] = sBorn[i];
            } else {
                releaseForRewind(sBorn[i].mBlock, sBorn[i].mBlock + sizeOfClass(sBorn[i].mClass));
            }
        }
    }
    if (pList == nullptr) {
        return;
    }
    sortBorn(pList, count);
    for (u32 i = 0; i < count;) {
        u8* const pStart = pList[i].mBlock;
        u8* pEnd = pStart + sizeOfClass(pList[i].mClass);
        for (i++; i < count && pList[i].mBlock == pEnd; i++) {
            pEnd += sizeOfClass(pList[i].mClass);
        }
        releaseForRewind(pStart, pEnd);
    }
    ::free(pList);
}

void* NebulaArena::alloc(u32 size, int alignment) {
    // 0 (the game's "any": new (pArena, 0)) or a power of two, which the mask below needs; never negative (the console's
    // heaps took a negative one to mean "from the top").
    if (alignment < 0 || (alignment & (alignment - 1)) != 0) {
        ARENA_PANIC("an allocation aligned to %d bytes", alignment);
    }
    // At least 16-byte aligned, as a native allocator's memory is.
    u32 align = static_cast< u32 >(alignment);
    if (align < 16) {
        align = 16;
    }

    const u32 extra = align > 16 ? align : 0;
    const u32 bytes = blockSize(static_cast< u64 >(size) + sizeof(Header) + extra);
    u32 rounded;
    const u32 index = classOf(bytes, &rounded);

    u8* const pBlock = static_cast< u8* >(takeBlock(bytes));
    if (sBornMark != 0) {
        noteBorn(pBlock, index);
    }
    mLive += rounded;
    mLiveBlocks[index]++;

    const uintptr_t data = (reinterpret_cast< uintptr_t >(pBlock) + sizeof(Header) + align - 1) & ~static_cast< uintptr_t >(align - 1);
    Header* const pHeader = reinterpret_cast< Header* >(data) - 1;
    pHeader->mClass = index;
    pHeader->mBack = static_cast< u32 >(reinterpret_cast< u8* >(pHeader) - pBlock);
    POISON_BLOCK(pBlock, data - reinterpret_cast< uintptr_t >(pBlock));
    POISON_BLOCK(reinterpret_cast< u8* >(data) + size, reinterpret_cast< uintptr_t >(pBlock) + rounded - data - size);
    return reinterpret_cast< void* >(data);
}

void NebulaArena::free(void* pData) {
    if (pData == nullptr) {
        return;
    }
    // An object freed without its destructor: the mods' weak references to it read null from here (LumaCore.weak).
    luma::weak::freed(pData);

    Header* const pHeader = static_cast< Header* >(pData) - 1;
    const u32 index = pHeader->mClass;
    u8* const pBlock = reinterpret_cast< u8* >(pHeader) - pHeader->mBack;

    *reinterpret_cast< void** >(pBlock) = mFree[index];
    mFree[index] = pBlock;
    mLive -= sizeOfClass(index);
    mLiveBlocks[index]--;
    POISON_BLOCK(pBlock, sizeOfClass(index));
}

s32 NebulaArena::getUses(Use* pUses, s32 max) {
    for (s32 i = 0; i < sArenaCount && i < max; i++) {
        const NebulaArena* const pArena = sArenas[i];
        pUses[i].mName = pArena->mName;
        pUses[i].mHanded = static_cast< u64 >(pArena->mNext - pArena->mStart);
        pUses[i].mInUse = pArena->mLive;
        pUses[i].mInMemory = static_cast< u64 >(pArena->mCommitted - pArena->mStart);
        pUses[i].mLiveBlocks = pArena->mLiveBlocks;
        pUses[i].mMadeBlocks = pArena->mMadeBlocks;
    }
    return sArenaCount;
}

u32 NebulaArena::getClassSize(s32 index) {
    return sizeOfClass(static_cast< u32 >(index));
}

NebulaArena* NebulaArena::makeCurrent() {
    NebulaArena* const pPrevious = sCurrent;
    sCurrent = this;
    return pPrevious;
}

void NebulaArena::destroyOwned() {
    // Each one's destructor takes it out of the list.
    while (mOwned.getFirst() != mOwned.getEnd()) {
        mOwned.getFirst()->getObject()->~ArenaOwned();
    }
}

void NebulaArena::shareBetweenThreads(bool shared) {
    sArenaSpin.share(shared);
}

void* NebulaArena::alloc(u32 size, int alignment, NebulaArena* pArena) {
    const ArenaUse use;
    if (pArena == nullptr) {
        pArena = sCurrent;
    }
    // Before GameSystem makes the root there is nowhere to put a block (a static's constructor, say): a null from new
    // would be written through later, far from here.
    if (pArena == nullptr) {
        ARENA_PANIC("an allocation of %u bytes before the first arena", size);
    }
    return pArena->alloc(size, alignment);
}

void NebulaArena::free(void* pData, NebulaArena* pArena) {
    const ArenaUse use;
    // A file's view lies in no arena: it stays until its arena goes, as a freed block's bytes did.
    NebulaArena* const pOwner = findFromRoot(pData);
    if (pOwner != nullptr) {
        pOwner->free(pData);
    }
    (void)pArena;
}

NebulaArena* NebulaArena::findFromRoot(void* pData) {
    const s32 place = countStartingBy(pData) - 1;
    if (place < 0) {
        return nullptr;
    }
    NebulaArena* const pArena = sArenas[place];
    return pData < static_cast< void* >(pArena->mEnd) ? pArena : nullptr;
}

void* operator new(size_t size) {
    return NebulaArena::alloc(blockSize(size), 4, nullptr);
}

void* operator new(size_t size, int alignment) {
    return NebulaArena::alloc(blockSize(size), alignment, nullptr);
}

void* operator new(size_t size, NebulaArena* pArena) {
    return NebulaArena::alloc(blockSize(size), 4, pArena);
}

void* operator new(size_t size, NebulaArena* pArena, int alignment) {
    return NebulaArena::alloc(blockSize(size), alignment, pArena);
}

void* operator new[](size_t size) {
    return NebulaArena::alloc(blockSize(size), 4, nullptr);
}

void* operator new[](size_t size, int alignment) {
    return NebulaArena::alloc(blockSize(size), alignment, nullptr);
}

void* operator new[](size_t size, NebulaArena* pArena, int alignment) {
    return NebulaArena::alloc(blockSize(size), alignment, pArena);
}

void operator delete(void* pData) {
    NebulaArena::free(pData, nullptr);
}

void operator delete[](void* pData) {
    NebulaArena::free(pData, nullptr);
}

s32 NebulaArena::list(NebulaArena** pArenas, s32 max) {
    for (s32 i = 0; i < sArenaCount && i < max; i++) {
        pArenas[i] = sArenas[i];
    }
    return sArenaCount;
}

u32 NebulaArena::recordBytes() {
    return static_cast< u32 >(sizeof(NebulaArena));
}

void NebulaArena::record(void* pRecord) const {
    memcpy(pRecord, static_cast< const void* >(this), sizeof(NebulaArena));
}

u64 NebulaArena::recordedHandedOut(const void* pRecord) const {
    u8* pNext;
    memcpy(&pNext, static_cast< const u8* >(pRecord) + offsetof(NebulaArena, mNext), sizeof(pNext));
    return static_cast< u64 >(pNext - mStart);
}

void NebulaArena::copyHandedOut(void* pTo, u64 bytes) const {
    copyWithPoison(static_cast< u8* >(pTo), mStart, static_cast< size_t >(bytes));
}

void NebulaArena::rewind(const void* pRecord, const void* pBytes) {
    const u64 handed = recordedHandedOut(pRecord);
    u8* const pNext = mStart + handed;
    u8* const pCommitted = mCommitted;
    if (mNext > pNext) {
        releaseForRewind(pNext, mNext);
        UNPOISON_BLOCK(pNext, mNext - pNext);
        memset(pNext, 0, static_cast< size_t >(mNext - pNext));
        POISON_BLOCK(pNext, mNext - pNext);  // as memory not yet handed out is
    }
    copyWithPoison(mStart, static_cast< u8* >(const_cast< void* >(pBytes)), static_cast< size_t >(handed));
    memcpy(static_cast< void* >(this), pRecord, sizeof(NebulaArena));
    mCommitted = pCommitted;  // memory committed since stays committed
}

// Last in the file, so the line numbers of the code above stay as they were. This file reads and writes memory it keeps
// poisoned (block headers, free links): compiled with the address sanitizer's instrumentation it would report its own
// accesses, and the arenas' poisoning could not be told from a fault. The build compiles it with -fno-sanitize=address
// and NEBULA_ASAN_HEAPS=1 (native/CMakeLists.txt, the NEBULA_SANITIZE block).
#if defined(__SANITIZE_ADDRESS__)
#define NEBULA_ARENA_INSTRUMENTED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define NEBULA_ARENA_INSTRUMENTED 1
#endif
#endif
#ifdef NEBULA_ARENA_INSTRUMENTED
#error "NebulaArena.cpp is compiled with the address sanitizer: native/CMakeLists.txt must give this file (and the rows module's copy of it) -fno-sanitize=address"
#endif

// The sized forms, which a program built with sized deallocation (the unit tests' C++ library: std::allocator) calls for
// blocks the arena's operator new gave; the module builds with -fno-sized-deallocation and never calls them. Without
// them those calls reach the C runtime's (or the address sanitizer's) delete, which frees memory it never gave.
void operator delete(void* pData, size_t) {
    NebulaArena::free(pData, nullptr);
}

void operator delete[](void* pData, size_t) {
    NebulaArena::free(pData, nullptr);
}
