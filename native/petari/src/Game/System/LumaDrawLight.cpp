#include "Game/System/LumaDrawLight.hpp"
#include "Game/System/LumaDrawPost.hpp"

#include "Game/Map/LightDirector.hpp"
#include "Game/Map/LightFunction.hpp"
#include "Game/Map/LightPointCtrl.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/GameLightSignal.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include <luma_draw_light.h>
#include <luma_modlog.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <nebula_frame_list.h>

#include <cstddef>
#include <cstring>

// The draw.light service (docs/modding/reference/services/draw.md). Game thread throughout: the calls, the provider, and the
// frame (GameScene::draw3D's begin).
//
// A light is a slot of one table across mods. Each frame drawn in a scene, each live light asks for a point light
// (LightPointCtrl::requestPointLightBy, keyed by its slot), as an actor's lamp: lit, faded in over the game's half second
// when it first asks and out when it stops.
// Intensity: the game's lamp falloff halves its light at h = 15 sqrt(b / (1 - b)) (reference distance 15); a light of
// candela c halves at h = 100 sqrt(c / 37.5) (a surface at h well lit), so b = h^2 / (h^2 + 225), which LightPointCtrl
// clamps to 0.95..0.999999 as it does the game's own (h 65 to 15000).
//
// No cost with no mod: frame() is one load while no light lives.

namespace luma {
    namespace draw {
        namespace light {
            namespace {
                const u32 kMost = LUMA_DRAW_LIGHTS_ALL_MOST;
                const f32 cReference = 15.0f;    // LightPointCtrl's reference distance
                const f32 cCandelaAtMetre = 37.5f; // a lamp halving at 1 m
                const f32 cFar = 3.0e38f;        // no player: as far as any

                struct Light {
                    LumaHandle handle;  // 0: a free slot
                    const LumaMod* mod;
                    f32 position[3];
                    f32 colour[3];
                    f32 candela;
                    f32 radius;  // the default taken
                    u32 flags;
                    f32 direction[3];  // unit, the spotlight's axis
                    f32 cone;          // degrees; 0 all round
                    u32 facts;   // frames given as facts (harness), up to 120
                };

                // A 1.0 desc ends before direction.
                const u32 kDescBytes = offsetof(LumaDrawLightDesc, direction);
                // One sun and one fog a mod; more mods than this asking at once are refused.
                const u32 kAskers = 32;

                struct Sun {
                    const LumaMod* mod;  // null: free
                    f32 direction[3];    // unit
                    f32 colour[3];
                    f32 ambient[3];
                };
                struct Fog {
                    const LumaMod* mod;
                    f32 start;
                    f32 end;
                    f32 colour[3];
                };

                const LumaServiceKernel* sKernel = nullptr;
                Sun sSuns[kAskers];
                Fog sFogs[kAskers];
                u32 sSunCount = 0;
                u32 sFogCount = 0;
                Frame::LightRecord sSunRecord;
                LightFunction::ModSun sSunShown;
                bool sShowing = false;  // an override was set for a frame: the next one is looked at once more
                Light sLights[kMost];
                u32 sHigh = 0;  // slots below are in use or were
                u32 sLive = 0;  // live lights
                LumaHandle sNextHandle = 0;

                // ---- Calls ----

                void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0, const char* pArg1,
                            const char* pArg2) {
                    const char* args[3] = {pArg0, pArg1, pArg2};
                    u32 count = 0;
                    while (count < 3 && args[count] != nullptr) {
                        count++;
                    }
                    sKernel->report(pMod, pWhere, code, args, count);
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
                        report(pMod, pWhere, 100u, nullptr, nullptr, nullptr);
                        return LUMA_E_THREAD;
                    }
                    return LUMA_OK;
                }

                bool inWorld(f32 value) {
                    // A NaN fails both.
                    return value >= -LUMA_DRAW_LIGHT_FAR && value <= LUMA_DRAW_LIGHT_FAR;
                }

