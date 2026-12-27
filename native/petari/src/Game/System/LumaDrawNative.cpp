#include "Game/System/LumaDrawNative.hpp"
#include "Game/System/LumaModEnum.hpp"

#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/System/LumaHook.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaTracedMesh.hpp"
#include "Game/System/NebulaHost.hpp"
#include <luma_draw_native.h>
#include <luma_modlog.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <nebula_frame_list.h>

// The draw.native service (docs/modding/reference/services/draw.md). The calls, the provider and point() run on the game
// thread; trampoline() runs on the host's render thread.
//
// A function is a slot of one table across mods, never moved, so a pass names it by its slot and the slot's generation
// then (the pass's user word). The host calls the trampoline when it reaches the pass, for every picture it draws from
// the list, maybe frames after the game recorded it. The trampoline counts itself in the slot's `calling`, then checks the
// generation: a slot the game changed since (removed, replaced, its mod stopped) is skipped. The game thread retires a
// slot by moving its generation on, and wipes it (or gives it to another function) only once it sees `calling` at
// zero after that (sequentially consistent on both sides: either the trampoline sees the new generation, or the game
// sees it calling), so a mod's function never starts after its mod's end, and its slot never changes under a call. The
// game thread never waits for a call: the trampoline is counted as a call reading a hook list is (CodeHold), so a mod
// taken out while its function runs keeps its library and memory until the call has returned (M-013).
//
// The shapes for the tracer (trace): registered meshes, each placed by the mod, given to the frame's list at WORLD_BEFORE
// under the scene's camera. The host draws them in the pictures the tracer lights and leaves them out of every other
// (NEBULA_ITEM_TRACED), as the frame tells the mod's function (LumaDrawNativeFrame::traced). A mesh the mod ends is freed
// at once: the host keeps it until the last list naming it has gone.
//
// No cost with no mod: point() is one load while no function is set, and one more at WORLD_BEFORE while no shape is.

namespace luma {
    namespace draw {
        namespace native {
            namespace {
                const u32 kMost = LUMA_DRAW_NATIVE_MOST;
                const u32 kFactFrames = 120;

                struct Fn {
                    const LumaMod* mod;  // null: free
                    u32 point;
                    LumaDrawNativeFn fn;
                    void* user;
                    u32 generation;      // moved on at every change (atomic)
                    u32 calling;         // the render thread's calls running now (atomic)
                    u32 facts;
                    bool retired;        // its generation moved on, a call may still run: wiped when none does
                };

                const LumaServiceKernel* sKernel = nullptr;
                Fn sFns[kMost];
                u32 sSet = 0;  // slots in use

                const u32 kTracedMost = LUMA_DRAW_NATIVE_TRACED_ALL_MOST;
                const u32 cNotTracedCode = 544;  // Draw.Native.NotTraced {where}: luma.json does not ask for it
                // The host grants it to a mod whose luma.json has "renderer": {"trace": true} (mod_consent.cpp).
                const char* const cTraceGrant = "renderer.trace";

                struct Traced {
                    LumaHandle handle;  // 0: free
                    const LumaMod* mod;
                    u32 mesh;       // the renderer's
                    u32 indices;
                    u32 slot;       // its draws' name from frame to frame
                    u32 generation; // moved on where it comes back into the scene: no motion from where it last stood
                    bool placed;
                    u32 facts;
                    f32 matrix[3][4];
                };
                Traced sTraced[kTracedMost];
                u32 sTracedLive = 0;
                u32 sTriangles = 0;  // of every live shape
                LumaHandle sNextTraced = 0;

                void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0) {
                    const char* args[1] = {pArg0};
                    sKernel->report(pMod, pWhere, code, args, pArg0 != nullptr ? 1u : 0u);
                }

