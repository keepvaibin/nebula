#include "Game/Render/FrameList.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Screen/ScreenLens.hpp"
#include <nebula_format.h>
#include <algorithm>
#include <atomic>
#include <string.h>
#if defined(__has_feature)
#if __has_feature(address_sanitizer) && !defined(_WIN32)
// The leak checker scans the heap, stacks and globals, not addresses the host reserved: the frame pages' span is given
// to it, so a heap block only a page points to (a page past cPageBytes, chained from one) is not reported as lost.
#include <sanitizer/lsan_interface.h>
#define NEBULA_FRAME_PAGES_LSAN 1
#endif
#endif
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/Array.hpp"

extern "C" const NebulaHostServices* nebula_host(void);

u32 PassState::word() const {
    u32 state = NEBULA_STATE_BLEND(blend_op, blend_src, blend_dst);
    state |= NEBULA_STATE_DEPTH(depth_test != 0, depth_func, depth_write != 0);
    state |= NEBULA_STATE_CULL(cull);
    state |= color_write != 0 ? NEBULA_STATE_COLOR_WRITE : 0u;
    state |= alpha_write == 2 ? NEBULA_STATE_ALPHA_PASS : alpha_write != 0 ? NEBULA_STATE_ALPHA_WRITE : 0u;
    state |= pixel_shading ? NEBULA_STATE_PIXEL_SHADING : 0u;
    if (stencil_func != 0xFF) {
        state |= NEBULA_STATE_STENCIL(stencil_func, stencil_op) | NEBULA_STATE_STENCIL_OWN;
    }
    return state;
}

namespace LightValues {
    void color(NebulaLight* pLight, NebulaColor8 color) {
        pLight->color[0] = color.r;
        pLight->color[1] = color.g;
        pLight->color[2] = color.b;
        pLight->color[3] = color.a;
    }

    void pos(NebulaLight* pLight, f32 x, f32 y, f32 z) {
        pLight->position[0] = x;
        pLight->position[1] = y;
        pLight->position[2] = z;
    }

    void dir(NebulaLight* pLight, f32 nx, f32 ny, f32 nz) {
        pLight->direction[0] = -nx;
        pLight->direction[1] = -ny;
        pLight->direction[2] = -nz;
    }

    void specularDir(NebulaLight* pLight, f32 nx, f32 ny, f32 nz) {
        const f32 hx = -nx;
        const f32 hy = -ny;
        const f32 hz = 1.0f - nz;
        f32 mag = hx * hx + hy * hy + hz * hz;
        if (mag != 0.0f) {
            mag = 1.0f / __builtin_sqrtf(mag);
        }
        specularDirHA(pLight, nx, ny, nz, hx * mag, hy * mag, hz * mag);
    }

    void specularDirHA(NebulaLight* pLight, f32 nx, f32 ny, f32 nz, f32 hx, f32 hy, f32 hz) {
        const f32 cInfiniteLightDistance = 1.0e18f;
        pLight->direction[0] = hx;
        pLight->direction[1] = hy;
        pLight->direction[2] = hz;
        pLight->position[0] = nx * -cInfiniteLightDistance;
        pLight->position[1] = ny * -cInfiniteLightDistance;
        pLight->position[2] = nz * -cInfiniteLightDistance;
    }

    void attn(NebulaLight* pLight, f32 a0, f32 a1, f32 a2, f32 k0, f32 k1, f32 k2) {
        pLight->angle[0] = a0;
        pLight->angle[1] = a1;
        pLight->angle[2] = a2;
        pLight->distance[0] = k0;
        pLight->distance[1] = k1;
        pLight->distance[2] = k2;
    }

    void noSpot(NebulaLight* pLight) {
        pLight->angle[0] = 1.0f;
        pLight->angle[1] = 0.0f;
        pLight->angle[2] = 0.0f;
    }

    void distAttn(NebulaLight* pLight, f32 refDistance, f32 refBrightness, LightFalloff falloff) {
        if (refDistance < 0.0f || refBrightness <= 0.0f || refBrightness >= 1.0f) {
            falloff = LIGHT_FALLOFF_NONE;
        }
        f32 k1 = 0.0f;
        f32 k2 = 0.0f;
        switch (falloff) {
        case LIGHT_FALLOFF_GENTLE:
            k1 = (1.0f - refBrightness) / (refBrightness * refDistance);
            break;
        case LIGHT_FALLOFF_MEDIUM:
            k1 = 0.5f * (1.0f - refBrightness) / (refBrightness * refDistance);
            k2 = 0.5f * (1.0f - refBrightness) / (refBrightness * refDistance * refDistance);
            break;
        case LIGHT_FALLOFF_STEEP:
            k2 = (1.0f - refBrightness) / (refBrightness * refDistance * refDistance);
            break;
        default:
            break;
        }
        pLight->distance[0] = 1.0f;
        pLight->distance[1] = k1;
        pLight->distance[2] = k2;
    }
}  // namespace LightValues

namespace PassStates {
    PassState use(u8 src, u8 dst, bool depthTest, u8 depthFunc, bool depthWrite, u8 cull, bool colorWrite, u8 alphaWrite) {
        PassState state = plain();
        setBlend(state, src, dst);
        setDepth(state, depthTest, depthFunc, depthWrite);
        state.cull = cull;
        state.color_write = colorWrite ? 1 : 0;
        state.alpha_write = alphaWrite;
        return state;
    }

    PassState plain() {
        PassState state;
        memset(&state, 0, sizeof(state));
        state.blend_op = NEBULA_BLEND_REPLACE;
        state.blend_src = NEBULA_FACTOR_ONE;
        state.blend_dst = NEBULA_FACTOR_ZERO;
        state.depth_func = NEBULA_COMPARE_ALWAYS;
        state.cull = NEBULA_CULL_NONE;
        state.color_write = 1;
        state.alpha_write = 2;
        state.stencil_func = 0xFF;
        state.line_width = 1.0f;
        state.point_size = 1.0f;
        return state;
    }

    PassState fromWord(u32 state) {
        PassState out = plain();
        out.blend_op = static_cast< u8 >(state & 3);
        out.blend_src = static_cast< u8 >(state >> 2 & 15);
        out.blend_dst = static_cast< u8 >(state >> 6 & 15);
        out.depth_test = (state & 1u << 10) != 0 ? 1 : 0;
        out.depth_func = static_cast< u8 >(state >> 11 & 7);
        out.depth_write = (state & 1u << 14) != 0 ? 1 : 0;
        out.cull = static_cast< u8 >(state >> 15 & 3);
        out.color_write = (state & NEBULA_STATE_COLOR_WRITE) != 0 ? 1 : 0;
        out.alpha_write = (state & NEBULA_STATE_ALPHA_PASS) != 0 ? 2 : (state & NEBULA_STATE_ALPHA_WRITE) != 0 ? 1 : 0;
        out.pixel_shading = (state & NEBULA_STATE_PIXEL_SHADING) != 0;
        if ((state & NEBULA_STATE_STENCIL_OWN) != 0) {
            out.stencil_func = static_cast< u8 >(state >> 20 & 3);
            out.stencil_op = static_cast< u8 >((state >> 22 & 3) | (state >> 24 & 4));
        }
        return out;
    }

    void setDepth(PassState& rState, bool test, u8 func, bool write) {
        rState.depth_test = test ? 1 : 0;
        rState.depth_func = test ? func : static_cast< u8 >(NEBULA_COMPARE_ALWAYS);
        rState.depth_write = test && write ? 1 : 0;
    }

    void setBlend(PassState& rState, u8 src, u8 dst) {
        rState.blend_op = NEBULA_BLEND_ADD;
        rState.blend_src = src;
        rState.blend_dst = dst;
    }

    void setNoBlend(PassState& rState) {
        rState.blend_op = NEBULA_BLEND_REPLACE;
        rState.blend_src = NEBULA_FACTOR_ONE;
        rState.blend_dst = NEBULA_FACTOR_ZERO;
    }
}  // namespace PassStates

namespace {
    // The world step's bodies in the water until the next list takes them (Frame::setWaterContacts).
    NebulaWaterContact sWaterContacts[NEBULA_WATER_CONTACTS_MOST];
    u32 sWaterContactCount;
    // The stage's zones in its scenario (Frame::setZones), kept until the next call; the stamp moves at each.
    NebulaZoneLayers sZones[NEBULA_ZONES_MOST];
    u32 sZoneCount;
    u32 sScenario;
    u32 sZonesStamp;

    const NebulaHostServices* host() {
        return nebula_host();
    }

    // The host's heap, which a frame's list cannot do without: no memory stops the game, naming what it was for.
    void* heapRealloc(void* pData, size_t bytes, const char* pWhat) {
        void* const pNew = pData != nullptr || bytes == 0 ? host()->heap_realloc(host()->user, pData, bytes)
                                                          : host()->heap_alloc(host()->user, bytes);
        if (pNew == nullptr && bytes != 0) {
            NEBULA_PANIC("out of memory: %llu bytes for %s", static_cast< unsigned long long >(bytes), pWhat);
        }
        return pNew;
    }

    void heapFree(void* pData) {
        if (pData != nullptr) {
            host()->heap_free(host()->user, pData);
        }
    }

    // A frame's block of cSpanLeastBytes to cSpanMostBytes comes from the frame pages' addresses (spanTake) and goes back
    // to them (spanGive); a smaller or longer one from the heap. Where a block lies says which it came from.
    void* spanTake(u32 bytes, size_t* pGot);
    void spanGive(void* pData, size_t bytes);
    bool spanFits(size_t bytes);
    bool inPages(const void* pData);

    // A block of `oldBytes` (or none) made at least `bytes` long, its contents kept up to the shorter of the two, as
    // realloc; *pGot is its length, the whole of its class's addresses for a block from the pages.
    void* blockResize(void* pData, size_t oldBytes, size_t bytes, size_t* pGot, const char* pWhat) {
        const bool fromPages = inPages(pData);
        const bool toPages = spanFits(bytes);
        *pGot = bytes;
        if (!fromPages && !toPages) {
            return heapRealloc(pData, bytes, pWhat);
        }
        void* const pNew = toPages ? spanTake(static_cast< u32 >(bytes), pGot) : heapRealloc(nullptr, bytes, pWhat);
        if (pData != nullptr) {
            memcpy(pNew, pData, oldBytes < bytes ? oldBytes : bytes);
            if (fromPages) {
                spanGive(pData, oldBytes);
            } else {
                heapFree(pData);
            }
        }
        return pNew;
    }

    // A block blockResize gave, `bytes` (the length it gave, or any more than half of it) long.
    void blockFree(void* pData, size_t bytes) {
        if (inPages(pData)) {
            spanGive(pData, bytes);
        } else {
            heapFree(pData);
        }
    }

    // A list that grows by doubling. Its storage is a frame block (blockResize) unless cSpans is false: the pages' own free
    // lists, which grow while the pages are held.
    template < class T, bool cSpans = true >
    struct Grown {
        T* mData;
        u32 mCount;
        u32 mRoom;
        u32 mPeak;  // the most it held at a store's reset since its last trim (P-343)

        T& add() {
            if (mCount == mRoom) {
                reserve(mRoom != 0 ? mRoom * 2 : 256);
            }
            return mData[mCount++];
        }

        // `count` more entries in one run; the first is returned.
        T* addRun(u32 count) {
            if (mCount + count > mRoom) {
                u32 room = mRoom != 0 ? mRoom : 256;
                while (room < mCount + count) {
                    room *= 2;
                }
                reserve(room);
            }
            T* pFirst = mData + mCount;
            mCount += count;
            return pFirst;
        }

        void reserve(u32 room) {
            const size_t bytes = static_cast< size_t >(room) * sizeof(T);
            if (!cSpans) {
                mData = static_cast< T* >(heapRealloc(mData, bytes, "a frame's list"));
                mRoom = room;
                return;
            }
            size_t got;
            mData = static_cast< T* >(blockResize(mData, static_cast< size_t >(mRoom) * sizeof(T), bytes, &got, "a frame's list"));
            mRoom = static_cast< u32 >(got / sizeof(T));
        }

        void release() {
            if (cSpans) {
                blockFree(mData, static_cast< size_t >(mRoom) * sizeof(T));
            } else {
                heapFree(mData);
            }
            mData = nullptr;
            mCount = 0;
            mRoom = 0;
        }

        // P-343: what it holds is let go of (a store taken again: nothing reads its lists); what it held is noted first.
        void clear() {
            if (mCount > mPeak) {
                mPeak = mCount;
            }
            mCount = 0;
        }

        // P-343: its room back to what it needed since the last trim, when that is half of it or less: the smallest of 256
        // doubled that holds the most it held, nothing when it held nothing. Without it a store's lists keep the most any
        // one list ever needed: the renderer takes every store again within frames when it runs behind (six lists in
        // flight on Direct3D 12 on an Intel UHD 750, 390 stores with their chunk stores), so none goes idle and is let go
        // of, and in a long play on one stage each list reached its own peak (+54 MB in 40,000 frames). Empty only.
        void trim() {
            u32 room = 256;
            while (room < mPeak) {
                room *= 2;
            }
            if (mPeak == 0) {
                release();
            } else if (room * 2 <= mRoom) {
                release();
                reserve(room);
            }
            mPeak = 0;
        }
    };

    // A row of NEBULA_ITEM_INSTANCES draws' instances.
    typedef f32 InstanceRow[4];

    struct Page {
        Page* mNext;
        u32 mRoom;
        u32 mUsed;
        u32 mTouched;  // the frame (sFrame) of the last list that wrote in it
        u32 mBig;      // a page past cPageBytes: the frame of the last block it was made that long for
    };

    // A store's pages: the first small (most chunk stores hold a few joints' matrices), each next one twice the one before
    // up to cPageBytes, or a block's own length past that.
    const u32 cFirstPageBytes = 64u << 10;
    const u32 cPageBytes = 1u << 20;

    // P-343: what a store holds goes back to the host once no list has needed it for this many frames: the pages past the
    // last one a list wrote in, and a store the renderer let go of and nobody took again (the pool grows to its peak while
    // the renderer is held up: up to eight lists queued, each with its chunk stores). Five seconds at 60 a second.
    const u32 cIdleFrames = 300;
    u32 sFrame = 0;  // one more at every list begun (Frame::begin), on the game thread

    // P-343: a store's pages of up to cPageBytes in addresses of their own (the host's memory services, as the game's
    // arenas), not the host's heap. They come and go with the lists in flight, tens of MB within seconds, which in the heap
    // moved its size with what the renderer was doing and hid what the heap keeps. A page given back is decommitted and
    // its addresses kept for the next page of its size. A page past cPageBytes (one block's own length) stays the heap's.
    // Pages are taken by the writers of the category runs on the workers too (G3.6 part 2c-3): a spin, each holding short.
    // The stores' lists and rings come from the same addresses (blockResize), up to 16 MB: a store is let go of whole once
    // idle, with all its lists, and in the heap those moved it by tens of MB as stores came and went.
    // DUO1/F-034: their lists of 4 KB to 32 KB too. Those stayed in the heap, and a renderer holding more lists moved its
    // blocks in use by 50 MB (texts/7001, the heap's blocks by the stacks that made them). They are cut from runs of
    // cSmallRunBytes of one class, committed whole, since a system's page may be 16 KB; a piece given back stays committed for
    // the next block of its class, and a run goes back once all its pieces have (giveSmallRuns).
    const u32 cSpanLeastBytes = 4u << 10;
    const u32 cSpanMostBytes = 16u << 20;
    const u32 cPageClasses = 13;   // 4 KB, 8 KB, ... 16 MB
    const u32 cSmallClasses = 4;   // of them, the ones cut from runs: 4 KB to 32 KB
    const u32 cSmallRunBytes = 256u << 10;
    static_assert((cSpanLeastBytes << cSmallClasses) == cFirstPageBytes && (cSpanLeastBytes << (cPageClasses - 1)) == cSpanMostBytes,
                  "the small classes end where a store's first page begins, the classes at the longest block");
    const u64 cPageSpan = 1ull << 36;  // 64 GB of addresses, reserved at the first page
    bool sPagesLocked = false;
    u8* sPageBase = nullptr;
    u64 sPageUsed = 0;  // of the span, the addresses a page has had
    Grown< u8*, false > sPagesFree[cPageClasses];  // a small class's stay committed
    Grown< u8*, false > sRunsFree;                 // small runs given back, decommitted
    u64 sSmallCommitted = 0;                       // in runs, whether their pieces are used or free

    struct PagesHeld {
        PagesHeld() {
            while (__atomic_exchange_n(&sPagesLocked, true, __ATOMIC_ACQUIRE)) {
                while (__atomic_load_n(&sPagesLocked, __ATOMIC_RELAXED)) {
                }
            }
        }
        ~PagesHeld() {
            __atomic_store_n(&sPagesLocked, false, __ATOMIC_RELEASE);
        }
    };

    // The class of a block of `bytes` (at most cSpanMostBytes): the smallest of cSpanLeastBytes doubled that holds it.
    u32 pageClass(u32 bytes, u32* pRoom) {
        u32 k = 0;
        u32 room = cSpanLeastBytes;
        while (room < bytes) {
            room *= 2;
            k++;
        }
        *pRoom = room;
        return k;
    }

    bool spanFits(size_t bytes) {
        return bytes >= cSpanLeastBytes && bytes <= cSpanMostBytes;
    }

    // Set once, at the first page, before any block from the pages exists: a thread holding one reads it set.
    bool inPages(const void* pData) {
        const u8* const pBase = __atomic_load_n(&sPageBase, __ATOMIC_ACQUIRE);
        const u8* const p = static_cast< const u8* >(pData);
        return pBase != nullptr && p >= pBase && p < pBase + cPageSpan;
    }

    // `bytes` more of the span's addresses, the span reserved at the first. Pages held.
    u8* spanMore(u32 bytes) {
        if (sPageBase == nullptr) {
            u8* const pBase = static_cast< u8* >(host()->memory_reserve(host()->user, cPageSpan));
            if (pBase == nullptr) {
                NEBULA_PANIC("no addresses left for a frame's memory");
            }
            __atomic_store_n(&sPageBase, pBase, __ATOMIC_RELEASE);
#ifdef NEBULA_FRAME_PAGES_LSAN
            __lsan_register_root_region(sPageBase, cPageSpan);
#endif
        }
        if (sPageUsed + bytes > cPageSpan) {
            NEBULA_PANIC("a frame's memory used all of its %llu bytes of addresses", static_cast< unsigned long long >(cPageSpan));
        }
        u8* const pMore = sPageBase + sPageUsed;
        sPageUsed += bytes;
        return pMore;
    }