                // `pGiven` as a unit vector in `pOut` (null: asked only). False for one not finite or of no length.
                bool aim(const f32* pGiven, f32* pOut) {
                    f32 square = 0.0f;
                    for (u32 i = 0; i < 3; i++) {
                        if (!inWorld(pGiven[i])) {
                            return false;
                        }
                        square += pGiven[i] * pGiven[i];
                    }
                    if (!(square > 1.0e-12f)) {
                        return false;
                    }
                    if (pOut != nullptr) {
                        const f32 scale = 1.0f / __builtin_sqrtf(square);
                        for (u32 i = 0; i < 3; i++) {
                            pOut[i] = pGiven[i] * scale;
                        }
                    }
                    return true;
                }

                // The first field of `rDesc` outside its range, or null.
                const char* wrongOf(const LumaDrawLightDesc& rDesc) {
                    for (u32 i = 0; i < 3; i++) {
                        if (!inWorld(rDesc.position[i])) {
                            return "position";
                        }
                    }
                    for (u32 i = 0; i < 3; i++) {
                        if (!(rDesc.colour[i] >= 0.0f && rDesc.colour[i] <= 1.0f)) {
                            return "colour";
                        }
                    }
                    if (!(rDesc.candela > 0.0f && rDesc.candela <= LUMA_DRAW_LIGHT_CANDELA_MOST)) {
                        return "candela";
                    }
                    if (!(rDesc.radius == 0.0f ||
                          (rDesc.radius >= LUMA_DRAW_LIGHT_RADIUS_LEAST && rDesc.radius <= LUMA_DRAW_LIGHT_RADIUS_MOST))) {
                        return "radius";
                    }
                    if ((rDesc.flags & ~static_cast< u32 >(LUMA_DRAW_LIGHT_CASTS)) != 0) {
                        return "flags";
                    }
                    if (rDesc.cone != 0.0f) {
                        if (!(rDesc.cone >= LUMA_DRAW_LIGHT_CONE_LEAST && rDesc.cone <= LUMA_DRAW_LIGHT_CONE_MOST)) {
                            return "cone";
                        }
                        if (!aim(rDesc.direction, nullptr)) {
                            return "direction";
                        }
                    }
                    return nullptr;
                }

