// SPDX-License-Identifier: GPL-3.0-only
// G3.6 part 2c (FRAME-MODEL 2.17), the switch's group `chunks`: each draw category run recorded by its own list writer
// and joined in order at the list's end. One frame of every kind of record (scene, seams, rings, instances, sort runs,
// targets, moves, light and ambient changes, sources, bloom, post, native calls, a category with no draw, a run left
// open at the end, one kept on the main writer by an open sort run) is recorded with the group old and new, and every
// record of both lists is read through its numbers: the two must hold the same, three frames over, the stores reused.
#include "Game/Render/FrameList.hpp"
#include "Game/Render/RenderPath.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/StringUtil.hpp"

#include "test_support.h"
#include "frame_pages_host.hpp"

#include <atomic>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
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

    NebulaFrameList* sLast;

    // The host's heap, counting the bytes it holds for the game (P-343: what the frame's lists keep): each block's length
    // in a header before it.
    std::atomic< long long > sHeldBytes{0};
    constexpr size_t cHeader = 16;

    void* heapAlloc(void*, size_t size) {
        auto* const pBlock = static_cast< unsigned char* >(malloc(size + cHeader));
        memcpy(pBlock, &size, sizeof(size));
        sHeldBytes += static_cast< long long >(size);
        return pBlock + cHeader;
    }
    void* heapRealloc(void*, void* p, size_t size) {
        if (p == nullptr) {
            return heapAlloc(nullptr, size);
        }
        auto* pBlock = static_cast< unsigned char* >(p) - cHeader;
        size_t old = 0;
        memcpy(&old, pBlock, sizeof(old));
        pBlock = static_cast< unsigned char* >(realloc(pBlock, size + cHeader));
        memcpy(pBlock, &size, sizeof(size));
        sHeldBytes += static_cast< long long >(size) - static_cast< long long >(old);
        return pBlock + cHeader;
    }
    void heapFree(void*, void* p) {
        if (p != nullptr) {
            auto* const pBlock = static_cast< unsigned char* >(p) - cHeader;
            size_t old = 0;
            memcpy(&old, pBlock, sizeof(old));
            sHeldBytes -= static_cast< long long >(old);
            free(pBlock);
        }
    }
    void log(void*, const char*) {
    }
    uint32_t option(void*, uint32_t) {
        return 0;
    }
    void gameStage(void*, const char*) {
    }
    uint32_t pipelineRegister(void*, const NebulaPipelineDesc*, const NebulaLayoutInput*) {
        return 1;
    }
    void submitFrame(void*, NebulaFrameList* pList) {
        sLast = pList;
    }
    void nativeCall(void*, const NebulaFrame*) {
    }

    NebulaHostServices sHost;

    const f32 cView[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const f32 cOtherView[3][4] = {{0, 1, 0, 2}, {1, 0, 0, 0}, {0, 0, 1, 0}};
    const f32 cScene[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, -3}, {0, 1, 0, 1}};

    // ---- the recorded frame ----

    thread_local u32 sMesh;  // each draw's own number, the same in both lists (each thread's: a run sets it)

    NebulaLight lightOf(u8 shade) {
        NebulaLight light = {};
        LightValues::color(&light, NebulaColor8{shade, static_cast< u8 >(shade + 1), static_cast< u8 >(shade + 2), 255});
        LightValues::pos(&light, shade, 2.0f, 3.0f);
        LightValues::dir(&light, 0.0f, -1.0f, 0.0f);
        return light;
    }

    // A model draw: its block under a camera, the lights now, a constants record (rows, or a material form's with an
    // ambient pair and own sources), the view now.
    void drawModel(u32 role, bool form) {
        const u32 mesh = ++sMesh;
        NebulaFrameBlock block = {};
        f32 (*pJoints)[4] = Frame::alloc< f32[4] >(3);
        for (u32 r = 0; r < 3; r++) {
            for (u32 c = 0; c < 4; c++) {
                pJoints[r][c] = static_cast< f32 >(mesh * 16 + r * 4 + c);
            }
        }
        block.joints = pJoints;
        block.model = mesh;
        block.joint_count = 1;
        block.slot = mesh;
        block.camera = Frame::camera(role == NEBULA_CAMERA_OTHER ? cOtherView : cView, role);
        block.normals_from = NEBULA_NONE32;
        const u32 blockIndex = Frame::addBlock(block);
        u32 itemBlock = blockIndex;
        if ((mesh % 3) == 0) {
            // A block reading the normals of the one before.
            NebulaFrameBlock second = block;
            second.model = mesh + 1000;
            second.normals_from = blockIndex;
            itemBlock = Frame::addBlock(second);
        }
        const u32 lights = Frame::currentLightSet(blockIndex);
        const f32 rows[2][4] = {{static_cast< f32 >(mesh), 1, 2, 3}, {4, 5, 6, static_cast< f32 >(mesh)}};
        u32 constants;
        if (form) {
            NebulaFrameSource* const pOwn = Frame::alloc< NebulaFrameSource >(2);
            for (u32 s = 0; s < 2; s++) {
                memset(&pOwn[s], 0, sizeof(pOwn[s]));
                pOwn[s].instance = NEBULA_NONE32;
                pOwn[s].source = static_cast< u8 >(s + 1);
                pOwn[s].rows = 1;
                pOwn[s].index = s;
                pOwn[s].value = Frame::addSourceValues(&rows[s], 1);
            }
            constants = Frame::addMaterialConstants(7, 1, 1, nullptr, 0, mesh, Frame::currentAmbient(), pOwn, 2,
                                                    Frame::camera(cView, role));
        } else {
            const u32 coords[2] = {mesh, 1};
            f32 (*pKept)[4] = Frame::alloc< f32[4] >(2);  // the list keeps the rows where they are: frame memory
            memcpy(pKept, rows, sizeof(rows));
            constants = Frame::addConstants(NEBULA_NONE32, 1, 1, pKept, coords, 2);
        }
        // An instance's sources, as a material writes them.
        Frame::addSource(mesh, 2, 0, 1, NEBULA_FRAME_SOURCE_FIRST, Frame::addSourceValues(&rows[1], 1));
        const u32 view = Frame::viewId();
        NebulaFrameItem& rItem = Frame::addItem();
        rItem.mesh = mesh;
        rItem.pipeline = 3;
        rItem.constants = constants;
        rItem.block = itemBlock;
        rItem.light_set = lights;
        rItem.view = view;
        rItem.slot = mesh;
        rItem.part = mesh * 2;
    }

    // A ring draw with its own indices.
    void drawRing() {
        const u32 mesh = ++sMesh;
        u32 at = 0;
        u8* const pVertices = static_cast< u8* >(FrameRing::vertices(3 * 20, &at));
        for (u32 i = 0; i < 60; i++) {
            pVertices[i] = static_cast< u8 >(mesh * 7 + i);
        }
        u32 first = 0;
        u32* const pIndices = FrameRing::indices(3, &first);
        pIndices[0] = 2;
        pIndices[1] = 1;
        pIndices[2] = mesh % 3;
        const u32 view = Frame::viewId();
        NebulaFrameItem& rItem = Frame::addItem();
        rItem.flags = NEBULA_ITEM_RING | NEBULA_ITEM_INDEXED;
        rItem.mesh = 20;
        rItem.ring_at = at;
        rItem.ring_count = 3;
        rItem.first = first;
        rItem.count = 3;
        rItem.slot = mesh;
        rItem.constants = NEBULA_NONE32;
        rItem.block = NEBULA_NONE32;
        rItem.light_set = NEBULA_NONE32;
        rItem.view = view;
    }

    // A draw of instances, two rows each.
    void drawInstances() {
        const u32 mesh = ++sMesh;
        u32 first = 0;
        f32 (*pRows)[4] = static_cast< f32 (*)[4] >(FrameRing::instanceRows(4, &first));
        for (u32 r = 0; r < 4; r++) {
            for (u32 c = 0; c < 4; c++) {
                pRows[r][c] = static_cast< f32 >(mesh * 100 + r * 4 + c);
            }
        }
        const u32 view = Frame::viewId();
        NebulaFrameItem& rItem = Frame::addItem();
        rItem.flags = NEBULA_ITEM_INSTANCES;
        rItem.mesh = 2;
        rItem.ring_at = first;
        rItem.ring_count = 2;
        rItem.count = 6;
        rItem.slot = mesh;
        rItem.constants = NEBULA_NONE32;
        rItem.block = NEBULA_NONE32;
        rItem.light_set = NEBULA_NONE32;
        rItem.view = view;
    }

    u32 sInsideList;   // a list id seen inside a category run
    u32 sOutsideList;  // the list's own

    void recordFrame(bool chunks) {
        sMesh = 0;
        Frame::begin();
        Frame::setPaths(chunks ? RenderPath::groupBit(RenderPath::Group_FrameChunks) : 0u);
        sOutsideList = Frame::listId();
        Frame::LightRecord light0;
        Frame::setLightRecord(&light0, lightOf(10), true);
        Frame::useLight(0, light0);
        Frame::useAmbient(0, NebulaColor8{20, 30, 40, 255});
        Frame::clear(0x102030FF, NEBULA_CLEAR_COLOR | NEBULA_CLEAR_DEPTH);
        Frame::sceneBegin(cScene);
        Frame::sceneView();
        drawModel(NEBULA_CAMERA_SCENE, true);
        // A run whose first draws continue the open draw pass (a seam), with a light and ambient change of its own.
        Frame::category(5);
        sInsideList = Frame::listId();
        drawModel(NEBULA_CAMERA_SCENE, false);
        drawRing();
        Frame::LightRecord light1;
        Frame::setLightRecord(&light1, lightOf(50), false);
        Frame::useLight(1, light1);
        Frame::useAmbient(1, NebulaColor8{60, 70, 80, 255});
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::sortBegin(Frame::camera(cView, NEBULA_CAMERA_SCENE));
        const f32 near[3] = {0, 0, 1};
        const f32 far[3] = {0, 0, 9};
        Frame::sortEntry(near, 0.5f, 0);
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::sortEntry(far, 0.0f, 1);
        drawInstances();
        drawRing();
        Frame::sortEnd();
        Frame::native(3, nativeCall, &sMesh);
        drawModel(NEBULA_CAMERA_OTHER, false);
        Frame::category(0);
        // Back on the main writer: the draw pass open at the run's end goes on (a seam). The run's lights stayed in it:
        // the main writer's draws set the ones they take (one writer's list holds the same).
        Frame::useLight(1, light1);
        Frame::useAmbient(1, NebulaColor8{60, 70, 80, 255});
        drawModel(NEBULA_CAMERA_SCENE, true);
        // A run with a target pass, the scene's opaque end, and a category inside it.
        Frame::category(7);
        Frame::targetBegin(reinterpret_cast< const void* >(static_cast< uintptr_t >(0x4321)), 0.5f, 0.5f, 0x11223344u);
        drawModel(NEBULA_CAMERA_OTHER, false);
        Frame::targetEnd(reinterpret_cast< const void* >(static_cast< uintptr_t >(0x4321)), NEBULA_TARGET_RGB);
        Frame::opaqueEnd();
        drawRing();
        Frame::category(9);
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::category(0);
        // A run with no draw between two of the main writer's.
        drawInstances();
        Frame::category(6);
        Frame::category(0);
        drawModel(NEBULA_CAMERA_SCENE, false);
        // A run kept on the main writer: a sort run is open where it starts.
        Frame::sortBegin(Frame::camera(cView, NEBULA_CAMERA_SCENE));
        Frame::sortEntry(near, 0.0f, 0);
        Frame::category(8);
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::category(0);
        Frame::sortEntry(far, 0.0f, 0);
        drawRing();
        Frame::sortEnd();
        const f32 bloom[4] = {1, 2, 3, 4};
        Frame::bloom(NEBULA_PASS_BLOOM_NORMAL, bloom, 1, 0.25f);
        Frame::sceneEnd();
        // The screen: a run with a phase, a move and its own view, then a post pass.
        Frame::phase(2);
        Frame::category(3);
        NebulaFrameMove move = {};
        move.source = NEBULA_MOVE_POINTER;
        move.axes = NEBULA_MOVE_ACROSS;
        Frame::moveBegin(move);
        Frame::View view = Frame::View::whole();
        view.viewport(0.25f, 0.25f, 0.5f, 0.5f, 0.0f, 1.0f);
        Frame::useView(view);
        drawRing();
        drawModel(NEBULA_CAMERA_OTHER, true);
        Frame::moveEnd();
        Frame::useView(Frame::View::whole());
        const f32 post[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {5, 6, 7, 8}};
        Frame::post(4, post);
        drawInstances();
        Frame::category(0);
        Frame::bloom(NEBULA_PASS_BLOOM_HOLD, nullptr, 0, 0.0f);
        Frame::cameraCut(3);
        Frame::show();
        // A run left open at the list's end.
        Frame::category(4);
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::end();
    }

    // A run that changes light 0, then a draw after it on the main writer: the red of that draw's light 0, and of the
    // draw before the run.
    struct LightReds {
        f32 mBefore;
        f32 mAfter;
    };

    f32 redOf(const NebulaFrameList& rList, u32 item) {
        const NebulaFrameLightSet& rSet = rList.light_sets[rList.items[item].light_set];
        return rList.lights[rSet.first].color[0];
    }

    LightReds recordScoped(bool chunks) {
        sMesh = 0;
        Frame::begin();
        Frame::setPaths(chunks ? RenderPath::groupBit(RenderPath::Group_FrameChunks) : 0u);
        Frame::LightRecord light0;
        Frame::setLightRecord(&light0, lightOf(10), true);
        Frame::useLight(0, light0);
        Frame::sceneBegin(cScene);
        Frame::sceneView();
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::category(5);
        Frame::LightRecord light9;
        Frame::setLightRecord(&light9, lightOf(90), true);
        Frame::useLight(0, light9);
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::category(0);
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::sceneEnd();
        Frame::end();
        const NebulaFrameList& rList = *sLast;
        expect(rList.item_count == 3, "the scoped frame's three draws");
        const LightReds reds = {redOf(rList, 0), redOf(rList, 2)};
        nebula_frame_list_release(sLast);
        return reds;
    }

    // ---- G3.6 part 2c-3: runs deferred and recorded by runChunks, on threads ----

    // The host's workers here: each range of a pass on a thread of its own, the last on the caller.
    std::atomic< u32 > sPasses{0};
    std::atomic< u32 > sThreadRanges{0};
    void parallelFor(void*, uint32_t count, uint32_t grain, void (*work)(void*, uint32_t, uint32_t), void* pContext) {
        sPasses++;
        std::vector< std::thread > threads;
        for (uint32_t first = 0; first < count; first += grain) {
            const uint32_t last = first + grain < count ? first + grain : count;
            if (last == count) {
                work(pContext, first, last);
            } else {
                sThreadRanges++;
                threads.emplace_back(work, pContext, first, last);
            }
        }
        for (std::thread& rThread : threads) {
            rThread.join();
        }
    }

    // Six runs in four groups (runs 0 and 2 on one thread, 1 and 4 on another), each with its draws' own numbers and
    // lights the game thread made before the frame.
    const u32 cRuns = 6;
    const u32 cRunGroups[cRuns] = {0, 1, 0, 2, 1, 3};
    Frame::LightRecord sRunLights[cRuns];

    void drawRun(u32 run) {
        sMesh = 1000 * (run + 1);
        if (run % 2 == 0) {
            Frame::useLight(1, sRunLights[run]);
            Frame::useAmbient(1, NebulaColor8{static_cast< u8 >(run), 70, 80, 255});
        }
        drawModel(run == 3 ? NEBULA_CAMERA_OTHER : NEBULA_CAMERA_SCENE, run % 3 != 0);
        if (run == 1) {
            drawRing();
        }
        if (run == 4) {
            drawInstances();
        }
        drawModel(NEBULA_CAMERA_SCENE, true);
    }

    void drawRunJob(void*, u32 job) {
        drawRun(job);
    }

    // The runs recorded one after another as chunks (deferred false), or deferred and recorded by runChunks.
    void recordRuns(bool deferred) {
        sMesh = 0;
        Frame::begin();
        Frame::setPaths(RenderPath::groupBit(RenderPath::Group_FrameChunks));
        Frame::LightRecord light0;
        Frame::setLightRecord(&light0, lightOf(10), true);
        Frame::useLight(0, light0);
        Frame::sceneBegin(cScene);
        Frame::sceneView();
        drawModel(NEBULA_CAMERA_SCENE, true);
        for (u32 run = 0; run < cRuns; run++) {
            if (deferred) {
                expect(Frame::deferChunk(static_cast< u8 >(10 + run)), "a run deferred");
            } else {
                Frame::category(static_cast< u8 >(10 + run));
                drawRun(run);
                Frame::category(0);
            }
        }
        if (deferred) {
            expect(Frame::deferredChunks() == cRuns, "six runs deferred");
            Frame::runChunks(4, cRunGroups, &drawRunJob, nullptr);
            expect(Frame::deferredChunks() == 0, "the deferred runs recorded");
        }
        sMesh = 500;
        drawModel(NEBULA_CAMERA_SCENE, true);
        Frame::sceneEnd();
        Frame::end();
    }

    // ---- every record read through its numbers ----

    struct Reader {
        const NebulaFrameList& rList;
        std::string mOut;
        // Where each record starts in mOut, and what it is (a failure names the record).
        std::vector< size_t > mMarkAt = {};
        std::vector< const char* > mMarkWhat = {};

        void mark(const char* pWhat) {
            mMarkAt.push_back(mOut.size());
            mMarkWhat.push_back(pWhat);
        }

        __attribute__((noinline)) void put(const void* p, size_t bytes) {
            mOut.append(static_cast< const char* >(p), bytes);
        }
        __attribute__((noinline)) void word(u32 value) {
            put(&value, 4);
        }
        __attribute__((noinline)) void camera(u32 index) {
            mark("camera");
            if (index == NEBULA_NONE32) {
                word(index);
            } else if (index >= rList.camera_count) {
                word(0xBAD0CA);
            } else {
                put(&rList.cameras[index], sizeof(NebulaFrameCamera));
            }
        }
        __attribute__((noinline)) void view(u32 index) {
            mark("view");
            if (index == NEBULA_NONE32) {
                word(index);
                return;
            }
            if (index >= rList.view_count) {
                word(0xBAD07E);
                return;
            }
            NebulaFrameView view = rList.views[index];
            const u32 move = view.move;
            view.move = 0;
            put(&view, sizeof(view));
            if (move != 0) {
                put(&rList.moves[move - 1], sizeof(NebulaFrameMove));
            }
        }
        __attribute__((noinline)) void rows(const f32 (*pRows)[4], u32 count) {
            put(pRows, count * 16u);
        }
        __attribute__((noinline)) void source(const NebulaFrameSource& rSource) {
            word(rSource.instance);
            word(rSource.source | rSource.rows << 8 | rSource.flags << 16);
            word(rSource.index);
            rows(rList.source_values + rSource.value, rSource.rows);
        }
        __attribute__((noinline)) void block(u32 index, bool follow) {
            mark("block");
            if (index == NEBULA_NONE32) {
                word(index);
                return;
            }
            const NebulaFrameBlock& rBlock = rList.blocks[index];
            rows(rBlock.joints, rBlock.joint_count * 3u);
            word(rBlock.model);
            word(rBlock.joint_count);
            word(rBlock.slot);
            word(rBlock.flags);
            word(rBlock.calc_mode);
            camera(rBlock.camera);
            if (follow) {
                block(rBlock.normals_from, false);
            }
        }
        __attribute__((noinline)) void constants(u32 index) {
            mark("constants");
            if (index == NEBULA_NONE32) {
                word(index);
                return;
            }
            const NebulaFrameConstants& rConstants = rList.constants[index];
            word(rConstants.slot);
            word(rConstants.vertex_rows);
            word(rConstants.pixel_rows);
            if (rConstants.rows != nullptr) {
                rows(rConstants.rows, rConstants.vertex_rows + rConstants.pixel_rows);
            }
            put(rConstants.coord_rows, rConstants.coord_row_count * 4u);
            word(rConstants.flags);
            word(rConstants.instance);
            if (rConstants.ambient != NEBULA_NONE32) {
                rows(rList.ambients + 2 * rConstants.ambient, 2);
            }
            for (u32 s = 0; s < rConstants.source_count; s++) {
                source(rConstants.sources[s]);
            }
            camera(rConstants.camera);
        }
        __attribute__((noinline)) void lightSet(u32 index) {
            mark("light set");
            if (index == NEBULA_NONE32) {
                word(index);
                return;
            }
            const NebulaFrameLightSet& rSet = rList.light_sets[index];
            word(rSet.count);
            put(rList.lights + rSet.first, rSet.count * sizeof(NebulaFrameLight));
            put(rList.light_follow + rSet.follow_first, (rSet.count + 31u) / 32u * 4u);
            camera(rSet.camera_plus_one != 0 ? rSet.camera_plus_one - 1u : NEBULA_NONE32);
        }
        __attribute__((noinline)) void item(const NebulaFrameItem& rItem) {
            mark("item");
            word(rItem.mesh);
            word(rItem.pipeline);
            word(rItem.textures);
            word(rItem.ring_count);
            word(rItem.count);
            word(rItem.slot);
            word(rItem.generation);
            word(rItem.part);
            word(rItem.flags);
            view(rItem.view);
            constants(rItem.constants);
            block(rItem.block, true);
            lightSet(rItem.light_set);
            if ((rItem.flags & NEBULA_ITEM_INSTANCES) != 0) {
                rows(reinterpret_cast< const f32 (*)[4] >(rList.instance_rows) + rItem.ring_at, rItem.ring_count * rItem.mesh);
            } else if ((rItem.flags & NEBULA_ITEM_RING) != 0) {
                put(static_cast< const u8* >(rList.ring_vertices) + rItem.ring_at, rItem.ring_count * rItem.mesh);
                if ((rItem.flags & NEBULA_ITEM_INDEXED) != 0) {
                    put(rList.ring_indices + rItem.first, rItem.count * 4u);
                }
            } else {
                word(rItem.first);
            }
        }
        void read() {
            word(rList.pass_count);
            for (u32 p = 0; p < rList.pass_count; p++) {
                const NebulaFramePass& rPass = rList.passes[p];
                mark("pass");
                word(rPass.kind | rPass.layer << 8 | rPass.phase << 16 | rPass.clear_channels << 24);
                word(rPass.target);
                word(rPass.clear_rgba);
                word(rPass.width);
                word(rPass.height);
                word(rPass.channels);
                word(rPass.arg0);
                word(rPass.arg1);
                word(rPass.pixels | rPass.load << 8);
                word(rPass.over_frame_texture);
                word(rPass.over_frame_depth);
                word(rPass.over_frame_channels);
                camera(rPass.scene_camera);
                view(rPass.scene_view);
                word(rPass.item_count);
                put(rList.pass_keys + rPass.first_key, (rPass.read_count + rPass.write_count) * 4u);
                if (rPass.kind == NEBULA_PASS_DRAW) {
                    for (u32 i = 0; i < rPass.item_count; i++) {
                        item(rList.items[rPass.first_item + i]);
                    }
                } else if (rPass.kind == NEBULA_PASS_NATIVE) {
                    put(&rList.native_calls[rPass.first_item], sizeof(NebulaCall));
                } else if (rPass.item_count != 0) {
                    rows(reinterpret_cast< const f32 (*)[4] >(rList.instance_rows) + rPass.first_item, rPass.item_count);
                }
            }
            word(rList.item_count);
            word(rList.sort_run_count);
            for (u32 r = 0; r < rList.sort_run_count; r++) {
                const NebulaFrameSortRun& rRun = rList.sort_runs[r];
                mark("sort run");
                word(rRun.pass);
                camera(rRun.camera);
                word(rRun.entry_count);
                for (u32 e = 0; e < rRun.entry_count; e++) {
                    put(&rList.sort_entries[rRun.first_entry + e], sizeof(NebulaFrameSortEntry));
                }
            }
            sources();
            word(rList.flags);
            word(rList.camera_epoch);
            put(rList.sky_up, sizeof(rList.sky_up));
            word(rList.sky_up_known);
            put(rList.water_point, sizeof(rList.water_point));
            put(rList.water_up, sizeof(rList.water_up));
        }
        // The list's instance sources: in any order across instances, each instance's in its own.
        __attribute__((noinline)) void sources() {
            mark("sources");
            std::vector< std::string > list;
            for (u32 s = 0; s < rList.source_count; s++) {
                Reader one{rList, {}};
                one.source(rList.sources[s]);
                list.push_back(one.mOut);
            }
            // By instance, each instance's in their order (an insertion sort: stable).
            for (size_t i = 1; i < list.size(); i++) {
                for (size_t j = i; j != 0 && list[j].compare(0, 4, list[j - 1], 0, 4) < 0; j--) {
                    list[j].swap(list[j - 1]);
                }
            }
            for (const std::string& rSource : list) {
                mOut += rSource;
            }
        }
    };

    // Where the first difference is: the record around it, and how many passes and items came before.
    void sayWhere(const Reader& rReader, size_t at) {
        u32 items = 0;
        u32 passes = 0;
        for (size_t m = 0; m < rReader.mMarkAt.size() && rReader.mMarkAt[m] <= at; m++) {
            items += strcmp(rReader.mMarkWhat[m], "item") == 0 ? 1 : 0;
            passes += strcmp(rReader.mMarkWhat[m], "pass") == 0 ? 1 : 0;
            if (m + 1 == rReader.mMarkAt.size() || rReader.mMarkAt[m + 1] > at) {
                printf("  in a %s (from byte %zu), pass %u, item %u\n", rReader.mMarkWhat[m], rReader.mMarkAt[m],
                       passes - 1, items - 1);
            }
        }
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
u64 meshLayoutKey(const NebulaModelMesh&) {
    NEBULA_PANIC("meshLayoutKey is not part of this test");
}
void meshLayoutInput(NebulaPipelineDesc*, NebulaLayoutInput*, u16, const NebulaModelMesh&) {
    NEBULA_PANIC("meshLayoutInput is not part of this test");
}
NebulaArena* NebulaArena::sRoot = nullptr;
NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}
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

    Frame::initDefaults();
    expect(RenderPath::groupNamed("chunks") == RenderPath::Group_FrameChunks, "the group by its plan-line name");
    expect((RenderPath::defaultNew() & RenderPath::groupBit(RenderPath::Group_FrameChunks)) != 0,
           "main's default: each category run on its own writer");

    // A frame first, so each recording below starts from what the one before it left (the same for both).
    recordFrame(false);
    nebula_frame_list_release(sLast);
    for (u32 round = 0; round < 3; round++) {
        recordFrame(false);
        NebulaFrameList* const pOne = sLast;
        expect(sInsideList == sOutsideList, "the group old: one writer");
        recordFrame(true);
        NebulaFrameList* const pJoined = sLast;
        expect(sInsideList != sOutsideList, "the group new: a category run has its own writer's list");
        expect(pOne != pJoined, "two lists");
        expect(pOne->pass_count == pJoined->pass_count && pOne->item_count == pJoined->item_count,
               "the same passes and items (each seam's pass merged)");
        Reader oneReader{*pOne, {}};
        oneReader.read();
        Reader joinedReader{*pJoined, {}};
        joinedReader.read();
        const std::string& one = oneReader.mOut;
        const std::string& joined = joinedReader.mOut;
        expect(one.size() > 4000, "the frame records something of every kind");
        if (one != joined) {
            size_t at = 0;
            while (at < one.size() && at < joined.size() && one[at] == joined[at]) {
                at++;
            }
            printf("round %u: the lists differ from byte %zu of %zu / %zu\n", round, at, one.size(), joined.size());
            sayWhere(oneReader, at);
            u32 a = 0;
            u32 b = 0;
            const size_t word = at & ~static_cast< size_t >(3);
            memcpy(&a, one.data() + word, word + 4 <= one.size() ? 4 : 0);
            memcpy(&b, joined.data() + word, word + 4 <= joined.size() ? 4 : 0);
            printf("  one writer's word %08x, joined %08x\n", a, b);
            expect(false, "the joined list holds what one writer's does");
        }
        // The renderer lets both go: the next round writes them (and the chunk stores) again.
        nebula_frame_list_release(pOne);
        nebula_frame_list_release(pJoined);
    }

    // A run's state stays in it: with the group new the main writer's draw after a run that changed light 0 takes the
    // main writer's light 0 (one writer's takes the run's).
    const LightReds one = recordScoped(false);
    const LightReds joined = recordScoped(true);
    expect(one.mBefore != one.mAfter, "one writer: the draw after the run takes the run's light");
    expect(joined.mBefore == joined.mAfter, "the group new: the draw after the run takes the main writer's own light");

    // Deferred runs recorded on threads hold what the same runs recorded one after another do, rounds over.
    for (u32 run = 0; run < cRuns; run++) {
        Frame::setLightRecord(&sRunLights[run], lightOf(static_cast< u8 >(30 + run)), false);
    }
    sHost.parallel_for = parallelFor;
    for (u32 round = 0; round < 3; round++) {
        recordRuns(false);
        NebulaFrameList* const pSerial = sLast;
        recordRuns(true);
        NebulaFrameList* const pThreaded = sLast;
        Reader serialReader{*pSerial, {}};
        serialReader.read();
        Reader threadedReader{*pThreaded, {}};
        threadedReader.read();
        if (serialReader.mOut != threadedReader.mOut) {
            size_t at = 0;
            while (at < serialReader.mOut.size() && at < threadedReader.mOut.size() && serialReader.mOut[at] == threadedReader.mOut[at]) {
                at++;
            }
            printf("round %u: the deferred runs' list differs from byte %zu\n", round, at);
            sayWhere(serialReader, at);
            expect(false, "runs recorded on threads hold what the same runs one after another do");
        }
        nebula_frame_list_release(pSerial);
        nebula_frame_list_release(pThreaded);
    }
    expect(sPasses.load() == 3 && sThreadRanges.load() == 9, "each round's four groups: three on threads of their own");

    // P-343: what the lists hold goes back to the host once nothing needs it. Steadily, the renderer holds two lists; held
    // up, it holds eleven (eight queued, two walked, one written), one with a block of 3 MiB; let go again, after six
    // seconds of steady frames the lists hold what they held before, give or take one first page.
    sHost.parallel_for = nullptr;
    NebulaFrameList* held[16] = {};
    u32 heldCount = 0;
    const auto steady = [&held, &heldCount](u32 frames) {
        for (u32 f = 0; f < frames; f++) {
            recordFrame(true);
            if (heldCount == 2) {
                nebula_frame_list_release(held[0]);
                held[0] = held[1];
                heldCount = 1;
            }
            held[heldCount++] = sLast;
        }
    };
    steady(400);
    const long long before = sHeldBytes.load();
    for (u32 f = 0; f < 9; f++) {
        recordFrame(true);
        held[heldCount++] = sLast;
    }
    Frame::begin();
    Frame::setPaths(RenderPath::groupBit(RenderPath::Group_FrameChunks));
    memset(Frame::arena(3u << 20, 16), 0x5A, 3u << 20);
    Frame::end();
    held[heldCount++] = sLast;
    const long long stalled = sHeldBytes.load();
    while (heldCount > 2) {
        nebula_frame_list_release(held[0]);
        for (u32 i = 1; i < heldCount; i++) {
            held[i - 1] = held[i];
        }
        heldCount--;
    }
    steady(360);
    const long long after = sHeldBytes.load();
    char said[160];
    snprintf(said, sizeof(said), "the lists' memory back after a stall: %lld bytes before, %lld held up, %lld after", before,
             stalled, after);
    expect(stalled > before + (3 << 20) && after <= before + (64 << 10), said);
    printf("%s\n", said);
    while (heldCount > 0) {
        nebula_frame_list_release(held[--heldCount]);
    }

    if (sFailures == 0) {
        printf("frame chunks tests: all pass\n");
    }
    return sFailures == 0 ? 0 : 1;
}