    // A small run's addresses, at a whole number of runs from the span's start (giveSmallRuns tells a piece's run by it); the
    // 64 KB blocks passed over are free ones of their class. Pages held.
    u8* runMore() {
        if (sRunsFree.mCount != 0) {
            return sRunsFree.mData[--sRunsFree.mCount];
        }
        while (sPageUsed % cSmallRunBytes != 0) {
            u8* const pPassed = spanMore(cFirstPageBytes);
            sPagesFree[cSmallClasses].add() = pPassed;
        }
        return spanMore(cSmallRunBytes);
    }

    void spanCommit(u8* pData, u32 bytes) {
        if (!host()->memory_commit(host()->user, pData, bytes)) {
            NEBULA_PANIC("out of memory: %u bytes for a frame's memory", static_cast< unsigned >(bytes));
        }
    }

    // Addresses of the class that holds `bytes` (at most cSpanMostBytes), committed; their length in *pRoom.
    u8* spanTakeRoom(u32 bytes, u32* pRoom) {
        u32 room;
        const u32 k = pageClass(bytes, &room);
        const bool small = k < cSmallClasses;
        u8* pPage;
        *pRoom = room;
        {
            const PagesHeld held;
            if (sPagesFree[k].mCount != 0) {
                pPage = sPagesFree[k].mData[--sPagesFree[k].mCount];
                if (small) {
                    return pPage;
                }
            } else if (!small) {
                pPage = spanMore(room);
            } else {
                pPage = runMore();
            }
        }
        if (!small) {
            spanCommit(pPage, room);
            return pPage;
        }
        spanCommit(pPage, cSmallRunBytes);
        const PagesHeld held;
        sSmallCommitted += cSmallRunBytes;
        const u32 rest = cSmallRunBytes / room - 1;
        u8** const ppRest = sPagesFree[k].addRun(rest);
        for (u32 i = 0; i < rest; i++) {
            ppRest[i] = pPage + static_cast< size_t >(rest - i) * room;  // the lowest is taken next
        }
        return pPage;
    }

    void* spanTake(u32 bytes, size_t* pGot) {
        u32 room;
        u8* const pData = spanTakeRoom(bytes, &room);
        *pGot = room;
        return pData;
    }

    // Addresses spanTake gave, `bytes` (more than half of their class) long: kept for the next block of their class,
    // decommitted unless they are a piece of a small run.
    void spanGive(void* pData, size_t bytes) {
        u32 room;
        const u32 k = pageClass(static_cast< u32 >(bytes), &room);
        if (k >= cSmallClasses) {
            host()->memory_decommit(host()->user, pData, room);
        }
        const PagesHeld held;
        sPagesFree[k].add() = static_cast< u8* >(pData);
    }

    // The small runs none of whose pieces is used go back to the host, their addresses kept for the next run of any small
    // class; what stays free is sorted, the lowest taken first, so the highest runs empty. One run of a class is left to it.
    void giveSmallRuns() {
        for (u32 k = 0; k < cSmallClasses; k++) {
            const u32 pieces = cSmallRunBytes / (cSpanLeastBytes << k);
            const PagesHeld held;
            Grown< u8*, false >& rFree = sPagesFree[k];
            if (rFree.mCount <= pieces) {
                continue;
            }
            std::sort(rFree.mData, rFree.mData + rFree.mCount, [](const u8* pA, const u8* pB) { return pA > pB; });
            const auto runOf = [](const u8* p) { return static_cast< u64 >(p - sPageBase) / cSmallRunBytes; };
            u32 kept = 0;
            u32 left = rFree.mCount;  // free pieces still held, so one whole run's worth stays
            for (u32 i = 0; i < rFree.mCount;) {
                u32 end = i + 1;
                while (end < rFree.mCount && runOf(rFree.mData[end]) == runOf(rFree.mData[i])) {
                    end++;
                }
                if (end - i == pieces && left > pieces) {
                    u8* const pRun = rFree.mData[end - 1];
                    host()->memory_decommit(host()->user, pRun, cSmallRunBytes);
                    sSmallCommitted -= cSmallRunBytes;
                    sRunsFree.add() = pRun;
                    left -= pieces;
                } else {
                    for (u32 n = i; n < end; n++) {
                        rFree.mData[kept++] = rFree.mData[n];
                    }
                }
                i = end;
            }
            rFree.mCount = kept;
        }
    }

    // A page of at least `bytes`, its length in *pRoom.
    Page* takePage(u32 bytes, u32* pRoom) {
        if (bytes > cPageBytes) {
            *pRoom = bytes;
            return static_cast< Page* >(heapRealloc(nullptr, bytes, "a frame's memory"));
        }
        return reinterpret_cast< Page* >(spanTakeRoom(bytes, pRoom));
    }

    void givePage(Page* pPage) {
        if (pPage->mRoom > cPageBytes) {
            heapFree(pPage);
            return;
        }
        spanGive(pPage, pPage->mRoom);
    }

    // The offset in the page of its next free byte aligned to `align` (a power of two): aligned by address, as a page is
    // only as aligned as the host's heap.
    u32 alignedOffset(const Page* pPage, u32 align) {
        const uintptr_t start = reinterpret_cast< uintptr_t >(pPage);
        const uintptr_t next = (start + pPage->mUsed + (align - 1)) & ~static_cast< uintptr_t >(align - 1);
        return static_cast< u32 >(next - start);
    }

    // A frame's list and everything it points to. The renderer holds on to two or three at a time; a list it let go is
    // written again, and when none is free there is one more.
    // A set the list holds, by what it holds (Frame::currentLightSet).
    struct ListedLightSet {
        u32 mHash;
        u32 mCamera;  // camera_plus_one
        u32 mCount;
        u32 mStampsFirst;
        u32 mSet;
    };

    struct Store;
    // How a stretch of one writer's records (the main writer's between two chunks, or a chunk) leaves the draw pass open
    // before it: closed, a draw pass of its own open, or as it found it (it opened and closed nothing).
    enum : u8 { cEndsClosed = 0, cEndsOpen = 1, cEndsThrough = 2 };

    // NebulaFramePass.reserved: a pass that marks a layer drawn twice (Frame::layerBegin).
    enum : u8 { cLayerBegin = 1, cLayerEnd = 2, cLayerAgain = 3 };

    // Where a chunk's records go in the list that holds it (G3.6 part 2c): its store, the main store's pass, item and
    // category-run counts when it began, how the main writer's stretch before it ends, and how the chunk ends.
    struct ChunkMark {
        Store* mStore;
        u32 mPassAt;
        u32 mItemAt;
        u32 mCategoryAt;
        u8 mMainEnds;
        u8 mChunkEnds;
    };

    struct Store {
        NebulaFrameList mList;
        Store* mNext;
        Grown< NebulaFramePass > mPasses;
        Grown< NebulaFrameItem > mItems;
        Grown< NebulaFrameView > mViews;
        Grown< Frame::View > mViewRecords;  // the game's record of each of mViews
        Grown< NebulaFrameCamera > mCameras;
        Grown< NebulaFrameBlock > mBlocks;
        Grown< NebulaFrameLightSet > mLightSets;
        Grown< NebulaFrameLight > mLights;
        Grown< u32 > mLightFollow;
        // Each set by what it holds: its camera and its lights' stamps (a run of mSetStamps), found by their hash.
        Grown< ListedLightSet > mListedSets;
        Grown< u32 > mSetStamps;
        Grown< u32 > mCategories;  // pairs: the first item of a run of draws, and the category they are drawn as
        Grown< NebulaFrameConstants > mConstants;
        Grown< u32 > mRingIndices;
        Grown< InstanceRow > mInstanceRows;
        Grown< NebulaCall > mNativeCalls;
        Grown< NebulaFrameMove > mMoves;
        Grown< u32 > mPassKeys;  // every pass's keys (passKeys)
        Grown< NebulaSurfaceDecal > mSurfaceDecals;  // the step's prints on the surfaces (addSurfaceDecal)
        NebulaWaterContact mWaterContacts[NEBULA_WATER_CONTACTS_MOST];  // the bodies in the water (WaterContacts::take)
        NebulaZoneLayers mZones[NEBULA_ZONES_MOST];  // the stage's zones (setZones), copied as the contacts are
        Grown< NebulaFrameSortEntry > mSortEntries;
        Grown< NebulaFrameSortRun > mSortRuns;
        // Step 3's new path (FRAME-MODEL 2.11): the instances' sources written, the values' rows, the ambient pairs.
        Grown< NebulaFrameSource > mSources;
        Grown< InstanceRow > mSourceValues;
        Grown< InstanceRow > mAmbients;
        // G3.6 part 2c (the switch's group `chunks`): the draw passes that continue the pass before them in the joined
        // list when a draw pass is open there (each writer's first draw pass after a chunk's edge: whether one is open is
        // known at the join), by this store's numbers, ascending; the chunks recorded
        // by their own writers while this list was written, in order, each at its mark; the chunk stores this list holds
        // (their memory is the list's until it is released); the join's spare arrays.
        Grown< u32 > mContinued;
        Grown< ChunkMark > mMarks;
        Store* mChunks;
        Store* mNextChunk;
        Grown< NebulaFramePass > mJoinPasses;
        Grown< NebulaFrameItem > mJoinItems;
        Grown< u32 > mJoinCategories;
        Grown< u32 > mJoinCameras;
        Grown< NebulaFrameSortRun > mJoinRuns;
        u32 mId;  // the list it is being written as (Frame::listId)
        u8* mRingVertices;
        u32 mRingBytes;
        u32 mRingRoom;
        u32 mRingPeak;  // the most of the ring a list wrote since its last trim (P-343)
        Page* mFirstPage;
        Page* mPage;
        u32 mFrame;      // the frame (sFrame) it was last taken for writing
        u32 mTrimFrame;  // the frame its lists and ring were last trimmed (P-343)
        u32 mOutput;     // svc.display: 1 + the output the list is a picture of; 0: the step's own
    };

    // svc.display: 1 + the output of the list being written (Frame::displayBegin to displayEnd), 0 otherwise.
    u32 sWritingOutput = 0;

    Store* sStores;
    u32 sNumber;
    std::atomic< u32 > sListIds{0};  // the last list id given (Frame::listId): one more at every store taken for writing

    bool sPixelLit;
    bool sEffectLight;
    // The switch's setting of the list being written (FRAME-MODEL 2.7.3).
    RenderPath::Setting sPaths;

    std::atomic< u32 > sLightRecordStamp{0};  // the last light record stamp given
    std::atomic< u32 > sNextSlot{1};

    // What one writer of a list holds while it writes (G3.6, FRAME-MODEL 2.17). The session's tables (the stores, the
    // pipelines, the texture tables, the site pipelines) and the counters every list shares (sNumber, sNextSlot,
    // sLightRecordStamp) are no writer's. The ids, slots and stamps are atomic: any writer may take one.
    struct Recorder {
        Store* mCurrent;
        s32 mOpenDraw = -1;
        // The next draw pass a draw opens continues the pass before it in the joined list (a draw pass was open where a
        // chunk started or ended, G3.6 part 2c); anything else that closes the open draw ends it.
        bool mSeam = false;
        u32 mSortRun = NEBULA_NONE32;  // the sort run being written (sortBegin to sortEnd)

        // The view draws take now (P-254): its record (initDefaults sets the first), and its id once the list holds it.
        Frame::View mView;
        bool mViewListed = false;
        u32 mViewIndex;
        // The move views are listed with now (Frame::moveBegin): 1 + its index in the list's moves, 0 none.
        u32 mMove = 0;
        // Frame::window: the part of the screen the frame's views are listed inside.
        f32 mWindow[4];
        bool mWindowed = false;

        // The lights now: each number's record as a draw last took it, and its stamp (0: none), as many as the game has
        // used (the highest number, plus one); the words saying which follow the camera. A light set of the list holds
        // these.
        Grown< NebulaFrameLight > mLights;
        Grown< u32 > mLightStamps;
        Grown< u32 > mLightFollow;
        u32 mLightsCamera = 0;
        bool mLightsDirty = true;
        bool mLightsSet = false;
        u32 mLightSet = NEBULA_NONE32;
        // The lights' ambient pair now (black to begin with), and its pair in the list being written (none: list it
        // again).
        f32 mAmbient[2][4];
        u32 mAmbientPair = NEBULA_NONE32;
        // The lights at a scene draw's start (startLights).
        Frame::LightRecord mStartLight;

        // The pass's own decisions.
        bool mPassAlpha = false;
        u8 mPassStencilTest = NEBULA_STENCIL_OFF;
        u8 mPassStencilOp = NEBULA_STENCIL_KEEP;

        u32 mTarget;
        u8 mLayer = NEBULA_LAYER_SCREEN;
        u8 mMainLayer = NEBULA_LAYER_SCREEN;
        u8 mPhase = 0xFF;

        u32 mSlot;
        u32 mGeneration;
        u32 mPart;
        u32 mCuts;
        u32 mWorldSteps = 0;
        u32 mSceneCamera = NEBULA_NONE32;
        u32 mSceneView = NEBULA_NONE32;
        u32 mSceneBegin = NEBULA_NONE32;  // the list's SCENE_BEGIN pass

        // The drawers' own states (Frame::local) by their kinds; null: not made yet.
        void* mLocals[Frame::Local_Kinds] = {};
        // The layout inputs of a pipeline being made (Frame::layoutRoom).
        MR::GrowBuffer< NebulaLayoutInput > mLayoutRooms[Frame::cLayoutRooms] = {};
    };

    // The game thread's writer of lists (the main writer).
    Recorder sMainRecorder;
    thread_local Recorder* sRecorder = &sMainRecorder;  // the writer this thread's calls go to (G3.6 part 2c-3)

    Recorder& rec() {
        return *sRecorder;
    }

    // Each pipeline's state word by its id (registerPipeline); each texture table that names a target by its id: 1 + the
    // first of its targets in sTableTargets, which end at a 0 (textureTable). For the session, as the host's ids are.
    Grown< u32 > sPipelineStates;
    Grown< u32 > sTableFirst;
    Grown< u32 > sTableTargets;

    // `key` among the keys from `first` on, once.
    void addKey(Grown< u32 >& rKeys, u32 first, u32 key) {
        for (u32 i = first; i < rKeys.mCount; i++) {
            if (rKeys.mData[i] == key) {
                return;
            }
        }
        rKeys.add() = key;
    }

    // State word bits (nebula_model.h NEBULA_STATE_DEPTH, NEBULA_STATE_STENCIL).
    bool testsDepth(u32 state) {
        return (state & (1u << 10)) != 0 && ((state >> 11) & 7u) != 7u;
    }
    bool writesDepth(u32 state) {
        return (state & (1u << 14)) != 0;
    }
    bool usesStencil(u32 state) {
        return ((state >> 20) & 3u) != 0;
    }
    bool writesStencil(u32 state) {
        return ((state >> 22) & 3u) != 0 || (state & NEBULA_STATE_STENCIL_VOLUME) != 0;
    }

    // Each pass's reads, then its writes, into the list's keys (nebula_frame_list.h: the rule the host derives the same by,
    // walk_plan.h derive_pass_keys).
    void passKeys(Store* pStore) {
        Grown< u32 >& rKeys = pStore->mPassKeys;
        for (u32 p = 0; p < pStore->mPasses.mCount; p++) {
            NebulaFramePass& rPass = pStore->mPasses.mData[p];
            const bool frame = rPass.target == 0;
            const u32 colour = frame ? static_cast< u32 >(NEBULA_KEY_FRAME_COLOR) : rPass.target;
            const u32 first = rKeys.mCount;
            u32 writes[6];
            u32 writeCount = 0;
            const auto write = [&](u32 key) {
                for (u32 i = 0; i < writeCount; i++) {
                    if (writes[i] == key) {
                        return;
                    }
                }
                writes[writeCount++] = key;
            };
            switch (rPass.kind) {
            case NEBULA_PASS_DRAW: {
                if (rPass.over_frame_texture != 0) {
                    addKey(rKeys, first, NEBULA_KEY_FRAME_COLOR);
                }
                if (rPass.over_frame_depth != 0) {
                    addKey(rKeys, first, NEBULA_KEY_FRAME_DEPTH);
                }
                write(colour);
                if (rPass.over_frame_texture != 0) {
                    write(rPass.over_frame_texture);
                }
                if (rPass.over_frame_depth != 0) {
                    write(rPass.over_frame_depth);
                }
                const u32 end = rPass.first_item + rPass.item_count;
                for (u32 i = rPass.first_item; i < end; i++) {
                    const NebulaFrameItem& rItem = pStore->mItems.mData[i];
                    if (rItem.textures < sTableFirst.mCount && sTableFirst.mData[rItem.textures] != 0) {
                        for (u32 t = sTableFirst.mData[rItem.textures] - 1; sTableTargets.mData[t] != 0; t++) {
                            addKey(rKeys, first, sTableTargets.mData[t]);
                        }
                    }
                    if (!frame) {
                        continue;
                    }
                    const u32 state = rItem.pipeline < sPipelineStates.mCount ? sPipelineStates.mData[rItem.pipeline] : 0;
                    if (testsDepth(state)) {
                        addKey(rKeys, first, NEBULA_KEY_FRAME_DEPTH);
                    }
                    if (usesStencil(state)) {
                        addKey(rKeys, first, NEBULA_KEY_FRAME_STENCIL);
                    }
                    if (writesDepth(state)) {
                        write(NEBULA_KEY_FRAME_DEPTH);
                    }
                    if (writesStencil(state)) {
                        write(NEBULA_KEY_FRAME_STENCIL);
                    }
                }
                break;
            }
            case NEBULA_PASS_CLEAR:
                if ((rPass.clear_channels & NEBULA_CLEAR_COLOR) != 0) {
                    write(colour);
                }
                if ((rPass.clear_channels & NEBULA_CLEAR_DEPTH) != 0 && frame) {
                    write(NEBULA_KEY_FRAME_DEPTH);
                }
                if ((rPass.clear_channels & (NEBULA_CLEAR_DEPTH | NEBULA_CLEAR_STENCIL)) != 0 && frame) {
                    write(NEBULA_KEY_FRAME_STENCIL);
                }
                break;
            case NEBULA_PASS_COPY_FRAME:
                addKey(rKeys, first, NEBULA_KEY_FRAME_COLOR);
                write(rPass.target);
                break;
            case NEBULA_PASS_COPY_DEPTH:
                addKey(rKeys, first, NEBULA_KEY_FRAME_DEPTH);
                write(rPass.target);
                break;
            case NEBULA_PASS_TAKE_FRAME:
                addKey(rKeys, first, NEBULA_KEY_FRAME_COLOR);
                write(rPass.target);
                write(NEBULA_KEY_FRAME_COLOR);
                break;
            case NEBULA_PASS_OPAQUE_END:
                addKey(rKeys, first, NEBULA_KEY_FRAME_DEPTH);
                break;
            case NEBULA_PASS_SCENE_END:
            case NEBULA_PASS_POST:
                addKey(rKeys, first, NEBULA_KEY_FRAME_COLOR);
                addKey(rKeys, first, NEBULA_KEY_FRAME_DEPTH);
                write(NEBULA_KEY_FRAME_COLOR);
                break;
            case NEBULA_PASS_BLOOM_HOLD:
            case NEBULA_PASS_BLOOM_NORMAL:
            case NEBULA_PASS_BLOOM_SIMPLE:
                addKey(rKeys, first, NEBULA_KEY_FRAME_COLOR);
                write(NEBULA_KEY_FRAME_COLOR);
                break;
            case NEBULA_PASS_SHOW:
                addKey(rKeys, first, NEBULA_KEY_FRAME_COLOR);
                break;
            case NEBULA_PASS_NATIVE:
                for (u32 key = NEBULA_KEY_FRAME_COLOR; key <= NEBULA_KEY_FRAME_STENCIL; key++) {
                    addKey(rKeys, first, key);
                    write(key);
                }
                break;
            default:
                break;
            }
            rPass.first_key = first;
            rPass.read_count = static_cast< u16 >(rKeys.mCount - first);
            rPass.write_count = static_cast< u16 >(writeCount);
            if (writeCount != 0) {
                memcpy(rKeys.addRun(writeCount), writes, writeCount * sizeof(u32));
            }
        }
    }