                // A desc the mod gave: its size (1.0's fields at least), then its values. LUMA_OK or the refusal,
                // reported.
                s32 checkDesc(const LumaMod* pMod, const char* pWhere, const LumaDrawLightDesc* pDesc) {
                    if (pDesc == nullptr) {
                        report(pMod, pWhere, 101u, "desc", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (pDesc->size < kDescBytes) {
                        char found[16];
                        char expected[16];
                        nebula_snprintf(found, sizeof(found), "%u", pDesc->size);
                        nebula_snprintf(expected, sizeof(expected), "%u", kDescBytes);
                        // Service.StructSize {where, struct, found, expected}: four arguments.
                        const char* args[3] = {"LumaDrawLightDesc", found, expected};
                        sKernel->report(pMod, pWhere, 103u, args, 3);
                        return LUMA_E_ARGUMENT;
                    }
                    if (const char* const pWrong = wrongOf(*pDesc); pWrong != nullptr) {
                        report(pMod, pWhere, 101u, pWrong, nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    return LUMA_OK;
                }

                void take(Light& rLight, const LumaDrawLightDesc& rDesc) {
                    for (u32 i = 0; i < 3; i++) {
                        rLight.position[i] = rDesc.position[i];
                        rLight.colour[i] = rDesc.colour[i];
                    }
                    rLight.candela = rDesc.candela;
                    rLight.radius = rDesc.radius == 0.0f ? LUMA_DRAW_LIGHT_RADIUS_DEFAULT : rDesc.radius;
                    rLight.flags = rDesc.flags;
                    rLight.cone = rDesc.cone;
                    if (rDesc.cone != 0.0f) {
                        (void)aim(rDesc.direction, rLight.direction);
                    }
                }

                // A desc read from the mod: 1.1's fields only where its size covers all of them.
                void trim(LumaDrawLightDesc& rDesc) {
                    if (rDesc.size < sizeof(LumaDrawLightDesc)) {
                        rDesc.direction[0] = rDesc.direction[1] = rDesc.direction[2] = 0.0f;
                        rDesc.cone = 0.0f;
                    }
                }

                Light* lightOf(const LumaMod* pMod, LumaHandle handle) {
                    if (handle == 0) {
                        return nullptr;
                    }
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sLights[i].handle == handle) {
                            return sLights[i].mod == pMod ? &sLights[i] : nullptr;
                        }
                    }
                    return nullptr;
                }

                // Where its light halves, world units.
                f32 halfOf(const Light& rLight) {
                    return 100.0f * __builtin_sqrtf(rLight.candela / cCandelaAtMetre);
                }

                // ---- Facts (harness) ----

                void lightFact(const char* pKind, const Light& rLight, const char* pMore) {
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "draw.light.%s%s%llu", pKind, pKind[0] != 0 ? "." : "",
                                    static_cast< unsigned long long >(rLight.handle));
                    char mod[160];
                    luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(rLight.mod));
                    // A spotlight's strength as the shaders sum it, on its axis (1) and at its edge (0).
                    char spot[96] = "";
                    if (rLight.cone != 0.0f) {
                        f32 k[3];
                        LightFunction::spotAttn(rLight.cone, k);
                        const f32 edge = MR::cosDegree(rLight.cone);
                        nebula_snprintf(spot, sizeof(spot), ",\"spot_axis\":%.2f,\"spot_edge\":%.2f",
                                        static_cast< double >(k[0] + k[1] + k[2]),
                                        static_cast< double >(k[0] + k[1] * edge + k[2] * edge * edge));
                    }
                    char json[448];
                    nebula_snprintf(json, sizeof(json),
                                    "{\"mod\":%s,\"x\":%.3f,\"y\":%.3f,\"z\":%.3f,\"candela\":%.3f,\"radius\":%.3f,\"half\":%.3f,"
                                    "\"casts\":%s,\"cone\":%.1f%s%s}",
                                    mod, static_cast< double >(rLight.position[0]), static_cast< double >(rLight.position[1]),
                                    static_cast< double >(rLight.position[2]), static_cast< double >(rLight.candela),
                                    static_cast< double >(rLight.radius), static_cast< double >(halfOf(rLight)),
                                    (rLight.flags & LUMA_DRAW_LIGHT_CASTS) != 0 ? "true" : "false",
                                    static_cast< double >(rLight.cone), pMore, spot);
                    luma::modlog::fact(key, json);
                }