                s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pWhat) {
                    report(pMod, pWhere, 101u, pWhat);
                    return LUMA_E_ARGUMENT;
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

                void wipe(Fn& rFn) {
                    rFn.mod = nullptr;
                    rFn.fn = nullptr;
                    rFn.user = nullptr;
                    rFn.point = 0;
                    rFn.facts = 0;
                    rFn.retired = false;
                    sSet--;
                }

                // No call of the slot's function starts after this; one running goes on (its mod's library stays until
                // it returns), and the slot is wiped when the game thread sees none running.
                void clear(Fn& rFn) {
                    __atomic_add_fetch(&rFn.generation, 1u, __ATOMIC_SEQ_CST);
                    if (__atomic_load_n(&rFn.calling, __ATOMIC_SEQ_CST) == 0u) {
                        wipe(rFn);
                    } else {
                        rFn.retired = true;
                    }
                }

                // Retired slots no call runs in any more: free again.
                void sweep() {
                    for (u32 i = 0; i < kMost; i++) {
                        if (sFns[i].retired && __atomic_load_n(&sFns[i].calling, __ATOMIC_SEQ_CST) == 0u) {
                            wipe(sFns[i]);
                        }
                    }
                }

                // The render thread: the slot and generation from the pass's user word.
                void trampoline(void* pToken, const NebulaFrame* pFrame) {
                    const uintptr_t token = reinterpret_cast< uintptr_t >(pToken);
                    const u32 slot = static_cast< u32 >(token & 0xFFu);
                    const u32 generation = static_cast< u32 >(token >> 8);
                    if (slot >= kMost) {
                        return;
                    }
                    Fn& rFn = sFns[slot];
                    // Counted before the generation is read: a take-out after this point keeps the mod's library until
                    // the call has left.
                    const CodeHold hold;
                    __atomic_add_fetch(&rFn.calling, 1u, __ATOMIC_SEQ_CST);
                    if ((__atomic_load_n(&rFn.generation, __ATOMIC_SEQ_CST) & 0xFFFFFFu) == generation && rFn.fn != nullptr) {
                        rFn.fn(rFn.user, pFrame);
                    }
                    __atomic_sub_fetch(&rFn.calling, 1u, __ATOMIC_SEQ_CST);
                }

                bool nativePoint(u32 point) {
                    return point == LUMA_DRAW_WORLD_BEFORE || point == LUMA_DRAW_WORLD_OPAQUE_AFTER ||
                           point == LUMA_DRAW_WORLD_AFTER || point == LUMA_DRAW_PRESENT;
                }

                // ---- Calls ----

                int32_t svcAt(const LumaMod* pMod, LumaDrawPoint point, LumaDrawNativeFn fn, void* pUser) {
                    const char* const pWhere = "draw.native.at";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    const u32 p = modEnum(point);
                    if (!nativePoint(p)) {
                        return badArgument(pMod, pWhere, "point");
                    }
                    // A function in the mod's code (M-029): anything else would be called where no guard can resume.
                    if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast<const void*>(fn)) != 1) {
                        return badArgument(pMod, pWhere, "fn");
                    }
                    sweep();
                    Fn* pOwn = nullptr;
                    Fn* pFree = nullptr;
                    for (u32 i = 0; i < kMost; i++) {
                        if (sFns[i].retired) {
                            continue;
                        }
                        if (sFns[i].mod == pMod && sFns[i].point == p) {
                            pOwn = &sFns[i];
                        } else if (sFns[i].mod == nullptr && pFree == nullptr) {
                            pFree = &sFns[i];
                        }
                    }
                    if (fn == nullptr) {
                        if (pOwn != nullptr) {
                            clear(*pOwn);
                        }
                        return LUMA_OK;
                    }
                    // A replaced function: its slot is retired (a call of it may still run) and the new one takes a free
                    // slot, so no slot changes under a call.
                    if (pFree == nullptr) {
                        char most[16];
                        nebula_snprintf(most, sizeof(most), "%u", kMost);
                        report(pMod, pWhere, 104u, most);
                        return LUMA_E_LIMIT;
                    }
                    if (pOwn != nullptr) {
                        clear(*pOwn);
                    }
                    Fn* const pSlot = pFree;
                    sSet++;
                    pSlot->mod = pMod;
                    pSlot->point = p;
                    pSlot->fn = fn;
                    pSlot->user = pUser;
                    pSlot->facts = 0;
                    return LUMA_OK;
                }