    void resetStore(Store* pStore) {
        pStore->mPasses.clear();
        pStore->mItems.clear();
        pStore->mViews.clear();
        pStore->mViewRecords.clear();
        pStore->mCameras.clear();
        pStore->mBlocks.clear();
        pStore->mLightSets.clear();
        pStore->mLights.clear();
        pStore->mLightFollow.clear();
        pStore->mListedSets.clear();
        pStore->mSetStamps.clear();
        pStore->mCategories.clear();
        pStore->mConstants.clear();
        pStore->mRingIndices.clear();
        pStore->mInstanceRows.clear();
        pStore->mNativeCalls.clear();
        pStore->mMoves.clear();
        pStore->mPassKeys.clear();
        pStore->mSurfaceDecals.clear();
        pStore->mSortEntries.clear();
        pStore->mSortRuns.clear();
        pStore->mSources.clear();
        pStore->mSourceValues.clear();
        pStore->mAmbients.clear();
        pStore->mContinued.clear();
        pStore->mMarks.clear();
        pStore->mJoinPasses.clear();
        pStore->mJoinItems.clear();
        pStore->mJoinCategories.clear();
        pStore->mJoinCameras.clear();
        pStore->mJoinRuns.clear();
        for (Store* p = pStore->mChunks; p != nullptr; p = p->mNextChunk) {
            nebula_frame_list_release(&p->mList);
        }
        pStore->mChunks = nullptr;
        if (pStore->mRingBytes > pStore->mRingPeak) {
            pStore->mRingPeak = pStore->mRingBytes;
        }
        pStore->mRingBytes = 0;
        // P-343: every cIdleFrames, the lists and the ring back to the most they needed since (Grown::trim).
        if (sFrame - pStore->mTrimFrame > cIdleFrames) {
            pStore->mTrimFrame = sFrame;
            pStore->mPasses.trim();
            pStore->mItems.trim();
            pStore->mViews.trim();
            pStore->mViewRecords.trim();
            pStore->mCameras.trim();
            pStore->mBlocks.trim();
            pStore->mLightSets.trim();
            pStore->mLights.trim();
            pStore->mLightFollow.trim();
            pStore->mListedSets.trim();
            pStore->mSetStamps.trim();
            pStore->mCategories.trim();
            pStore->mConstants.trim();
            pStore->mRingIndices.trim();
            pStore->mInstanceRows.trim();
            pStore->mNativeCalls.trim();
            pStore->mMoves.trim();
            pStore->mPassKeys.trim();
            pStore->mSurfaceDecals.trim();
            pStore->mSortEntries.trim();
            pStore->mSortRuns.trim();
            pStore->mSources.trim();
            pStore->mSourceValues.trim();
            pStore->mAmbients.trim();
            pStore->mContinued.trim();
            pStore->mMarks.trim();
            pStore->mJoinPasses.trim();
            pStore->mJoinItems.trim();
            pStore->mJoinCategories.trim();
            pStore->mJoinCameras.trim();
            pStore->mJoinRuns.trim();
            u32 ringRoom = cFirstPageBytes;
            while (ringRoom < pStore->mRingPeak) {
                ringRoom *= 2;
            }
            if (pStore->mRingPeak == 0 || ringRoom * 2 <= pStore->mRingRoom) {
                blockFree(pStore->mRingVertices, pStore->mRingRoom);
                pStore->mRingVertices = nullptr;
                pStore->mRingRoom = 0;
                if (pStore->mRingPeak != 0) {
                    size_t got;
                    pStore->mRingVertices = static_cast< u8* >(blockResize(nullptr, 0, ringRoom, &got, "a frame's ring"));
                    pStore->mRingRoom = static_cast< u32 >(got);
                }
            }
            pStore->mRingPeak = 0;
        }
        // A list writes its pages in order from the first, so the ones no list wrote in for cIdleFrames are the chain's
        // end: they go back to the host (P-343).
        // A page made longer than cPageBytes for one block goes back too once no block that long came for cIdleFrames,
        // though shorter ones were written in it.
        Page** ppLink = &pStore->mFirstPage;
        while (*ppLink != nullptr && sFrame - (*ppLink)->mTouched <= cIdleFrames) {
            Page* const p = *ppLink;
            if (p->mRoom > cPageBytes && sFrame - p->mBig > cIdleFrames) {
                *ppLink = p->mNext;
                givePage(p);
                continue;
            }
            p->mUsed = sizeof(Page);
            ppLink = &p->mNext;
        }
        for (Page* p = *ppLink; p != nullptr;) {
            Page* const pNext = p->mNext;
            givePage(p);
            p = pNext;
        }
        *ppLink = nullptr;
        pStore->mPage = pStore->mFirstPage;
        memset(&pStore->mList, 0, sizeof(pStore->mList));
    }

    // Everything a store holds back to the host, its chunk stores let go of (free for any list to take). Only a store the
    // renderer let go of: nothing reads its memory.
    void freeStore(Store* pStore) {
        for (Store* p = pStore->mChunks; p != nullptr; p = p->mNextChunk) {
            nebula_frame_list_release(&p->mList);
        }
        pStore->mPasses.release();
        pStore->mItems.release();
        pStore->mViews.release();
        pStore->mViewRecords.release();
        pStore->mCameras.release();
        pStore->mBlocks.release();
        pStore->mLightSets.release();
        pStore->mLights.release();
        pStore->mLightFollow.release();
        pStore->mListedSets.release();
        pStore->mSetStamps.release();
        pStore->mCategories.release();
        pStore->mConstants.release();
        pStore->mRingIndices.release();
        pStore->mInstanceRows.release();
        pStore->mNativeCalls.release();
        pStore->mMoves.release();
        pStore->mPassKeys.release();
        pStore->mSurfaceDecals.release();
        pStore->mSortEntries.release();
        pStore->mSortRuns.release();
        pStore->mSources.release();
        pStore->mSourceValues.release();
        pStore->mAmbients.release();
        pStore->mContinued.release();
        pStore->mMarks.release();
        pStore->mJoinPasses.release();
        pStore->mJoinItems.release();
        pStore->mJoinCategories.release();
        pStore->mJoinCameras.release();
        pStore->mJoinRuns.release();
        blockFree(pStore->mRingVertices, pStore->mRingRoom);
        for (Page* p = pStore->mFirstPage; p != nullptr;) {
            Page* const pNext = p->mNext;
            givePage(p);
            p = pNext;
        }
        heapFree(pStore);
    }

    // P-343: the stores the renderer let go of and no list took for cIdleFrames go back to the host. A main store's chunk
    // stores are let go of with it and follow once they too have been idle that long. At each list begun.
    void freeIdleStores() {
        if (sFrame % cIdleFrames == 0) {
            giveSmallRuns();
        }
        for (Store** ppLink = &sStores; *ppLink != nullptr;) {
            Store* const p = *ppLink;
            if (nebula_frame_list_released(&p->mList) != 0 && sFrame - p->mFrame > cIdleFrames) {
                *ppLink = p->mNext;
                freeStore(p);
            } else {
                ppLink = &p->mNext;
            }
        }
    }

    // P-343: with --diagnostics scene-loads, every cReportFrames lists begun: the stores (taken by the renderer or let go
    // of, main or chunk), the frame pages' addresses (had, free for reuse, so committed), the stores' pages and rings,
    // and their lists by field: over a long play on one stage, which of them grows.
    const u32 cReportFrames = 3600;
    const char* const cStoreLists[] = {
        "mPasses",
        "mItems",
        "mViews",
        "mViewRecords",
        "mCameras",
        "mBlocks",
        "mLightSets",
        "mLights",
        "mLightFollow",
        "mListedSets",
        "mSetStamps",
        "mCategories",
        "mConstants",
        "mRingIndices",
        "mInstanceRows",
        "mNativeCalls",
        "mMoves",
        "mPassKeys",
        "mSortEntries",
        "mSortRuns",
        "mSources",
        "mSourceValues",
        "mAmbients",
        "mContinued",
        "mMarks",
        "mJoinPasses",
        "mJoinItems",
        "mJoinCategories",
        "mJoinCameras",
        "mJoinRuns",
        "mSurfaceDecals",
    };
    const u32 cStoreListCount = sizeof(cStoreLists) / sizeof(cStoreLists[0]);

    template < typename T >
    u64 roomBytes(const Grown< T >& rList) {
        return static_cast< u64 >(rList.mRoom) * sizeof(T);
    }

    void logFramePages() {
        if (sFrame % cReportFrames != 0 || host()->option(host()->user, NEBULA_OPTION_DIAGNOSE_SCENE_LOADS) == 0) {
            return;
        }
        u32 stores = 0, released = 0, chunks = 0, oldest = 0;
        u64 pageBytes = 0, ringBytes = 0, pages = 0;
        u64 sum[cStoreListCount] = {};
        for (Store* p = sStores; p != nullptr; p = p->mNext) {
            stores++;
            if (nebula_frame_list_released(&p->mList) != 0) {
                released++;
            }
            for (Store* c = p->mChunks; c != nullptr; c = c->mNextChunk) {
                chunks++;
            }
            if (sFrame - p->mFrame > oldest) {
                oldest = sFrame - p->mFrame;
            }
            for (Page* q = p->mFirstPage; q != nullptr; q = q->mNext) {
                pages++;
                pageBytes += q->mRoom;
            }
            ringBytes += p->mRingRoom;
                sum[0] += roomBytes(p->mPasses);
                sum[1] += roomBytes(p->mItems);
                sum[2] += roomBytes(p->mViews);
                sum[3] += roomBytes(p->mViewRecords);
                sum[4] += roomBytes(p->mCameras);
                sum[5] += roomBytes(p->mBlocks);
                sum[6] += roomBytes(p->mLightSets);
                sum[7] += roomBytes(p->mLights);
                sum[8] += roomBytes(p->mLightFollow);
                sum[9] += roomBytes(p->mListedSets);
                sum[10] += roomBytes(p->mSetStamps);
                sum[11] += roomBytes(p->mCategories);
                sum[12] += roomBytes(p->mConstants);
                sum[13] += roomBytes(p->mRingIndices);
                sum[14] += roomBytes(p->mInstanceRows);
                sum[15] += roomBytes(p->mNativeCalls);
                sum[16] += roomBytes(p->mMoves);
                sum[17] += roomBytes(p->mPassKeys);
                sum[18] += roomBytes(p->mSortEntries);
                sum[19] += roomBytes(p->mSortRuns);
                sum[20] += roomBytes(p->mSources);
                sum[21] += roomBytes(p->mSourceValues);
                sum[22] += roomBytes(p->mAmbients);
                sum[23] += roomBytes(p->mContinued);
                sum[24] += roomBytes(p->mMarks);
                sum[25] += roomBytes(p->mJoinPasses);
                sum[26] += roomBytes(p->mJoinItems);
                sum[27] += roomBytes(p->mJoinCategories);
                sum[28] += roomBytes(p->mJoinCameras);
                sum[29] += roomBytes(p->mJoinRuns);
                sum[30] += roomBytes(p->mSurfaceDecals);
        }
        u64 freeBytes = 0, smallFree = 0, small = 0;  // free addresses, and what of the small runs' pieces is free
        u32 freeCount = 0;
        {
            const PagesHeld held;
            for (u32 k = 0; k < cPageClasses; k++) {
                const u64 bytes = static_cast< u64 >(sPagesFree[k].mCount) * (static_cast< u64 >(cSpanLeastBytes) << k);
                freeCount += sPagesFree[k].mCount;
                (k < cSmallClasses ? smallFree : freeBytes) += bytes;
            }
            freeBytes += static_cast< u64 >(sRunsFree.mCount) * cSmallRunBytes;
            small = sSmallCommitted;
        }
        const MR::FormattedName line(
                   "[frame-pages] frame %u: stores %u (released %u, chunks held %u, the longest untaken %u frames); pages %llu, "
                   "%llu KB; rings %llu KB; span had %llu KB, free %llu KB in %u, committed %llu KB; small %llu KB, free %llu KB",
                   sFrame, stores, released, chunks, oldest, static_cast< unsigned long long >(pages),
                   static_cast< unsigned long long >(pageBytes >> 10), static_cast< unsigned long long >(ringBytes >> 10),
                   static_cast< unsigned long long >(sPageUsed >> 10), static_cast< unsigned long long >(freeBytes >> 10), freeCount,
                   static_cast< unsigned long long >((sPageUsed - freeBytes) >> 10), static_cast< unsigned long long >(small >> 10),
                   static_cast< unsigned long long >(smallFree >> 10));
        host()->log(host()->user, line.c_str());
        for (u32 i = 0; i < cStoreListCount; i++) {
            if (sum[i] >= (64u << 10)) {
                const MR::FormattedName list("[frame-pages] list %s %llu KB", cStoreLists[i], static_cast< unsigned long long >(sum[i] >> 10));
                host()->log(host()->user, list.c_str());
            }
        }
    }

    Store* store() {
        Recorder& R = rec();
        if (R.mCurrent != nullptr) {
            return R.mCurrent;
        }
        Store* pFree = nullptr;
        for (Store* p = sStores; p != nullptr; p = p->mNext) {
            if (nebula_frame_list_released(&p->mList) != 0) {
                pFree = p;
                break;
            }
        }
        if (pFree == nullptr) {
            pFree = static_cast< Store* >(heapRealloc(nullptr, sizeof(Store), "a frame's list"));
            memset(pFree, 0, sizeof(Store));
            pFree->mNext = sStores;
            sStores = pFree;
        }
        resetStore(pFree);
        pFree->mFrame = sFrame;
        pFree->mId = ++sListIds;
        pFree->mOutput = sWritingOutput;
        R.mCurrent = pFree;
        R.mOpenDraw = -1;
        R.mSortRun = NEBULA_NONE32;
        R.mViewListed = false;
        R.mMove = 0;
        R.mWindowed = false;
        R.mLightsDirty = true;
        R.mLightSet = NEBULA_NONE32;
        R.mAmbientPair = NEBULA_NONE32;
        R.mSceneBegin = NEBULA_NONE32;
        R.mSceneCamera = NEBULA_NONE32;
        R.mSceneView = NEBULA_NONE32;
        return pFree;
    }

    NebulaFramePass& addPass(u8 kind) {
        Recorder& R = rec();
        Store* pStore = store();
        R.mOpenDraw = -1;
        R.mSeam = false;
        NebulaFramePass& rPass = pStore->mPasses.add();
        memset(&rPass, 0, sizeof(rPass));
        rPass.kind = kind;
        rPass.layer = R.mLayer;
        rPass.phase = R.mPhase;
        rPass.target = R.mTarget;
        rPass.scene_camera = NEBULA_NONE32;
        rPass.scene_view = NEBULA_NONE32;
        return rPass;
    }

    // A projection of the game's builders in the host's depth terms: the depth row turned over (P-254).
    void hostProjection(const f32 (*pMtx)[4], f32 (*pOut)[4]) {
        memcpy(pOut, pMtx, sizeof(f32) * 16);
        for (u32 i = 0; i < 4; i++) {
            pOut[2][i] = -pMtx[2][i];
        }
    }

    // Site pipelines by what names them; the renderer's table is the real one, this saves building a description.
    struct SitePipeline {
        u64 mKey;
        u32 mState;
        u32 mPipeline;
    };
    SitePipeline* sSitePipelines;
    u32 sSiteRoom;
    u32 sSiteCount;

    SitePipeline& siteEntry(u64 key, u32 state) {
        if (sSiteCount * 4 >= sSiteRoom * 3) {
            const u32 room = sSiteRoom != 0 ? sSiteRoom * 2 : 1024;
            auto* pNew = static_cast< SitePipeline* >(heapRealloc(nullptr, room * sizeof(SitePipeline), "the pipeline table"));
            memset(pNew, 0, room * sizeof(SitePipeline));
            for (u32 i = 0; i < sSiteRoom; i++) {
                const SitePipeline& rOld = sSitePipelines[i];
                if (rOld.mKey == 0) { continue; }
                u32 at = static_cast< u32 >((rOld.mKey ^ rOld.mState) * 2654435761u) & (room - 1);
                while (pNew[at].mKey != 0) { at = (at + 1) & (room - 1); }
                pNew[at] = rOld;
            }
            host()->heap_free(host()->user, sSitePipelines);
            sSitePipelines = pNew;
            sSiteRoom = room;
        }
        u32 at = static_cast< u32 >((key ^ state) * 2654435761u) & (sSiteRoom - 1);
        while (sSitePipelines[at].mKey != 0 &&
               (sSitePipelines[at].mKey != key || sSitePipelines[at].mState != state)) {
            at = (at + 1) & (sSiteRoom - 1);
        }
        SitePipeline& rEntry = sSitePipelines[at];
        if (rEntry.mKey == 0) { rEntry.mKey = key; rEntry.mState = state; ++sSiteCount; }
        return rEntry;
    }
}  // namespace

namespace Frame {
    void initDefaults() {
        useView(View::whole());
    }

    u32 number() {
        return sNumber;
    }

    u32 listId() {
        return store()->mId;
    }

