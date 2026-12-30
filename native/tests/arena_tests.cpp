// SPDX-License-Identifier: GPL-3.0-only
// NebulaArena (Game/System/NebulaArena.cpp): blocks of every size class are aligned, disjoint and in their arena; a freed
// block comes back zeroed; the host commits whole steps; a bad size or alignment, and an allocation before the root
// arena, panic; owned objects and child arenas go with their arena, once; destroying an arena tells every table that
// keeps addresses in it and gives its addresses back; the current arena after a destroy and in a scope.
// In an address-sanitizer build (NEBULA_ASAN_HEAPS) also what the sanitizer sees of the blocks: a block's header, the bytes
// after its data and a freed block are poisoned; a live block's data, and a block taken again, are not.
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/Array.hpp"

#include "Game/Render/RenderTexture.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/LumaAnim.hpp"
#include "Game/System/LumaContentFx.hpp"
#include "Game/System/LumaContentModel.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaDrawInst.hpp"
#include "Game/System/LumaDrawView.hpp"
#include "Game/System/LumaPlayer.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/LumaWeak.hpp"

#include "test_support.h"

#include <algorithm>
#include <chrono>
#include <stdint.h>
#include <vector>
#include <stdio.h>
#include <string.h>

#ifdef NEBULA_ASAN_HEAPS
#include <sanitizer/asan_interface.h>
#endif

extern "C" {
extern uint64_t arena_test_reserved;
extern uint64_t arena_test_committed;
extern uint64_t arena_test_commit_calls;
extern uint64_t arena_test_odd_commits;
extern void (*arena_test_on_commit)(void);
}

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // Each table told of a range as an arena goes: which, and the range.
    struct Released {
        int mTable;
        uintptr_t mStart;
        uintptr_t mEnd;
    };
    Released sReleased[256];
    int sReleasedCount;

    void note(int table, const void* pStart, const void* pEnd) {
        if (sReleasedCount < 256) {
            sReleased[sReleasedCount++] = {table, reinterpret_cast< uintptr_t >(pStart), reinterpret_cast< uintptr_t >(pEnd)};
        }
    }

    enum { cForget = 9, cUnload = 10, cWeak = 11, cClasses = 12 };

    // The blocks NebulaArena::free told the weak references of, the last of them.
    int sWeakFreed;
    const void* sWeakFreedLast;

    // How many of the nine tables, the textures, the files and the weak references were told of the arena that started
    // at `start`.
    int toldOf(const void* start) {
        unsigned seen = 0;
        for (int i = 0; i < sReleasedCount; i++) {
            if (sReleased[i].mStart == reinterpret_cast< uintptr_t >(start)) {
                seen |= 1u << sReleased[i].mTable;
            }
        }
        int count = 0;
        for (; seen != 0; seen &= seen - 1) {
            count++;
        }
        return count;
    }

    int sDestroyed;

    class Owned : public ArenaOwned {
    public:
        explicit Owned(int tag) : mTag(tag) {
        }
        ~Owned() override {
            sDestroyed++;
            mTag = -1;
        }
        int mTag;
    };

    bool aligned(const void* p, u32 alignment) {
        return (reinterpret_cast< uintptr_t >(p) & (alignment - 1)) == 0;
    }

    bool inside(const NebulaArena* pArena, const void* p, u32 size) {
        return p >= pArena->getStartAddr() && static_cast< const u8* >(p) + size <= pArena->getEndAddr();
    }

#ifdef NEBULA_ASAN_HEAPS
    // What the sanitizer's shadow says of the memory: no byte of [p, p + size) poisoned / every byte of it poisoned.
    bool nonePoisoned(const u8* p, u32 size) {
        return __asan_region_is_poisoned(const_cast< u8* >(p), size) == nullptr;
    }

    bool allPoisoned(const u8* p, u32 size) {
        for (u32 i = 0; i < size; i++) {
            if (!__asan_address_is_poisoned(p + i)) {
                return false;
            }
        }
        return true;
    }

    // A failure line that names the block's size and alignment.
    void expectBlock(bool ok, const char* pWhat, u32 size, u32 alignment) {
        if (!ok) {
            printf("FAIL %s (size %u, alignment %u)\n", pWhat, size, alignment);
            sFailures++;
        }
    }

    // A block just handed out: its data is open to the program, its 16-byte header and the byte after its data are not.
    // The data is written and read back, as the program does (the sanitizer reports a poisoned byte there and ends the test).
    void expectLive(u8* p, u32 size, u32 alignment) {
        expectBlock(nonePoisoned(p, size), "every byte of a live block's data is not poisoned", size, alignment);
        expectBlock(allPoisoned(p - 16, 16), "the block's header is poisoned", size, alignment);
        expectBlock(__asan_address_is_poisoned(p + size) != 0, "the byte after the block's last byte is poisoned", size, alignment);
        memset(p, 0x5A, size);
        bool intact = true;
        for (u32 i = 0; i < size; i++) {
            intact = intact && p[i] == 0x5A;
        }
        expectBlock(intact, "a live block's data reads back what was written", size, alignment);
    }