                int32_t svcBackend(const LumaMod* pMod, uint32_t* pOut) {
                    const char* const pWhere = "draw.native.backend";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    if (luma_value_out(sKernel, pMod, pOut, uint32_t(NebulaHost::option(NEBULA_OPTION_GRAPHICS_BACKEND))) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                    return LUMA_OK;
                }

                s32 limit(const LumaMod* pMod, const char* pWhere, u32 most) {
                    char text[16];
                    nebula_snprintf(text, sizeof(text), "%u", most);
                    report(pMod, pWhere, 104u, text);
                    return LUMA_E_LIMIT;
                }

                void endTraced(Traced& rTraced) {
                    const NebulaHostServices* pHost = nebula_host();
                    pHost->mesh_free(pHost->user, rTraced.mesh);
                    sTriangles -= rTraced.indices / 3u;
                    sTracedLive--;
                    rTraced = Traced();
                }

                Traced* tracedOf(const LumaMod* pMod, LumaHandle handle) {
                    for (u32 i = 0; handle != 0 && i < kTracedMost; i++) {
                        if (sTraced[i].handle == handle) {
                            return sTraced[i].mod == pMod ? &sTraced[i] : nullptr;
                        }
                    }
                    return nullptr;
                }

                int32_t svcTrace(const LumaMod* pMod, const LumaDrawNativeMesh* pGiven, LumaDrawNativeTraced* pOut) {
                    const char* const pWhere = "draw.native.trace";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    if (sKernel->granted(pMod, cTraceGrant) == 0) {
                        report(pMod, pWhere, cNotTracedCode, nullptr);
                        return LUMA_E_DENIED;
                    }
                    // The mod's struct, corners and indices through the kernel (M-029).
                    LumaDrawNativeMesh mesh = {};
                    uint32_t size = 0;
                    if (pGiven == nullptr || luma_struct_size(sKernel, pMod, pGiven, &size) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "mesh");
                    }
                    if (size < sizeof(LumaDrawNativeMesh)) {
                        char found[16];
                        char expected[16];
                        nebula_snprintf(found, sizeof(found), "%u", size);
                        nebula_snprintf(expected, sizeof(expected), "%u", static_cast< u32 >(sizeof(LumaDrawNativeMesh)));
                        const char* args[3] = {"LumaDrawNativeMesh", found, expected};
                        sKernel->report(pMod, pWhere, 103u, args, 3);
                        return LUMA_E_ARGUMENT;
                    }
                    if (luma_struct_in(sKernel, pMod, pGiven, size, &mesh) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "mesh");
                    }
                    if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                    if (const char* const pWrong = tracedCountsWrong(mesh); pWrong != nullptr) {
                        return badArgument(pMod, pWhere, pWrong);
                    }
                    u32 own = 0;
                    Traced* pFree = nullptr;
                    for (u32 i = 0; i < kTracedMost; i++) {
                        if (sTraced[i].handle == 0) {
                            pFree = pFree == nullptr ? &sTraced[i] : pFree;
                        } else if (sTraced[i].mod == pMod) {
                            own++;
                        }
                    }
                    if (own >= LUMA_DRAW_NATIVE_TRACED_MOST) {
                        return limit(pMod, pWhere, LUMA_DRAW_NATIVE_TRACED_MOST);
                    }
                    if (pFree == nullptr) {
                        return limit(pMod, pWhere, kTracedMost);
                    }
                    const u32 triangles = mesh.index_count / 3u;
                    if (tracedTooLarge(mesh) || sTriangles + triangles > LUMA_DRAW_NATIVE_TRACED_TRIANGLES_MOST) {
                        return limit(pMod, pWhere, LUMA_DRAW_NATIVE_TRACED_TRIANGLES_MOST);
                    }
                    const u64 indexBytes = static_cast< u64 >(mesh.index_count) * sizeof(u32);
                    const u64 vertexBytes = static_cast< u64 >(mesh.vertex_count) * sizeof(VertexPNC);
                    u8* const pRoom = static_cast< u8* >(sKernel->alloc(pMod, vertexBytes + indexBytes, 16));
                    if (pRoom == nullptr) {
                        return LUMA_E_MEMORY;
                    }
                    VertexPNC* const pVertices = reinterpret_cast< VertexPNC* >(pRoom);
                    u32* const pIndices = reinterpret_cast< u32* >(pRoom + vertexBytes);
                    const char* pWrong = nullptr;
                    for (u32 at = 0; at < mesh.vertex_count && pWrong == nullptr;) {
                        LumaDrawNativeVertex some[32];
                        const u32 left = mesh.vertex_count - at;
                        const u32 count = left < 32u ? left : 32u;
                        if (sKernel->copy_in(pMod, some, mesh.vertices + at, count * sizeof(some[0])) != LUMA_OK) {
                            pWrong = "vertices";
                            break;
                        }
                        for (u32 i = 0; i < count; i++) {
                            if (!tracedVertexOk(some[i])) {
                                pWrong = "vertices";
                                break;
                            }
                            f32 normal[3];
                            tracedNormal(some[i], normal);
                            pVertices[at + i] = VertexPNC{some[i].position[0], some[i].position[1], some[i].position[2],
                                                          normal[0], normal[1], normal[2], Rgba8(some[i].colour | 0xFFu)};
                        }
                        at += count;
                    }
                    if (pWrong == nullptr && (sKernel->copy_in(pMod, pIndices, mesh.indices, indexBytes) != LUMA_OK ||
                                              !tracedIndicesOk(pIndices, mesh.index_count, mesh.vertex_count))) {
                        pWrong = "indices";
                    }
                    if (pWrong != nullptr) {
                        sKernel->free(pMod, pRoom);
                        return badArgument(pMod, pWhere, pWrong);
                    }
                    NebulaFrameMesh made;
                    made.vertices = pVertices;
                    made.vertex_bytes = static_cast< u32 >(vertexBytes);
                    made.stride = sizeof(VertexPNC);
                    made.indices = pIndices;
                    made.index_count = mesh.index_count;
                    made.kind = NEBULA_MESH_PLAIN;
                    const NebulaHostServices* pHost = nebula_host();
                    Traced& rTraced = *pFree;
                    rTraced = Traced();
                    rTraced.mesh = pHost->mesh_register(pHost->user, &made);  // the renderer takes a copy
                    sKernel->free(pMod, pRoom);
                    if (rTraced.mesh == 0) {
                        return LUMA_E_MEMORY;
                    }
                    rTraced.handle = ++sNextTraced;
                    rTraced.mod = pMod;
                    rTraced.indices = mesh.index_count;
                    rTraced.slot = Frame::newSlot();
                    sTracedLive++;
                    sTriangles += triangles;
                    (void)luma_value_out(sKernel, pMod, pOut, rTraced.handle);
                    return LUMA_OK;
                }

                int32_t svcTracePlace(const LumaMod* pMod, LumaDrawNativeTraced shape, const float* pMatrixGiven) {
                    const char* const pWhere = "draw.native.trace_place";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    Traced* const pTraced = tracedOf(pMod, shape);
                    if (pTraced == nullptr) {
                        report(pMod, pWhere, 102u, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    if (pMatrixGiven == nullptr) {
                        pTraced->placed = false;
                        return LUMA_OK;
                    }
                    f32 matrix[3][4];
                    if (sKernel->copy_in(pMod, matrix, pMatrixGiven, sizeof(matrix)) != LUMA_OK || !tracedMatrixOk(matrix[0])) {
                        return badArgument(pMod, pWhere, "matrix");
                    }
                    memcpy(pTraced->matrix, matrix, sizeof(matrix));
                    if (!pTraced->placed) {
                        pTraced->generation++;
                        pTraced->placed = true;
                    }
                    return LUMA_OK;
                }

                int32_t svcTraceEnd(const LumaMod* pMod, LumaDrawNativeTraced shape) {
                    const char* const pWhere = "draw.native.trace_end";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    Traced* const pTraced = tracedOf(pMod, shape);
                    if (pTraced == nullptr) {
                        report(pMod, pWhere, 102u, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    endTraced(*pTraced);
                    return LUMA_OK;
                }

                // The placed shapes into the frame's list, under the scene's camera.
                void traced() {
                    const u32 slot = Frame::objectSlot();
                    const u32 generation = Frame::objectGeneration();
                    const bool facts = luma::modlog::facts();
                    for (u32 i = 0; i < kTracedMost; i++) {
                        Traced& rTraced = sTraced[i];
                        if (rTraced.handle == 0 || !rTraced.placed || sKernel->mod_live(rTraced.mod) == 0) {
                            continue;
                        }
                        Frame::setObject(rTraced.slot, rTraced.generation);
                        SiteMaterial material;
                        material.init(NEBULA_SHADER_VERTEX_COLOR, SiteMaterial::BLEND_OPAQUE, NEBULA_COMPARE_LEQUAL, true, NEBULA_CULL_NONE);
                        TypedDraw site(material, rTraced.matrix);
                        site.drawSiteMesh(rTraced.mesh, rTraced.indices, sizeof(VertexPNC), VertexLayout< VertexPNC >::inputs(),
                                          VertexLayout< VertexPNC >::count, NEBULA_ITEM_ONE_MATRIX | NEBULA_ITEM_TRACED);
                        if (facts && rTraced.facts < kFactFrames) {
                            rTraced.facts++;
                            char key[56];
                            nebula_snprintf(key, sizeof(key), "draw.native.traced.%llu", static_cast< unsigned long long >(rTraced.handle));
                            char mod[160];
                            luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(rTraced.mod));
                            char json[140];
                            nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"triangles\":%u}", mod, rTraced.indices / 3u);
                            luma::modlog::fact(key, json);
                        }
                    }
                    Frame::setObject(slot, generation);
                }

                const LumaDrawNativeService cTable = {
                    {sizeof(LumaDrawNativeService), LUMA_DRAW_NATIVE_MAJOR, LUMA_DRAW_NATIVE_MINOR},
                    svcAt,
                    svcBackend,
                    svcTrace,
                    svcTracePlace,
                    svcTraceEnd,
                };

                // ---- The provider ----

                // After the mod's stop: none of its functions starts again; one running goes on, and the mod's library
                // and memory go only after it returned (the grace counts it).
                void modGone(void* pUser, const LumaMod* pMod) {
                    (void)pUser;
                    sweep();
                    for (u32 i = 0; i < kMost; i++) {
                        if (!sFns[i].retired && sFns[i].mod == pMod) {
                            clear(sFns[i]);
                        }
                    }
                    for (u32 i = 0; sTracedLive != 0 && i < kTracedMost; i++) {
                        if (sTraced[i].handle != 0 && sTraced[i].mod == pMod) {
                            endTraced(sTraced[i]);
                        }
                    }
                }

                void registered(void* pUser, const LumaServiceKernel* pKernel) {
                    (void)pUser;
                    sKernel = pKernel;
                }

                // Beside the registry's (100 to 104). The permission `native` is the catalog's.
                const LumaServiceRow cRows[] = {
                    {cNotTracedCode, "Draw.Native.NotTraced", {"where", nullptr, nullptr, nullptr}},
                };

                const LumaServiceProvider cProvider = {
                    sizeof(LumaServiceProvider),
                    LUMA_DRAW_NATIVE_NAME,
                    &cTable.base,
                    nullptr,
                    cRows,
                    sizeof(cRows) / sizeof(cRows[0]),
                    nullptr,
                    nullptr,
                    modGone,
                    nullptr,
                    registered,
                };
            }  // namespace

            void point(u32 point) {
                if (point == LUMA_DRAW_WORLD_BEFORE && sTracedLive != 0) {
                    traced();
                }
                if (sSet == 0) {
                    return;
                }
                const bool facts = luma::modlog::facts();
                for (u32 i = 0; i < kMost; i++) {
                    Fn& rFn = sFns[i];
                    if (rFn.mod == nullptr || rFn.retired || rFn.point != point || sKernel->mod_live(rFn.mod) == 0) {
                        continue;
                    }
                    const u32 generation = __atomic_load_n(&rFn.generation, __ATOMIC_SEQ_CST);
                    // The slot in the low byte, the generation above (24 bits kept: a pass is never older than the lists
                    // the host keeps, far fewer than 2^24 changes of one slot).
                    const uintptr_t token = static_cast< uintptr_t >(i) | static_cast< uintptr_t >(generation & 0xFFFFFFu) << 8;
                    Frame::native(point, trampoline, reinterpret_cast< void* >(token));
                    if (facts && rFn.facts < kFactFrames) {
                        rFn.facts++;
                        char key[40];
                        nebula_snprintf(key, sizeof(key), "draw.native.%u", point);
                        char mod[160];
                        luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(rFn.mod));
                        char json[120];
                        nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"point\":%u}", mod, point);
                        luma::modlog::fact(key, json);
                    }
                }
            }

            const LumaServiceProvider* provider() {
                return &cProvider;
            }
        }  // namespace native
    }  // namespace draw
}  // namespace luma
