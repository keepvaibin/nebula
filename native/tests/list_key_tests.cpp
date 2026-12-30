// SPDX-License-Identifier: GPL-3.0-only
// What a cache of the list being written is keyed by, and when a material instance gets its id (G3.6 part 2b-ii).
//
// Frame::listId names the list being written: one number for each list, never reused. The caches that hold an index into
// the list (the pose's block, a site material's listed record, a material form's record) keep it, so two lists written in
// one frame (each list writer has its own, part 2c) never take each other's indexes, and the list a store holds for a
// later frame is another list. The frame's number is the same for all of them and is no key.
//
// A material instance's id is given when the material is made (init, startCopy), in the order made: it does not follow
// the order the draws come in.
#include "Game/Render/FrameList.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/StringUtil.hpp"

#include "test_support.h"
#include "frame_pages_host.hpp"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailures++;
        }
    }

    NebulaFrameList* sSubmitted[8];
    u32 sSubmitCount;

    void* heapAlloc(void*, size_t size) {
        return malloc(size);
    }
    void* heapRealloc(void*, void* p, size_t size) {
        return realloc(p, size);
    }
    void heapFree(void*, void* p) {
        free(p);
    }
    void log(void*, const char*) {
    }
    uint32_t option(void*, uint32_t) {
        return 0;
    }
    void gameStage(void*, const char*) {
    }
    void submitFrame(void*, NebulaFrameList* pList) {
        sSubmitted[sSubmitCount % 8] = pList;
        sSubmitCount++;
    }

    NebulaHostServices sHost;

    // Site materials hold their constants inline: too large for main's frame.
    SiteMaterial sBefore;
    SiteMaterial sSite;

    NebulaFrameList* lastList() {
        return sSubmitted[(sSubmitCount - 1) % 8];
    }
}  // namespace

extern "C" const NebulaHostServices* nebula_host(void) {
    return &sHost;
}

// What FrameList.cpp and Material.cpp take from the rest of the game.
namespace RenderTexture {
    u32 idOf(const void* pImage) {
        return static_cast< u32 >(reinterpret_cast< uintptr_t >(pImage) & 0xFFFF);
    }
}  // namespace RenderTexture
namespace GameAssets {
    bool open(const char*, File*) {
        return false;
    }
    const void* map(s32) {
        return nullptr;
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
namespace ModelSys {
    Mtx mViewMtx;
    u32 mViewRole;
    void (*mViewEffect)(u8 camera, Mtx44 out) = nullptr;  // no view of svc.viewport draws here
    u32 currentCamera() {
        return NEBULA_NONE32;
    }
}  // namespace ModelSys
namespace MR {
    const Pos3f& getCameraViewMtx() {
        NEBULA_PANIC("MR::getCameraViewMtx is not part of this test");
    }
}  // namespace MR
namespace Arenas {
    NebulaArena* permanent() {
        NEBULA_PANIC("Arenas::permanent is not part of this test");
    }
}  // namespace Arenas
NebulaArena* NebulaArena::makeCurrent() {
    NEBULA_PANIC("NebulaArena::makeCurrent is not part of this test");
}
ArenaOwned::ArenaOwned() : mArena(nullptr) {
    (void)mArena;
}
ArenaOwned::~ArenaOwned() {
}
const NebulaFrameTexture& GameTexture::frameTexture() const {
    NEBULA_PANIC("GameTexture::frameTexture is not part of this test");
}
// Material.cpp's and TypedDraw.cpp's draws, which this test does not reach.
u32 ModelData::getTextureId(u32) const {
    NEBULA_PANIC("ModelData::getTextureId is not part of this test");
}
u32 Model::block(const Material*) {
    NEBULA_PANIC("Model::block is not part of this test");
}
NebulaArena* NebulaArena::sRoot = nullptr;
NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}
void* operator new[](size_t size, NebulaArena*, int) {
    return ::operator new[](size);
}
void* operator new(size_t size, NebulaArena*, int) {
    return ::operator new(size);
}

namespace {
    // A material as startCopy leaves it, its sources as the file gave them (nothing written yet).
    void makeCopy(Material* pMaterial, const NebulaModelMatl* pFile, ModelData* pData) {
        pMaterial->mFile = pFile;
        pMaterial->mData = pData;
        pMaterial->startCopy();
        pMaterial->mLoadStamp = pMaterial->mSources.getStamp();
    }

