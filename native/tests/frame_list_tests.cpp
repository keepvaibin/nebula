// SPDX-License-Identifier: GPL-3.0-only
// The frame-list writer (Game/Render/FrameList.cpp) against the list the renderer reads (nebula_frame_list.h): passes
// and their items, categories by run, cameras once each, world lights ascending by id with the newest values, a camera
// cut on one list only; a list the renderer holds is never written again and one it
// let go is, from empty; frame memory aligned and reused, its pages in addresses of their own (not the heap), given back
// when idle and taken again at the same addresses; the ring past its first room, it and the lists of 64 KB and more in
// the same addresses; and Pipelines.bin read whole,
// with a short or lying file read no further than its end.
#include "Game/Render/FrameList.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/StringUtil.hpp"

#include "frame_pages_host.hpp"
#include "test_support.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    // What the host was handed.
    NebulaFrameList* sSubmitted[8];
    u32 sSubmitCount;
    u32 sRegistered;
    u32 sRegisteredInputs;

    // Pipelines.bin as the store serves it: in its own block, exactly its length, so a read past it is a read past
    // the block (the address sanitizer build reports it).
    u8* sPipelineFile;
    u32 sPipelineLength;

    bool sHeapEmpty;  // the host's heap has nothing left
    u32 sHeapPageSized;  // blocks the heap gave of a frame page's length (64 KB to 1 MB)

    void countHeap(void* p, size_t size) {
        if (p == nullptr && size >= (64u << 10) && size <= (1u << 20)) {
            sHeapPageSized++;
        }
    }
    // The heap's blocks in use and their bytes: what texts/7001 reads of the process's.
    std::map< void*, size_t > sHeapBlocks;
    u64 sHeapLive;

    void heapLost(void* p) {
        const auto at = sHeapBlocks.find(p);
        if (at != sHeapBlocks.end()) {
            sHeapLive -= at->second;
            sHeapBlocks.erase(at);
        }
    }
    void heapGot(void* p, size_t size) {
        if (p != nullptr) {
            sHeapBlocks[p] = size;
            sHeapLive += size;
        }
    }
    void* heapAlloc(void*, size_t size) {
        countHeap(nullptr, size);
        void* const pNew = sHeapEmpty ? nullptr : malloc(size);
        heapGot(pNew, size);
        return pNew;
    }
    void* heapRealloc(void*, void* p, size_t size) {
        countHeap(p, size);
        heapLost(p);
        void* const pNew = realloc(p, size);
        heapGot(pNew, size);
        return pNew;
    }

    using frame_pages_host::inSpan;
    using frame_pages_host::sCommitted;
    using frame_pages_host::sHighest;
    using frame_pages_host::sReserveCalls;
    void heapFree(void*, void* p) {
        heapLost(p);
        free(p);
    }
    void log(void*, const char*) {
    }
    uint32_t option(void*, uint32_t) {
        return 0;
    }
    void gameStage(void*, const char*) {
    }
    uint32_t pipelineRegister(void*, const NebulaPipelineDesc* pDesc, const NebulaLayoutInput* pInputs) {
        sRegistered++;
        sRegisteredInputs += pDesc->input_count;
        // Every input read as written: semantic = record number, offset = input number.
        for (u32 i = 0; i < pDesc->input_count; i++) {
            if (pInputs[i].offset != i || pInputs[i].semantic != pDesc->state) {
                sFailures++;
                printf("FAIL pipeline input %u of record %u read wrong\n", i, pDesc->state);
            }
        }
        return sRegistered;
    }
    bool sReleaseAtOnce;  // the renderer lets each list go as it is handed over
    u32 sLastItemCount;   // the last list handed over: its items, and the last item's mesh
    u32 sLastItemMesh;

    void submitFrame(void*, NebulaFrameList* pList) {
        sLastItemCount = pList->item_count;
        sLastItemMesh = pList->item_count != 0 ? pList->items[pList->item_count - 1].mesh : 0;
        if (sReleaseAtOnce) {
            pList->released = 1;
        }
        sSubmitted[sSubmitCount % 8] = pList;  // the last eight (lastList)
        sSubmitCount++;
    }

    // svc.display: the display lists handed over, by output, and the pictures asked for them.
    NebulaFrameList* sDisplayLists[16];
    NebulaOutputPicture sDisplayPicture;
    u32 sDisplayOutput;
    u32 sDisplayCount;

    void outputSubmit(void*, uint32_t output, const NebulaOutputPicture* pPicture, NebulaFrameList* pList) {
        sDisplayOutput = output;
        sDisplayPicture = *pPicture;
        sDisplayLists[sDisplayCount % 16] = pList;
        sDisplayCount++;
    }

    NebulaHostServices sHost;

    const f32 cView[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const f32 cOtherView[3][4] = {{1, 0, 0, 5}, {0, 1, 0, 0}, {0, 0, 1, 0}};

    NebulaFrameList* lastList() {
        return sSubmitted[(sSubmitCount - 1) % 8];
    }

    // Pipelines.bin: `count` records claimed, `written` of them present, record r with r + 1 inputs.
    void makePipelineFile(u32 count, u32 written, u32 cut) {
        static u8 sBytes[4096];
        u32 at = 0;
        memcpy(sBytes, NEBULA_PIPELINE_FILE_MAGIC, 8);
        memcpy(sBytes + 8, &count, 4);
        memset(sBytes + 12, 0, 4);
        at = NEBULA_PIPELINE_FILE_HEADER_BYTES;
        for (u32 r = 0; r < written; r++) {
            const u64 vertex = 0x100 + r;
            const u64 pixel = 0x200 + r;
            const u32 state = r;
            const u32 inputs = r + 1;
            const u32 stride = 12;
            memcpy(sBytes + at, &vertex, 8);
            memcpy(sBytes + at + 8, &pixel, 8);
            memcpy(sBytes + at + 16, &state, 4);
            memcpy(sBytes + at + 20, &inputs, 4);
            memcpy(sBytes + at + 24, &stride, 4);
            at += NEBULA_PIPELINE_RECORD_BYTES;
            for (u32 i = 0; i < inputs; i++) {
                NebulaLayoutInput input = {};
                input.semantic = static_cast< uint16_t >(r);
                input.offset = i;
                memcpy(sBytes + at, &input, NEBULA_LAYOUT_INPUT_BYTES);
                at += NEBULA_LAYOUT_INPUT_BYTES;
            }
        }
        sPipelineLength = at > cut ? cut : at;
        free(sPipelineFile);
        sPipelineFile = static_cast< u8* >(malloc(sPipelineLength));
        memcpy(sPipelineFile, sBytes, sPipelineLength);
    }
}  // namespace