    struct Writer {
        Recorder mRecorder;  // first: useWriter takes the recorder's address for the writer's
        Writer* mNext = nullptr;
    };

    // The session's writers, as its stores are: made once (on the game thread) and kept until the process ends.
    Writer* sWriters = nullptr;

    Writer* newWriter() {
        Writer* const pWriter = new (heapRealloc(nullptr, sizeof(Writer), "a list writer")) Writer();
        pWriter->mNext = sWriters;
        sWriters = pWriter;
        // Starts as the game thread's does (initDefaults): the whole target's view.
        Recorder* const pBefore = sRecorder;
        sRecorder = &pWriter->mRecorder;
        useView(View::whole());
        sRecorder = pBefore;
        return pWriter;
    }

    Writer* useWriter(Writer* pWriter) {
        Writer* const pBefore = sRecorder == &sMainRecorder ? nullptr : reinterpret_cast< Writer* >(sRecorder);
        sRecorder = pWriter != nullptr ? &pWriter->mRecorder : &sMainRecorder;
        return pBefore;
    }

    // ---- G3.6 part 2c: category runs recorded by their own writers, joined in order (the switch's group `chunks`) ----

    // The frame's chunk writers (the n-th category run of a frame recorded on its own has writer n), how many the frame
    // has used, and the one recording now.
    Grown< Writer* > sChunkWriters;
    u32 sChunkCount = 0;
    thread_local Writer* sChunk = nullptr;

    template < class T >
    static void copyGrown(Grown< T >& rTo, const Grown< T >& rFrom) {
        rTo.mCount = 0;
        if (rFrom.mCount != 0) {
            memcpy(rTo.addRun(rFrom.mCount), rFrom.mData, rFrom.mCount * sizeof(T));
        }
    }

    template < class T >
    static void copyAppend(Grown< T >& rTo, const Grown< T >& rFrom) {
        if (rFrom.mCount != 0) {
            memcpy(rTo.addRun(rFrom.mCount), rFrom.mData, rFrom.mCount * sizeof(T));
        }
    }

    template < class T >
    static void swapGrown(Grown< T >& rA, Grown< T >& rB) {
        const Grown< T > held = rA;
        rA = rB;
        rB = held;
    }

    // What a chunk's draws take from the main writer where the chunk starts: its values, never its numbers in a list (a
    // view, light set or ambient pair is listed again in the chunk's). Nothing goes back: the main writer goes on after
    // the chunk with the values it had, so a chunk's start never depends on the chunk before it (FRAME-MODEL 2.17), and a
    // draw that wants a view, lights or an object sets them. Its first draw pass may continue the one open before it
    // (a seam), settled at the join.
    static void seedRecorder(Recorder& rTo, const Recorder& rFrom) {
        rTo.mView = rFrom.mView;
        rTo.mViewListed = false;
        rTo.mWindowed = rFrom.mWindowed;
        memcpy(rTo.mWindow, rFrom.mWindow, sizeof(rTo.mWindow));
        copyGrown(rTo.mLights, rFrom.mLights);
        copyGrown(rTo.mLightStamps, rFrom.mLightStamps);
        copyGrown(rTo.mLightFollow, rFrom.mLightFollow);
        rTo.mLightsCamera = 0;
        rTo.mLightsDirty = true;
        rTo.mLightsSet = rFrom.mLightsSet;
        rTo.mLightSet = NEBULA_NONE32;
        memcpy(rTo.mAmbient, rFrom.mAmbient, sizeof(rTo.mAmbient));
        rTo.mAmbientPair = NEBULA_NONE32;
        rTo.mStartLight = rFrom.mStartLight;
        rTo.mPassAlpha = rFrom.mPassAlpha;
        rTo.mPassStencilTest = rFrom.mPassStencilTest;
        rTo.mPassStencilOp = rFrom.mPassStencilOp;
        rTo.mTarget = rFrom.mTarget;
        rTo.mLayer = rFrom.mLayer;
        rTo.mMainLayer = rFrom.mMainLayer;
        rTo.mPhase = rFrom.mPhase;
        rTo.mSlot = rFrom.mSlot;
        rTo.mGeneration = rFrom.mGeneration;
        rTo.mPart = rFrom.mPart;
        rTo.mCuts = rFrom.mCuts;
        rTo.mWorldSteps = rFrom.mWorldSteps;
        rTo.mOpenDraw = -1;
        rTo.mSeam = true;
    }

    static u8 endsOf(const Recorder& R) {
        return R.mOpenDraw >= 0 ? cEndsOpen : R.mSeam ? cEndsThrough : cEndsClosed;
    }

    static void categoryRun(u8 category);

    // A chunk's start (chunkBegin, deferChunk), on the game thread: its writer, its mark in the main store, its values
    // from the main writer's, its own store with the scene's camera and view listed as the main list has them (its
    // passes name them). The chunk's writer is in use after it. Null, and nothing done, when the run stays on the main
    // writer: a sort run, a move or a target pass open here would span the seam.
    static Writer* chunkStart() {
        Recorder& M = sMainRecorder;
        if (M.mSortRun != NEBULA_NONE32 || M.mMove != 0 || M.mTarget != 0) {
            return nullptr;
        }
        Store* const pMain = store();
        while (sChunkWriters.mCount <= sChunkCount) {
            sChunkWriters.add() = newWriter();
        }
        Writer* const pWriter = sChunkWriters.mData[sChunkCount++];
        ChunkMark& rMark = pMain->mMarks.add();
        rMark.mStore = nullptr;
        rMark.mPassAt = pMain->mPasses.mCount;
        rMark.mItemAt = pMain->mItems.mCount;
        rMark.mCategoryAt = pMain->mCategories.mCount;
        rMark.mMainEnds = endsOf(M);
        rMark.mChunkEnds = cEndsThrough;
        // The main writer's draw pass open here is behind the chunk's records: its next draw opens a pass, a seam.
        M.mOpenDraw = -1;
        M.mSeam = true;
        useWriter(pWriter);
        Recorder& C = pWriter->mRecorder;
        C.mCurrent = nullptr;
        Store* const pChunk = store();  // a store of its own, taken now
        seedRecorder(C, M);
        if (M.mSceneCamera != NEBULA_NONE32) {
            const NebulaFrameCamera& rCamera = pMain->mCameras.mData[M.mSceneCamera];
            C.mSceneCamera = camera(rCamera.view, rCamera.role);
        }
        if (M.mSceneView != NEBULA_NONE32) {
            NebulaFrameView& rView = pChunk->mViews.add();
            rView = pMain->mViews.mData[M.mSceneView];
            pChunk->mViewRecords.add() = pMain->mViewRecords.mData[M.mSceneView];
            if (rView.move != 0) {
                pChunk->mMoves.add() = pMain->mMoves.mData[rView.move - 1];
                rView.move = pChunk->mMoves.mCount;
            }
            C.mSceneView = pChunk->mViews.mCount - 1;
        }
        return pWriter;
    }

    // The chunk's store is the list's (its mark names it, the main store holds it until the list is let go of), and the
    // main writer's draws after the mark are of no category: the main store's runs before the mark are never continued
    // past it. Game thread, the chunk's writer no longer in use.
    static void chunkLink(Store* pMain, ChunkMark& rMark, Store* pChunk) {
        rMark.mStore = pChunk;
        pChunk->mNextChunk = pMain->mChunks;
        pMain->mChunks = pChunk;
        pMain->mCategories.add() = pMain->mItems.mCount;
        pMain->mCategories.add() = 0;
    }

    // A chunk's end, by the thread that recorded it: nothing left open, the pass state as the main writer's was at its
    // start (the pass its draws go in is the main writer's), and how it leaves the draw pass, into its mark.
    static void chunkFinish(Recorder& C, ChunkMark& rMark, u8 layer, u8 mainLayer, u8 phase) {
        if (C.mSortRun != NEBULA_NONE32 || C.mMove != 0 || C.mTarget != 0) {
            NEBULA_PANIC("Frame: a sort run, a move or a target open at the end of a category run recorded on its own (G3.6 part 2c)");
        }
        if (C.mLayer != layer || C.mMainLayer != mainLayer || C.mPhase != phase) {
            NEBULA_PANIC("Frame: a category run recorded on its own changed the layer or the phase (G3.6 part 2c)");
        }
        rMark.mChunkEnds = endsOf(C);
        C.mCurrent = nullptr;
    }

    static void chunkBegin() {
        Writer* const pWriter = chunkStart();
        if (pWriter != nullptr) {
            sChunk = pWriter;
        }
    }

    static void chunkEnd() {
        Recorder& C = sChunk->mRecorder;
        const Recorder& M = sMainRecorder;
        Store* const pChunk = store();
        Store* const pMain = M.mCurrent;
        ChunkMark& rMark = pMain->mMarks.mData[pMain->mMarks.mCount - 1];
        chunkFinish(C, rMark, M.mLayer, M.mMainLayer, M.mPhase);
        useWriter(nullptr);
        sChunk = nullptr;
        chunkLink(pMain, rMark, pChunk);
    }

    // ---- G3.6 part 2c-3: deferred chunks, recorded on the workers ----

    // A deferred run: its writer (its store taken), its mark, its category, and the main writer's pass state at its start.
    struct ChunkJob {
        Writer* mWriter;
        u32 mMark;
        u8 mCategory;
        u8 mLayer;
        u8 mMainLayer;
        u8 mPhase;
    };
    Grown< ChunkJob > sJobs;
    // runChunks' order of the jobs: each group's first job, and each job's next in its group (NEBULA_NONE32: none).
    Grown< u32 > sGroupFirst;
    Grown< u32 > sJobNext;

    struct ChunkPass {
        Store* mpMain;
        const u32* mpFirst;
        const u32* mpNext;
        void (*mDraw)(void* context, u32 job);
        void* mpContext;
    };

    // One deferred run recorded by this thread, in its own writer.
    static void recordChunk(const ChunkPass& rPass, u32 job) {
        const ChunkJob& rJob = sJobs.mData[job];
        Recorder* const pBefore = sRecorder;
        sRecorder = &rJob.mWriter->mRecorder;
        categoryRun(rJob.mCategory);
        rPass.mDraw(rPass.mpContext, job);
        categoryRun(0);
        chunkFinish(rec(), rPass.mpMain->mMarks.mData[rJob.mMark], rJob.mLayer, rJob.mMainLayer, rJob.mPhase);
        sRecorder = pBefore;
    }

    static void recordGroups(void* pContext, u32 first, u32 last) {
        const ChunkPass& rPass = *static_cast< const ChunkPass* >(pContext);
        for (u32 g = first; g < last; g++) {
            for (u32 job = rPass.mpFirst[g]; job != NEBULA_NONE32; job = rPass.mpNext[job]) {
                recordChunk(rPass, job);
            }
        }
    }