    void write(Material* pMaterial, f32 red) {
        const f32 colour[4] = {red, 0.0f, 0.0f, 1.0f};
        pMaterial->mSources.setRegister(0, colour);
    }

    // Four threads take light record stamps and draw slots at once (each list writer may, part 2c): every stamp and
    // every slot is given once.
    void sharedCounters() {
        const u32 cThreads = 4;
        const u32 cEach = 20000;
        std::vector< u32 > stamps(cThreads * cEach);
        std::vector< u32 > slots(cThreads * cEach);
        std::vector< std::thread > threads;
        for (u32 t = 0; t < cThreads; t++) {
            threads.emplace_back([t, &stamps, &slots]() {
                Frame::LightRecord record;
                NebulaLight light = {};
                for (u32 i = 0; i < cEach; i++) {
                    light.position[0] = static_cast< f32 >(i + 1);  // a new light each time: a new stamp
                    Frame::setLightRecord(&record, light, false);
                    stamps[t * cEach + i] = record.mStamp;
                    slots[t * cEach + i] = Frame::newSlot();
                }
            });
        }
        for (std::thread& rThread : threads) {
            rThread.join();
        }
        std::sort(stamps.begin(), stamps.end());
        std::sort(slots.begin(), slots.end());
        expect(stamps.front() != 0, "no stamp is 0 (a record never set)");
        expect(std::adjacent_find(stamps.begin(), stamps.end()) == stamps.end(), "four threads' stamps: each given once");
        expect(std::adjacent_find(slots.begin(), slots.end()) == slots.end(), "four threads' slots: each given once");
    }

    std::atomic< u32 > sRegistered{0};
    uint32_t pipelineRegister(void*, const NebulaPipelineDesc*, const NebulaLayoutInput*) {
        return sRegistered.fetch_add(1u) + 1u;
    }

    // Four threads ask for the same 3000 site pipelines, each in its own order, while the table grows past its first room
    // (Frame::lockTables): each pipeline is registered with the host once, and every thread is given its one id.
    void sharedTables() {
        sHost.pipeline_register = pipelineRegister;
        const u32 cThreads = 4;
        const u32 cKeys = 3000;
        const u32 cOrders[cThreads] = {1, 7, 11, 13};  // each prime to 3000: every key once per thread
        const u32 before = sRegistered.load();
        std::vector< u32 > ids(cThreads * cKeys);
        std::vector< std::thread > threads;
        for (u32 t = 0; t < cThreads; t++) {
            threads.emplace_back([t, &ids, &cOrders]() {
                for (u32 i = 0; i < cKeys; i++) {
                    const u32 k = (i * cOrders[t] + t * 101u) % cKeys;
                    ids[t * cKeys + k] = Frame::sitePipeline(1u + k / 16u, k % 16u, nullptr, 0, 0);
                }
            });
        }
        for (std::thread& rThread : threads) {
            rThread.join();
        }
        expect(sRegistered.load() - before == cKeys, "four threads: each pipeline registered once");
        bool same = true;
        for (u32 k = 0; k < cKeys; k++) {
            for (u32 t = 1; t < cThreads; t++) {
                same &= ids[t * cKeys + k] == ids[k];
            }
        }
        expect(same, "four threads: every thread given the pipeline's one id");
        std::vector< u32 > first(ids.begin(), ids.begin() + cKeys);
        std::sort(first.begin(), first.end());
        expect(first.front() != 0 && std::adjacent_find(first.begin(), first.end()) == first.end(),
               "four threads: each pipeline its own id");
    }
}  // namespace

// The list written is the step's own: no mod has a display (Game/System/LumaDisplay.hpp).
namespace luma {
    namespace display {
        s32 current() {
            return -1;
        }
    }  // namespace display
}  // namespace luma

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
    sHost.submit_frame = submitFrame;

    Frame::initDefaults();

    // The list being written has an id; it holds while the list is written and is no frame's number.
    Frame::begin();
    const u32 frame = Frame::number();
    const u32 first = Frame::listId();
    expect(first != 0, "a list's id is never 0 (a cache nothing was kept in reads 0)");
    expect(Frame::listId() == first, "the same list, the same id");
    Frame::addItem().mesh = 1;