#endif
}  // namespace

// The tables NebulaArena::destroy tells; the textures and file views.
namespace lumacore {
    void released(const void* pStart, const void* pEnd) {
        note(0, pStart, pEnd);
    }
}  // namespace lumacore
namespace luma {
    namespace viewport {
        void released(const void*, const void*) {}
    }  // namespace viewport
    namespace display {
        void released(const void*, const void*) {}
    }  // namespace display
    namespace mii {
        void released(const void*, const void*) {}
    }  // namespace mii
    namespace content {
        namespace fx {
            void released(const void* pStart, const void* pEnd) {
                note(1, pStart, pEnd);
            }
        }  // namespace fx
        namespace model {
            void released(const void* pStart, const void* pEnd) {
                note(2, pStart, pEnd);
            }
        }  // namespace model
    }  // namespace content
    namespace draw {
        void released(const void* pStart, const void* pEnd) {
            note(3, pStart, pEnd);
        }
        namespace inst {
            void released(const void* pStart, const void* pEnd) {
                note(4, pStart, pEnd);
            }
        }  // namespace inst
        namespace view {
            void released(const void* pStart, const void* pEnd) {
                note(5, pStart, pEnd);
            }
        }  // namespace view
    }  // namespace draw
    namespace ui {
        void released(const void* pStart, const void* pEnd) {
            note(6, pStart, pEnd);
        }
    }  // namespace ui
    namespace anim {
        void released(const void* pStart, const void* pEnd) {
            note(7, pStart, pEnd);
        }
    }  // namespace anim
    namespace player {
        void released(const void* pStart, const void* pEnd) {
            note(8, pStart, pEnd);
        }
    }  // namespace player
    namespace classes {
        void stateReleased(const void* pStart, const void* pEnd) {
            note(cClasses, pStart, pEnd);
        }
    }  // namespace classes
    namespace weak {
        void released(const void* pStart, const void* pEnd) {
            note(cWeak, pStart, pEnd);
        }
        void freed(const void* pData) {
            sWeakFreed++;
            sWeakFreedLast = pData;
        }
    }  // namespace weak
}  // namespace luma
namespace RenderTexture {
    void forget(uintptr_t start, uintptr_t end) {
        note(cForget, reinterpret_cast< const void* >(start), reinterpret_cast< const void* >(end));
    }
}  // namespace RenderTexture
namespace GameAssets {
    void unloadArena(const NebulaArena* pArena) {
        note(cUnload, pArena->getStartAddr(), pArena->getEndAddr());
    }
}  // namespace GameAssets