extern "C" const NebulaHostServices* nebula_host(void) {
    return &sHost;
}

// What FrameList.cpp takes from the rest of the game.
namespace RenderTexture {
    u32 idOf(const void* pImage) {
        return static_cast< u32 >(reinterpret_cast< uintptr_t >(pImage) & 0xFFFF);
    }
}  // namespace RenderTexture
namespace GameAssets {
    bool open(const char*, File* pFile) {
        if (sPipelineFile == nullptr) {
            return false;
        }
        pFile->mEntry = 1;
        pFile->mLength = sPipelineLength;
        return true;
    }
    const void* map(s32) {
        return sPipelineFile;
    }
}  // namespace GameAssets
namespace MR {
    FormattedName::FormattedName(const char* pFormat, ...) : mText(mInline) {
        va_list args;
        va_start(args, pFormat);
        vsnprintf(mInline, sizeof(mInline), pFormat, args);
        va_end(args);
    }
    FormattedName::~FormattedName() {
    }
}  // namespace MR
// Material.cpp's mesh layouts, for Frame::sitePipeline(shader, state, mesh), which this test does not reach.
u64 meshLayoutKey(const NebulaModelMesh&) {
    NEBULA_PANIC("meshLayoutKey is not part of this test");
}
void meshLayoutInput(NebulaPipelineDesc*, NebulaLayoutInput*, u16, const NebulaModelMesh&) {
    NEBULA_PANIC("meshLayoutInput is not part of this test");
}
// The layout rooms (MR::GrowBuffer) come from the arenas: the C library's memory here.
NebulaArena* NebulaArena::sRoot = nullptr;
NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}
// The global new[], so the delete[] the code under test uses matches it (the address sanitizer checks the pair).
void* operator new[](size_t size, NebulaArena*, int) {
    return ::operator new[](size);
}