    // A site material's record in the list being written (SiteMaterial::listed): made once for a list and named again by
    // the next draws of it. `before` is listed first, so the material's record is the list's second.
    SiteMaterial& before = sBefore;
    before.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, 0);
    before.setColor(0, 0, 255, 0, 255);
    SiteMaterial& site = sSite;
    site.init(NEBULA_SHADER_FLAT_COLOR, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_ALWAYS, false, 0);
    site.setColor(0, 255, 0, 0, 255);
    u32 constantsFirst = 0;
    u32 table = 0;
    before.listed(&constantsFirst, &table);
    expect(constantsFirst == 0, "the first record of a list is its first");
    site.listed(&constantsFirst, &table);
    expect(constantsFirst == 1, "the material's record is the list's second");
    u32 constantsAgain = 0;
    site.listed(&constantsAgain, &table);
    expect(constantsAgain == constantsFirst, "named again in the same list: the same record");

    // A second writer's list, in the same frame: its own id, its own items, and the first's again on return.
    Frame::Writer* const pWriter = Frame::newWriter();
    expect(Frame::useWriter(pWriter) == nullptr, "the game thread's writer is the one replaced");
    const u32 other = Frame::listId();
    expect(Frame::number() == frame, "the second writer writes the same frame");
    expect(other != 0 && other != first, "a second list in the same frame has an id of its own");
    expect(Frame::listId() == other, "and keeps it");
    expect(Frame::itemCount() == 0, "its list starts empty");
    // The same material drawn into the second list in the same frame: that list's own record (its first), not the first
    // list's index 1; and the first list's again, on return, is one of the first list's.
    u32 constantsOther = 0;
    site.listed(&constantsOther, &table);
    expect(constantsOther == 0, "the second list holds its own record of the material, not the first list's index");
    Frame::addItem().mesh = 2;
    Frame::addItem().mesh = 3;
    expect(Frame::itemCount() == 2, "its own items");
    expect(Frame::useWriter(nullptr) == pWriter, "the second writer is the one replaced");
    expect(Frame::listId() == first, "back on the first list, its id");
    expect(Frame::itemCount() == 1 && Frame::itemAt(0).mesh == 1, "and its items");
    u32 constantsBack = 0;
    site.listed(&constantsBack, &table);
    expect(constantsBack >= 2, "back in the first list: a record of that list (past its two), never the second list's");

    // The frame ends: the next list is another, and so is the one a store is written again as.
    Frame::end();
    expect(sSubmitCount == 1 && Frame::number() == frame + 1, "one list handed over, the frame goes on");
    NebulaFrameList* const pFirstList = lastList();
    Frame::begin();
    const u32 second = Frame::listId();
    expect(second != first && second != other, "the next frame's list has an id not given before");
    Frame::end();
    pFirstList->released = 1;
    Frame::begin();
    const u32 third = Frame::listId();
    Frame::addItem().mesh = 4;
    Frame::end();
    expect(lastList() == pFirstList, "the store the renderer let go is written again");
    expect(third != first && third != second && third != other, "a store written again is another list: a new id");

    // Instance ids: given when the material is made, in the order made, whatever the order the draws take them in.
    static unsigned char sDataBytes[sizeof(ModelData)];  // a model with no forms: nothing to read from it
    ModelData* const pData = reinterpret_cast< ModelData* >(sDataBytes);
    NebulaModelMatl file;
    memset(&file, 0, sizeof(file));
    Material a;
    Material b;
    Material c;
    makeCopy(&a, &file, pData);
    makeCopy(&b, &file, pData);
    makeCopy(&c, &file, pData);
    const u32 idA = a.mInstance.mId;
    const u32 idB = b.mInstance.mId;
    const u32 idC = c.mInstance.mId;
    expect(idA != 0 && idB != 0 && idC != 0, "a material has its id from when it was made");
    expect(idA < idB && idB < idC, "ids in the order the materials were made");
    expect(a.instanceOf() == NEBULA_NONE32, "a material as it was loaded has no instance");

    // Drawn in the opposite order (c, then a, then b): each names the id it was made with.
    write(&c, 0.25f);
    write(&a, 0.5f);
    write(&b, 0.75f);
    Frame::begin();
    expect(c.instanceOf() == idC, "the material drawn first keeps the id it was made with (c)");
    expect(a.instanceOf() == idA, "the material drawn second keeps its id (a)");
    expect(b.instanceOf() == idB, "the material drawn last keeps its id (b)");
    expect(c.instanceOf() == idC, "and names it again");
    Material d;
    makeCopy(&d, &file, pData);
    expect(d.mInstance.mId > idC, "a material made after the draws has an id past theirs");
    Frame::end();

    sharedCounters();
    sharedTables();

    if (sFailures == 0) {
        printf("list key tests: all pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