int main() {
    NebulaArena::setRewindHolder(luma::classes::stateReleased);
    // Before the root arena there is nowhere to put a block: a stop that says so, never a null `new` hands back.
    expect(NEBULA_TEST_PANICS((void)operator new(16)), "new before the root arena panics");
    expect(strstr(nebula_test_panic_text, "arena") != nullptr, "the panic names the arena");
    expect(NebulaArena::current() == nullptr, "no arena yet");

    NebulaArena* const pRoot = NebulaArena::create(nullptr);
    expect(NebulaArena::root() == pRoot && NebulaArena::current() == pRoot, "the root is current");
    const uint64_t rootReserved = arena_test_reserved;
    expect(rootReserved != 0, "the root reserved its addresses");

    // Every class (16-byte steps to 1 KiB, then four to a doubling) at each alignment: aligned, inside, writable, disjoint.
    NebulaArena* const pScene = NebulaArena::create(pRoot);
    {
        static const u32 cAlign[] = {0, 1, 4, 16, 32, 64, 256, 4096};  // 0: the game's "any"
        static void* sBlocks[2048];
        static u32 sSizes[2048];
        u32 count = 0;
        for (u32 size = 0; size <= 70000 && count < 2040; size = size < 1100 ? size + 7 : size * 5 / 4) {
            for (u32 a = 0; a < sizeof(cAlign) / sizeof(cAlign[0]) && count < 2040; a++) {
                u8* const p = static_cast< u8* >(pScene->alloc(size, static_cast< int >(cAlign[a])));
                const u32 want = cAlign[a] < 16 ? 16 : cAlign[a];
                expect(aligned(p, want), "a block is aligned");
                expect(inside(pScene, p, size), "a block lies in its arena");
                expect(NebulaArena::findFromRoot(p) == pScene, "findFromRoot finds a block's arena");
                memset(p, static_cast< int >(count & 0xFF), size);
                sBlocks[count] = p;
                sSizes[count] = size;
                count++;
            }
        }
        bool intact = true;
        for (u32 i = 0; i < count; i++) {
            const u8* const p = static_cast< const u8* >(sBlocks[i]);
            for (u32 b = 0; b < sSizes[i]; b++) {
                if (p[b] != static_cast< u8 >(i & 0xFF)) {
                    intact = false;
                    break;
                }
            }
        }
        expect(intact, "no block overlaps another");
        expect(arena_test_odd_commits == 0, "the host commits whole MiB steps");
    }

    // A freed block comes back for the same size, zeroed as new memory is.
    {
        u8* const p = static_cast< u8* >(pScene->alloc(200, 16));
        memset(p, 0xAB, 200);
        sWeakFreed = 0;
        pScene->free(p);
        expect(sWeakFreed == 1 && sWeakFreedLast == p, "a freed block's weak references are told, with its address");
        pScene->free(nullptr);
        expect(sWeakFreed == 1, "a null free tells nothing");
        u8* const q = static_cast< u8* >(pScene->alloc(200, 16));
        expect(q == p, "a freed block is taken again for its size");
        bool zero = true;
        for (u32 b = 0; b < 200; b++) {
            zero = zero && q[b] == 0;
        }
        expect(zero, "a reused block is zeroed");
        // Freed through the static free, which finds the block's arena by its address.
        NebulaArena::free(q, nullptr);
        expect(pScene->alloc(200, 16) == q, "the static free finds the block's arena");
    }

    // What an arena reports of its use (getUses, P-343): a block in use counts its whole class (its 16-byte header and data,
    // rounded up: 100 bytes are a 128-byte block, 5000 a 5120-byte one); a freed block leaves "in use" and stays handed out;
    // a block taken again from a free list hands out nothing new; memory is whole steps.
    {
        NebulaArena* const pUse = NebulaArena::create(pRoot);
        pUse->setName("use");
        const auto useOf = [](const char* pName) {
            static NebulaArena::Use sUses[64];
            const s32 count = NebulaArena::getUses(sUses, 64);
            for (s32 i = 0; i < count && i < 64; i++) {
                if (sUses[i].mName != nullptr && strcmp(sUses[i].mName, pName) == 0) {
                    return sUses[i];
                }
            }
            return NebulaArena::Use{nullptr, ~0ull, ~0ull, ~0ull};
        };
        // The size classes of a 128-byte and a 5120-byte block.
        s32 c128 = -1;
        s32 c5120 = -1;
        for (s32 c = 0; c < NebulaArena::cClasses; c++) {
            c128 = NebulaArena::getClassSize(c) == 128 ? c : c128;
            c5120 = NebulaArena::getClassSize(c) == 5120 ? c : c5120;
        }
        expect(c128 >= 0 && c5120 >= 0, "classes of 128 and 5120 bytes");
        NebulaArena::Use use = useOf("use");
        expect(use.mName != nullptr && use.mHanded == 0 && use.mInUse == 0 && use.mInMemory == 0, "a new arena has used nothing");
        void* const pSmall = pUse->alloc(100, 16);
        void* const pLarge = pUse->alloc(5000, 16);
        use = useOf("use");
        expect(use.mInUse == 128 + 5120 && use.mHanded == 128 + 5120, "blocks in use count their whole classes");
        expect(use.mInMemory == (1u << 20), "a whole step in memory");
        pUse->free(pSmall);
        use = useOf("use");
        expect(use.mInUse == 5120 && use.mHanded == 128 + 5120, "a freed block leaves in use and stays handed out");
        expect(use.mLiveBlocks[c128] == 0 && use.mMadeBlocks[c128] == 1 && use.mLiveBlocks[c5120] == 1 && use.mMadeBlocks[c5120] == 1,
               "a freed block leaves its class's blocks in use, not its made ones");
        void* const pAgain = pUse->alloc(100, 16);
        use = useOf("use");
        expect(pAgain == pSmall && use.mInUse == 128 + 5120 && use.mHanded == 128 + 5120, "a block taken again hands out nothing new");
        (void)pUse->alloc(100, 16);
        use = useOf("use");
        expect(use.mInUse == 2 * 128 + 5120 && use.mHanded == 2 * 128 + 5120, "a new block of a size with none free is handed out");
        expect(use.mLiveBlocks[c128] == 2 && use.mMadeBlocks[c128] == 2, "a block taken again is not made again; a new one is");
        NebulaArena::free(pLarge, nullptr);
        use = useOf("use");
        expect(use.mInUse == 2 * 128 && use.mLiveBlocks[c5120] == 0 && use.mMadeBlocks[c5120] == 1, "the static free counts too");
        NebulaArena::destroy(pUse);
        expect(useOf("use").mName == nullptr, "a destroyed arena is not reported");
    }

#ifdef NEBULA_ASAN_HEAPS
    // What the sanitizer sees (NebulaArena.cpp, NEBULA_ASAN_HEAPS): the sizes include ones that fill their class exactly (a
    // block is 16 bytes of header and the data: 0, 112, 1008, 1264 and 2032 leave no byte over) and ones that do not, each
    // at the game's usual alignment and at larger ones (an aligned block has bytes before its header too).
    {
        static const u32 cSizes[] = {0, 1, 7, 8, 9, 15, 16, 17, 100, 112, 113, 200, 1008, 1009, 1264, 1265, 2032, 2033, 5000, 70001};
        static const u32 cAligns[] = {0, 16, 64, 256, 4096};
        for (u32 s = 0; s < sizeof(cSizes) / sizeof(cSizes[0]); s++) {
            for (u32 a = 0; a < sizeof(cAligns) / sizeof(cAligns[0]); a++) {
                const u32 size = cSizes[s];
                const u32 alignment = cAligns[a];
                u8* const p = static_cast< u8* >(pScene->alloc(size, static_cast< int >(alignment)));
                expectLive(p, size, alignment);

                // Freed: the whole block, its data and its header, is poisoned.
                pScene->free(p);
                expectBlock(allPoisoned(p, size), "a freed block's data is poisoned", size, alignment);
                expectBlock(allPoisoned(p - 16, 16), "a freed block's header is poisoned", size, alignment);

                // Taken again for its size: open as a new block is, and the bytes around it poisoned as before.
                u8* const q = static_cast< u8* >(pScene->alloc(size, static_cast< int >(alignment)));
                expectBlock(q == p, "a freed block is taken again for its size", size, alignment);
                expectLive(q, size, alignment);
                pScene->free(q);
            }
        }
        // The slack of a block that does not fill its class (1 byte: 16 + 1 in a 32-byte class) is poisoned, all of it.
        u8* const pSmall = static_cast< u8* >(pScene->alloc(1, 16));
        expectBlock(allPoisoned(pSmall + 1, 15), "the slack of a one-byte block is poisoned", 1, 16);
        pScene->free(pSmall);
    }
#endif

    // A large block commits as it grows; its ends are writable.
    {
        const uint64_t before = arena_test_committed;
        u8* const p = static_cast< u8* >(pScene->alloc(64u << 20, 16));
        p[0] = 1;
        p[(64u << 20) - 1] = 2;
        expect(arena_test_committed - before >= (64ull << 20), "64 MiB committed for a 64 MiB block");
    }

    // A size past the largest block (a corrupt length) and an alignment that is not a power of two panic.
    expect(NEBULA_TEST_PANICS(pScene->alloc(0x7FFFFFF0u, 16)), "a size past the largest block panics");
    expect(NEBULA_TEST_PANICS(pScene->alloc(32, 24)), "alignment 24 panics");
    expect(!NEBULA_TEST_PANICS(pScene->alloc(32, 0)), "alignment 0 is the game's any: 16");
    expect(NEBULA_TEST_PANICS(pScene->alloc(32, -4)), "a negative alignment panics");

    // Plain new goes to the current arena; a scope makes another current and gives the first back.
    {
        Owned* const pInRoot = new Owned(1);
        expect(NebulaArena::findFromRoot(pInRoot) == pRoot, "plain new uses the current arena");
        {
            NebulaArena::CurrentScope scope(pScene);
            expect(NebulaArena::current() == pScene, "a scope makes its arena current");
            Owned* const pInScene = new Owned(2);
            expect(NebulaArena::findFromRoot(pInScene) == pScene, "new in a scope uses its arena");
        }
        expect(NebulaArena::current() == pRoot, "the scope gives the arena back");
        delete pInRoot;
    }

    // Objects and child arenas go with their arena, each once; one deleted first is not destroyed again; every table is
    // told of each arena's range; its addresses go back to the host.
    {
        NebulaArena* const pChild = NebulaArena::create(pScene);
        NebulaArena* const pGrandchild = NebulaArena::create(pChild);
        Owned* const pA = new (pChild) Owned(3);
        Owned* const pB = new (pGrandchild) Owned(4);
        Owned* const pGone = new (pChild) Owned(5);
        void* const pBlock = pGrandchild->alloc(64, 16);
        sDestroyed = 0;
        delete pGone;
        expect(sDestroyed == 1, "a deleted object is destroyed");
        expect(pA->mTag == 3 && pB->mTag == 4, "the others stay");

        const uint64_t reservedBefore = arena_test_reserved;
        const uint64_t span = static_cast< uint64_t >(static_cast< const u8* >(pChild->getEndAddr()) -
                                                      static_cast< const u8* >(pChild->getStartAddr()));
        const void* const childStart = pChild->getStartAddr();
        const void* const grandchildStart = pGrandchild->getStartAddr();
        sReleasedCount = 0;
        sDestroyed = 0;
        NebulaArena::destroy(pChild);
        expect(sDestroyed == 2, "both remaining objects destroyed, once each");
        expect(NebulaArena::findFromRoot(pBlock) == nullptr, "a child arena's block is in no arena");
        expect(NebulaArena::findFromRoot(const_cast< void* >(childStart)) == nullptr, "the arena is gone");
        expect(arena_test_reserved == reservedBefore - 2 * span, "both arenas' addresses go back to the host");
        expect(toldOf(childStart) == 12, "every table, the textures, the files and the weak references told of the child's range");
        expect(toldOf(grandchildStart) == 12, "every table, the textures, the files and the weak references told of the grandchild's range");
    }

    // Destroying the current arena makes the root's first child current, or the root.
    {
        NebulaArena* const pNext = NebulaArena::create(pRoot);
        pNext->makeCurrent();
        NebulaArena::destroy(pNext);
        expect(NebulaArena::current() == pScene, "the root's first child is current after a destroy");
        pScene->makeCurrent();
        NebulaArena::destroy(pScene);
        expect(NebulaArena::current() == pRoot, "the root is current when it has no child");
        expect(arena_test_reserved == rootReserved, "only the root's addresses are held");
    }

    // Many arenas made and destroyed in a mixed order: findFromRoot finds the arena that holds an address, its first and
    // last byte included, and none past its end or for a destroyed one (P-013: a halving search over the arenas by
    // address). Timed against a walk over every arena, as findFromRoot was before.
    {
        const int cMany = 300;
        std::vector< NebulaArena* > live;
        u64 random = 0x2545F4914F6CDD1Dull;
        auto next = [&random]() {
            random ^= random << 13;
            random ^= random >> 7;
            random ^= random << 17;
            return random;
        };
        auto walk = [&live, pRoot](const void* pData) -> NebulaArena* {
            if (pData >= pRoot->getStartAddr() && pData < pRoot->getEndAddr()) {
                return pRoot;
            }
            for (NebulaArena* pArena : live) {
                if (pData >= pArena->getStartAddr() && pData < pArena->getEndAddr()) {
                    return pArena;
                }
            }
            return nullptr;
        };
        std::vector< const void* > gone;
        std::vector< NebulaArena* > parents;  // each live arena's parent
        for (int i = 0; i < cMany; i++) {
            NebulaArena* const pParent = live.empty() || next() % 2 == 0 ? pRoot : live[next() % live.size()];
            live.push_back(NebulaArena::create(pParent));
            parents.push_back(pParent);
            if (next() % 3 == 0) {
                // A childless one goes: its children would go with it.
                const size_t index = next() % live.size();
                NebulaArena* const pArena = live[index];
                if (std::find(parents.begin(), parents.end(), pArena) == parents.end()) {
                    gone.push_back(pArena->getStartAddr());
                    live.erase(live.begin() + static_cast< long >(index));
                    parents.erase(parents.begin() + static_cast< long >(index));
                    NebulaArena::destroy(pArena);
                }
            }
        }
        bool found = true;
        for (NebulaArena* pArena : live) {
            const u8* const pStart = static_cast< const u8* >(pArena->getStartAddr());
            const u8* const pEnd = static_cast< const u8* >(pArena->getEndAddr());
            const void* const probes[] = {pStart, pStart + 1, pEnd - 1, pEnd, pStart - 1, pStart + (pEnd - pStart) / 2};
            for (const void* pProbe : probes) {
                found = found && NebulaArena::findFromRoot(const_cast< void* >(pProbe)) == walk(pProbe);
            }
            found = found && NebulaArena::findFromRoot(const_cast< u8* >(pStart)) == pArena &&
                    NebulaArena::findFromRoot(const_cast< u8* >(pEnd - 1)) == pArena;
        }
        for (const void* pStart : gone) {
            found = found && NebulaArena::findFromRoot(const_cast< void* >(pStart)) == walk(pStart);
        }
        found = found && NebulaArena::findFromRoot(nullptr) == nullptr &&
                NebulaArena::findFromRoot(reinterpret_cast< void* >(~static_cast< uintptr_t >(0))) == nullptr;
        expect(found, "findFromRoot finds each address's arena among many, made and destroyed in a mixed order");

        // Each live arena's addresses, asked in a mixed order, as deletes ask.
        std::vector< void* > asks;
        for (int i = 0; i < 1 << 16; i++) {
            NebulaArena* const pArena = live[next() % live.size()];
            asks.push_back(static_cast< u8* >(const_cast< void* >(pArena->getStartAddr())) + next() % (1u << 30));
        }
        uintptr_t sum = 0;
        double searchBest = 1e30;
        double walkBest = 1e30;
        for (int run = 0; run < 5; run++) {
            const auto start = std::chrono::steady_clock::now();
            for (void* pAsk : asks) {
                sum += reinterpret_cast< uintptr_t >(NebulaArena::findFromRoot(pAsk));
            }
            const auto middle = std::chrono::steady_clock::now();
            for (void* pAsk : asks) {
                sum -= reinterpret_cast< uintptr_t >(walk(pAsk));
            }
            const auto end = std::chrono::steady_clock::now();
            const double searchTime = std::chrono::duration< double, std::nano >(middle - start).count() / asks.size();
            const double walkTime = std::chrono::duration< double, std::nano >(end - middle).count() / asks.size();
            searchBest = searchTime < searchBest ? searchTime : searchBest;
            walkBest = walkTime < walkBest ? walkTime : walkBest;
        }
        expect(sum == 0, "the search and the walk find the same arenas");
        printf("findFromRoot over %zu arenas: walk %.1f ns, search %.1f ns a lookup\n", live.size() + 1, walkBest, searchBest);

        // Last made first: each arena's children were made after it, so each goes childless.
        while (!live.empty()) {
            NebulaArena::destroy(live.back());
            live.pop_back();
        }
        expect(arena_test_reserved == rootReserved, "every arena's addresses go back to the host");
    }

    // The world snapshot (svc.state): a recorded arena rewound holds its bytes and hands out the same addresses again,
    // what was handed out since reads zero, and every table is told of that range and no other.
    {
        NebulaArena* const pArena = NebulaArena::create(pRoot);
        u8* const pKept = static_cast< u8* >(pArena->alloc(64, 16));
        u8* const pFreed = static_cast< u8* >(pArena->alloc(64, 16));
        memset(pKept, 0x11, 64);
        pArena->free(pFreed);
        std::vector< u8 > record(NebulaArena::recordBytes());
        const u64 handed = pArena->handedOut();
        std::vector< u8 > bytes(static_cast< size_t >(handed));
        pArena->record(record.data());
        pArena->copyHandedOut(bytes.data(), bytes.size());
        expect(pArena->recordedHandedOut(record.data()) == handed, "the record says how much was handed out");

        memset(pKept, 0x22, 64);
        u8* const pTaken = static_cast< u8* >(pArena->alloc(64, 16));  // the freed block again
        u8* const pLater = static_cast< u8* >(pArena->alloc(100000, 16));
        expect(pTaken == pFreed, "a freed block is taken again");
        memset(pLater, 0x33, 100000);
        sReleasedCount = 0;
        const u8* const pEndOfRecord = static_cast< const u8* >(pArena->getStartAddr()) + handed;
        const u8* const pEndNow = static_cast< const u8* >(pArena->getStartAddr()) + pArena->handedOut();
        pArena->rewind(record.data(), bytes.data());

        expect(pArena->handedOut() == handed, "a rewound arena has handed out what it had");
        expect(pKept[0] == 0x11 && pKept[63] == 0x11, "a rewound arena holds its bytes again");
#ifdef NEBULA_ASAN_HEAPS
        // The poison is the record's again, so a use after free that follows a rewind is still reported.
        expect(allPoisoned(pFreed, 64), "a block free at the record is poisoned again after the rewind");
        expect(nonePoisoned(pKept, 64) && allPoisoned(pKept - 16, 16), "a block in use is not, and its header is");
        expect(allPoisoned(pLater, 100000), "what was handed out since the record is poisoned as new memory is");
#else
        expect(pLater[0] == 0 && pLater[99999] == 0, "what was handed out since the record reads zero");
#endif
        bool told = sReleasedCount != 0;
        for (int i = 0; i < sReleasedCount; i++) {
            told = told && sReleased[i].mStart == reinterpret_cast< uintptr_t >(pEndOfRecord) &&
                   sReleased[i].mEnd == reinterpret_cast< uintptr_t >(pEndNow);
        }
        expect(told && toldOf(pEndOfRecord) == 11,
               "the nine tables, the weak references and the mods' classes are told of what was handed out since, only of that");
        expect(pArena->alloc(64, 16) == pFreed, "the free list is as recorded");
        expect(pArena->alloc(100000, 16) == pLater, "the next block is where it was");
        expect(pLater[0] == 0 && pLater[99999] == 0, "and it is new memory");
        NebulaArena* list[16];
        const s32 count = NebulaArena::list(list, 16);
        bool listed = false;
        for (s32 i = 0; i < count && i < 16; i++) {
            listed = listed || list[i] == pArena;
        }
        expect(listed, "the arena is listed");
        NebulaArena::destroy(pArena);
    }

    // A block that was free, or another object's, when the record was taken and was handed out again since: a mod may
    // hold a handle on it, which must end with the rewind (releaseBorn).
    {
        NebulaArena* const pArena = NebulaArena::create(pRoot);
        u8* const pFreed = static_cast< u8* >(pArena->alloc(64, 16));
        u8* const pFreedToo = static_cast< u8* >(pArena->alloc(64, 16));
        u8* const pKept = static_cast< u8* >(pArena->alloc(64, 16));
        u8* const pBefore = static_cast< u8* >(pArena->alloc(200, 16));
        pArena->free(pFreed);
        pArena->free(pFreedToo);
        const u32 mark = NebulaArena::markBorn();
        const u64 handed = pArena->handedOut();
        const auto toldOfBlock = [](const u8* pData) {
            u32 tables = 0;
            for (int i = 0; i < sReleasedCount; i++) {
                if (sReleased[i].mStart <= reinterpret_cast< uintptr_t >(pData) && reinterpret_cast< uintptr_t >(pData) < sReleased[i].mEnd) {
                    tables |= 1u << sReleased[i].mTable;
                }
            }
            u32 count = 0;
            for (; tables != 0; tables &= tables - 1) {
                count++;
            }
            return count;
        };
        sReleasedCount = 0;
        pArena->releaseBorn(mark, handed);
        expect(sReleasedCount == 0, "with nothing handed out since the mark nothing is told");
        u8* const pOne = static_cast< u8* >(pArena->alloc(64, 16));
        u8* const pTwo = static_cast< u8* >(pArena->alloc(64, 16));
        u8* const pNew = static_cast< u8* >(pArena->alloc(100000, 16));
        expect((pOne == pFreed && pTwo == pFreedToo) || (pOne == pFreedToo && pTwo == pFreed), "the free blocks are taken again");
        pArena->releaseBorn(mark, handed);
        expect(toldOfBlock(pOne) == 11 && toldOfBlock(pTwo) == 11, "every holder is told of a block handed out again since the mark");
        expect(toldOfBlock(pKept) == 0 && toldOfBlock(pBefore) == 0, "and of no block held all along");
        expect(toldOfBlock(pNew) == 0, "what lies past the record is rewind's to tell");
        expect(sReleasedCount == 11, "neighbouring blocks are told as one range");
        const u32 later = NebulaArena::markBorn();
        sReleasedCount = 0;
        pArena->releaseBorn(later, pArena->handedOut());
        expect(sReleasedCount == 0, "a later snapshot's mark does not take the earlier blocks");
        NebulaArena::endBorn();
        sReleasedCount = 0;
        pArena->releaseBorn(mark, handed);
        expect(sReleasedCount == 0 && !NebulaArena::bornLost(), "with no snapshot held nothing is noted");
        NebulaArena::destroy(pArena);
    }

    // A GrowBuffer outside every arena, grown after a snapshot and put back (NebulaArena::outside): a world file's
    // global is restored with its items, so they are in the root; any other keeps its pointer and room, so its items are
    // in kept memory. Either way the items it names are still held, and no later block takes them.
    {
        static MR::GrowBuffer< u32 > sWorldBuffer;
        static MR::GrowBuffer< u32 > sStaysBuffer;
        NebulaArena* const pKept = NebulaArena::kept();
        NebulaArena::sWorld[0][0] = &sWorldBuffer;
        NebulaArena::sWorld[0][1] = &sWorldBuffer + 1;
        for (u32 i = 0; i < 16; i++) {
            sWorldBuffer.room(16)[i] = 100 + i;
            sStaysBuffer.room(16)[i] = 200 + i;
        }
        // Plain malloc: the snapshot of the root must not lie in the root (new does, here).
        u8* const pRecord = static_cast< u8* >(malloc(NebulaArena::recordBytes()));
        const u32 mark = NebulaArena::markBorn();
        const u64 handed = pRoot->handedOut();
        u8* const pBytes = static_cast< u8* >(malloc(static_cast< size_t >(handed)));
        pRoot->record(pRecord);
        pRoot->copyHandedOut(pBytes, handed);
        const MR::GrowBuffer< u32 > worldThen = sWorldBuffer;

        sWorldBuffer.room(64)[63] = 1;
        sStaysBuffer.room(64)[63] = 2;

        pRoot->releaseBorn(mark, handed);
        pRoot->rewind(pRecord, pBytes);
        sWorldBuffer = worldThen;
        NebulaArena::endBorn();
        free(pRecord);
        free(pBytes);

        const auto taken = [](NebulaArena* pArena, const u32* pItems, u32 count) {
            bool hit = false;
            for (int i = 0; i < 8; i++) {
                u8* const p = static_cast< u8* >(pArena->alloc(count * sizeof(u32), 16));
                hit = hit || p == reinterpret_cast< const u8* >(pItems);
            }
            return hit;
        };
        expect(sWorldBuffer.mRoom == 16 && NebulaArena::findFromRoot(sWorldBuffer.mItems) == pRoot,
               "a world global's items are in the root");
        expect(sWorldBuffer.mItems[0] == 100 && sWorldBuffer.mItems[15] == 115 && !taken(pRoot, sWorldBuffer.mItems, 16) &&
                   !taken(pKept, sWorldBuffer.mItems, 16),
               "a world global grown after a snapshot gets its items back");
        expect(sStaysBuffer.mRoom == 64 && NebulaArena::findFromRoot(sStaysBuffer.mItems) == pKept,
               "another global's items are kept memory");
        expect(sStaysBuffer.mItems[63] == 2 && sStaysBuffer.mItems[15] == 215 && !taken(pKept, sStaysBuffer.mItems, 64),
               "which a restore leaves");
        NebulaArena::sWorld[0][0] = nullptr;
        NebulaArena::sWorld[0][1] = nullptr;
    }

    // Two users of the game's memory at once (P-012): a new that starts while another is inside the arena (here from
    // the host's commit, as a second thread's would) stops and says so, rather than sharing a free list. Last: the outer
    // new is left where the stop took it.
    {
        arena_test_on_commit = [] { arena_test_on_commit = nullptr; (void)operator new(16); };
        const bool stopped = NEBULA_TEST_PANICS((void)operator new(256u << 20));
        arena_test_on_commit = nullptr;
        expect(stopped, "a new inside another new stops");
        expect(strstr(nebula_test_panic_text, "two threads") != nullptr, "the stop names two users at once");
    }

    if (sFailures == 0) {
        printf("arena tests: all pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