    // The chunks spliced into the main store at their marks, in order (FRAME-MODEL 2.17). The passes, items, category runs
    // and sort runs are ordered: each chunk's go in at its mark, the main store's after a mark move up. Everything else a
    // chunk listed is added after the main store's, its numbers moved by what was there; cameras are found again by what
    // they hold. A draw pass that continues the one before it (a seam) is merged into it.
    static void joinChunks(Store* pMain) {
        const u32 marks = pMain->mMarks.mCount;
        // Per chunk: where its unordered records start in the main store, once added.
        struct Base {
            u32 views, moves, blocks, lightSets, lights, follow, constants, ambients, values, rows, calls;
            u32 ringIndices, ring, entries, runs, cameras;
        };
        Base* const pBases = static_cast< Base* >(arena(marks * sizeof(Base), alignof(Base)));
        Grown< u32 >& rCameraMap = pMain->mJoinCameras;
        rCameraMap.mCount = 0;
        const u32 mainEntries = pMain->mSortEntries.mCount;
        const u32 mainRuns = pMain->mSortRuns.mCount;
        for (u32 k = 0; k < marks; k++) {
            Store* const pChunk = pMain->mMarks.mData[k].mStore;
            Base& b = pBases[k];
            b.views = pMain->mViews.mCount;
            b.moves = pMain->mMoves.mCount;
            b.blocks = pMain->mBlocks.mCount;
            b.lightSets = pMain->mLightSets.mCount;
            b.lights = pMain->mLights.mCount;
            b.follow = pMain->mLightFollow.mCount;
            b.constants = pMain->mConstants.mCount;
            b.ambients = pMain->mAmbients.mCount / 2;
            b.values = pMain->mSourceValues.mCount;
            b.rows = pMain->mInstanceRows.mCount;
            b.calls = pMain->mNativeCalls.mCount;
            b.ringIndices = pMain->mRingIndices.mCount;
            b.entries = pMain->mSortEntries.mCount;
            b.runs = pMain->mSortRuns.mCount;
            b.cameras = rCameraMap.mCount;
            for (u32 i = 0; i < pChunk->mCameras.mCount; i++) {
                const NebulaFrameCamera& rCamera = pChunk->mCameras.mData[i];
                rCameraMap.add() = camera(rCamera.view, rCamera.role);
            }
            const u32 cameraBase = b.cameras;
            auto cameraOf = [&rCameraMap, cameraBase](u32 index) {
                return index == NEBULA_NONE32 ? NEBULA_NONE32 : rCameraMap.mData[cameraBase + index];
            };
            // The ring's vertices after the main store's, 16-aligned as every run there is.
            b.ring = 0;
            if (pChunk->mRingBytes != 0) {
                const u32 at = (pMain->mRingBytes + 15u) & ~15u;
                const u32 bytes = pChunk->mRingBytes;
                if (at + bytes > pMain->mRingRoom) {
                    u32 room = pMain->mRingRoom != 0 ? pMain->mRingRoom * 2 : cFirstPageBytes;
                    while (at + bytes > room) {
                        room *= 2;
                    }
                    size_t got;
                    pMain->mRingVertices = static_cast< u8* >(blockResize(pMain->mRingVertices, pMain->mRingRoom, room, &got, "a frame's ring"));
                    pMain->mRingRoom = static_cast< u32 >(got);
                }
                memcpy(pMain->mRingVertices + at, pChunk->mRingVertices, bytes);
                pMain->mRingBytes = at + bytes;
                b.ring = at;
            }
            for (u32 i = 0; i < pChunk->mViews.mCount; i++) {
                NebulaFrameView& rView = pMain->mViews.add();
                rView = pChunk->mViews.mData[i];
                if (rView.move != 0) {
                    rView.move += b.moves;
                }
                pMain->mViewRecords.add() = pChunk->mViewRecords.mData[i];
            }
            copyAppend(pMain->mMoves, pChunk->mMoves);
            // A chunk's prints after the main writer's, as many as the list holds.
            for (u32 i = 0; i < pChunk->mSurfaceDecals.mCount && pMain->mSurfaceDecals.mCount < NEBULA_SURFACE_DECALS_MOST; i++) {
                pMain->mSurfaceDecals.add() = pChunk->mSurfaceDecals.mData[i];
            }
            for (u32 i = 0; i < pChunk->mBlocks.mCount; i++) {
                NebulaFrameBlock& rBlock = pMain->mBlocks.add();
                rBlock = pChunk->mBlocks.mData[i];
                rBlock.camera = cameraOf(rBlock.camera);
                if (rBlock.normals_from != NEBULA_NONE32) {
                    rBlock.normals_from += b.blocks;
                }
            }
            for (u32 i = 0; i < pChunk->mLightSets.mCount; i++) {
                NebulaFrameLightSet& rSet = pMain->mLightSets.add();
                rSet = pChunk->mLightSets.mData[i];
                rSet.first += b.lights;
                rSet.follow_first += b.follow;
                if (rSet.camera_plus_one != 0) {
                    rSet.camera_plus_one = cameraOf(rSet.camera_plus_one - 1u) + 1u;
                }
            }
            copyAppend(pMain->mLights, pChunk->mLights);
            copyAppend(pMain->mLightFollow, pChunk->mLightFollow);
            for (u32 i = 0; i < pChunk->mConstants.mCount; i++) {
                NebulaFrameConstants& rConstants = pMain->mConstants.add();
                rConstants = pChunk->mConstants.mData[i];
                if (rConstants.ambient != NEBULA_NONE32) {
                    rConstants.ambient += b.ambients;
                }
                rConstants.camera = cameraOf(rConstants.camera);
                // A record's own sources are in the chunk's memory, which is the list's: their values move with the list's.
                NebulaFrameSource* const pOwn = const_cast< NebulaFrameSource* >(rConstants.sources);
                for (u32 s = 0; s < rConstants.source_count; s++) {
                    pOwn[s].value += b.values;
                }
            }
            copyAppend(pMain->mAmbients, pChunk->mAmbients);
            for (u32 i = 0; i < pChunk->mSources.mCount; i++) {
                NebulaFrameSource& rSource = pMain->mSources.add();
                rSource = pChunk->mSources.mData[i];
                rSource.value += b.values;
            }
            copyAppend(pMain->mSourceValues, pChunk->mSourceValues);
            copyAppend(pMain->mInstanceRows, pChunk->mInstanceRows);
            copyAppend(pMain->mNativeCalls, pChunk->mNativeCalls);
            copyAppend(pMain->mRingIndices, pChunk->mRingIndices);
            // The entries' first items and the runs' passes are set with the ordered records below.
            copyAppend(pMain->mSortEntries, pChunk->mSortEntries);
            for (u32 i = 0; i < pChunk->mSortRuns.mCount; i++) {
                NebulaFrameSortRun& rRun = pMain->mSortRuns.add();
                rRun = pChunk->mSortRuns.mData[i];
                rRun.first_entry += b.entries;
                rRun.camera = cameraOf(rRun.camera);
            }
        }

        // The ordered records: the main store's up to each mark, the chunk's, the rest after the last.
        Grown< NebulaFramePass >& rPasses = pMain->mJoinPasses;
        Grown< NebulaFrameItem >& rItems = pMain->mJoinItems;
        Grown< u32 >& rCategories = pMain->mJoinCategories;
        rPasses.mCount = 0;
        rItems.mCount = 0;
        rCategories.mCount = 0;
        // Each main pass's number in the joined list (a merged pass: the one it was merged into).
        u32* const pMainPassTo = static_cast< u32* >(arena((pMain->mPasses.mCount + 1) * sizeof(u32), 4));
        u32 mainPass = 0;
        u32 mainItem = 0;
        u32 mainCategory = 0;
        u32 mainContinued = 0;
        // Whether a draw pass is open at this point of the joined list: one writer's would take the next draw.
        bool open = false;
        // A pass into the joined list: merged into the one before when it continues it and that one is open, else added.
        // Its number there.
        auto addJoined = [&rPasses, &open](const NebulaFramePass& rPass, u32 firstItem, const Grown< u32 >& rContinued,
                                           u32* pNext, u32 pass) -> u32 {
            if (*pNext < rContinued.mCount && rContinued.mData[*pNext] == pass) {
                (*pNext)++;
                if (open) {
                    NebulaFramePass& rBefore = rPasses.mData[rPasses.mCount - 1];
                    if (rBefore.kind != NEBULA_PASS_DRAW || rPass.kind != NEBULA_PASS_DRAW ||
                        rBefore.first_item + rBefore.item_count != firstItem || rBefore.layer != rPass.layer ||
                        rBefore.phase != rPass.phase || rBefore.target != rPass.target) {
                        NEBULA_PANIC("Frame: a seam's pass does not follow its draw pass (G3.6 part 2c)");
                    }
                    rBefore.item_count += rPass.item_count;
                    return rPasses.mCount - 1;
                }
            }
            NebulaFramePass& rTo = rPasses.add();
            rTo = rPass;
            if (rPass.kind == NEBULA_PASS_DRAW) {
                rTo.first_item = firstItem;
            }
            return rPasses.mCount - 1;
        };
        // The main store's records before a mark (or to its end).
        auto mainUpTo = [&](u32 passEnd, u32 itemEnd, u32 categoryEnd) {
            const u32 itemShift = rItems.mCount - mainItem;
            if (itemEnd > mainItem) {
                memcpy(rItems.addRun(itemEnd - mainItem), pMain->mItems.mData + mainItem,
                       (itemEnd - mainItem) * sizeof(NebulaFrameItem));
                mainItem = itemEnd;
            }
            for (; mainPass < passEnd; mainPass++) {
                const NebulaFramePass& rPass = pMain->mPasses.mData[mainPass];
                pMainPassTo[mainPass] = addJoined(rPass, rPass.first_item + itemShift, pMain->mContinued, &mainContinued, mainPass);
            }
            for (; mainCategory + 1 < categoryEnd; mainCategory += 2) {
                rCategories.add() = pMain->mCategories.mData[mainCategory] + itemShift;
                rCategories.add() = pMain->mCategories.mData[mainCategory + 1];
            }
        };
        for (u32 k = 0; k < marks; k++) {
            const ChunkMark& rMark = pMain->mMarks.mData[k];
            Store* const pChunk = rMark.mStore;
            const Base& b = pBases[k];
            const u32 cameraBase = b.cameras;
            auto cameraOf = [&rCameraMap, cameraBase](u32 index) {
                return index == NEBULA_NONE32 ? NEBULA_NONE32 : rCameraMap.mData[cameraBase + index];
            };
            mainUpTo(rMark.mPassAt, rMark.mItemAt, rMark.mCategoryAt);
            if (rMark.mMainEnds != cEndsThrough) {
                open = rMark.mMainEnds == cEndsOpen;
            }
            const u32 itemBase = rItems.mCount;
            for (u32 i = 0; i < pChunk->mItems.mCount; i++) {
                NebulaFrameItem& rItem = rItems.add();
                rItem = pChunk->mItems.mData[i];
                rItem.view += b.views;
                if (rItem.constants != NEBULA_NONE32) {
                    rItem.constants += b.constants;
                }
                if (rItem.block != NEBULA_NONE32) {
                    rItem.block += b.blocks;
                }
                if (rItem.light_set != NEBULA_NONE32) {
                    rItem.light_set += b.lightSets;
                }
                if ((rItem.flags & NEBULA_ITEM_INSTANCES) != 0) {
                    rItem.ring_at += b.rows;
                } else if ((rItem.flags & NEBULA_ITEM_RING) != 0) {
                    rItem.ring_at += b.ring;
                    if ((rItem.flags & NEBULA_ITEM_INDEXED) != 0) {
                        rItem.first += b.ringIndices;
                    }
                }
            }
            u32* const pChunkPassTo = static_cast< u32* >(arena((pChunk->mPasses.mCount + 1) * sizeof(u32), 4));
            u32 chunkContinued = 0;
            for (u32 p = 0; p < pChunk->mPasses.mCount; p++) {
                NebulaFramePass rPass = pChunk->mPasses.mData[p];
                if ((rPass.kind == NEBULA_PASS_POST || rPass.kind == NEBULA_PASS_BLOOM_HOLD ||
                     rPass.kind == NEBULA_PASS_BLOOM_NORMAL || rPass.kind == NEBULA_PASS_BLOOM_SIMPLE) &&
                    rPass.item_count != 0) {
                    rPass.first_item += b.rows;
                } else if (rPass.kind == NEBULA_PASS_NATIVE) {
                    rPass.first_item += b.calls;
                }
                rPass.scene_camera = cameraOf(rPass.scene_camera);
                if (rPass.scene_view != NEBULA_NONE32) {
                    rPass.scene_view += b.views;
                }
                pChunkPassTo[p] = addJoined(rPass, rPass.first_item + itemBase, pChunk->mContinued, &chunkContinued, p);
            }
            if (chunkContinued != pChunk->mContinued.mCount) {
                NEBULA_PANIC("Frame: a chunk's seam pass not found in the join (G3.6 part 2c)");
            }
            if (rMark.mChunkEnds != cEndsThrough) {
                open = rMark.mChunkEnds == cEndsOpen;
            }
            for (u32 c = 0; c + 1 < pChunk->mCategories.mCount; c += 2) {
                rCategories.add() = pChunk->mCategories.mData[c] + itemBase;
                rCategories.add() = pChunk->mCategories.mData[c + 1];
            }
            for (u32 e = 0; e < pChunk->mSortEntries.mCount; e++) {
                pMain->mSortEntries.mData[b.entries + e].first_item += itemBase;
            }
            for (u32 r = 0; r < pChunk->mSortRuns.mCount; r++) {
                NebulaFrameSortRun& rRun = pMain->mSortRuns.mData[b.runs + r];
                if (rRun.pass != NEBULA_NONE32) {
                    rRun.pass = pChunkPassTo[rRun.pass];
                }
            }
        }
        // The main store's own sort entries: an item's number moves up by the chunk items before it.
        for (u32 e = 0; e < mainEntries; e++) {
            NebulaFrameSortEntry& rEntry = pMain->mSortEntries.mData[e];
            u32 shift = 0;
            for (u32 k = 0; k < marks; k++) {
                if (pMain->mMarks.mData[k].mItemAt <= rEntry.first_item) {
                    shift += pMain->mMarks.mData[k].mStore->mItems.mCount;
                }
            }
            rEntry.first_item += shift;
        }
        mainUpTo(pMain->mPasses.mCount, pMain->mItems.mCount, pMain->mCategories.mCount);
        if (mainContinued != pMain->mContinued.mCount) {
            NEBULA_PANIC("Frame: a seam's pass not found in the join (G3.6 part 2c)");
        }
        for (u32 r = 0; r < mainRuns; r++) {
            NebulaFrameSortRun& rRun = pMain->mSortRuns.mData[r];
            if (rRun.pass != NEBULA_NONE32) {
                rRun.pass = pMainPassTo[rRun.pass];
            }
        }
        // The sort runs in list order, as the renderer reads them: by pass, then by their first item (stable).
        Grown< NebulaFrameSortRun >& rRuns = pMain->mJoinRuns;
        rRuns.mCount = 0;
        const NebulaFrameSortEntry* const pEntries = pMain->mSortEntries.mData;
        auto before = [pEntries](const NebulaFrameSortRun& rA, const NebulaFrameSortRun& rB) {
            if (rA.pass != rB.pass) {
                return rA.pass < rB.pass;
            }
            const u32 a = rA.entry_count != 0 ? pEntries[rA.first_entry].first_item : 0;
            const u32 b = rB.entry_count != 0 ? pEntries[rB.first_entry].first_item : 0;
            return a < b;
        };
        for (u32 r = 0; r < pMain->mSortRuns.mCount; r++) {
            const NebulaFrameSortRun run = pMain->mSortRuns.mData[r];
            u32 at = rRuns.mCount;
            rRuns.add();
            while (at != 0 && before(run, rRuns.mData[at - 1])) {
                rRuns.mData[at] = rRuns.mData[at - 1];
                at--;
            }
            rRuns.mData[at] = run;
        }
        // The joined records become the list's; the store's own become the spares.
        swapGrown(pMain->mPasses, rPasses);
        swapGrown(pMain->mItems, rItems);
        swapGrown(pMain->mCategories, rCategories);
        swapGrown(pMain->mSortRuns, rRuns);
    }

    const RenderPath::Setting& paths() {
        return sPaths;
    }

    void setPaths(RenderPath::Groups newGroups) {
        sPaths.mNew = newGroups;
    }

    void begin() {
        ++sFrame;
        freeIdleStores();
        logFramePages();
        store();
        sChunkCount = 0;
        sPixelLit = host()->option(host()->user, NEBULA_OPTION_PIXEL_LIT) != 0;
        sEffectLight = host()->option(host()->user, NEBULA_OPTION_EFFECT_LIGHT) != 0;
        sPaths.mNew = RenderPath::defaultNew();
        // Draws before the first object's take no object's identity (not the last frame's last object, with its count).
        setObject(0, 0);
    }

    // The passes between the last layerBegin and its layerEnd once more, right after layerAgain. A pass is a record that
    // names its items: the items are drawn again, not made again.
    static void repeatLayer(Store* pStore) {
        u32 begin = NEBULA_NONE32;
        u32 end = NEBULA_NONE32;
        u32 again = NEBULA_NONE32;
        for (u32 i = 0; i < pStore->mPasses.mCount; i++) {
            const u8 mark = pStore->mPasses.mData[i].reserved;
            if (mark == cLayerBegin) {
                begin = i;
            } else if (mark == cLayerEnd) {
                end = i;
            } else if (mark == cLayerAgain) {
                again = i;
            }
        }
        if (begin == NEBULA_NONE32 || end == NEBULA_NONE32 || again == NEBULA_NONE32 || begin > end || end > again) {
            return;
        }
        const u32 count = end - begin - 1u;
        const u32 after = pStore->mPasses.mCount - again - 1u;
        if (count == 0) {
            return;
        }
        (void)pStore->mPasses.addRun(count);
        NebulaFramePass* const pPasses = pStore->mPasses.mData;
        memmove(pPasses + again + 1u + count, pPasses + again + 1u, after * sizeof(NebulaFramePass));
        memcpy(pPasses + again + 1u, pPasses + begin + 1u, count * sizeof(NebulaFramePass));
        // The sort runs name passes by number and stay in pass order: the layer's runs once more for its second
        // drawing, then those of the passes that moved up.
        const u32 runs = pStore->mSortRuns.mCount;
        u32 head = 0;
        while (head < runs && pStore->mSortRuns.mData[head].pass <= again) {
            head++;
        }
        u32 repeated = 0;
        for (u32 r = 0; r < head; r++) {
            const u32 pass = pStore->mSortRuns.mData[r].pass;
            if (pass > begin && pass < end) {
                repeated++;
            }
        }
        if (repeated != 0) {
            (void)pStore->mSortRuns.addRun(repeated);
        }
        NebulaFrameSortRun* const pRuns = pStore->mSortRuns.mData;
        if (repeated != 0) {
            memmove(pRuns + head + repeated, pRuns + head, (runs - head) * sizeof(NebulaFrameSortRun));
        }
        for (u32 r = head + repeated; r < runs + repeated; r++) {
            if (pRuns[r].pass != NEBULA_NONE32) {
                pRuns[r].pass += count;
            }
        }
        u32 to = head;
        for (u32 r = 0; r < head && to < head + repeated; r++) {
            if (pRuns[r].pass > begin && pRuns[r].pass < end) {
                pRuns[to] = pRuns[r];
                pRuns[to].pass = again + (pRuns[r].pass - begin);
                to++;
            }
        }
    }

    // The records of the writer's list, whole: what the host is given.
    static NebulaFrameList& finishList(Recorder& R, Store* pStore);

    void end() {
        if (sChunk != nullptr) {
            chunkEnd();
        }
        if (sJobs.mCount != 0) {
            NEBULA_PANIC("Frame: %u deferred category runs never recorded (runChunks) at the list's end (G3.6 part 2c-3)", sJobs.mCount);
        }
        Recorder& R = rec();
        NebulaFrameList& rList = finishList(R, store());
        host()->submit_frame(host()->user, &rList);
        R.mCurrent = nullptr;
        sNumber++;
        R.mPhase = 0xFF;
    }

    static NebulaFrameList& finishList(Recorder& R, Store* pStore) {
        if (pStore->mMarks.mCount != 0) {
            joinChunks(pStore);
        }
        repeatLayer(pStore);
        NebulaFrameList& rList = pStore->mList;
        rList.passes = pStore->mPasses.mData;
        rList.items = pStore->mItems.mData;
        rList.views = pStore->mViews.mData;
        rList.cameras = pStore->mCameras.mData;
        rList.blocks = pStore->mBlocks.mData;
        rList.light_sets = pStore->mLightSets.mData;
        rList.lights = pStore->mLights.mData;
        rList.light_follow = pStore->mLightFollow.mData;
        // Each item's category, by the runs the draws were made in: a draw writes its item's flags whole when it is
        // made, so they are set now.
        for (u32 run = 0; run + 1 < pStore->mCategories.mCount; run += 2) {
            const u32 next = run + 2 < pStore->mCategories.mCount ? pStore->mCategories.mData[run + 2] : pStore->mItems.mCount;
            const u32 last = next < pStore->mItems.mCount ? next : pStore->mItems.mCount;
            const u32 bits = pStore->mCategories.mData[run + 1] << NEBULA_ITEM_CATEGORY_SHIFT;
            for (u32 item = pStore->mCategories.mData[run]; item < last; item++) {
                pStore->mItems.mData[item].flags = (pStore->mItems.mData[item].flags & ~static_cast< u32 >(NEBULA_ITEM_CATEGORY_MASK)) | bits;
            }
        }
        rList.constants = pStore->mConstants.mData;
        rList.ring_vertices = pStore->mRingVertices;
        rList.ring_indices = pStore->mRingIndices.mData;
        rList.instance_rows = pStore->mInstanceRows.mData;
        rList.instance_row_count = pStore->mInstanceRows.mCount;
        rList.native_calls = pStore->mNativeCalls.mData;
        rList.native_call_count = pStore->mNativeCalls.mCount;
        rList.moves = pStore->mMoves.mData;
        rList.move_count = pStore->mMoves.mCount;
        rList.sources = pStore->mSources.mData;
        rList.source_count = pStore->mSources.mCount;
        rList.source_values = pStore->mSourceValues.mData;
        rList.source_value_count = pStore->mSourceValues.mCount;
        rList.ambients = pStore->mAmbients.mData;
        rList.ambient_count = pStore->mAmbients.mCount / 2;
        passKeys(pStore);
        rList.pass_keys = pStore->mPassKeys.mData;
        rList.pass_key_count = pStore->mPassKeys.mCount;
        rList.sort_entries = pStore->mSortEntries.mData;
        rList.sort_entry_count = pStore->mSortEntries.mCount;
        rList.sort_runs = pStore->mSortRuns.mData;
        rList.sort_run_count = pStore->mSortRuns.mCount;
        rList.pass_count = pStore->mPasses.mCount;
        rList.item_count = pStore->mItems.mCount;
        rList.view_count = pStore->mViews.mCount;
        rList.camera_count = pStore->mCameras.mCount;
        rList.block_count = pStore->mBlocks.mCount;
        rList.light_set_count = pStore->mLightSets.mCount;
        rList.light_count = pStore->mLights.mCount;
        rList.light_follow_count = pStore->mLightFollow.mCount;
        rList.constants_count = pStore->mConstants.mCount;
        rList.ring_vertex_bytes = pStore->mRingBytes;
        rList.ring_index_count = pStore->mRingIndices.mCount;
        rList.camera_epoch = R.mCuts;
        rList.world_steps = R.mWorldSteps;
        // The step's screen effects go with its list; the next step's draw code writes its own.
        rList.screen_lens = ScreenLens::record();
        ScreenLens::clear(ScreenLens::record());
        rList.surface_decals = pStore->mSurfaceDecals.mData;
        rList.surface_decal_count = pStore->mSurfaceDecals.mCount;
        // The bodies in the water at the last world step, in the first list made after it (setWaterContacts): copied, as
        // the renderer reads the list after the game's next step.
        rList.water_contact_count = 0;
        for (; rList.water_contact_count < sWaterContactCount; rList.water_contact_count++) {
            pStore->mWaterContacts[rList.water_contact_count] = sWaterContacts[rList.water_contact_count];
        }
        sWaterContactCount = 0;
        rList.water_contacts = pStore->mWaterContacts;
        rList.reserved_contacts = 0;
        for (u32 i = 0; i < sZoneCount; i++) {
            pStore->mZones[i] = sZones[i];
        }
        rList.zones = pStore->mZones;
        rList.zone_count = sZoneCount;
        rList.scenario = sScenario;
        rList.zones_stamp = sZonesStamp;
        rList.reserved_zones = 0;
        rList.released = 0;
        return rList;
    }

    // ---- svc.display: a display's picture as a list of its own ----

    // The most lists of one output the renderer holds at once; past them the display misses a picture.
    const u32 cDisplayListsOut = 4u;
    Writer* sDisplayWriter = nullptr;

    bool displayBegin(u32 output) {
        u32 out = 0;
        for (Store* p = sStores; p != nullptr; p = p->mNext) {
            out += p->mOutput == output + 1u && nebula_frame_list_released(&p->mList) == 0 ? 1u : 0u;
        }
        if (out >= cDisplayListsOut || sRecorder != &sMainRecorder || sChunk != nullptr) {
            return false;
        }
        if (sDisplayWriter == nullptr) {
            sDisplayWriter = newWriter();
        }
        // The main writer's values, none of its records: nothing goes back to it.
        Recorder& D = sDisplayWriter->mRecorder;
        seedRecorder(D, sMainRecorder);
        D.mCurrent = nullptr;
        D.mSeam = false;
        D.mWindowed = false;
        D.mTarget = 0;
        D.mLayer = NEBULA_LAYER_SCREEN;
        D.mMainLayer = NEBULA_LAYER_SCREEN;
        D.mPhase = 0xFF;
        sWritingOutput = output + 1u;
        (void)useWriter(sDisplayWriter);
        (void)store();
        setObject(0, 0);
        useView(View::whole());
        return true;
    }

    void displayEnd(const NebulaOutputPicture& rPicture) {
        Recorder& R = rec();
        NebulaFrameList& rList = finishList(R, store());
        host()->output_submit(host()->user, sWritingOutput - 1u, &rPicture, &rList);
        R.mCurrent = nullptr;
        R.mPhase = 0xFF;
        sWritingOutput = 0;
        (void)useWriter(nullptr);
    }