int main() {
    sHost.size = sizeof(sHost);
    sHost.version = NEBULA_GAME_API_VERSION;
    sHost.heap_alloc = heapAlloc;
    sHost.heap_realloc = heapRealloc;
    sHost.heap_free = heapFree;
    frame_pages_host::install(sHost);
    sHost.log = log;
    sHost.option = option;
    sHost.game_stage = gameStage;
    sHost.pipeline_register = pipelineRegister;
    sHost.submit_frame = submitFrame;
    sHost.output_submit = outputSubmit;

    Frame::initDefaults();

    // Frame 1: a clear, a draw pass of three items in two categories, a show; cameras, world lights, a cut.
    const u32 number = Frame::number();
    Frame::begin();
    Frame::clear(0x204060FF, NEBULA_CLEAR_COLOR | NEBULA_CLEAR_DEPTH);
    Frame::category(2);
    Frame::addItem().mesh = 11;
    Frame::addItem().mesh = 12;
    Frame::category(5);
    Frame::category(3);  // a run with no draw takes the next category
    Frame::addItem().mesh = 13;
    expect(Frame::camera(cView, 1) == Frame::camera(cView, 1), "an equal camera is one entry");
    expect(Frame::camera(cView, 1) != Frame::camera(cView, 2), "another role is another camera");
    expect(Frame::camera(cOtherView, 1) != Frame::camera(cView, 1), "another view is another camera");
    Frame::cameraCut(7);
    Frame::worldSteps(41);
    Frame::show();
    Frame::end();

    expect(sSubmitCount == 1, "one list handed over");
    expect(Frame::number() == number + 1, "the frame number goes on");
    NebulaFrameList* const pFirst = lastList();
    expect(pFirst->released == 0, "a list is handed over held");
    expect(pFirst->pass_count == 3, "clear, draw, show");
    if (pFirst->pass_count == 3) {
        expect(pFirst->passes[0].kind == NEBULA_PASS_CLEAR && pFirst->passes[0].clear_rgba == 0x204060FF &&
                   pFirst->passes[0].clear_channels == 5,
               "the clear pass as asked");
        expect(pFirst->passes[1].kind == NEBULA_PASS_DRAW && pFirst->passes[1].first_item == 0 &&
                   pFirst->passes[1].item_count == 3,
               "the draw pass holds its three items");
        expect(pFirst->passes[2].kind == NEBULA_PASS_SHOW, "the show pass last");
    }
    expect(pFirst->item_count == 3 && pFirst->items[0].mesh == 11 && pFirst->items[2].mesh == 13, "the items in order");
    const u32 cat0 = (pFirst->items[0].flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
    const u32 cat1 = (pFirst->items[1].flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
    const u32 cat2 = (pFirst->items[2].flags & NEBULA_ITEM_CATEGORY_MASK) >> NEBULA_ITEM_CATEGORY_SHIFT;
    expect(cat0 == 2 && cat1 == 2 && cat2 == 3, "each item's category by its run");
    expect(pFirst->camera_count == 3, "three cameras");
    expect(pFirst->camera_epoch == 7, "the cuts so far on the list");
    expect(pFirst->world_steps == 41, "the world's steps on the list");

    // Frame memory: aligned as asked; a block past a page gets one of its own.
    Frame::begin();
    u8* const pSmall = static_cast< u8* >(Frame::arena(3, 1));
    u8* const pAligned = static_cast< u8* >(Frame::arena(100, 256));
    u8* const pBig = static_cast< u8* >(Frame::arena(3u << 20, 16));
    expect((reinterpret_cast< uintptr_t >(pAligned) & 255) == 0, "frame memory aligned as asked");
    // A block of a whole page or more at a large alignment fits the page made for it (never one page after another).
    u8* const pPageAligned = static_cast< u8* >(Frame::arena(1u << 20, 4096));
    expect((reinterpret_cast< uintptr_t >(pPageAligned) & 4095) == 0, "a page-sized block aligned to 4096");
    pPageAligned[(1u << 20) - 1] = 3;
    pSmall[0] = 1;
    pBig[0] = 1;
    pBig[(3u << 20) - 1] = 2;
    // The ring past its first room, and its indices past theirs: both in the frame pages' addresses (P-343), the heap
    // giving no block of a page's length for them.
    sHeapPageSized = 0;
    u32 at = 0;
    u8* const pRing = static_cast< u8* >(FrameRing::vertices(16, &at));
    memset(pRing, 0x5A, 16);
    u32 at2 = 0;
    u8* const pRing2 = static_cast< u8* >(FrameRing::vertices(3u << 20, &at2));
    pRing2[(3u << 20) - 1] = 1;
    u32 first = 0;
    u32* const pIndices = FrameRing::indices(100000, &first);
    pIndices[99999] = 7;
    Frame::addItem().mesh = 21;
    Frame::end();
    NebulaFrameList* const pSecond = lastList();
    expect(pSecond != pFirst, "a held list is not written again");
    expect(pFirst->item_count == 3 && pFirst->items[0].mesh == 11, "the held list is as it was");
    expect(pFirst->pass_count == 3 && pFirst->camera_count == 3, "the held list's passes and cameras stay");
    expect(pSecond->camera_epoch == 7, "a list with no cut since keeps the count");
    expect(pSecond->ring_vertex_bytes == at2 + (3u << 20) && (at2 & 15) == 0, "ring vertices 16-byte aligned, counted");
    expect(static_cast< const u8* >(pSecond->ring_vertices)[at] == 0x5A, "earlier ring bytes survive the ring's growth");
    expect(pSecond->ring_index_count == first + 100000 && pSecond->ring_indices[first + 99999] == 7, "ring indices kept");
    expect(inSpan(pSecond->ring_vertices) && inSpan(pSecond->ring_indices), "the ring and a list of 64 KB and more in the span");
    expect(sHeapPageSized == 0, "no block of a page's length from the heap for the ring or its indices");

    // The renderer lets the first go: the next frame writes it again, from empty, and its memory is reused.
    pFirst->released = 1;
    Frame::begin();
    void* const pAgain = Frame::arena(3, 1);
    Frame::addItem().mesh = 31;
    Frame::end();
    NebulaFrameList* const pThird = lastList();
    expect(pThird == pFirst, "a released list is written again");
    expect(pThird->released == 0, "and is held again");
    expect(pThird->item_count == 1 && pThird->items[0].mesh == 31, "from empty");
    expect(pThird->camera_count == 0 &&
               pThird->pass_count == 1,
           "nothing of its last frame left");
    expect(pAgain != nullptr, "frame memory again");

    // P-343: frame memory of up to a page's length lies in addresses of the host's memory services, one span for every
    // store, not in its heap; a block past a page has a page of its own from the heap.
    expect(sReserveCalls == 1, "one span of addresses for the frame pages");
    expect(inSpan(pSmall) && inSpan(pAligned) && inSpan(pAgain), "frame memory in the span");
    expect(!inSpan(pBig) && !inSpan(pPageAligned), "a block past a page's length from the heap");
    // A frame of 8 MB of blocks; then cIdleFrames and more of a few bytes each: the pages no list wrote in go back
    // (decommitted). 8 MB again takes the same addresses, and the heap gives no block of a page's length for it.
    sReleaseAtOnce = true;
    const auto bigFrame = [] {
        Frame::begin();
        for (u32 i = 0; i < 40; i++) {
            u8* const p = static_cast< u8* >(Frame::arena(200u << 10, 16));
            expect(inSpan(p), "a 200 KB block in the span");
            p[0] = 1;
            p[(200u << 10) - 1] = 2;
        }
        Frame::addItem().mesh = 51;
        Frame::end();
    };
    sHeapPageSized = 0;
    bigFrame();
    expect(sHeapPageSized == 0, "no frame page from the heap");
    const u64 committedBig = sCommitted;
    u8* const pHighestBig = sHighest;
    expect(committedBig >= (8u << 20), "8 MB of pages committed");
    for (u32 f = 0; f < 310; f++) {
        Frame::begin();
        static_cast< u8* >(Frame::arena(16, 16))[0] = 1;
        Frame::addItem().mesh = 52;
        Frame::end();
    }
    expect(sCommitted + (7u << 20) <= committedBig, "the idle pages decommitted");
    sHeapPageSized = 0;
    bigFrame();
    expect(sHeapPageSized == 0, "no frame page from the heap again");
    expect(sHighest == pHighestBig, "the pages again in the addresses given back");
    expect(sReserveCalls == 1, "still one span");
    // A store taken again every frame (each list let go of at once, as a renderer behind takes every store again within
    // frames) never goes idle: its lists' room goes back to what they needed since the last trim. A frame of 100,000
    // items (their list in the span), then cIdleFrames twice over of one item each: the pages they wrote go back (as
    // above, 9 MB of them here) and the items' room with them (7.6 MB of items).
    Frame::begin();
    for (u32 i = 0; i < 100000; i++) {
        Frame::addItem().mesh = 61;
    }
    Frame::end();
    const u64 committedItems = sCommitted;
    expect(committedItems >= (4u << 20), "100,000 items' room committed");
    for (u32 f = 0; f < 620; f++) {
        Frame::begin();
        Frame::addItem().mesh = 62;
        Frame::end();
    }
    expect(sCommitted + 100000u * sizeof(NebulaFrameItem) + (7u << 20) <= committedItems,
           "a busy store's lists back to what they need (P-343)");
    Frame::begin();
    for (u32 i = 0; i < 100000; i++) {
        Frame::addItem().mesh = 63;
    }
    Frame::end();
    expect(sLastItemCount == 100000 && sLastItemMesh == 63, "a trimmed list grows again");
    sReleaseAtOnce = false;

    // DUO1/F-034: a renderer holding more lists takes no more of the heap than each one's own record (8 KB): its lists of
    // 4 KB and more lie in the span with its pages. Let go of and idle, they go back, and the next lists take the same
    // addresses. In the heap those lists were 1,085 KB for these 24.
    {
        NebulaFrameList* held[24] = {};
        const auto holdLists = [&held](u32 mesh) {
            for (u32 l = 0; l < 24; l++) {
                Frame::begin();
                for (u32 i = 0; i < 40; i++) {
                    Frame::addItem().mesh = mesh + l * 40 + i;
                }
                static_cast< u8* >(Frame::arena(16, 16))[0] = 1;
                Frame::end();
                held[l] = lastList();
            }
            for (u32 l = 0; l < 24; l++) {
                bool kept = held[l]->item_count == 40 && inSpan(held[l]->items);
                for (u32 i = 0; kept && i < 40; i++) {
                    kept = held[l]->items[i].mesh == mesh + l * 40 + i;
                }
                expect(kept, "a held list's own 40 items, in the span");
            }
        };
        const auto settle = [] {
            sReleaseAtOnce = true;
            for (u32 f = 0; f < 1300; f++) {
                Frame::begin();
                Frame::addItem().mesh = 72;
                Frame::end();
            }
            sReleaseAtOnce = false;
        };
        const auto letGo = [&held, &settle] {
            for (NebulaFrameList*& rHeld : held) {  // each once: settled, its record is the heap's again
                if (rHeld != nullptr) {
                    rHeld->released = 1;
                    rHeld = nullptr;
                }
            }
            settle();
        };
        for (NebulaFrameList* const p : sSubmitted) {  // whatever the tests above still held
            p->released = 1;
        }
        settle();
        const u64 heapBefore = sHeapLive;
        const u64 heapMost = heapBefore + 24u * (12u << 10);
        const u64 committedBefore = sCommitted;
        holdLists(1000);
        const u64 committedHeld = sCommitted;
        expect(sHeapLive < heapMost, "24 lists held: the heap holds no more than a record for each (DUO1/F-034)");
        expect(committedHeld > committedBefore + (24u << 14), "their lists and pages committed in the span");
        u8* const pHighest = sHighest;
        letGo();
        // A run of each small class may stay for the next block of it.
        const u64 committedMost = committedBefore + 4u * (256u << 10);
        expect(committedHeld > committedMost, "what the lists held is more than what may stay");
        expect(sCommitted <= committedMost, "let go of and idle, they go back to the host");
        holdLists(5000);
        expect(sHighest == pHighest, "the next lists take the same addresses");
        expect(sHeapLive < heapMost, "and again no more than that");
        letGo();
        for (u32 round = 0; round < 6; round++) {
            holdLists(9000 + round);
            letGo();
        }
        expect(sHighest == pHighest && sHeapLive < heapMost, "nor does holding and letting go over and over");
        expect(sCommitted <= committedMost, "and it goes back every time");
        // One more list held each round, so runs are made at every place among the 64 KB pages.
        for (u32 count = 1; count <= 24; count++) {
            for (u32 l = 0; l < count; l++) {
                Frame::begin();
                for (u32 i = 0; i < 40u * count; i++) {
                    Frame::addItem().mesh = i;
                }
                static_cast< u8* >(Frame::arena(60u << 10, 16))[0] = 1;
                Frame::end();
                held[l] = lastList();
            }
            letGo();
        }
        expect(sCommitted <= committedMost, "nor is any kept however many lists of whatever length there were");
    }

    // A test's setting of the switch (FRAME-MODEL 2.7.3, set after begin) is the list's; the next list starts from main's
    // defaults again. No group is switched now (R3.13), so the setting is a set of bits no group reads.
    Frame::begin();
    Frame::setPaths(0x5u);
    expect(Frame::paths().mNew == 0x5u, "the list's setting");
    Frame::addItem().mesh = 41;
    Frame::end();
    Frame::begin();
    expect(Frame::paths().mNew == RenderPath::defaultNew(), "the next list by main's defaults");
    Frame::addItem().mesh = 42;
    Frame::end();

    // The world step's bodies in the water (RB-04): the next list carries a copy, the one after none; past the most, the
    // nearest NEBULA_WATER_CONTACTS_MOST.
    {
        NebulaWaterContact contacts[NEBULA_WATER_CONTACTS_MOST + 3] = {};
        for (u32 i = 0; i < NEBULA_WATER_CONTACTS_MOST + 3; i++) {
            contacts[i].now[1] = static_cast< float >(i);
            contacts[i].radius = 40.0f;
        }
        Frame::setWaterContacts(contacts, 2);
        contacts[0].now[1] = -1.0f;  // the caller's buffer is its own again
        Frame::begin();
        Frame::addItem().mesh = 43;
        Frame::end();
        const NebulaFrameList* pList = lastList();
        expect(pList->water_contact_count == 2 && pList->water_contacts != contacts && pList->water_contacts[0].now[1] == 0.0f &&
                   pList->water_contacts[1].now[1] == 1.0f && pList->water_contacts[1].radius == 40.0f,
               "a step's bodies in the water reach the next list, copied");
        // The renderer reads a list after the game's next step: the list keeps its own bodies.
        NebulaWaterContact moved[1] = {};
        moved[0].now[1] = 99.0f;
        Frame::setWaterContacts(moved, 1);
        expect(pList->water_contacts[0].now[1] == 0.0f, "a list keeps its bodies when the next step's are set");
        Frame::setWaterContacts(moved, 0);
        Frame::begin();
        Frame::addItem().mesh = 44;
        Frame::end();
        expect(lastList()->water_contact_count == 0, "a list after it has none (the world did not step)");
        Frame::setWaterContacts(contacts, NEBULA_WATER_CONTACTS_MOST + 3);
        Frame::begin();
        Frame::addItem().mesh = 45;
        Frame::end();
        expect(lastList()->water_contact_count == NEBULA_WATER_CONTACTS_MOST, "at most NEBULA_WATER_CONTACTS_MOST bodies");
    }

    // The stage's zones (RB-28): set once the scenario is chosen, carried by every list until the stage ends.
    {
        static NebulaZoneLayers zones[NEBULA_ZONES_MOST + 2] = {};
        for (u32 i = 0; i < NEBULA_ZONES_MOST + 2; i++) {
            zones[i].zone_hash = 1000u + i;
            zones[i].layers = 1u | (2u << i % 16u);
            zones[i].zone_id = static_cast< s32 >(i);
            zones[i].placement[0][3] = static_cast< float >(i) * 10.0f;
        }
        Frame::begin();
        Frame::addItem().mesh = 46;
        Frame::end();
        const NebulaFrameList* pBefore = lastList();
        expect(pBefore->zone_count == 0 && pBefore->scenario == 0, "no zones before a stage sets them");
        Frame::setZones(zones, 2, 3);
        zones[1].layers = 0;  // the caller's array is its own again
        Frame::begin();
        Frame::addItem().mesh = 47;
        Frame::end();
        const NebulaFrameList* pFirst = lastList();
        expect(pFirst->zone_count == 2 && pFirst->zones != zones && pFirst->scenario == 3 && pFirst->zones[1].zone_hash == 1001u &&
                   pFirst->zones[1].layers == (1u | 4u) && pFirst->zones[1].placement[0][3] == 10.0f,
               "the zones reach the next list, copied, with the scenario");
        const u32 stamp = pFirst->zones_stamp;
        expect(stamp != pBefore->zones_stamp, "the stamp moves when the zones are set");
        Frame::begin();
        Frame::addItem().mesh = 48;
        Frame::end();
        expect(lastList()->zone_count == 2 && lastList()->zones_stamp == stamp && lastList()->zones[0].zone_hash == 1000u,
               "a later list carries the same zones and stamp (they last the stage)");
        const NebulaZoneLayers* pKept = pFirst->zones;
        Frame::setZones(zones + 5, 1, 4);
        expect(pKept[0].zone_hash == 1000u, "a list keeps its zones when new ones are set");
        Frame::setZones(nullptr, 0, 0);
        Frame::begin();
        Frame::addItem().mesh = 49;
        Frame::end();
        expect(lastList()->zone_count == 0 && lastList()->scenario == 0 && lastList()->zones_stamp != stamp, "none once the stage ends");
        Frame::setZones(zones, NEBULA_ZONES_MOST + 2, 1);
        Frame::begin();
        Frame::addItem().mesh = 50;
        Frame::end();
        expect(lastList()->zone_count == NEBULA_ZONES_MOST, "at most NEBULA_ZONES_MOST zones");
        Frame::setZones(nullptr, 0, 0);
    }

    // svc.display: a display's picture is a list of its own after the step's. The step's list and the next one are
    // what they are without it, number() does not move, and four of an output's lists may be out at once.
    {
        sReleaseAtOnce = false;
        const auto step = [] {
            Frame::begin();
            Frame::clear(0x204060FF, NEBULA_CLEAR_COLOR | NEBULA_CLEAR_DEPTH);
            Frame::category(2);
            Frame::addItem().mesh = 61;
            (void)Frame::camera(cView, 1);
            Frame::addItem().mesh = 62;
            Frame::show();
            Frame::end();
            return lastList();
        };
        NebulaFrameList* const pAlone = step();
        const u32 before = Frame::number();
        NebulaOutputPicture picture = {};
        picture.width = 640;
        picture.height = 480;
        picture.clear = 0x010203FF;
        expect(Frame::displayBegin(1), "a display's list begins after the step's");
        Frame::category(2);
        Frame::addItem().mesh = 99;
        (void)Frame::camera(cOtherView, 1);
        Frame::show();
        Frame::displayEnd(picture);
        expect(sDisplayCount == 1 && sDisplayOutput == 1 && sDisplayPicture.width == 640 && sDisplayPicture.clear == 0x010203FF,
               "the list goes to its output with its picture");
        const NebulaFrameList* const pDisplay = sDisplayLists[0];
        expect(pDisplay->item_count == 1 && pDisplay->items[0].mesh == 99 && pDisplay->camera_count == 1, "it holds its own draws");
        expect(Frame::number() == before, "a display's list is no step of its own");
        NebulaFrameList* const pAfter = step();
        expect(pAfter->item_count == pAlone->item_count && pAfter->pass_count == pAlone->pass_count &&
                   pAfter->camera_count == pAlone->camera_count,
               "the step's list after a display's: as many passes, items and cameras");
        expect(memcmp(pAfter->items, pAlone->items, pAlone->item_count * sizeof(pAlone->items[0])) == 0, "the same items");
        expect(memcmp(pAfter->passes, pAlone->passes, pAlone->pass_count * sizeof(pAlone->passes[0])) == 0, "the same passes");
        expect(memcmp(pAfter->cameras, pAlone->cameras, pAlone->camera_count * sizeof(pAlone->cameras[0])) == 0, "the same cameras");

        for (u32 i = 1; i < 4; i++) {
            expect(Frame::displayBegin(1), "four of an output's lists out at once");
            Frame::show();
            Frame::displayEnd(picture);
        }
        expect(!Frame::displayBegin(1), "no fifth while four are held");
        expect(Frame::displayBegin(2), "another output's are counted apart");
        Frame::show();
        Frame::displayEnd(picture);
        sDisplayLists[1]->released = 1;
        expect(Frame::displayBegin(1), "one let go, the next is written");
        Frame::show();
        Frame::displayEnd(picture);
        for (u32 i = 0; i < sDisplayCount; i++) {
            sDisplayLists[i]->released = 1;
        }
        pAlone->released = 1;
        pAfter->released = 1;
    }

    // Pipelines.bin: whole; then claiming more records than it holds, cut inside a record and inside an input, and
    // claiming more inputs than are left. Each registers the whole records only and reads nothing past the end.
    makePipelineFile(3, 3, 100000);
    sRegistered = 0;
    sRegisteredInputs = 0;
    Frame::registerPipelineList();
    expect(sRegistered == 3 && sRegisteredInputs == 6, "every record of a whole file");
    const u32 whole = sPipelineLength;
    const u32 cuts[] = {whole - 1, whole - NEBULA_LAYOUT_INPUT_BYTES, NEBULA_PIPELINE_FILE_HEADER_BYTES + 5,
                        NEBULA_PIPELINE_FILE_HEADER_BYTES, 9, 0};
    for (u32 c = 0; c < sizeof(cuts) / sizeof(cuts[0]); c++) {
        makePipelineFile(3, 3, cuts[c]);
        sRegistered = 0;
        sRegisteredInputs = 0;
        Frame::registerPipelineList();
        expect(sRegistered <= 2, "a cut file registers only its whole records");
    }
    makePipelineFile(1000000, 2, 100000);
    sRegistered = 0;
    Frame::registerPipelineList();
    expect(sRegistered == 2, "a file claiming more records than it holds registers the ones it holds");

    if (sFailures == 0) {
        printf("frame list tests: all pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