                void end(Light& rLight, const char* pWhy) {
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "draw.light.end.%llu", static_cast< unsigned long long >(rLight.handle));
                        char json[48];
                        nebula_snprintf(json, sizeof(json), "{\"why\":\"%s\"}", pWhy);
                        luma::modlog::fact(key, json);
                    }
                    rLight = Light();
                    sLive--;
                }

                // ---- The service ----

                int32_t svcAdd(const LumaMod* pMod, const LumaDrawLightDesc* pDescGiven, LumaDrawLight* pOut) {
                    const char* const pWhere = "draw.light.add";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's desc and out through the kernel (M-029).
                    LumaDrawLightDesc pDescCopy = {};
                    const LumaDrawLightDesc* const pDesc = pDescGiven != nullptr ? &pDescCopy : nullptr;
                    if (pDescGiven != nullptr) {
                        uint32_t pDescSize = 0;
                        if (luma_struct_size(sKernel, pMod, pDescGiven, &pDescSize) != LUMA_OK ||
                            luma_struct_in(sKernel, pMod, pDescGiven, pDescSize, &pDescCopy) != LUMA_OK) {
                            report(pMod, pWhere, 101u, "desc", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                        trim(pDescCopy);
                    }
                    if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "out", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (const s32 status = checkDesc(pMod, pWhere, pDesc); status != LUMA_OK) {
                        return status;
                    }
                    u32 own = 0;
                    u32 slot = kMost;
                    for (u32 i = 0; i < kMost; i++) {
                        if (sLights[i].handle == 0) {
                            if (slot == kMost) {
                                slot = i;
                            }
                            if (i >= sHigh) {
                                break;
                            }
                        } else if (sLights[i].mod == pMod) {
                            own++;
                        }
                    }
                    if (own >= LUMA_DRAW_LIGHTS_MOST || slot == kMost) {
                        char text[16];
                        nebula_snprintf(text, sizeof(text), "%u", own >= LUMA_DRAW_LIGHTS_MOST ? LUMA_DRAW_LIGHTS_MOST : kMost);
                        report(pMod, pWhere, 104u, text, nullptr, nullptr);
                        return LUMA_E_LIMIT;
                    }
                    Light& rLight = sLights[slot];
                    rLight = Light();
                    rLight.handle = ++sNextHandle;
                    rLight.mod = pMod;
                    take(rLight, *pDesc);
                    if (slot >= sHigh) {
                        sHigh = slot + 1;
                    }
                    sLive++;
                    if (luma::modlog::facts()) {
                        lightFact("add", rLight, "");
                    }
                    (void)luma_value_out(sKernel, pMod, pOut, rLight.handle);
                    return LUMA_OK;
                }

                int32_t svcMove(const LumaMod* pMod, LumaDrawLight light, const float* pPositionGiven) {
                    const char* const pWhere = "draw.light.move";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    float position[3];
                    const float* const pPosition = pPositionGiven != nullptr ? position : nullptr;
                    if (pPositionGiven != nullptr && sKernel->copy_in(pMod, position, pPositionGiven, sizeof(position)) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "position", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    Light* const pLight = lightOf(pMod, light);
                    if (pLight == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    if (pPosition == nullptr || !inWorld(pPosition[0]) || !inWorld(pPosition[1]) || !inWorld(pPosition[2])) {
                        report(pMod, pWhere, 101u, "position", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    for (u32 i = 0; i < 3; i++) {
                        pLight->position[i] = pPosition[i];
                    }
                    return LUMA_OK;
                }

                int32_t svcSet(const LumaMod* pMod, LumaDrawLight light, const LumaDrawLightDesc* pDescGiven) {
                    const char* const pWhere = "draw.light.set";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's desc and out through the kernel (M-029).
                    LumaDrawLightDesc pDescCopy = {};
                    const LumaDrawLightDesc* const pDesc = pDescGiven != nullptr ? &pDescCopy : nullptr;
                    if (pDescGiven != nullptr) {
                        uint32_t pDescSize = 0;
                        if (luma_struct_size(sKernel, pMod, pDescGiven, &pDescSize) != LUMA_OK ||
                            luma_struct_in(sKernel, pMod, pDescGiven, pDescSize, &pDescCopy) != LUMA_OK) {
                            report(pMod, pWhere, 101u, "desc", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                        trim(pDescCopy);
                    }
                    Light* const pLight = lightOf(pMod, light);
                    if (pLight == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    if (const s32 status = checkDesc(pMod, pWhere, pDesc); status != LUMA_OK) {
                        return status;
                    }
                    take(*pLight, *pDesc);
                    return LUMA_OK;
                }

                int32_t svcRemove(const LumaMod* pMod, LumaDrawLight light) {
                    const char* const pWhere = "draw.light.remove";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    Light* const pLight = lightOf(pMod, light);
                    if (pLight == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    end(*pLight, "removed");
                    return LUMA_OK;
                }

                bool shade(const f32* pColour) {
                    return pColour[0] >= 0.0f && pColour[0] <= 1.0f && pColour[1] >= 0.0f && pColour[1] <= 1.0f && pColour[2] >= 0.0f &&
                           pColour[2] <= 1.0f;
                }

                // The mod's entry among `pList`, else (asked to take one) a free one, else null.
                template < typename T >
                T* entryOf(T* pList, const LumaMod* pMod, bool take) {
                    T* pFree = nullptr;
                    for (u32 i = 0; i < kAskers; i++) {
                        if (pList[i].mod == pMod) {
                            return &pList[i];
                        }
                        if (pList[i].mod == nullptr && pFree == nullptr) {
                            pFree = &pList[i];
                        }
                    }
                    return take ? pFree : nullptr;
                }

                // Of the entries, the live mod highest in the Mods list.
                template < typename T >
                const T* winnerOf(const T* pList) {
                    const T* pBest = nullptr;
                    s32 best = 0;
                    for (u32 i = 0; i < kAskers; i++) {
                        if (pList[i].mod == nullptr || sKernel->mod_live(pList[i].mod) == 0) {
                            continue;
                        }
                        const s32 order = sKernel->mod_order(pList[i].mod);
                        if (pBest == nullptr || order < best) {
                            pBest = &pList[i];
                            best = order;
                        }
                    }
                    return pBest;
                }

                void overrideFact(const char* pKind, const LumaMod* pMod, bool set) {
                    if (!luma::modlog::facts()) {
                        return;
                    }
                    char mod[160];
                    luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(pMod));
                    char json[200];
                    nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"set\":%s}", mod, set ? "true" : "false");
                    char key[32];
                    nebula_snprintf(key, sizeof(key), "draw.light.%s", pKind);
                    luma::modlog::fact(key, json);
                }

                // A struct the mod gave, whole: LUMA_OK or the refusal, reported.
                template < typename T >
                s32 structIn(const LumaMod* pMod, const char* pWhere, const char* pName, const T* pGiven, T* pOut) {
                    uint32_t size = 0;
                    if (luma_struct_size(sKernel, pMod, pGiven, &size) != LUMA_OK || size < sizeof(T) ||
                        sKernel->copy_in(pMod, pOut, pGiven, sizeof(T)) != LUMA_OK) {
                        report(pMod, pWhere, 101u, pName, nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    return LUMA_OK;
                }

                int32_t svcSetSun(const LumaMod* pMod, const LumaDrawSun* pGiven) {
                    const char* const pWhere = "draw.light.set_sun";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    if (pGiven == nullptr) {
                        if (Sun* const pOwn = entryOf(sSuns, pMod, false); pOwn != nullptr) {
                            *pOwn = Sun();
                            sSunCount--;
                            overrideFact("sun", pMod, false);
                        }
                        return LUMA_OK;
                    }
                    LumaDrawSun given = {};
                    if (const s32 status = structIn(pMod, pWhere, "sun", pGiven, &given); status != LUMA_OK) {
                        return status;
                    }
                    Sun sun = {};
                    sun.mod = pMod;
                    const char* pWrong = !aim(given.direction, sun.direction) ? "direction"
                                         : !shade(given.colour)              ? "colour"
                                         : !shade(given.ambient)             ? "ambient"
                                                                             : nullptr;
                    if (pWrong != nullptr) {
                        report(pMod, pWhere, 101u, pWrong, nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    memcpy(sun.colour, given.colour, sizeof(sun.colour));
                    memcpy(sun.ambient, given.ambient, sizeof(sun.ambient));
                    Sun* const pOwn = entryOf(sSuns, pMod, true);
                    if (pOwn == nullptr) {
                        report(pMod, pWhere, 104u, "32", nullptr, nullptr);
                        return LUMA_E_LIMIT;
                    }
                    if (pOwn->mod == nullptr) {
                        sSunCount++;
                        overrideFact("sun", pMod, true);
                    }
                    *pOwn = sun;
                    return LUMA_OK;
                }

                int32_t svcSetFog(const LumaMod* pMod, const LumaDrawFog* pGiven) {
                    const char* const pWhere = "draw.light.set_fog";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    if (pGiven == nullptr) {
                        if (Fog* const pOwn = entryOf(sFogs, pMod, false); pOwn != nullptr) {
                            *pOwn = Fog();
                            sFogCount--;
                            overrideFact("fog", pMod, false);
                        }
                        return LUMA_OK;
                    }
                    LumaDrawFog given = {};
                    if (const s32 status = structIn(pMod, pWhere, "fog", pGiven, &given); status != LUMA_OK) {
                        return status;
                    }
                    const char* pWrong = !(given.begin >= 0.0f && given.begin < LUMA_DRAW_LIGHT_FOG_FAR) ? "begin"
                                         : !(given.full > given.begin && given.full <= LUMA_DRAW_LIGHT_FOG_FAR) ? "full"
                                         : !shade(given.colour) ? "colour"
                                                                : nullptr;
                    if (pWrong != nullptr) {
                        report(pMod, pWhere, 101u, pWrong, nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (luma::draw::post::fogProgram() == 0) {
                        return LUMA_E_ABSENT;  // this renderer builds no post program
                    }
                    Fog* const pOwn = entryOf(sFogs, pMod, true);
                    if (pOwn == nullptr) {
                        report(pMod, pWhere, 104u, "32", nullptr, nullptr);
                        return LUMA_E_LIMIT;
                    }
                    if (pOwn->mod == nullptr) {
                        sFogCount++;
                        overrideFact("fog", pMod, true);
                    }
                    pOwn->mod = pMod;
                    pOwn->start = given.begin;
                    pOwn->end = given.full;
                    memcpy(pOwn->colour, given.colour, sizeof(pOwn->colour));
                    return LUMA_OK;
                }

                u8 byteOf(f32 value) { return static_cast< u8 >(value * 255.0f + 0.5f); }

                // The frame's sun and fog from the mods', or none.
                void overrides() {
                    const Sun* const pSun = sSunCount != 0 ? winnerOf(sSuns) : nullptr;
                    if (pSun != nullptr) {
                        NebulaLight light = {};
                        const f32 cFarAway = 1.0e8f;
                        LightValues::pos(&light, -pSun->direction[0] * cFarAway, -pSun->direction[1] * cFarAway,
                                         -pSun->direction[2] * cFarAway);
                        LightValues::attn(&light, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
                        const NebulaColor8 colour = {byteOf(pSun->colour[0]), byteOf(pSun->colour[1]), byteOf(pSun->colour[2]), 255};
                        LightValues::color(&light, colour);
                        Frame::setLightRecord(&sSunRecord, light, false);
                        const NebulaColor8 ambient = {byteOf(pSun->ambient[0]), byteOf(pSun->ambient[1]), byteOf(pSun->ambient[2]), 255};
                        sSunShown.light = &sSunRecord;
                        sSunShown.ambient = ambient;
                        LightFunction::setModSun(&sSunShown);
                    } else {
                        LightFunction::setModSun(nullptr);
                    }
                }

                const LumaDrawLightService cTable = {
                    {sizeof(LumaDrawLightService), LUMA_DRAW_LIGHT_MAJOR, LUMA_DRAW_LIGHT_MINOR},
                    svcAdd,
                    svcMove,
                    svcSet,
                    svcRemove,
                    svcSetSun,
                    svcSetFog,
                };

                // ---- The provider ----

                // The mod's stop (or its taking out): its lights go from the next frame.
                void modGone(void* pUser, const LumaMod* pMod) {
                    (void)pUser;
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sLights[i].handle != 0 && sLights[i].mod == pMod) {
                            end(sLights[i], "mod");
                        }
                    }
                    bool taken = false;
                    if (Sun* const pSun = entryOf(sSuns, pMod, false); pSun != nullptr) {
                        *pSun = Sun();
                        sSunCount--;
                        overrideFact("sun", pMod, false);
                        taken = true;
                    }
                    if (Fog* const pFog = entryOf(sFogs, pMod, false); pFog != nullptr) {
                        *pFog = Fog();
                        sFogCount--;
                        overrideFact("fog", pMod, false);
                        taken = true;
                    }
                    if (taken) {
                        overrides();  // no frame of a scene may come before the next one drawn
                    }
                }

                void registered(void* pUser, const LumaServiceKernel* pKernel) {
                    (void)pUser;
                    sKernel = pKernel;
                }

                // No rows of its own: the registry's (101 to 104) say everything it refuses.
                const LumaServiceProvider cProvider = {
                    sizeof(LumaServiceProvider),
                    LUMA_DRAW_LIGHT_NAME,
                    &cTable.base,
                    nullptr,
                    nullptr,
                    0,
                    nullptr,
                    nullptr,
                    modGone,
                    nullptr,
                    registered,
                };
            }  // namespace

            bool fog(f32 (*pOut)[4]) {
                const Fog* const pFog = sFogCount != 0 ? winnerOf(sFogs) : nullptr;
                if (pFog == nullptr) {
                    return false;
                }
                pOut[0][0] = pFog->start;
                pOut[0][1] = pFog->end;
                pOut[1][0] = pFog->colour[0];
                pOut[1][1] = pFog->colour[1];
                pOut[1][2] = pFog->colour[2];
                return true;
            }

            void frame() {
                if (sSunCount != 0 || sFogCount != 0 || sShowing) {
                    overrides();
                    sShowing = sSunCount != 0 || sFogCount != 0;
                } else {
                    LightFunction::setModSun(nullptr);  // a restored state puts an old pointer back
                }
                if (sLive == 0) {
                    return;
                }
                LightPointCtrl* const pPoint = MR::isExistSceneObj(SceneObj_LightDirector)
                                                   ? MR::getSceneObj< LightDirector >(SceneObj_LightDirector)->mPointCtrl
                                                   : nullptr;
                const bool player = MR::isExistSceneObj(SceneObj_MarioHolder);
                const bool facts = luma::modlog::facts();
                for (u32 i = 0; i < sHigh; i++) {
                    Light& rLight = sLights[i];
                    if (rLight.handle == 0) {
                        continue;
                    }
                    const f32 half = halfOf(rLight);
                    GameLightSignal::modLight(NebulaHost::objectId(&rLight), rLight.position, rLight.colour, half, rLight.candela,
                                              rLight.radius, rLight.flags);
                    if (pPoint != nullptr) {
                        const Vec3f at(rLight.position[0], rLight.position[1], rLight.position[2]);
                        const f32 distance = player ? MR::calcDistanceToPlayer(at) : cFar;
                        const f32 h2 = half * half;
                        const Color8 colour(static_cast< u8 >(rLight.colour[0] * 255.0f + 0.5f),
                                            static_cast< u8 >(rLight.colour[1] * 255.0f + 0.5f),
                                            static_cast< u8 >(rLight.colour[2] * 255.0f + 0.5f), 255);
                        pPoint->requestPointLightBy(&rLight, distance, at, colour, h2 / (h2 + cReference * cReference), -1,
                                                    rLight.cone != 0.0f ? rLight.direction : nullptr, rLight.cone);
                    }
                    if (facts && rLight.facts < 120u) {
                        // Whether its point light is lit now.
                        const bool chosen = pPoint != nullptr && pPoint->isLit(&rLight);
                        lightFact("", rLight, chosen ? ",\"chosen\":true" : ",\"chosen\":false");
                        rLight.facts++;
                    }
                }
            }

            const LumaServiceProvider* provider() { return &cProvider; }
        }
    }
}