    void* localState(LocalKind kind, u32 bytes, u32 align, bool* pMade) {
        void*& rState = rec().mLocals[kind];
        *pMade = rState == nullptr;
        if (rState == nullptr) {
            // The host's heap, any thread's (a writer on a worker makes its states there too); it aligns to 16.
            if (align > 16u) {
                NEBULA_PANIC("a drawer's state of kind %d aligned to %u", static_cast< int >(kind), align);
            }
            rState = heapRealloc(nullptr, bytes != 0 ? bytes : 1u, "a drawer's state");
        }
        return rState;
    }

    void* arena(u32 bytes, u32 align) {
        // A length past this is a bad count; with the page's header and the alignment it would wrap.
        if (bytes > 0x7FFFFF00u || align > 4096u || (align & (align - 1)) != 0) {
            NEBULA_PANIC("frame memory of %u bytes aligned to %u", bytes, align);
        }
        if (align == 0) {
            align = 1;
        }
        Store* pStore = store();
        Page* pPage = pStore->mPage;
        u32 at = 0;
        if (pPage != nullptr) {
            at = alignedOffset(pPage, align);
        }
        while (pPage == nullptr || at + bytes > pPage->mRoom) {
            Page* pNext = nullptr;
            if (pPage != nullptr) {
                pPage->mTouched = pStore->mFrame;  // passed over: the pages a list reached stay the chain's start
                pNext = pPage->mNext;
            }
            if (pNext == nullptr) {
                // Room for the block after the header at any address the heap gives.
                const u32 need = bytes + static_cast< u32 >(sizeof(Page)) + align;
                const u32 grown = pPage == nullptr ? cFirstPageBytes : pPage->mRoom >= cPageBytes / 2 ? cPageBytes : pPage->mRoom * 2;
                u32 room;
                pNext = takePage(need > grown ? need : grown, &room);
                pNext->mNext = nullptr;
                pNext->mRoom = room;
                pNext->mUsed = sizeof(Page);
                if (pPage != nullptr) {
                    pPage->mNext = pNext;
                } else {
                    pStore->mFirstPage = pNext;
                }
            }
            pPage = pNext;
            at = alignedOffset(pPage, align);
        }
        pPage->mUsed = at + bytes;
        pPage->mTouched = pStore->mFrame;
        if (bytes + static_cast< u32 >(sizeof(Page)) + align > cPageBytes) {
            pPage->mBig = pStore->mFrame;
        }
        pStore->mPage = pPage;
        return reinterpret_cast< u8* >(pPage) + at;
    }

    NebulaFrameItem& addItem() {
        Recorder& R = rec();
        Store* pStore = store();
        if (R.mOpenDraw < 0) {
            const bool seam = R.mSeam;
            NebulaFramePass& rPass = addPass(NEBULA_PASS_DRAW);
            rPass.first_item = pStore->mItems.mCount;
            R.mOpenDraw = static_cast< s32 >(pStore->mPasses.mCount - 1);
            if (seam) {
                pStore->mContinued.add() = static_cast< u32 >(R.mOpenDraw);
            }
        }
        pStore->mPasses.mData[R.mOpenDraw].item_count++;
        NebulaFrameItem& rItem = pStore->mItems.add();
        memset(&rItem, 0, sizeof(rItem));
        return rItem;
    }

    NebulaFrameItem& itemAt(u32 index) {
        return store()->mItems.mData[index];
    }

    u32 itemCount() {
        return store()->mItems.mCount;
    }

    u32 addConstants(u32 slot, u32 vertexRows, u32 pixelRows, const f32 (*pRows)[4], const u32* pCoordRows, u32 coordCount, u32 flags) {
        u32* pKept = coordCount != 0 ? Frame::alloc< u32 >(coordCount) : nullptr;
        if (coordCount != 0) { memcpy(pKept, pCoordRows, coordCount * sizeof(u32)); }
        Store* pStore = store();
        NebulaFrameConstants& rConstants = pStore->mConstants.add();
        rConstants.slot = slot; rConstants.vertex_rows = vertexRows;
        rConstants.pixel_rows = pixelRows; rConstants.rows = pRows;
        rConstants.coord_rows = pKept; rConstants.coord_row_count = coordCount;
        rConstants.flags = flags;
        rConstants.instance = NEBULA_NONE32;
        rConstants.ambient = NEBULA_NONE32;
        rConstants.sources = nullptr;
        rConstants.source_count = 0;
        rConstants.camera = NEBULA_NONE32;
        return pStore->mConstants.mCount - 1;
    }

    u32 addMaterialConstants(u32 slot, u32 vertexRows, u32 pixelRows, const u32* pCoordRows, u32 coordCount, u32 instance,
                             u32 ambient, const NebulaFrameSource* pSources, u32 sourceCount, u32 camera) {
        const u32 index = addConstants(slot, vertexRows, pixelRows, nullptr, pCoordRows, coordCount, 0);
        NebulaFrameConstants& rConstants = store()->mConstants.mData[index];
        rConstants.instance = instance;
        rConstants.ambient = ambient;
        rConstants.sources = pSources;
        rConstants.source_count = sourceCount;
        rConstants.camera = camera;
        return index;
    }

    u32 addSourceValues(const f32 (*pRows)[4], u32 count) {
        Grown< InstanceRow >& rValues = store()->mSourceValues;
        const u32 first = rValues.mCount;
        memcpy(rValues.addRun(count), pRows, count * sizeof(InstanceRow));
        return first;
    }

    void addSource(u32 instance, u32 source, u32 index, u32 rows, u32 flags, u32 value) {
        NebulaFrameSource& rSource = store()->mSources.add();
        rSource.instance = instance;
        rSource.source = static_cast< u8 >(source);
        rSource.rows = static_cast< u8 >(rows);
        rSource.flags = static_cast< u8 >(flags);
        rSource.reserved = 0;
        rSource.index = index;
        rSource.value = value;
    }

    u32 currentAmbient() {
        Recorder& R = rec();
        if (R.mAmbientPair == NEBULA_NONE32) {
            Store* pStore = store();
            memcpy(pStore->mAmbients.addRun(2), R.mAmbient, sizeof(R.mAmbient));
            R.mAmbientPair = pStore->mAmbients.mCount / 2 - 1;
        }
        return R.mAmbientPair;
    }


    u32 addBlock(const NebulaFrameBlock& rBlock) {
        Store* pStore = store();
        pStore->mBlocks.add() = rBlock;
        return pStore->mBlocks.mCount - 1;
    }

    u32 camera(const f32 (*pView)[4], u32 role) {
        Store* pStore = store();
        for (u32 i = pStore->mCameras.mCount; i != 0; i--) {
            const NebulaFrameCamera& rCamera = pStore->mCameras.mData[i - 1];
            if (rCamera.role == role && memcmp(rCamera.view, pView, sizeof(rCamera.view)) == 0) {
                return static_cast< u32 >(i - 1);
            }
        }
        NebulaFrameCamera& rCamera = pStore->mCameras.add();
        memcpy(rCamera.view, pView, sizeof(rCamera.view));
        rCamera.role = role;
        return static_cast< u32 >(pStore->mCameras.mCount - 1);
    }

    View View::whole() {
        View view;
        memset(&view, 0, sizeof(view));
        const f32 projection[4][4] = {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f, -2.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
        view.orthographic(projection);
        view.viewport(0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f);
        view.scissor(0.0f, 0.0f, 1.0f, 1.0f);
        return view;
    }

    void View::perspective(const f32 (*pMtx)[4], f32 nearZ, f32 farZ, f32 fovYDegrees) {
        hostProjection(pMtx, mProjection);
        mNear = nearZ;
        mFar = farZ;
        mFovY = fovYDegrees * (3.14159265f / 180.0f);
        mOrthographic = false;
        memset(mClipPlane, 0, sizeof(mClipPlane));
    }

    void View::orthographic(const f32 (*pMtx)[4]) {
        hostProjection(pMtx, mProjection);
        mNear = 0.0f;
        mFar = 0.0f;
        mFovY = 0.0f;
        mOrthographic = true;
        memset(mClipPlane, 0, sizeof(mClipPlane));
    }

    void View::viewport(f32 left, f32 top, f32 width, f32 height, f32 nearZ, f32 farZ) {
        mViewport[0] = left;
        mViewport[1] = top;
        mViewport[2] = width;
        mViewport[3] = height;
        mViewport[4] = nearZ;
        mViewport[5] = farZ;
    }

    void View::depth(f32 scale, f32 offset) {
        mViewport[4] = mViewport[4] * scale + offset;
        mViewport[5] = mViewport[5] * scale + offset;
    }

    void View::scissor(f32 left, f32 top, f32 width, f32 height) {
        mScissor[0] = left;
        mScissor[1] = top;
        mScissor[2] = width;
        mScissor[3] = height;
    }

    void useView(const View& rView) {
        Recorder& R = rec();
        R.mView = rView;
        R.mViewListed = false;
    }

    void useViewId(u32 id) {
        Recorder& R = rec();
        Store* pStore = store();
        if (id >= pStore->mViewRecords.mCount) {
            NEBULA_PANIC("Frame: a view id this list does not hold");
        }
        R.mView = pStore->mViewRecords.mData[id];
        R.mViewIndex = id;
        // A view listed with another move (or none) is listed again with the one the draws take now.
        R.mViewListed = pStore->mViews.mData[id].move == R.mMove;
    }

    const View& view() {
        Recorder& R = rec();
        return R.mView;
    }

    u32 viewId() {
        Recorder& R = rec();
        Store* pStore = store();
        if (!R.mViewListed) {
            NebulaFrameView& rView = pStore->mViews.add();
            memset(&rView, 0, sizeof(rView));
            memcpy(rView.projection, R.mView.mProjection, sizeof(rView.projection));
            rView.near_z = R.mView.mNear;
            rView.far_z = R.mView.mFar;
            rView.fov_y = R.mView.mFovY;
            for (u32 i = 0; i < 4; i++) {
                rView.viewport[i] = R.mView.mViewport[i] * NEBULA_FRAME_UNITS;
                rView.scissor[i] = R.mView.mScissor[i] * NEBULA_FRAME_UNITS;
            }
            if (R.mWindowed && R.mTarget == 0) {
                for (u32 i = 0; i < 4; i++) {
                    const f32 origin = i < 2 ? R.mWindow[i] * NEBULA_FRAME_UNITS : 0.0f;
                    rView.viewport[i] = origin + rView.viewport[i] * R.mWindow[2 + (i & 1)];
                    rView.scissor[i] = origin + rView.scissor[i] * R.mWindow[2 + (i & 1)];
                }
            }
            rView.viewport[4] = R.mView.mViewport[4];
            rView.viewport[5] = R.mView.mViewport[5];
            rView.orthographic = R.mView.mOrthographic ? 1 : 0;
            rView.move = R.mMove;
            memcpy(rView.clip_plane, R.mView.mClipPlane, sizeof(rView.clip_plane));
            pStore->mViewRecords.add() = R.mView;
            R.mViewIndex = static_cast< u32 >(pStore->mViews.mCount - 1);
            R.mViewListed = true;
        }
        return R.mViewIndex;
    }

    void moveBegin(const NebulaFrameMove& rMove) {
        Recorder& R = rec();
        Store* pStore = store();
        pStore->mMoves.add() = rMove;
        R.mMove = pStore->mMoves.mCount;
        R.mViewListed = false;
    }

    void setWaterContacts(const NebulaWaterContact* pContacts, u32 count) {
        sWaterContactCount = count < NEBULA_WATER_CONTACTS_MOST ? count : NEBULA_WATER_CONTACTS_MOST;
        for (u32 i = 0; i < sWaterContactCount; i++) {
            sWaterContacts[i] = pContacts[i];
        }
    }

    void setZones(const NebulaZoneLayers* pZones, u32 count, u32 scenario) {
        sZoneCount = count < NEBULA_ZONES_MOST ? count : NEBULA_ZONES_MOST;
        for (u32 i = 0; i < sZoneCount; i++) {
            sZones[i] = pZones[i];
        }
        sScenario = scenario;
        sZonesStamp++;
    }

    void addSurfaceDecal(const NebulaSurfaceDecal& rDecal) {
        Store* pStore = store();
        if (pStore->mSurfaceDecals.mCount < NEBULA_SURFACE_DECALS_MOST) {
            pStore->mSurfaceDecals.add() = rDecal;
        }
    }

    u32 surfaceDecalCount() {
        return store()->mSurfaceDecals.mCount;
    }

    void moveEnd() {
        Recorder& R = rec();
        if (R.mMove != 0) {
            R.mMove = 0;
            R.mViewListed = false;
        }
    }

    static void growLights(u32 count) {
        Recorder& R = rec();
        while (R.mLights.mCount < count) {
            memset(&R.mLights.add(), 0, sizeof(NebulaFrameLight));
            R.mLightStamps.add() = 0;
        }
    }

    static void growLightFollow(u32 words) {
        Recorder& R = rec();
        while (R.mLightFollow.mCount < words) {
            R.mLightFollow.add() = 0;
        }
    }

    u32 currentLightSet(u32 block) {
        Recorder& R = rec();
        if (!R.mLightsSet) {
            return NEBULA_NONE32;
        }
        Store* pStore = store();
        const u32 camera = pStore->mBlocks.mData[block].camera;
        const u32 cameraPlusOne = camera != NEBULA_NONE32 ? camera + 1u : 0u;
        if (R.mLightsCamera != cameraPlusOne) {
            R.mLightsCamera = cameraPlusOne;
            R.mLightsDirty = true;
        }
        if (!R.mLightsDirty && R.mLightSet != NEBULA_NONE32) {
            return R.mLightSet;
        }
        R.mLightsDirty = false;
        // The set the list holds already with these lights under this camera, by their stamps.
        const u32 count = R.mLights.mCount;
        u32 hash = 2166136261u ^ cameraPlusOne;
        for (u32 i = 0; i < count; i++) {
            hash = (hash ^ R.mLightStamps.mData[i]) * 16777619u;
        }
        for (u32 i = 0; i < pStore->mListedSets.mCount; i++) {
            const ListedLightSet& rListed = pStore->mListedSets.mData[i];
            if (rListed.mHash == hash && rListed.mCamera == cameraPlusOne && rListed.mCount == count &&
                memcmp(pStore->mSetStamps.mData + rListed.mStampsFirst, R.mLightStamps.mData, count * sizeof(u32)) == 0) {
                R.mLightSet = rListed.mSet;
                return R.mLightSet;
            }
        }
        // A new set: the lights' run, and the words for as many lights.
        const u32 words = (count + 31u) / 32u;
        growLightFollow(words);
        NebulaFrameLightSet& rSet = pStore->mLightSets.add();
        rSet.first = pStore->mLights.mCount;
        rSet.count = count;
        rSet.follow_first = pStore->mLightFollow.mCount;
        rSet.camera_plus_one = cameraPlusOne;
        if (count != 0) {
            memcpy(pStore->mLights.addRun(count), R.mLights.mData, count * sizeof(NebulaFrameLight));
        }
        if (words != 0) {
            memcpy(pStore->mLightFollow.addRun(words), R.mLightFollow.mData, words * sizeof(u32));
        }
        R.mLightSet = static_cast< u32 >(pStore->mLightSets.mCount - 1);
        ListedLightSet& rListed = pStore->mListedSets.add();
        rListed.mHash = hash;
        rListed.mCamera = cameraPlusOne;
        rListed.mCount = count;
        rListed.mStampsFirst = pStore->mSetStamps.mCount;
        rListed.mSet = R.mLightSet;
        if (count != 0) {
            memcpy(pStore->mSetStamps.addRun(count), R.mLightStamps.mData, count * sizeof(u32));
        }
        return R.mLightSet;
    }

    void setLightRecord(LightRecord* pRecord, const NebulaLight& rLight, bool follows) {
        NebulaFrameLight light;
        for (u32 c = 0; c < 4; c++) {
            light.color[c] = rLight.color[c];
        }
        memcpy(light.angle, rLight.angle, sizeof(light.angle));
        memcpy(light.distance, rLight.distance, sizeof(light.distance));
        memcpy(light.position, rLight.position, sizeof(light.position));
        memcpy(light.direction, rLight.direction, sizeof(light.direction));
        if (pRecord->mStamp != 0 && pRecord->mFollows == follows && memcmp(&pRecord->mLight, &light, sizeof(light)) == 0) {
            return;
        }
        pRecord->mLight = light;
        pRecord->mFollows = follows;
        u32 stamp;
        do {
            stamp = sLightRecordStamp.fetch_add(1u, std::memory_order_relaxed) + 1u;
        } while (stamp == 0);  // a stamp of 0 is a record never set
        pRecord->mStamp = stamp;
    }

    // The set holds no light from number `count` on.
    static void trimLights(u32 count) {
        Recorder& R = rec();
        if (R.mLights.mCount <= count) {
            return;
        }
        R.mLights.mCount = count;
        R.mLightStamps.mCount = count;
        for (u32 n = count; n < R.mLightFollow.mCount * 32u; n++) {
            R.mLightFollow.mData[n / 32u] &= ~(1u << (n % 32u));
        }
        R.mLightsDirty = true;
    }

    static void takeLight(u32 index, const LightRecord& rRecord) {
        Recorder& R = rec();
        R.mLightsSet = true;
        growLights(index + 1);
        if (R.mLightStamps.mData[index] == rRecord.mStamp) {
            return;
        }
        R.mLights.mData[index] = rRecord.mLight;
        R.mLightStamps.mData[index] = rRecord.mStamp;
        growLightFollow(index / 32u + 1u);
        u32& rWord = R.mLightFollow.mData[index / 32u];
        rWord = rRecord.mFollows ? (rWord | 1u << (index % 32u)) : (rWord & ~(1u << (index % 32u)));
        R.mLightsDirty = true;
    }

    void useLight(u32 index, const LightRecord& rRecord) {
        if (index == cPointLight) {
            trimLights(cMorePointLights);
        }
        takeLight(index, rRecord);
    }

    void usePointLights(const LightRecord* const* ppRecords, u32 count) {
        if (count == 0) {
            trimLights(cMorePointLights);
            return;
        }
        takeLight(cPointLight, *ppRecords[0]);
        for (u32 i = 1; i < count; i++) {
            takeLight(cMorePointLights + i - 1, *ppRecords[i]);
        }
        trimLights(cMorePointLights + count - 1);
    }

    u32 tintLights(const f32* pColor, NebulaFrameLight* pSaved, u32* pStamps) {
        Recorder& R = rec();
        u32 count = R.mLights.mCount;
        count = count < cTintedLights ? count : cTintedLights;
        for (u32 i = 0; i < count; i++) {
            NebulaFrameLight& rLight = R.mLights.mData[i];
            pSaved[i] = rLight;
            pStamps[i] = R.mLightStamps.mData[i];
            for (u32 c = 0; c < 3; c++) {
                rLight.color[c] *= pColor[c];
            }
            // A stamp of its own: the list finds a set it holds already by its lights' stamps.
            if (pStamps[i] != 0) {
                R.mLightStamps.mData[i] = sLightRecordStamp.fetch_add(1u, std::memory_order_relaxed) + 1u;
            }
        }
        R.mLightsDirty = true;
        return count;
    }

    void untintLights(const NebulaFrameLight* pSaved, const u32* pStamps, u32 count) {
        Recorder& R = rec();
        for (u32 i = 0; i < count && i < R.mLights.mCount; i++) {
            R.mLights.mData[i] = pSaved[i];
            R.mLightStamps.mData[i] = pStamps[i];
        }
        R.mLightsDirty = true;
    }

    void useAmbient(u32 channel, const f32* pColor) {
        Recorder& R = rec();
        f32* pAmbient = R.mAmbient[channel & 1];
        if (memcmp(pAmbient, pColor, sizeof(R.mAmbient[0])) != 0) {
            memcpy(pAmbient, pColor, sizeof(R.mAmbient[0]));
            R.mAmbientPair = NEBULA_NONE32;
        }
    }

    void useAmbient(u32 channel, NebulaColor8 color) {
        const f32 value[4] = {color.r / 255.0f, color.g / 255.0f, color.b / 255.0f, color.a / 255.0f};
        useAmbient(channel, value);
    }

    const f32* ambientColor(u32 channel) {
        Recorder& R = rec();
        return R.mAmbient[channel & 1];
    }

    void startLights() {
        Recorder& R = rec();
        NebulaLight light = {};
        LightValues::color(&light, NebulaColor8{255, 255, 255, 255});
        LightValues::pos(&light, 0.0f, 0.0f, 0.0f);
        LightValues::dir(&light, 0.0f, -1.0f, 0.0f);
        LightValues::attn(&light, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
        LightValues::specularDir(&light, 0.0f, -1.0f, 0.0f);
        LightValues::specularDirHA(&light, 0.0f, -1.0f, 0.0f, 0.0f, -1.0f, 0.0f);
        LightValues::attn(&light, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f);
        setLightRecord(&R.mStartLight, light, true);
        for (u32 i = 0; i < cMorePointLights; i++) {
            takeLight(i, R.mStartLight);
        }
        trimLights(cMorePointLights);
    }

    u32 finishState(u32 state) {
        Recorder& R = rec();
        if ((state & NEBULA_STATE_ALPHA_PASS) != 0) {
            state &= ~NEBULA_STATE_ALPHA_PASS;
            if (R.mPassAlpha) {
                state |= NEBULA_STATE_ALPHA_WRITE;
            }
        }
        if ((state & NEBULA_STATE_STENCIL_OWN) != 0) {
            state &= ~NEBULA_STATE_STENCIL_OWN;
        } else {
            state &= ~NEBULA_STATE_STENCIL(3, NEBULA_STENCIL_VOLUME | 3);
            state |= NEBULA_STATE_STENCIL(R.mPassStencilTest, R.mPassStencilOp);
        }
        return state;
    }

    void setPassAlpha(bool write) {
        Recorder& R = rec();
        R.mPassAlpha = write;
    }

    void setPassStencil(u8 test, u8 op) {
        Recorder& R = rec();
        R.mPassStencilTest = test;
        R.mPassStencilOp = op;
    }

    NebulaLayoutInput* layoutRoom(u32 which, u32 count) {
        return rec().mLayoutRooms[which].room(count);
    }

    // The tables' lock (lockTables): a spin, as each holding is short (a find, or an add with the host's registration,
    // which most pipelines had before play from the cook's list).
    std::atomic< bool > sTablesHeld{false};

    void lockTables() {
        while (sTablesHeld.exchange(true, std::memory_order_acquire)) {
            while (sTablesHeld.load(std::memory_order_relaxed)) {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
                __builtin_ia32_pause();
#elif defined(__aarch64__) || defined(__arm__)
                __asm__ __volatile__("yield");
#endif
            }
        }
    }

    void unlockTables() {
        sTablesHeld.store(false, std::memory_order_release);
    }

    // registerPipeline with the tables' lock held by the caller.
    static u32 registerHeld(const NebulaPipelineDesc& rDesc, const NebulaLayoutInput* pInputs);

    u32 sitePipeline(u32 shader, u32 state, const NebulaLayoutInput* pInputs, u32 inputCount, u32 stride) {
        TablesHeld held;
        u64 key = static_cast< u64 >(shader) << 1;
        key = key << 16 | stride;
        for (u32 i = 0; i < inputCount; i++) {
            key = (key ^ pInputs[i].semantic ^ static_cast< u64 >(pInputs[i].offset) << 8) * 0x100000001B3ull;
        }
        SitePipeline& rEntry = siteEntry(key, state);
        if (rEntry.mPipeline != 0) { return rEntry.mPipeline; }
        {
                NebulaPipelineDesc desc;
                memset(&desc, 0, sizeof(desc));
                desc.vertex = NEBULA_PROGRAM_SITE | static_cast< u64 >(shader) << 1;
                desc.pixel = NEBULA_PROGRAM_SITE | static_cast< u64 >(shader) << 1;
                desc.state = state;
                desc.position_stride = static_cast< u32 >(stride);
                desc.input_count = static_cast< u32 >(inputCount);
                rEntry.mKey = key;
                rEntry.mState = state;
                rEntry.mPipeline = registerHeld(desc, pInputs);
                return rEntry.mPipeline;
        }
    }

    // An instanced draw's pipeline: `vertexShader` builds the corners from the instance rows, `pixelShader` colours them.
    u32 instancePipeline(u32 vertexShader, u32 pixelShader, u32 instanceBytes, u32 state) {
        TablesHeld held;
        const u64 key = static_cast< u64 >(vertexShader) << 1 << 16 | static_cast< u64 >(pixelShader) << 32;
        SitePipeline& rEntry = siteEntry(key, state);
        if (rEntry.mPipeline != 0) {
            return rEntry.mPipeline;
        }
        NebulaPipelineDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.vertex = NEBULA_PROGRAM_SITE | static_cast< u64 >(vertexShader) << 1;
        desc.pixel = NEBULA_PROGRAM_SITE | static_cast< u64 >(pixelShader) << 1;
        desc.state = state;
        // No vertex streams: the stride only keeps the layout from naming a matrix stream.
        desc.position_stride = instanceBytes;
        rEntry.mKey = key;
        rEntry.mState = state;
        rEntry.mPipeline = registerHeld(desc, nullptr);
        return rEntry.mPipeline;
    }

    u32 particleShapePipeline(u32 state) {
        return instancePipeline(NEBULA_SHADER_PARTICLE_SHAPES, NEBULA_SHADER_PARTICLE, sizeof(NebulaParticleShape), state);
    }

    u32 glyphPipeline(u32 state) {
        return instancePipeline(NEBULA_SHADER_GLYPH_INSTANCES, NEBULA_SHADER_FONT_TEXT, sizeof(NebulaGlyphInstance), state);
    }

    u32 shapePipeline(u32 pixelShader, u32 state) {
        return instancePipeline(NEBULA_SHADER_SHAPE_INSTANCES, pixelShader, sizeof(NebulaShapeInstance), state);
    }

    u32 sitePipeline(u32 shader, u32 state, const NebulaModelMesh* pMesh) {
        TablesHeld held;
        const u64 key = (meshLayoutKey(*pMesh) * 0x9E3779B97F4A7C15ull + shader) ^ 0x4000000000000000ull;
        SitePipeline& rEntry = siteEntry(key, state);
        if (rEntry.mPipeline != 0) { return rEntry.mPipeline; }
        {
                NebulaPipelineDesc desc;
                memset(&desc, 0, sizeof(desc));
                desc.vertex = NEBULA_PROGRAM_SITE | static_cast< u64 >(shader) << 1;
                desc.pixel = NEBULA_PROGRAM_SITE | static_cast< u64 >(shader) << 1;
                desc.state = state;
                static const u8 cSemantics[] = {NEBULA_INPUT_NORMAL, NEBULA_INPUT_COLOR0, NEBULA_INPUT_COLOR1, NEBULA_INPUT_TANGENT, NEBULA_INPUT_BINORMAL};
                NebulaLayoutInput* pRoom = layoutRoom(cLayoutRoomBuild, static_cast< u32 >(sizeof(cSemantics)) + NEBULA_MATERIAL_SLOTS);
                for (u8 semantic : cSemantics) {
                    meshLayoutInput(&desc, pRoom, semantic, *pMesh);
                }
                for (u16 coord = 0; coord < NEBULA_MATERIAL_SLOTS; coord++) {
                    meshLayoutInput(&desc, pRoom, static_cast< u16 >(NEBULA_INPUT_COORD0 + coord), *pMesh);
                }
                rEntry.mKey = key;
                rEntry.mState = state;
                rEntry.mPipeline = registerHeld(desc, pRoom);
                return rEntry.mPipeline;
        }
    }

    u32 formPipeline(u64 vertex, u64 pixel, const u8* pFormInputs, u32 formInputCount, u32 state, const NebulaLayoutInput* pInputs, u32 inputCount, u32 stride) {
        TablesHeld held;
        u64 key = (vertex ^ pixel * 0x9E3779B97F4A7C15ull) + stride;
        for (u32 i = 0; i < inputCount; i++) {
            key = (key ^ pInputs[i].semantic ^ static_cast< u64 >(pInputs[i].offset) << 8) * 0x100000001B3ull;
        }
        for (u32 f = 0; f < formInputCount; f++) {
            key = (key ^ pFormInputs[f]) * 0x100000001B3ull;
        }
        key |= 1;
        SitePipeline& rEntry = siteEntry(key, state);
        if (rEntry.mPipeline != 0) { return rEntry.mPipeline; }
        {
                NebulaPipelineDesc desc;
                memset(&desc, 0, sizeof(desc));
                desc.vertex = vertex;
                desc.pixel = pixel;
                desc.state = state;
                desc.position_stride = static_cast< u32 >(stride);
                u16 programCoord = 0;
                NebulaLayoutInput* pRoom = layoutRoom(cLayoutRoomBuild, formInputCount);
                for (u32 f = 0; f < formInputCount; f++) {
                    NebulaLayoutInput& rInput = pRoom[desc.input_count++];
                    const u8 semantic = pFormInputs[f];
                    rInput.semantic = semantic;
                    rInput.stream = NEBULA_STREAM_ZERO;
                    rInput.format = semantic >= NEBULA_INPUT_COORD0 ? 1 : semantic == NEBULA_INPUT_COLOR0 || semantic == NEBULA_INPUT_COLOR1 ? 2 : 0;
                    for (u32 n = 0; n < inputCount; n++) {
                        if (pInputs[n].semantic == semantic) {
                            rInput = pInputs[n];
                            break;
                        }
                    }
                    if (semantic >= NEBULA_INPUT_COORD0) {
                        rInput.semantic = static_cast< u16 >(NEBULA_INPUT_COORD0 + programCoord++);
                    }
                }
                rEntry.mKey = key;
                rEntry.mState = state;
                rEntry.mPipeline = registerHeld(desc, pRoom);
                return rEntry.mPipeline;
        }
    }

    bool pixelLit() {
        return sPixelLit;
    }

    bool effectLight() {
        return sEffectLight;
    }

    void notDrawn(const ModelData* pData, u32 material, u32 replace, u32 pass) {
        MR::FormattedName text("not drawn: %s has no form replacing %u pass %u", pData->getMaterialName(static_cast< u32 >(material)),
                        replace, pass);
        host()->log(host()->user, text.c_str());
    }

    void setObject(u32 slot, u32 generation) {
        Recorder& R = rec();
        R.mSlot = slot;
        R.mGeneration = generation;
        R.mPart = 0;
    }

    u32 objectSlot() {
        Recorder& R = rec();
        return R.mSlot;
    }

    u32 objectGeneration() {
        Recorder& R = rec();
        return R.mGeneration;
    }

    u32 nextPart() {
        Recorder& R = rec();
        return R.mPart++;
    }

    void setPart(u32 part) {
        Recorder& R = rec();
        R.mPart = part;
    }

    u32 newSlot() {
        return sNextSlot.fetch_add(1u, std::memory_order_relaxed);
    }

    void targetBegin(const void* pKey, f32 across, f32 down, u32 clearRgba) {
        Recorder& R = rec();
        R.mTarget = RenderTexture::idOf(pKey);
        R.mLayer = NEBULA_LAYER_TARGET;
        NebulaFramePass& rPass = addPass(NEBULA_PASS_DRAW);
        rPass.first_item = store()->mItems.mCount;
        rPass.load = 1;
        rPass.clear_rgba = clearRgba;
        rPass.width = static_cast< u32 >(across * NEBULA_FRAME_UNITS);
        rPass.height = static_cast< u32 >(down * NEBULA_FRAME_UNITS);
        R.mOpenDraw = static_cast< s32 >(store()->mPasses.mCount - 1);
    }

    void targetBeginPixels(const void* pKey, u32 width, u32 height, u32 clearRgba) {
        Recorder& R = rec();
        targetBegin(pKey, 0.0f, 0.0f, clearRgba);
        NebulaFramePass& rPass = store()->mPasses.mData[R.mOpenDraw];
        rPass.width = width;
        rPass.height = height;
        rPass.pixels = 1;
    }

    void targetBeginOverFrame(const void* pKey, f32 across, f32 down, u32 clearRgba, const void* pFrameKey,
                              NebulaTargetChannels channels, const void* pDepthKey) {
        Recorder& R = rec();
        targetBegin(pKey, across, down, clearRgba);
        NebulaFramePass& rPass = store()->mPasses.mData[R.mOpenDraw];
        rPass.over_frame_texture = RenderTexture::idOf(pFrameKey);
        rPass.over_frame_depth = RenderTexture::idOf(pDepthKey);
        rPass.over_frame_channels = channels;
    }

    void targetBeginPixelsOverFrame(const void* pKey, u32 width, u32 height, u32 clearRgba, const void* pFrameKey,
                                    NebulaTargetChannels channels, const void* pDepthKey) {
        Recorder& R = rec();
        targetBeginOverFrame(pKey, 0.0f, 0.0f, clearRgba, pFrameKey, channels, pDepthKey);
        NebulaFramePass& rPass = store()->mPasses.mData[R.mOpenDraw];
        rPass.width = width;
        rPass.height = height;
        rPass.pixels = 1;
    }

    void targetEnd(const void*, NebulaTargetChannels channels) {
        Recorder& R = rec();
        Store* pStore = store();
        // Every pass into the target carries what its picture holds.
        for (u32 i = pStore->mPasses.mCount; i != 0; i--) {
            NebulaFramePass& rPass = pStore->mPasses.mData[i - 1];
            if (rPass.target != R.mTarget) {
                break;
            }
            rPass.channels = channels;
        }
        R.mOpenDraw = -1;
        R.mSeam = false;
        R.mTarget = 0;
        R.mLayer = R.mMainLayer;
    }

    void clear(u32 clearRgba, u32 channels) {
        NebulaFramePass& rPass = addPass(NEBULA_PASS_CLEAR);
        rPass.clear_rgba = clearRgba;
        rPass.clear_channels = static_cast< u8 >(channels);
    }

    void clearFrame(u32 clearRgba, u32 channels) {
        clear(clearRgba, channels);
    }

    void registerPipelineList() {
        GameAssets::File file;
        if (!GameAssets::open("/NebulaData/Pipelines.bin", &file)) {
            return;
        }
        // The file's format: nebula_frame_list.h NEBULA_PIPELINE_FILE_MAGIC. Records follow each other unaligned.
        const u8* pBytes = static_cast< const u8* >(GameAssets::map(file.mEntry));
        const u32 length = static_cast< u32 >(file.mLength);
        if (length < NEBULA_PIPELINE_FILE_HEADER_BYTES || memcmp(pBytes, NEBULA_PIPELINE_FILE_MAGIC, 8) != 0) {
            return;
        }
        u32 count;
        memcpy(&count, pBytes + 8, sizeof(count));
        u32 at = NEBULA_PIPELINE_FILE_HEADER_BYTES;
        const NebulaHostServices* pHost = nebula_host();
        for (u32 i = 0; i < count; i++) {
            if (length - at < NEBULA_PIPELINE_RECORD_BYTES) {
                return;
            }
            NebulaPipelineDesc desc;
            memcpy(&desc.vertex, pBytes + at, 8);
            memcpy(&desc.pixel, pBytes + at + 8, 8);
            memcpy(&desc.state, pBytes + at + 16, 4);
            memcpy(&desc.input_count, pBytes + at + 20, 4);
            memcpy(&desc.position_stride, pBytes + at + 24, 4);
            at += NEBULA_PIPELINE_RECORD_BYTES;
            if ((length - at) / NEBULA_LAYOUT_INPUT_BYTES < desc.input_count) {
                return;
            }
            NebulaLayoutInput* pInputs = layoutRoom(cLayoutRoomBuild, desc.input_count);
            memcpy(pInputs, pBytes + at, desc.input_count * sizeof(NebulaLayoutInput));
            at += desc.input_count * NEBULA_LAYOUT_INPUT_BYTES;
            pHost->pipeline_register(pHost->user, &desc, pInputs);
            if (desc.pixel == (NEBULA_PROGRAM_SITE | static_cast< u64 >(NEBULA_SHADER_PARTICLE) << 1)) {
                // Dynamic emitters choose this form only after proving their alpha test cannot reject. Prepare both
                // forms with the existing particle state list, before play, so the optimization adds no first-use hitch.
                desc.state |= NEBULA_STATE_PIXEL_SHADING;
                pHost->pipeline_register(pHost->user, &desc, pInputs);
            }
        }
    }

    u32 registerPipeline(const NebulaPipelineDesc& rDesc, const NebulaLayoutInput* pInputs) {
        TablesHeld held;
        return registerHeld(rDesc, pInputs);
    }

    static u32 registerHeld(const NebulaPipelineDesc& rDesc, const NebulaLayoutInput* pInputs) {
        const u32 id = host()->pipeline_register(host()->user, &rDesc, pInputs);
        if (id != NEBULA_NONE32) {
            while (sPipelineStates.mCount <= id) {
                sPipelineStates.add() = 0;
            }
            sPipelineStates.mData[id] = rDesc.state;
        }
        return id;
    }

    u32 textureTable(const NebulaFrameTexture* pList, u32 count) {
        TablesHeld held;
        const u32 id = host()->texture_table(host()->user, pList, count);
        bool target = false;
        for (u32 i = 0; i < count && !target; i++) {
            target = (pList[i].texture & NEBULA_TEXTURE_TARGET) != 0;
        }
        if (!target || id == NEBULA_NONE32) {
            return id;
        }
        while (sTableFirst.mCount <= id) {
            sTableFirst.add() = 0;
        }
        if (sTableFirst.mData[id] == 0) {
            sTableFirst.mData[id] = sTableTargets.mCount + 1;
            const u32 first = sTableTargets.mCount;
            for (u32 i = 0; i < count; i++) {
                if ((pList[i].texture & NEBULA_TEXTURE_TARGET) != 0) {
                    addKey(sTableTargets, first, pList[i].texture);
                }
            }
            sTableTargets.add() = 0;
        }
        return id;
    }

    void copyFrame(const void* pKey, bool listOnly) {
        const u32 texture = RenderTexture::idOf(pKey);
        NebulaFramePass& rPass = addPass(NEBULA_PASS_COPY_FRAME);
        rPass.target = texture;
        rPass.arg0 = listOnly ? NEBULA_COPY_LIST_ONLY : 0u;
    }

    void copyEye(const void* pKey, u32 eye, u32 serial) {
        const u32 texture = RenderTexture::idOf(pKey);
        NebulaFramePass& rPass = addPass(NEBULA_PASS_COPY_FRAME);
        rPass.target = texture;
        rPass.arg0 = NEBULA_COPY_XR_EYE | (eye & 1u) << NEBULA_COPY_XR_EYE_SHIFT;
        rPass.arg1 = serial;
    }

    void copyFrameWide(const void* pKey) {
        const u32 texture = RenderTexture::idOf(pKey);
        NebulaFramePass& rPass = addPass(NEBULA_PASS_COPY_FRAME);
        rPass.target = texture;
        rPass.arg0 = NEBULA_COPY_WIDE;
    }

    // The layer's ends are marks on passes (NebulaFramePass.reserved), so that they hold through the chunks' join.
    static void layerMark(u8 mark) {
        NebulaFramePass& rPass = addPass(NEBULA_PASS_DRAW);
        rPass.first_item = store()->mItems.mCount;
        rPass.reserved = mark;
    }

    void layerBegin() {
        layerMark(cLayerBegin);
    }

    void layerEnd() {
        layerMark(cLayerEnd);
    }

    void layerAgain() {
        layerMark(cLayerAgain);
    }

    void copyDepth(const void* pKey) {
        const u32 texture = RenderTexture::idOf(pKey);
        NebulaFramePass& rPass = addPass(NEBULA_PASS_COPY_DEPTH);
        rPass.target = texture;
    }

    void takeFrame(const void* pKey) {
        const u32 texture = RenderTexture::idOf(pKey);
        NebulaFramePass& rPass = addPass(NEBULA_PASS_TAKE_FRAME);
        rPass.target = texture;
    }

    void show() {
        addPass(NEBULA_PASS_SHOW);
    }

    void sceneBegin(const f32 (*pView)[4]) {
        if (sChunk != nullptr) {
            NEBULA_PANIC("Frame: the scene begun inside a category run recorded on its own (G3.6 part 2c)");
        }
        Recorder& R = rec();
        Store* pStore = store();
        pStore->mList.flags |= NEBULA_FRAME_HAS_SCENE;
        NebulaFramePass& rPass = addPass(NEBULA_PASS_SCENE_BEGIN);
        R.mSceneBegin = pStore->mPasses.mCount - 1;
        R.mMainLayer = NEBULA_LAYER_SCENE;
        R.mLayer = NEBULA_LAYER_SCENE;
        R.mOpenDraw = -1;
        R.mSeam = false;
        rPass.scene_camera = NEBULA_NONE32;
        rPass.scene_view = NEBULA_NONE32;
        if (pView != nullptr) {
            R.mSceneCamera = camera(pView, NEBULA_CAMERA_SCENE);
            R.mSceneView = viewId();
            rPass.scene_camera = R.mSceneCamera;
            rPass.scene_view = R.mSceneView;
            if (pView[3][3] != 0.0f) {
                // The player's up in the eye space of the scene's view.
                const f32 x = pView[0][0] * pView[3][0] + pView[0][1] * pView[3][1] + pView[0][2] * pView[3][2];
                const f32 y = pView[1][0] * pView[3][0] + pView[1][1] * pView[3][1] + pView[1][2] * pView[3][2];
                const f32 z = pView[2][0] * pView[3][0] + pView[2][1] * pView[3][1] + pView[2][2] * pView[3][2];
                const f32 squared = x * x + y * y + z * z;
                if (squared > 0.0f) {
                    const f32 scale = 1.0f / __builtin_sqrtf(squared);
                    pStore->mList.sky_up[0] = x * scale;
                    pStore->mList.sky_up[1] = y * scale;
                    pStore->mList.sky_up[2] = z * scale;
                    pStore->mList.sky_up_known = 1;
                }
            }
        }
    }

    void sceneByWater(const f32* pPoint, const f32* pUp, bool inWater) {
        NebulaFrameList& rList = store()->mList;
        rList.flags |= inWater ? NEBULA_FRAME_CAMERA_IN_WATER : 0u;
        for (u32 k = 0; k < 3; k++) {
            rList.water_point[k] = pPoint[k];
            rList.water_up[k] = pUp[k];
        }
    }

    void sceneView() {
        if (sChunk != nullptr) {
            NEBULA_PANIC("Frame: the scene's view set inside a category run recorded on its own (G3.6 part 2c)");
        }
        Recorder& R = rec();
        if (R.mSceneBegin == NEBULA_NONE32) {
            return;
        }
        R.mSceneView = viewId();
        NebulaFramePass& rPass = store()->mPasses.mData[R.mSceneBegin];
        if (rPass.scene_camera != NEBULA_NONE32) {
            rPass.scene_view = R.mSceneView;
        }
    }

    // The open sort run's last entry ends at the items so far.
    void sortClose(Store* pStore) {
        Recorder& R = rec();
        const NebulaFrameSortRun& rRun = pStore->mSortRuns.mData[R.mSortRun];
        if (rRun.entry_count != 0) {
            NebulaFrameSortEntry& rEntry = pStore->mSortEntries.mData[rRun.first_entry + rRun.entry_count - 1];
            rEntry.item_count = pStore->mItems.mCount - rEntry.first_item;
        }
    }

    void sortBegin(u32 camera) {
        Recorder& R = rec();
        Store* pStore = store();
        R.mSortRun = pStore->mSortRuns.mCount;
        NebulaFrameSortRun& rRun = pStore->mSortRuns.add();
        rRun.pass = NEBULA_NONE32;
        rRun.camera = camera;
        rRun.first_entry = pStore->mSortEntries.mCount;
        rRun.entry_count = 0;
    }

    void sortEntry(const f32* pPoint, f32 bias, u32 rank) {
        Recorder& R = rec();
        if (R.mSortRun == NEBULA_NONE32) {
            return;
        }
        Store* pStore = store();
        sortClose(pStore);
        NebulaFrameSortEntry& rEntry = pStore->mSortEntries.add();
        rEntry.first_item = pStore->mItems.mCount;
        rEntry.item_count = 0;
        rEntry.rank = rank;
        rEntry.point[0] = pPoint[0];
        rEntry.point[1] = pPoint[1];
        rEntry.point[2] = pPoint[2];
        rEntry.bias = bias;
        pStore->mSortRuns.mData[R.mSortRun].entry_count++;
    }

    void sortEnd() {
        Recorder& R = rec();
        if (R.mSortRun == NEBULA_NONE32) {
            return;
        }
        Store* pStore = store();
        sortClose(pStore);
        NebulaFrameSortRun& rRun = pStore->mSortRuns.mData[R.mSortRun];
        // The run is the draw pass open at its end's when every entry's draws are in it; else, or with no draw, it is
        // drawn in the game's order and not listed.
        const u32 first = rRun.entry_count != 0 ? pStore->mSortEntries.mData[rRun.first_entry].first_item : 0;
        if (R.mOpenDraw >= 0 && rRun.entry_count != 0 && first < pStore->mItems.mCount &&
            pStore->mPasses.mData[R.mOpenDraw].first_item <= first) {
            rRun.pass = static_cast< u32 >(R.mOpenDraw);
        } else {
            pStore->mSortEntries.mCount = rRun.first_entry;
            pStore->mSortRuns.mCount = R.mSortRun;
        }
        R.mSortRun = NEBULA_NONE32;
    }

    void opaqueEnd() {
        Recorder& R = rec();
        NebulaFramePass& rPass = addPass(NEBULA_PASS_OPAQUE_END);
        rPass.scene_camera = R.mSceneCamera;
        rPass.scene_view = viewId();
    }

    void sceneEnd() {
        Recorder& R = rec();
        NebulaFramePass& rPass = addPass(NEBULA_PASS_SCENE_END);
        rPass.scene_camera = R.mSceneCamera;
        rPass.scene_view = R.mSceneView;
        R.mMainLayer = NEBULA_LAYER_SCREEN;
        R.mLayer = NEBULA_LAYER_SCREEN;
    }

    void scene2D(bool) {
        Recorder& R = rec();
        R.mOpenDraw = -1;
        R.mSeam = false;
        setObject(0, 0);
    }

    void splitViews() {
        store()->mList.flags |= NEBULA_FRAME_SPLIT_VIEWS;
    }

    void window(f32 left, f32 top, f32 width, f32 height) {
        Recorder& R = rec();
        R.mWindow[0] = left;
        R.mWindow[1] = top;
        R.mWindow[2] = width;
        R.mWindow[3] = height;
        R.mWindowed = true;
        R.mViewListed = false;
    }

    void windowEnd() {
        Recorder& R = rec();
        R.mWindowed = false;
        R.mViewListed = false;
    }

    void mirror(bool begin) {
        Recorder& R = rec();
        R.mMainLayer = begin ? NEBULA_LAYER_MIRROR : NEBULA_LAYER_SCENE;
        if (R.mTarget == 0) {
            R.mLayer = R.mMainLayer;
        }
        R.mOpenDraw = -1;
        R.mSeam = false;
        setObject(0, 0);
    }

    // A phase's draws made outside any object (the silhouette fill, the mirror's fill) start from no object, so their
    // numbers do not depend on how many draws the object drawn last made.
    void phase(u8 phase) {
        Recorder& R = rec();
        R.mPhase = phase;
        R.mOpenDraw = -1;
        R.mSeam = false;
        setObject(0, 0);
    }

    static void categoryRun(u8 category) {
        Store* pStore = store();
        Grown< u32 >& rRuns = pStore->mCategories;
        if (rRuns.mCount >= 2 && rRuns.mData[rRuns.mCount - 1] == category) {
            return;  // the run goes on
        }
        if (rRuns.mCount >= 2 && rRuns.mData[rRuns.mCount - 2] == pStore->mItems.mCount) {
            rRuns.mData[rRuns.mCount - 1] = category;  // the run before held no draw
            return;
        }
        rRuns.add() = pStore->mItems.mCount;
        rRuns.add() = category;
    }

    void category(u8 category) {
        if (sJobs.mCount != 0 && sRecorder == &sMainRecorder) {
            NEBULA_PANIC("Frame: a category run on the main writer with deferred runs not recorded (G3.6 part 2c-3)");
        }
        if (category != 0 && sChunk == nullptr && sRecorder == &sMainRecorder &&
            sPaths.of(RenderPath::Group_FrameChunks) == RenderPath::Path_New) {
            chunkBegin();
        }
        categoryRun(category);
        if (category == 0 && sChunk != nullptr) {
            chunkEnd();
        }
    }

    bool deferChunk(u8 category) {
        if (category == 0 || sChunk != nullptr || sRecorder != &sMainRecorder ||
            sPaths.of(RenderPath::Group_FrameChunks) != RenderPath::Path_New) {
            return false;
        }
        const Recorder& M = sMainRecorder;
        Writer* const pWriter = chunkStart();
        if (pWriter == nullptr) {
            return false;
        }
        Store* const pChunk = store();
        useWriter(nullptr);
        Store* const pMain = M.mCurrent;
        ChunkJob& rJob = sJobs.add();
        rJob.mWriter = pWriter;
        rJob.mMark = pMain->mMarks.mCount - 1;
        rJob.mCategory = category;
        rJob.mLayer = M.mLayer;
        rJob.mMainLayer = M.mMainLayer;
        rJob.mPhase = M.mPhase;
        chunkLink(pMain, pMain->mMarks.mData[rJob.mMark], pChunk);
        return true;
    }

    u32 deferredChunks() {
        return sJobs.mCount;
    }

    void runChunks(u32 groupCount, const u32* pGroupOf, void (*draw)(void* context, u32 job), void* context) {
        const u32 jobs = sJobs.mCount;
        if (jobs == 0) {
            return;
        }
        if (sRecorder != &sMainRecorder || sChunk != nullptr) {
            NEBULA_PANIC("Frame: the deferred category runs recorded from inside one (G3.6 part 2c-3)");
        }
        // Each group's jobs in their order: built back to front, each job put first in its group.
        sGroupFirst.mCount = 0;
        sJobNext.mCount = 0;
        u32* const pFirst = sGroupFirst.addRun(groupCount);
        u32* const pNext = sJobNext.addRun(jobs);
        for (u32 g = 0; g < groupCount; g++) {
            pFirst[g] = NEBULA_NONE32;
        }
        for (u32 job = jobs; job-- != 0;) {
            const u32 group = pGroupOf[job];
            if (group >= groupCount) {
                NEBULA_PANIC("Frame: a deferred category run's group %u of %u (G3.6 part 2c-3)", group, groupCount);
            }
            pNext[job] = pFirst[group];
            pFirst[group] = job;
        }
        ChunkPass pass;
        pass.mpMain = sMainRecorder.mCurrent;
        pass.mpFirst = pFirst;
        pass.mpNext = pNext;
        pass.mDraw = draw;
        pass.mpContext = context;
#if defined(NEBULA_PLAIN_MODULE)
        // On the workers in the plain module only: a mod's hook may run in any draw and was written for the game thread.
        if (groupCount > 1) {
            NebulaHost::parallelFor(groupCount, 1, &recordGroups, &pass);
        } else {
            recordGroups(&pass, 0, groupCount);
        }
#else
        recordGroups(&pass, 0, groupCount);
#endif
        sJobs.mCount = 0;
    }

    void bloom(u32 kind, const f32* pValues, u32 channel, f32 ring) {
        u32 first = 0;
        if (pValues != nullptr) {
            Grown< InstanceRow >& rRows = store()->mInstanceRows;
            first = rRows.mCount;
            memcpy(rRows.addRun(1), pValues, sizeof(InstanceRow));
        }
        NebulaFramePass& rPass = addPass(static_cast< u8 >(kind));
        rPass.first_item = first;
        rPass.item_count = pValues != nullptr ? 1 : 0;
        rPass.arg0 = channel;
        __builtin_memcpy(&rPass.arg1, &ring, sizeof(rPass.arg1));
    }

    void post(u32 program, const f32 (*pRows)[4], const u32* pTextures) {
        Grown< InstanceRow >& rRows = store()->mInstanceRows;
        const u32 first = rRows.mCount;
        const u32 count = pTextures != nullptr ? 5u : 4u;
        InstanceRow* const pTo = rRows.addRun(count);
        memcpy(pTo, pRows, 4 * sizeof(InstanceRow));
        if (pTextures != nullptr) {
            memcpy(pTo + 4, pTextures, sizeof(InstanceRow));  // the pass's four pictures' texture ids (draw.post 1.1)
        }
        NebulaFramePass& rPass = addPass(NEBULA_PASS_POST);
        rPass.arg0 = program;
        rPass.first_item = first;
        rPass.item_count = count;
    }

    void native(u32 point, void (*fn)(void*, const NebulaFrame*), void* pUser) {
        Grown< NebulaCall >& rCalls = store()->mNativeCalls;
        const u32 index = rCalls.mCount;
        NebulaCall& rCall = rCalls.add();
        rCall.fn = fn;
        rCall.user = pUser;
        NebulaFramePass& rPass = addPass(NEBULA_PASS_NATIVE);
        rPass.arg0 = point;
        rPass.first_item = index;
        rPass.item_count = 1;
    }

    void cameraCut(u32 cuts) {
        // The cuts are the list's (its camera_epoch), whichever writer records the run they come in: the main writer's,
        // which the list is handed over with (G3.6). A cut comes from the game thread (the camera's step, a mod's view).
        sMainRecorder.mCuts = cuts;
    }

    void worldSteps(u32 steps) { sMainRecorder.mWorldSteps = steps; }

}  // namespace Frame

namespace FrameRing {
    void* vertices(u32 bytes, u32* pAt) {
        Store* pStore = store();
        const u32 at = (pStore->mRingBytes + 15u) & ~15u;
        if (at + bytes > pStore->mRingRoom) {
            // From 64 KB, as a store's first page: most chunk stores write a few draws' vertices.
            u32 room = pStore->mRingRoom != 0 ? pStore->mRingRoom * 2 : cFirstPageBytes;
            while (at + bytes > room) {
                room *= 2;
            }
            size_t got;
            pStore->mRingVertices = static_cast< u8* >(blockResize(pStore->mRingVertices, pStore->mRingRoom, room, &got, "a frame's ring"));
            pStore->mRingRoom = static_cast< u32 >(got);
        }
        pStore->mRingBytes = at + bytes;
        *pAt = at;
        return pStore->mRingVertices + at;
    }

    u32* indices(u32 count, u32* pFirst) {
        Store* pStore = store();
        Grown< u32 >& rRing = pStore->mRingIndices;
        if (rRing.mCount + count > rRing.mRoom) {
            u32 room = rRing.mRoom != 0 ? rRing.mRoom * 2 : 1u << 16;
            while (rRing.mCount + count > room) {
                room *= 2;
            }
            rRing.reserve(room);
        }
        *pFirst = rRing.mCount;
        rRing.mCount += count;
        return rRing.mData + *pFirst;
    }

    void* instanceRows(u32 count, u32* pFirst) {
        Grown< InstanceRow >& rRows = store()->mInstanceRows;
        if (rRows.mCount + count > rRows.mRoom) {
            u32 room = rRows.mRoom != 0 ? rRows.mRoom : 1024;
            while (rRows.mCount + count > room) {
                room *= 2;
            }
            rRows.reserve(room);
        }
        *pFirst = rRows.mCount;
        rRows.mCount += count;
        return rRows.mData + *pFirst;
    }

    u32 instanceRowCount() {
        return store()->mInstanceRows.mCount;
    }
}  // namespace FrameRing
