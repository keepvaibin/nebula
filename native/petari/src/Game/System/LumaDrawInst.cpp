#include "Game/System/LumaDrawInst.hpp"

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Player/MarioParts.hpp"
#include "Game/Player/PlayerModel.hpp"
#include "Game/Render/Material.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/JointUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include <luma_draw_inst.h>
#include <luma_modlog.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <cstdlib>
#include <cstring>

// The draw.inst service (docs/modding/reference/services/draw.md). Game thread throughout: the calls, the provider, the frame
// (GameScene::calcAnim's end) and released (NebulaArena::destroy).
//
// An override is a slot of one table across mods: an actor, its model, and what the mod set.
//  - Colours: the model's materials become its own copies (Model::ownMaterial, made in the actor's arena so they go
//    with its scene), and each frame, after the game's own animation of them, each colour is the game's value (taken
//    again whenever the game wrote it: the value found is not the one this wrote last frame), a named parameter in
//    its place, times the override's colour. MaterialEntry::draw reads the copies when it draws.
//  - Parts: MeshEntry::Flag_ModHidden on the meshes of a joint and its children (the draw passes them over); the
//    override keeps which it hid, a bit a mesh, and clears those at its end.
//  - Scale: the model's draw pose (Model::viewCalc's capture of its joints, which the draw and the shadows
//    read) scaled about the actor's base in the base's own axes; the joints themselves (the game's logic, its hit
//    sensors) stay the game's. A frame's pose is captured again from the joints next frame, so nothing compounds.
// The player is one actor drawn by several models (a body a form, Boo's skin): his overrides are on the one drawn
// now. When he takes another, each leaves the old model as at its end and goes on with the new one (retarget): its
// colours and scale, its named parameters' materials and its hidden parts found again by name.
// The end (release, the mod's end, the actor's death) puts back what the game wrote where the copy still holds this
// override's value, and shows its hidden meshes; at the scene's end nothing is touched (its memory is going).
//
// Overrides of one model, of one mod or several, act as one (M-070): the first of them in the table (the lead) keeps
// the record of what the game wrote and writes, once a frame, the game's value (or the newest override's parameter)
// times every override's colour; the pose is scaled once, by every override's scale. A mesh stays hidden while any
// override hides it. An override's end leaves the others' values: the record goes to the next of the model, and the
// game's values come back only when no override of the model colours it.
//
// No cost with no mod: frame() and released() are one load each while no override lives.

namespace luma {
    namespace draw {
        namespace inst {
            namespace {
                const u32 kMost = LUMA_DRAW_INSTS_ALL_MOST;
                const u32 kParamsMost = 16;     // named parameters an override keeps
                const u32 kColours8 = 8;        // material 0 1, ambient 0 1, constant 0 to 3
                const u32 kColours16 = 4;       // registers 0 to 3
                const u32 kFactFrames = 120;    // frames an override is told as a fact (harness)
                const u32 cMissingCode = 101;   // Service.Argument names what is missing (no rows of its own)
                const s32 kAllMaterials = -1;
                const s32 kNoMaterial = -2;

                // A register in 255ths, rounded to its step (each channel -1024 to 1023 for -4 to 4).
                struct Steps {
                    s16 r, g, b, a;
                };

                // What the game wrote last and what this wrote, a material.
                struct MaterialState {
                    NebulaColor8 game8[kColours8];
                    NebulaColor8 wrote8[kColours8];
                    Steps game16[kColours16];
                    Steps wrote16[kColours16];
                    bool seen;
                };

                struct Param {
                    s32 material;      // kAllMaterials: every one; kNoMaterial: the drawn model has none of its name
                    const char* name;  // the material's, as the model data holds it (null: every one)
                    u32 which;         // 0..7 an 8-bit colour, 8..11 a register
                    f32 value[4];
                };

                // A part the mod asked to hide or show, to ask again of the player's next model (null name: every part).
                struct PartAsk {
                    const char* name;  // the joint's, as the model data holds it
                    bool show;
                };

                // A mod's texture on a map (set_texture), held until replaced or the override's end.
                struct Tex {
                    s32 material;      // kAllMaterials or kNoMaterial as Param's
                    const char* name;  // the material's, as the model data holds it (null: every one)
                    u32 map;
                    const GameTexture* texture;
                };

                struct Inst {
                    LumaHandle handle;  // 0: a free slot
                    const LumaMod* mod;
                    LiveActor* actor;
                    Model* model;
                    LumaColor colour;
                    f32 scale[3];
                    Param params[kParamsMost];
                    u32 paramCount;
                    MaterialState* materials;  // per material once a colour or parameter was set (malloc)
                    u32 materialCount;
                    u32* hidden;               // a bit a mesh this hid (malloc), or null
                    u32 meshCount;
                    bool coloured;             // colours were written and are to be kept up or put back
                    u32 scaledStamp;           // the draw pose's stamp once scaled: a pose not captured again is not
                                               // scaled twice (a model the game did not view this frame)
                    u32 facts;     // frames told as a fact (harness), to kFactFrames
                    u32 factHash;  // the last fact's words: after kFactFrames a fact again only when they change
                    bool player;   // the actor is the player: `model` follows the one he is drawn with
                    PartAsk* asks;  // the player's parts asked for, newest last (malloc), or null
                    u32 askCount;
                    Tex textures[LUMA_DRAW_INST_TEXTURES_MOST];
                    u32 textureCount;
                };

                const LumaServiceKernel* sKernel = nullptr;
                Inst sInsts[kMost];
                u32 sHigh = 0;
                u32 sLive = 0;
                LumaHandle sNextHandle = 0;

                const char* const cParamNames[kColours8 + kColours16] = {
                    "material0", "material1", "ambient0",  "ambient1",  "constant0", "constant1",
                    "constant2", "constant3", "register0", "register1", "register2", "register3"};

                // ---- The model and its names ----

                bool isPlayer(const LiveActor* pActor) {
                    return lumacore::isA(lumacore::classOf(pActor), lumacore::kClassId< MarioActor >);
                }

                // The model an override acts on: the actor's, or the one the player is drawn with now.
                Model* drawnModel(LiveActor* pActor) {
                    if (!isPlayer(pActor)) {
                        return MR::getModel(pActor);
                    }
                    MarioActor* const pPlayer = static_cast< MarioActor* >(pActor);
                    if (pPlayer->mTeresaModel != nullptr && !MR::isDead(pPlayer->mTeresaModel)) {
                        return MR::getModel(pPlayer->mTeresaModel);  // Boo: the body is not drawn, the skin is
                    }
                    return pPlayer->getModel();
                }

                s32 materialOf(const ModelData* pData, const char* pName) {
                    for (u32 i = 0; i < pData->getMaterialCount(); i++) {
                        const char* const pFound = pData->getMaterialName(i);
                        if (pFound != nullptr && ::strcmp(pFound, pName) == 0) {
                            return static_cast< s32 >(i);
                        }
                    }
                    return kNoMaterial;
                }

                bool sameName(const char* pA, const char* pB) {
                    return pA == nullptr ? pB == nullptr : pB != nullptr && ::strcmp(pA, pB) == 0;
                }

                // ---- Calls ----

                void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0, const char* pArg1) {
                    const char* args[2] = {pArg0, pArg1};
                    u32 count = 0;
                    while (count < 2 && args[count] != nullptr) {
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
                        report(pMod, pWhere, 100u, nullptr, nullptr);
                        return LUMA_E_THREAD;
                    }
                    return LUMA_OK;
                }

                Inst* instOf(const LumaMod* pMod, LumaHandle handle) {
                    if (handle == 0) {
                        return nullptr;
                    }
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sInsts[i].handle == handle) {
                            return sInsts[i].mod == pMod ? &sInsts[i] : nullptr;
                        }
                    }
                    return nullptr;
                }

                // An override of this mod's from `pWhere`: LUMA_OK and *ppInst, or the refusal, reported.
                s32 enterInst(const LumaMod* pMod, const char* pWhere, LumaHandle handle, Inst** ppInst) {
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    *ppInst = instOf(pMod, handle);
                    if (*ppInst == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    return LUMA_OK;
                }

                bool finite(f32 value) {
                    return value == value && value - value == 0.0f;
                }

                // ---- Colours ----

                // Colour `which` of a material (material 0 1, ambient 0 1, constant 0 to 3) in the console's bytes,
                // and its setter, which marks the material when the value changes.
                NebulaColor8 colour8(const Material* pMaterial, u32 which) {
                    const MaterialSources& rSources = pMaterial->mSources;
                    return colorBytes(which < 2 ? rSources.getMaterialColor(which)
                                      : which < 4 ? rSources.getAmbientColor(which - 2)
                                                  : rSources.getConstant(which - 4));
                }

                void setColour8(Material* pMaterial, u32 which, NebulaColor8 colour) {
                    f32 value[4];
                    colorFromBytes(colour, value);
                    if (which < 2) {
                        pMaterial->mSources.setMaterialColor(which, value);
                    } else if (which < 4) {
                        pMaterial->mSources.setAmbientColor(which - 2, value);
                    } else {
                        pMaterial->mSources.setConstant(which - 4, value);
                    }
                }

                bool same8(const NebulaColor8& rA, const NebulaColor8& rB) {
                    return rA.r == rB.r && rA.g == rB.g && rA.b == rB.b && rA.a == rB.a;
                }

                bool same16(const Steps& rA, const Steps& rB) {
                    return rA.r == rB.r && rA.g == rB.g && rA.b == rB.b && rA.a == rB.a;
                }

                Steps stepsOf(const f32* pColor) {
                    return {static_cast< s16 >(colorStep(pColor[0], -32768, 32767)), static_cast< s16 >(colorStep(pColor[1], -32768, 32767)),
                            static_cast< s16 >(colorStep(pColor[2], -32768, 32767)), static_cast< s16 >(colorStep(pColor[3], -32768, 32767))};
                }

                u8 byte(f32 value) {
                    const f32 clamped = value < 0.0f ? 0.0f : value > 255.0f ? 255.0f : value;
                    return static_cast< u8 >(clamped + 0.5f);
                }

                s16 tenBits(f32 value) {
                    const f32 clamped = value < -1024.0f ? -1024.0f : value > 1023.0f ? 1023.0f : value;
                    return static_cast< s16 >(clamped < 0.0f ? clamped - 0.5f : clamped + 0.5f);
                }

                // The parameter in the game's value's place for material `index`, colour `which`, or null: of the
                // model's overrides from `lead` on, the newest override's (the highest handle), its latest set.
                const Param* paramFor(u32 lead, u32 index, u32 which) {
                    const Param* pFound = nullptr;
                    LumaHandle foundHandle = 0;
                    const Model* const pModel = sInsts[lead].model;
                    for (u32 n = lead; n < sHigh; n++) {
                        const Inst& rInst = sInsts[n];
                        if (rInst.handle == 0 || rInst.model != pModel || rInst.handle < foundHandle) {
                            continue;
                        }
                        for (u32 i = 0; i < rInst.paramCount; i++) {
                            const Param& rParam = rInst.params[i];
                            if (rParam.which == which &&
                                (rParam.material == kAllMaterials || rParam.material == static_cast< s32 >(index))) {
                                pFound = &rParam;  // the latest set wins
                                foundHandle = rInst.handle;
                            }
                        }
                    }
                    return pFound;
                }

                // ---- One model's overrides together (M-070) ----

                // The first live override of slot `index`'s model in the table: the one that writes for them all.
                u32 leadOf(u32 index) {
                    const Model* const pModel = sInsts[index].model;
                    for (u32 n = 0; n < index; n++) {
                        if (sInsts[n].handle != 0 && sInsts[n].model == pModel) {
                            return n;
                        }
                    }
                    return index;
                }

                // Another live override of the model, the first in the table, or null.
                Inst* otherOf(const Inst& rInst) {
                    for (u32 n = 0; n < sHigh; n++) {
                        if (&sInsts[n] != &rInst && sInsts[n].handle != 0 && sInsts[n].model == rInst.model) {
                            return &sInsts[n];
                        }
                    }
                    return nullptr;
                }

                // The record of what the game wrote, and the pose's last scaled stamp, moved to `rTo` (an override's
                // end, or a newer override taking a lower slot and so the lead).
                void handOver(Inst& rFrom, Inst& rTo) {
                    if (rTo.materials == nullptr && rFrom.materials != nullptr) {
                        rTo.materials = rFrom.materials;
                        rTo.materialCount = rFrom.materialCount;
                        rTo.coloured = rFrom.coloured;
                        rFrom.materials = nullptr;
                        rFrom.materialCount = 0;
                        rFrom.coloured = false;
                    }
                    if (rFrom.scaledStamp > rTo.scaledStamp) {
                        rTo.scaledStamp = rFrom.scaledStamp;
                    }
                }

                // A mesh of this override's model that another override of it hides.
                bool hiddenByOther(const Inst& rInst, u32 mesh) {
                    for (u32 n = 0; n < sHigh; n++) {
                        const Inst& rOther = sInsts[n];
                        if (&rOther != &rInst && rOther.handle != 0 && rOther.model == rInst.model && rOther.hidden != nullptr &&
                            mesh < rOther.meshCount && (rOther.hidden[mesh / 32u] & (1u << (mesh % 32u))) != 0) {
                            return true;
                        }
                    }
                    return false;
                }

                // Where the override's copies are made: the actor's arena, so they go with its scene.
                NebulaArena* arenaOf(const Inst& rInst) {
                    NebulaArena* const pArena = NebulaArena::findFromRoot(rInst.actor);
                    return pArena != nullptr ? pArena : NebulaArena::current();
                }

                // The materials as copies of the model's own, and their states (once).
                bool ownMaterials(Inst& rInst) {
                    if (rInst.materials != nullptr) {
                        return true;
                    }
                    ModelData* const pData = rInst.model->getModelData();
                    const u32 count = pData->getMaterialCount();
                    rInst.materials = static_cast< MaterialState* >(::calloc(count == 0 ? 1 : count, sizeof(MaterialState)));
                    if (rInst.materials == nullptr) {
                        return false;
                    }
                    rInst.materialCount = count;
                    const NebulaArena::CurrentScope scope(arenaOf(rInst));
                    for (u32 i = 0; i < count; i++) {
                        (void)rInst.model->ownMaterial(i);
                    }
                    return true;
                }

                // This frame's colours, by the lead (slot `lead`) for its model's overrides: the game's value (or the
                // newest parameter) times m, every override's colour multiplied; or, `restore`, the game's value back
                // where the overrides' value still stands.
                void writeColours(u32 lead, const f32* m, bool restore) {
                    Inst& rInst = sInsts[lead];
                    for (u32 i = 0; i < rInst.materialCount; i++) {
                        Material* const pMaterial = rInst.model->mMaterials[i];
                        MaterialState& rState = rInst.materials[i];
                        for (u32 k = 0; k < kColours8; k++) {
                            const NebulaColor8 colour = colour8(pMaterial, k);
                            if (!rState.seen || !same8(colour, rState.wrote8[k])) {
                                rState.game8[k] = colour;  // the game wrote it (or it is the first look)
                            }
                            NebulaColor8 value = rState.game8[k];
                            if (!restore) {
                                f32 c[4] = {static_cast< f32 >(value.r), static_cast< f32 >(value.g), static_cast< f32 >(value.b),
                                            static_cast< f32 >(value.a)};
                                if (const Param* pParam = paramFor(lead, i, k); pParam != nullptr) {
                                    for (u32 j = 0; j < 4; j++) {
                                        c[j] = pParam->value[j] * 255.0f;
                                    }
                                }
                                value = {byte(c[0] * m[0]), byte(c[1] * m[1]), byte(c[2] * m[2]), byte(c[3] * m[3])};
                            }
                            if (!same8(colour, value)) {
                                setColour8(pMaterial, k, value);  // the renderer takes its rows again
                            }
                            rState.wrote8[k] = value;
                        }
                        for (u32 k = 0; k < kColours16; k++) {
                            const Steps colour = stepsOf(pMaterial->mSources.getRegister(k));
                            if (!rState.seen || !same16(colour, rState.wrote16[k])) {
                                rState.game16[k] = colour;
                            }
                            Steps value = rState.game16[k];
                            if (!restore) {
                                f32 c[4] = {static_cast< f32 >(value.r), static_cast< f32 >(value.g), static_cast< f32 >(value.b),
                                            static_cast< f32 >(value.a)};
                                if (const Param* pParam = paramFor(lead, i, kColours8 + k); pParam != nullptr) {
                                    for (u32 j = 0; j < 4; j++) {
                                        c[j] = pParam->value[j] * 255.0f;
                                    }
                                }
                                value = {tenBits(c[0] * m[0]), tenBits(c[1] * m[1]), tenBits(c[2] * m[2]), tenBits(c[3] * m[3])};
                            }
                            if (!same16(colour, value)) {
                                const f32 floats[4] = {value.r / 255.0f, value.g / 255.0f, value.b / 255.0f, value.a / 255.0f};
                                pMaterial->mSources.setRegister(k, floats);
                            }
                            rState.wrote16[k] = value;
                        }
                        rState.seen = true;
                    }
                }

                // ---- Textures ----

                // Every map of the model's materials shows its overrides' newest texture, or its own again. A swap keeps
                // the map's picture number of when the first texture went on, so a clip that moves it wins.
                void writeTextures(Model* pModel) {
                    const ModelData* const pData = pModel->getModelData();
                    for (u32 i = 0; i < pData->getMaterialCount(); i++) {
                        for (u32 map = 0; map < 8; map++) {
                            const GameTexture* pShow = nullptr;
                            LumaHandle newest = 0;
                            if (pModel->getMaterial(i)->usesMap(map)) {
                                for (u32 n = 0; n < sHigh; n++) {
                                    const Inst& rInst = sInsts[n];
                                    if (rInst.handle == 0 || rInst.model != pModel || rInst.handle < newest) {
                                        continue;
                                    }
                                    for (u32 t = 0; t < rInst.textureCount; t++) {
                                        const Tex& rTex = rInst.textures[t];
                                        if (rTex.map == map && (rTex.material == kAllMaterials || rTex.material == static_cast< s32 >(i))) {
                                            pShow = rTex.texture;  // the latest set wins
                                            newest = rInst.handle;
                                        }
                                    }
                                }
                            }
                            Material* pMaterial = pModel->getMaterial(i);
                            if (pShow == nullptr) {
                                if (pMaterial->mSwap != nullptr) {
                                    pMaterial->mSwap->mTexture[map] = nullptr;
                                }
                                continue;
                            }
                            pMaterial = pModel->ownMaterial(i);
                            if (pMaterial->mSwap == nullptr) {
                                pMaterial->mSwap = new (NebulaArena::findFromRoot(pModel), 0) Material::TextureSwap();
                                memset(pMaterial->mSwap, 0, sizeof(*pMaterial->mSwap));
                            }
                            if (pMaterial->mSwap->mTexture[map] == nullptr) {
                                pMaterial->mSwap->mFileIndex[map] = pMaterial->getTextureIndex(map);
                            }
                            pMaterial->mSwap->mTexture[map] = pShow;
                        }
                    }
                }

                // The override's textures let go and taken off its model (`touch`: the model's memory stays).
                void dropTextures(Inst& rInst, bool touch) {
                    const u32 count = rInst.textureCount;
                    if (count == 0) {
                        return;
                    }
                    rInst.textureCount = 0;
                    if (touch) {
                        const NebulaArena::CurrentScope scope(arenaOf(rInst));
                        writeTextures(rInst.model);
                    }
                    for (u32 t = 0; t < count; t++) {
                        luma::draw::letGo(rInst.textures[t].texture);
                    }
                }

                // ---- Parts ----

                void hideJoint(Inst& rInst, Joint* pJoint, bool show) {
                    for (Material* pMaterial = pJoint->getMesh(); pMaterial != nullptr; pMaterial = pMaterial->getNext()) {
                        const u32 mesh = pMaterial->getMesh()->getIndex();
                        if (mesh >= rInst.meshCount) {
                            continue;
                        }
                        MeshEntry* const pEntry = rInst.model->getMeshEntry(mesh);
                        const u32 bit = 1u << (mesh % 32u);
                        if (show) {
                            if ((rInst.hidden[mesh / 32u] & bit) != 0) {
                                rInst.hidden[mesh / 32u] &= ~bit;
                                if (!hiddenByOther(rInst, mesh)) {
                                    pEntry->offFlag(MeshEntry::Flag_ModHidden);  // one flag a mesh: shown when none hides it
                                }
                            }
                        } else {
                            pEntry->onFlag(MeshEntry::Flag_ModHidden);
                            rInst.hidden[mesh / 32u] |= bit;
                        }
                    }
                    for (Joint* pChild = pJoint->mChild; pChild != nullptr; pChild = pChild->mYounger) {
                        hideJoint(rInst, pChild, show);
                    }
                }

                void showAll(Inst& rInst) {
                    if (rInst.hidden == nullptr) {
                        return;
                    }
                    for (u32 mesh = 0; mesh < rInst.meshCount; mesh++) {
                        if ((rInst.hidden[mesh / 32u] & (1u << (mesh % 32u))) != 0 && !hiddenByOther(rInst, mesh)) {
                            rInst.model->getMeshEntry(mesh)->offFlag(MeshEntry::Flag_ModHidden);
                        }
                    }
                    ::memset(rInst.hidden, 0, (rInst.meshCount / 32u + 1u) * sizeof(u32));
                }

                // The joint named `pName` (null: every mesh) shown or hidden on the override's model. False: it has no such joint.
                bool setPart(Inst& rInst, const char* pName, bool show) {
                    Joint* pJoint = nullptr;
                    if (pName != nullptr) {
                        // By its own lookup: MR::getJoint gives the root for a name the model lacks (the game's tables).
                        const s32 index = rInst.model->mModelData->findJoint(pName);
                        pJoint = index >= 0 ? rInst.model->mModelData->getJointAt(static_cast< u32 >(index)) : nullptr;
                        if (pJoint == nullptr) {
                            return false;
                        }
                    }
                    if (pJoint != nullptr) {
                        hideJoint(rInst, pJoint, show);
                    } else if (show) {
                        showAll(rInst);
                    } else {
                        for (u32 mesh = 0; mesh < rInst.meshCount; mesh++) {
                            rInst.model->getMeshEntry(mesh)->onFlag(MeshEntry::Flag_ModHidden);
                            rInst.hidden[mesh / 32u] |= 1u << (mesh % 32u);
                        }
                    }
                    return true;
                }

                // The player's ask kept: the newest of a name in place of its earlier one, "every part" in place of all.
                bool keepAsk(Inst& rInst, const char* pName, bool show) {
                    u32 count = 0;
                    for (u32 i = 0; pName != nullptr && i < rInst.askCount; i++) {
                        if (!sameName(rInst.asks[i].name, pName)) {
                            rInst.asks[count++] = rInst.asks[i];
                        }
                    }
                    rInst.askCount = count;
                    if (pName == nullptr && show) {
                        return true;  // nothing hidden: nothing to ask again
                    }
                    PartAsk* const pAsks = static_cast< PartAsk* >(::realloc(rInst.asks, (count + 1u) * sizeof(PartAsk)));
                    if (pAsks == nullptr) {
                        return false;
                    }
                    rInst.asks = pAsks;
                    rInst.asks[count] = {pName, show};
                    rInst.askCount = count + 1u;
                    return true;
                }

                // ---- Scale ----

                bool scaled(const f32* pScale) {
                    return pScale[0] != 1.0f || pScale[1] != 1.0f || pScale[2] != 1.0f;
                }

                // The draw pose about its base, by the lead for its model's overrides (pScale every override's
                // scale multiplied): each joint J' = A J with A = R S R^T (R the base's turn), its place
                // t' = b + A (t - b). The pose's "no scale" bits cleared: its normals are worked out again.
                // The joints of pPose scaled about b, in b's own axes.
                void scaleJoints(ModelPose* pPose, const f32 (*b)[4], const f32* pScale) {
                    f32 a[3][3];
                    for (u32 r = 0; r < 3; r++) {
                        for (u32 c = 0; c < 3; c++) {
                            a[r][c] = b[r][0] * pScale[0] * b[c][0] + b[r][1] * pScale[1] * b[c][1] +
                                      b[r][2] * pScale[2] * b[c][2];
                        }
                    }
                    for (u32 j = 0; j < pPose->mJointCount; j++) {
                        f32(*const m)[4] = pPose->mJoints[j];
                        f32 out[3][4];
                        for (u32 r = 0; r < 3; r++) {
                            for (u32 c = 0; c < 3; c++) {
                                out[r][c] = a[r][0] * m[0][c] + a[r][1] * m[1][c] + a[r][2] * m[2][c];
                            }
                            out[r][3] = b[r][3] + a[r][0] * (m[0][3] - b[0][3]) + a[r][1] * (m[1][3] - b[1][3]) +
                                        a[r][2] * (m[2][3] - b[2][3]);
                        }
                        ::memcpy(m, out, sizeof(out));
                    }
                    ::memset(pPose->mFlags, 0, (pPose->mJointCount / 32u + 1u) * sizeof(u32));
                    pPose->mStamp++;
                }

                void scalePose(Inst& rInst, const f32* pScale) {
                    ModelPose* const pPose = rInst.model->getDrawPose();
                    if (pPose != &rInst.model->mPose || pPose->mJointCount == 0 ||
                        (rInst.scaledStamp != 0 && pPose->mStamp == rInst.scaledStamp)) {
                        return;  // a pose another model writes (a copy, a shared one), or this one scaled already
                    }
                    scaleJoints(pPose, pPose->mBase, pScale);
                    rInst.scaledStamp = pPose->mStamp;
                }

                // ---- The player's other models ----

                bool jointUnder(const ModelData* pData, const Joint* pJoint, const char* pName) {
                    const char* const pFound = pData->getJointName(pJoint->getJntNo());
                    if (pFound != nullptr && ::strcmp(pFound, pName) == 0) {
                        return true;
                    }
                    for (const Joint* pChild = pJoint->getChild(); pChild != nullptr; pChild = pChild->getYounger()) {
                        if (jointUnder(pData, pChild, pName)) {
                            return true;
                        }
                    }
                    return false;
                }

                // Whether the override's asks leave the joint pPart hidden: the newest ask that takes it in says.
                bool asksHide(const Inst& rInst, const char* pPart) {
                    const ModelData* const pData = rInst.model->getModelData();
                    bool hidden = false;
                    for (u32 i = 0; i < rInst.askCount; i++) {
                        const PartAsk& rAsk = rInst.asks[i];
                        const s32 index = rAsk.name != nullptr ? pData->findJoint(rAsk.name) : -1;
                        if (rAsk.name == nullptr ||
                            (index >= 0 && jointUnder(pData, pData->getJointAt(static_cast< u32 >(index)), pPart))) {
                            hidden = !rAsk.show;
                        }
                    }
                    return hidden;
                }

                bool isOfPlayer(const Inst& rInst, const LiveActor* pPlayer) {
                    return rInst.handle != 0 && rInst.player && rInst.actor == pPlayer;
                }

                // ---- Facts (harness) ----

                void instFact(Inst& rInst) {
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "draw.inst.%llu", static_cast< unsigned long long >(rInst.handle));
                    char mod[160];
                    luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(rInst.mod));
                    u32 hidden = 0;
                    for (u32 mesh = 0; rInst.hidden != nullptr && mesh < rInst.meshCount; mesh++) {
                        hidden += (rInst.hidden[mesh / 32u] >> (mesh % 32u)) & 1u;
                    }
                    // The model as every override of it leaves it (M-070): its meshes a mod hides ("flagged"), and
                    // material 0's first colour as the game wrote it ("g0") and as written ("w0"), r g b in one number.
                    // "drawn": the override is on the model the actor is drawn with (the player's form).
                    u32 flagged = 0;
                    for (u32 mesh = 0; mesh < rInst.meshCount; mesh++) {
                        flagged += rInst.model->getMeshEntry(mesh)->checkFlag(MeshEntry::Flag_ModHidden) ? 1u : 0u;
                    }
                    const Inst& rLead = sInsts[leadOf(static_cast< u32 >(&rInst - sInsts))];
                    u32 game0 = 0;
                    u32 wrote0 = 0;
                    if (rLead.materials != nullptr && rLead.materialCount != 0 && rLead.materials[0].seen) {
                        const NebulaColor8& rGame = rLead.materials[0].game8[0];
                        const NebulaColor8& rWrote = rLead.materials[0].wrote8[0];
                        game0 = static_cast< u32 >(rGame.r) << 16 | static_cast< u32 >(rGame.g) << 8 | rGame.b;
                        wrote0 = static_cast< u32 >(rWrote.r) << 16 | static_cast< u32 >(rWrote.g) << 8 | rWrote.b;
                    }
                    char json[384];
                    nebula_snprintf(json, sizeof(json),
                                    "{\"mod\":%s,\"colour\":%u,\"params\":%u,\"materials\":%u,\"hidden\":%u,\"sx\":%.3f,"
                                    "\"sy\":%.3f,\"sz\":%.3f,\"flagged\":%u,\"g0\":%u,\"w0\":%u,\"drawn\":%u}",
                                    mod, static_cast< unsigned >(rInst.colour), rInst.paramCount, rInst.materialCount, hidden,
                                    static_cast< double >(rInst.scale[0]), static_cast< double >(rInst.scale[1]),
                                    static_cast< double >(rInst.scale[2]), flagged, game0, wrote0,
                                    static_cast< unsigned >(rInst.model == drawnModel(rInst.actor)));
                    u32 hash = 2166136261u;
                    for (const char* p = json; *p != 0; p++) {
                        hash = (hash ^ static_cast< u8 >(*p)) * 16777619u;
                    }
                    if (rInst.facts >= kFactFrames && hash == rInst.factHash) {
                        return;
                    }
                    if (rInst.facts < kFactFrames) {
                        rInst.facts++;
                    }
                    rInst.factHash = hash;
                    luma::modlog::fact(key, json);
                }

                // The override off its model. `touch` false at the scene's end (its memory is going: nothing is put back).
                void takeOff(Inst& rInst, bool touch) {
                    if (Inst* const pOther = otherOf(rInst); pOther != nullptr) {
                        // The model keeps overrides: they write without this one's colour and scale from the next
                        // frame, from the record of the game's values this kept.
                        handOver(rInst, *pOther);
                    }
                    if (touch) {
                        if (rInst.coloured && rInst.materials != nullptr) {
                            const f32 none[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                            writeColours(static_cast< u32 >(&rInst - sInsts), none, true);
                        }
                        showAll(rInst);
                    }
                }

                // The player is drawn with another model: the override leaves the old one and goes on with `pModel`.
                void retarget(Inst& rInst, Model* pModel) {
                    takeOff(rInst, true);
                    const u32 textures = rInst.textureCount;
                    if (textures != 0) {
                        rInst.textureCount = 0;
                        const NebulaArena::CurrentScope scope(arenaOf(rInst));
                        writeTextures(rInst.model);  // the old model's own again
                        rInst.textureCount = textures;
                    }
                    ::free(rInst.materials);
                    rInst.materials = nullptr;
                    rInst.materialCount = 0;
                    rInst.coloured = false;
                    rInst.scaledStamp = 0;
                    ::free(rInst.hidden);
                    rInst.hidden = nullptr;
                    rInst.model = pModel;
                    rInst.meshCount = pModel->getModelData()->getMeshCount();
                    for (u32 i = 0; i < rInst.paramCount; i++) {
                        Param& rParam = rInst.params[i];
                        rParam.material = rParam.name == nullptr ? kAllMaterials : materialOf(pModel->getModelData(), rParam.name);
                    }
                    for (u32 i = 0; i < rInst.textureCount; i++) {
                        Tex& rTex = rInst.textures[i];
                        rTex.material = rTex.name == nullptr ? kAllMaterials : materialOf(pModel->getModelData(), rTex.name);
                    }
                    if (rInst.askCount != 0) {
                        rInst.hidden = static_cast< u32* >(::calloc(rInst.meshCount / 32u + 1u, sizeof(u32)));
                        for (u32 i = 0; rInst.hidden != nullptr && i < rInst.askCount; i++) {
                            (void)setPart(rInst, rInst.asks[i].name, rInst.asks[i].show);
                        }
                    }
                }

                // The override's end.
                void end(Inst& rInst, const char* pWhy, bool touch) {
                    takeOff(rInst, touch);
                    dropTextures(rInst, touch);
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "draw.inst.end.%llu", static_cast< unsigned long long >(rInst.handle));
                        char json[48];
                        nebula_snprintf(json, sizeof(json), "{\"why\":\"%s\"}", pWhy);
                        luma::modlog::fact(key, json);
                    }
                    ::free(rInst.materials);
                    ::free(rInst.hidden);
                    ::free(rInst.asks);
                    rInst = Inst();
                    sLive--;
                }

                // ---- The service ----

                int32_t svcOf(const LumaMod* pMod, LumaActor actor, LumaDrawInst* pOut) {
                    const char* const pWhere = "draw.inst.of";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's actor and out through the scene's actor list and the kernel (M-029).
                    LiveActor* const pActor = lumacore::liveActorOf(actor);
                    const char* pWrong = pActor == nullptr                                 ? "actor"
                                         : luma_out_ready(sKernel, pMod, pOut) != LUMA_OK ? "out"
                                                                                          : nullptr;
                    if (pWrong == nullptr && (!lumacore::isA(lumacore::classOf(pActor), lumacore::kClassId< LiveActor >) ||
                                              MR::isDead(pActor) || pActor->mModelManager == nullptr ||
                                              MR::getModel(pActor) == nullptr)) {
                        pWrong = "actor";
                    }
                    if (pWrong != nullptr) {
                        report(pMod, pWhere, cMissingCode, pWrong, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    u32 own = 0;
                    u32 slot = kMost;
                    for (u32 i = 0; i < kMost; i++) {
                        if (sInsts[i].handle == 0) {
                            if (slot == kMost) {
                                slot = i;
                            }
                            if (i >= sHigh) {
                                break;
                            }
                        } else if (sInsts[i].mod == pMod) {
                            if (sInsts[i].actor == pActor) {
                                (void)luma_value_out(sKernel, pMod, pOut, sInsts[i].handle);  // the one it has on this actor already
                                return LUMA_OK;
                            }
                            own++;
                        }
                    }
                    if (own >= LUMA_DRAW_INSTS_MOST || slot == kMost) {
                        char text[16];
                        nebula_snprintf(text, sizeof(text), "%u", own >= LUMA_DRAW_INSTS_MOST ? LUMA_DRAW_INSTS_MOST : kMost);
                        report(pMod, pWhere, 104u, text, nullptr);
                        return LUMA_E_LIMIT;
                    }
                    Inst& rInst = sInsts[slot];
                    rInst = Inst();
                    rInst.handle = ++sNextHandle;
                    rInst.mod = pMod;
                    rInst.actor = pActor;
                    rInst.player = isPlayer(pActor);
                    rInst.model = drawnModel(pActor);
                    rInst.colour = 0xFFFFFFFFu;
                    rInst.scale[0] = rInst.scale[1] = rInst.scale[2] = 1.0f;
                    rInst.meshCount = rInst.model->getModelData()->getMeshCount();
                    if (slot >= sHigh) {
                        sHigh = slot + 1;
                    }
                    sLive++;
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "draw.inst.of.%llu", static_cast< unsigned long long >(rInst.handle));
                        char mod[160];
                        luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(pMod));
                        char json[160];
                        nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"meshes\":%u}", mod, rInst.meshCount);
                        luma::modlog::fact(key, json);
                    }
                    (void)luma_value_out(sKernel, pMod, pOut, rInst.handle);
                    return LUMA_OK;
                }

                int32_t svcSetColour(const LumaMod* pMod, LumaDrawInst inst, LumaColor colour) {
                    Inst* pInst = nullptr;
                    if (const s32 status = enterInst(pMod, "draw.inst.set_colour", inst, &pInst); status != LUMA_OK) {
                        return status;
                    }
                    pInst->colour = colour;
                    return LUMA_OK;
                }

                int32_t svcSetMaterialParam(const LumaMod* pMod, LumaDrawInst inst, const char* pMaterialGiven,
                                            const char* pNameGiven, const float* pValueGiven) {
                    const char* const pWhere = "draw.inst.set_material_param";
                    Inst* pInst = nullptr;
                    if (const s32 status = enterInst(pMod, pWhere, inst, &pInst); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's texts and value through the kernel (M-029).
                    char pMaterialText[1024];
                    const char* const pMaterial = pMaterialGiven != nullptr ? pMaterialText : nullptr;
                    if (pMaterialGiven != nullptr && luma_text_in(sKernel, pMod, pMaterialGiven, pMaterialText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "material", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    char pNameText[1024];
                    const char* const pName = pNameGiven != nullptr ? pNameText : nullptr;
                    if (pNameGiven != nullptr && luma_text_in(sKernel, pMod, pNameGiven, pNameText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "name", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    float pValueCopy[4];
                    const float* const pValue = pValueGiven != nullptr ? pValueCopy : nullptr;
                    if (pValueGiven != nullptr && sKernel->copy_in(pMod, pValueCopy, pValueGiven, sizeof(pValueCopy)) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "value", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    u32 which = kColours8 + kColours16;
                    for (u32 i = 0; pName != nullptr && i < kColours8 + kColours16; i++) {
                        if (::strcmp(pName, cParamNames[i]) == 0) {
                            which = i;
                        }
                    }
                    if (which == kColours8 + kColours16) {
                        report(pMod, pWhere, 101u, "name", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    const f32 least = which < kColours8 ? 0.0f : -4.0f;
                    const f32 most = which < kColours8 ? 1.0f : 4.0f;
                    for (u32 j = 0; j < 4; j++) {
                        if (pValue == nullptr || !finite(pValue[j]) || pValue[j] < least || pValue[j] > most) {
                            report(pMod, pWhere, 101u, "value", nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                    }
                    s32 material = kAllMaterials;
                    const char* pFound = nullptr;  // the name as the model data holds it, for the player's next models
                    if (pMaterial != nullptr) {
                        const ModelData* pData = pInst->model->getModelData();
                        material = materialOf(pData, pMaterial);
                        if (material != kNoMaterial) {
                            pFound = pData->getMaterialName(static_cast< u32 >(material));
                        } else if (pInst->player) {
                            // A material of the player's own body, set while another form is drawn.
                            pData = MR::getModel(pInst->actor)->getModelData();
                            const s32 own = materialOf(pData, pMaterial);
                            pFound = own != kNoMaterial ? pData->getMaterialName(static_cast< u32 >(own)) : nullptr;
                        }
                        if (pFound == nullptr) {
                            report(pMod, pWhere, 101u, "material", nullptr);
                            return LUMA_E_NOT_FOUND;
                        }
                    }
                    // The same material and name again: in its place; else a new one.
                    u32 at = pInst->paramCount;
                    for (u32 i = 0; i < pInst->paramCount; i++) {
                        if (sameName(pInst->params[i].name, pFound) && pInst->params[i].which == which) {
                            at = i;
                        }
                    }
                    if (at == kParamsMost) {
                        char text[16];
                        nebula_snprintf(text, sizeof(text), "%u", kParamsMost);
                        report(pMod, pWhere, 104u, text, nullptr);
                        return LUMA_E_LIMIT;
                    }
                    Param& rParam = pInst->params[at];
                    rParam.material = material;
                    rParam.name = pFound;
                    rParam.which = which;
                    for (u32 j = 0; j < 4; j++) {
                        rParam.value[j] = pValue[j];
                    }
                    if (at == pInst->paramCount) {
                        pInst->paramCount++;
                    }
                    return LUMA_OK;
                }

                int32_t svcSetTexture(const LumaMod* pMod, LumaDrawInst inst, const char* pMaterialGiven, uint32_t map,
                                      LumaDrawTexture texture) {
                    const char* const pWhere = "draw.inst.set_texture";
                    Inst* pInst = nullptr;
                    if (const s32 status = enterInst(pMod, pWhere, inst, &pInst); status != LUMA_OK) {
                        return status;
                    }
                    char pMaterialText[1024];
                    const char* const pMaterial = pMaterialGiven != nullptr ? pMaterialText : nullptr;
                    if (pMaterialGiven != nullptr && luma_text_in(sKernel, pMod, pMaterialGiven, pMaterialText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "material", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (map >= 8) {
                        report(pMod, pWhere, 101u, "map", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    s32 material = kAllMaterials;
                    const char* pFound = nullptr;
                    const ModelData* pData = pInst->model->getModelData();
                    if (pMaterial != nullptr) {
                        material = materialOf(pData, pMaterial);
                        if (material != kNoMaterial) {
                            pFound = pData->getMaterialName(static_cast< u32 >(material));
                        } else if (pInst->player) {
                            const ModelData* const pOwn = MR::getModel(pInst->actor)->getModelData();
                            const s32 own = materialOf(pOwn, pMaterial);
                            pFound = own != kNoMaterial ? pOwn->getMaterialName(static_cast< u32 >(own)) : nullptr;
                        }
                    }
                    // Some material asked for reads the map (the player's own body, when another form is drawn, is taken on trust).
                    bool reads = pMaterial != nullptr && material == kNoMaterial && pFound != nullptr;
                    for (u32 i = 0; !reads && i < pData->getMaterialCount(); i++) {
                        reads = (pMaterial == nullptr || material == static_cast< s32 >(i)) && pInst->model->getMaterial(i)->usesMap(map);
                    }
                    if ((pMaterial != nullptr && pFound == nullptr) || !reads) {
                        report(pMod, pWhere, 101u, "material", nullptr);
                        return LUMA_E_NOT_FOUND;
                    }
                    const GameTexture* pTexture = nullptr;
                    if (texture != 0) {
                        pTexture = luma::draw::hold(pMod, texture);
                        if (pTexture == nullptr) {
                            report(pMod, pWhere, 102u, nullptr, nullptr);
                            return LUMA_E_HANDLE;
                        }
                    }
                    u32 at = pInst->textureCount;
                    for (u32 i = 0; i < pInst->textureCount; i++) {
                        if (pInst->textures[i].map == map && sameName(pInst->textures[i].name, pFound)) {
                            at = i;
                        }
                    }
                    const GameTexture* const pOld = at < pInst->textureCount ? pInst->textures[at].texture : nullptr;
                    if (pTexture == nullptr) {
                        if (pOld == nullptr) {
                            return LUMA_OK;  // nothing of this override's there
                        }
                        for (u32 i = at + 1; i < pInst->textureCount; i++) {
                            pInst->textures[i - 1] = pInst->textures[i];
                        }
                        pInst->textureCount--;
                    } else {
                        if (at == LUMA_DRAW_INST_TEXTURES_MOST) {
                            luma::draw::letGo(pTexture);
                            char most[16];
                            nebula_snprintf(most, sizeof(most), "%u", LUMA_DRAW_INST_TEXTURES_MOST);
                            report(pMod, pWhere, 104u, most, nullptr);
                            return LUMA_E_LIMIT;
                        }
                        pInst->textures[at] = Tex{material, pFound, map, pTexture};
                        if (at == pInst->textureCount) {
                            pInst->textureCount++;
                        }
                    }
                    {
                        const NebulaArena::CurrentScope scope(arenaOf(*pInst));
                        writeTextures(pInst->model);
                    }
                    if (pOld != nullptr) {
                        luma::draw::letGo(pOld);  // after the model reads it no more
                    }
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "draw.inst.texture.%llu", static_cast< unsigned long long >(pInst->handle));
                        char json[64];
                        nebula_snprintf(json, sizeof(json), "{\"map\":%u,\"held\":%u}", map, pInst->textureCount);
                        luma::modlog::fact(key, json);
                    }
                    return LUMA_OK;
                }

                int32_t svcSetVisible(const LumaMod* pMod, LumaDrawInst inst, const char* pPartGiven, int32_t on) {
                    const char* const pWhere = "draw.inst.set_visible";
                    Inst* pInst = nullptr;
                    if (const s32 status = enterInst(pMod, pWhere, inst, &pInst); status != LUMA_OK) {
                        return status;
                    }
                    char pPartText[1024];
                    const char* const pPart = pPartGiven != nullptr ? pPartText : nullptr;
                    if (pPartGiven != nullptr && luma_text_in(sKernel, pMod, pPartGiven, pPartText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "part", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    const char* pFound = nullptr;  // the joint's name as the model data holds it
                    if (pPart != nullptr) {
                        const ModelData* pData = pInst->model->mModelData;
                        s32 index = pData->findJoint(pPart);
                        if (index < 0 && pInst->player) {
                            // A part of the player's own body, named while another form is drawn.
                            pData = MR::getModel(pInst->actor)->mModelData;
                            index = pData->findJoint(pPart);
                        }
                        if (index < 0) {
                            report(pMod, pWhere, 101u, "part", nullptr);
                            return LUMA_E_NOT_FOUND;
                        }
                        pFound = pData->getJointName(static_cast< u32 >(index));
                    }
                    if (pInst->hidden == nullptr) {
                        pInst->hidden = static_cast< u32* >(::calloc(pInst->meshCount / 32u + 1u, sizeof(u32)));
                    }
                    if (pInst->hidden == nullptr || (pInst->player && !keepAsk(*pInst, pFound, on != 0))) {
                        report(pMod, pWhere, 104u, "memory", nullptr);
                        return LUMA_E_LIMIT;
                    }
                    (void)setPart(*pInst, pFound, on != 0);  // a form without the joint keeps the ask for the next
                    return LUMA_OK;
                }

                int32_t svcSetScale(const LumaMod* pMod, LumaDrawInst inst, const float* pScaleGiven) {
                    const char* const pWhere = "draw.inst.set_scale";
                    Inst* pInst = nullptr;
                    if (const s32 status = enterInst(pMod, pWhere, inst, &pInst); status != LUMA_OK) {
                        return status;
                    }
                    float pScaleCopy[3];
                    const float* const pScale = pScaleGiven != nullptr ? pScaleCopy : nullptr;
                    if (pScaleGiven != nullptr && sKernel->copy_in(pMod, pScaleCopy, pScaleGiven, sizeof(pScaleCopy)) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "scale", nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    for (u32 j = 0; j < 3; j++) {
                        if (pScale == nullptr || !(pScale[j] > 0.0f && pScale[j] <= LUMA_DRAW_INST_SCALE_MOST)) {
                            report(pMod, pWhere, 101u, "scale", nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                    }
                    for (u32 j = 0; j < 3; j++) {
                        pInst->scale[j] = pScale[j];
                    }
                    return LUMA_OK;
                }

                int32_t svcRelease(const LumaMod* pMod, LumaDrawInst inst) {
                    Inst* pInst = nullptr;
                    if (const s32 status = enterInst(pMod, "draw.inst.release", inst, &pInst); status != LUMA_OK) {
                        return status;
                    }
                    end(*pInst, "released", true);
                    return LUMA_OK;
                }

                const LumaDrawInstService cTable = {
                    {sizeof(LumaDrawInstService), LUMA_DRAW_INST_MAJOR, LUMA_DRAW_INST_MINOR},
                    svcOf,
                    svcSetColour,
                    svcSetMaterialParam,
                    svcSetTexture,
                    svcSetVisible,
                    svcSetScale,
                    svcRelease,
                };

                // ---- The provider ----

                void modGone(void* pUser, const LumaMod* pMod) {
                    (void)pUser;
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sInsts[i].handle != 0 && sInsts[i].mod == pMod) {
                            end(sInsts[i], "mod", true);
                        }
                    }
                }

                void registered(void* pUser, const LumaServiceKernel* pKernel) {
                    (void)pUser;
                    sKernel = pKernel;
                }

                // No rows of its own: the registry's (101 to 104) say everything it refuses.
                const LumaServiceProvider cProvider = {
                    sizeof(LumaServiceProvider),
                    LUMA_DRAW_INST_NAME,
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

                bool inRange(const void* p, const void* pStart, const void* pEnd) {
                    return p >= pStart && p < pEnd;
                }
            }  // namespace

            void frame() {
                if (sLive == 0) {
                    return;
                }
                // The player's overrides follow the model he is drawn with, before any of them writes.
                for (u32 i = 0; i < sHigh; i++) {
                    Inst& rInst = sInsts[i];
                    if (rInst.handle == 0 || !rInst.player || MR::isDead(rInst.actor)) {
                        continue;
                    }
                    if (Model* const pNow = drawnModel(rInst.actor); pNow != nullptr && pNow != rInst.model) {
                        retarget(rInst, pNow);
                    }
                }
                const bool facts = luma::modlog::facts();
                for (u32 i = 0; i < sHigh; i++) {
                    Inst& rInst = sInsts[i];
                    if (rInst.handle == 0) {
                        continue;
                    }
                    if (MR::isDead(rInst.actor)) {
                        end(rInst, "actor", true);
                        continue;
                    }
                    if (leadOf(i) == i) {
                        // The model's overrides as one: their colours and scales multiplied, written once.
                        f32 m[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                        f32 scale[3] = {1.0f, 1.0f, 1.0f};
                        bool colours = false;
                        bool textures = false;
                        for (u32 n = i; n < sHigh; n++) {
                            Inst& rMember = sInsts[n];
                            if (rMember.handle == 0 || rMember.model != rInst.model || MR::isDead(rMember.actor)) {
                                continue;
                            }
                            if (n != i) {
                                handOver(rMember, rInst);  // a record an earlier lead kept
                            }
                            m[0] *= static_cast< f32 >(rMember.colour >> 24) / 255.0f;
                            m[1] *= static_cast< f32 >(rMember.colour >> 16 & 255u) / 255.0f;
                            m[2] *= static_cast< f32 >(rMember.colour >> 8 & 255u) / 255.0f;
                            m[3] *= static_cast< f32 >(rMember.colour & 255u) / 255.0f;
                            for (u32 j = 0; j < 3; j++) {
                                scale[j] *= rMember.scale[j];
                            }
                            colours = colours || rMember.colour != 0xFFFFFFFFu || rMember.paramCount != 0;
                            textures = textures || rMember.textureCount != 0;
                        }
                        if (textures) {
                            const NebulaArena::CurrentScope scope(arenaOf(rInst));
                            writeTextures(rInst.model);
                        }
                        if (colours || rInst.coloured) {
                            if (ownMaterials(rInst)) {
                                writeColours(i, m, !colours);
                                rInst.coloured = colours;
                            }
                        }
                        if (scaled(scale)) {
                            scalePose(rInst, scale);
                        }
                    }
                    if (facts) {
                        instFact(rInst);  // each frame to kFactFrames, then at each change (a scale set later: 2452)
                    }
                }
            }

            void playerColour(const LiveActor* pPlayer, NebulaColor8& rColour) {
                for (u32 i = 0; i < sHigh && sLive != 0; i++) {
                    if (const Inst& rInst = sInsts[i]; isOfPlayer(rInst, pPlayer)) {
                        rColour.r = byte(rColour.r * static_cast< f32 >(rInst.colour >> 24) / 255.0f);
                        rColour.g = byte(rColour.g * static_cast< f32 >(rInst.colour >> 16 & 255u) / 255.0f);
                        rColour.b = byte(rColour.b * static_cast< f32 >(rInst.colour >> 8 & 255u) / 255.0f);
                        rColour.a = byte(rColour.a * static_cast< f32 >(rInst.colour & 255u) / 255.0f);
                    }
                }
            }

            PlayerLight::PlayerLight(const LiveActor* pPlayer) : mCount(0), mAmbientTinted(false) {
                NebulaColor8 colour = {255, 255, 255, 255};
                playerColour(pPlayer, colour);
                if (colour.r != 255 || colour.g != 255 || colour.b != 255) {
                    const f32 tint[3] = {colour.r / 255.0f, colour.g / 255.0f, colour.b / 255.0f};
                    mCount = Frame::tintLights(tint, mSaved, mStamps);
                }
            }

            PlayerLight::PlayerLight(const Model* pModel) : mCount(0), mAmbientTinted(false) {
                for (u32 i = 0; i < sHigh && sLive != 0; i++) {
                    const Inst& rInst = sInsts[i];
                    if (rInst.handle != 0 && rInst.player && rInst.model == pModel) {
                        NebulaColor8 colour = {255, 255, 255, 255};
                        playerColour(rInst.actor, colour);
                        if (colour.r != 255 || colour.g != 255 || colour.b != 255) {
                            const f32 tint[3] = {colour.r / 255.0f, colour.g / 255.0f, colour.b / 255.0f};
                            mCount = Frame::tintLights(tint, mSaved, mStamps);
                            ::memcpy(mAmbient, Frame::ambientColor(0), sizeof(mAmbient));
                            const f32 ambient[4] = {mAmbient[0] * tint[0], mAmbient[1] * tint[1], mAmbient[2] * tint[2], mAmbient[3]};
                            Frame::useAmbient(0, ambient);
                            mAmbientTinted = true;
                        }
                        return;
                    }
                }
            }

            PlayerLight::~PlayerLight() {
                if (mAmbientTinted) {
                    Frame::useAmbient(0, mAmbient);
                }
                if (mCount != 0) {
                    Frame::untintLights(mSaved, mStamps, mCount);
                }
            }

            bool playerPartHidden(const LiveActor* pPlayer, const char* pJoint) {
                for (u32 i = 0; i < sHigh && sLive != 0; i++) {
                    if (isOfPlayer(sInsts[i], pPlayer) && asksHide(sInsts[i], pJoint)) {
                        return true;
                    }
                }
                return false;
            }

            void playerScale(const LiveActor* pPlayer, ModelPose* pPose, const f32 (*pBase)[4]) {
                f32 scale[3] = {1.0f, 1.0f, 1.0f};
                for (u32 i = 0; i < sHigh && sLive != 0; i++) {
                    if (isOfPlayer(sInsts[i], pPlayer)) {
                        for (u32 j = 0; j < 3; j++) {
                            scale[j] *= sInsts[i].scale[j];
                        }
                    }
                }
                if (scaled(scale) && pPose != nullptr && pPose->mJointCount != 0) {
                    scaleJoints(pPose, pBase, scale);
                }
            }

            // ---- svc.state (LumaState.cpp) ----

            u64 stateMark() {
                return sNextHandle;
            }

            // Before the game's memory is put back: overrides made since `mark` end.
            void stateRewinding(u64 mark) {
                for (u32 i = 0; i < sHigh; i++) {
                    if (sInsts[i].handle > mark) {
                        end(sInsts[i], "restore", true);
                    }
                }
            }

            void unswapForSave() {
                for (u32 i = 0; i < sHigh && sLive != 0; i++) {
                    Inst& rInst = sInsts[i];
                    if (rInst.handle == 0 || rInst.textureCount == 0) {
                        continue;
                    }
                    const ModelData* const pData = rInst.model->getModelData();
                    for (u32 m = 0; m < pData->getMaterialCount(); m++) {
                        Material::TextureSwap* const pSwap = rInst.model->getMaterial(m)->mSwap;
                        for (u32 t = 0; t < rInst.textureCount && pSwap != nullptr; t++) {
                            const Tex& rTex = rInst.textures[t];
                            if (rTex.material == kAllMaterials || rTex.material == static_cast< s32 >(m)) {
                                pSwap->mTexture[rTex.map] = nullptr;
                            }
                        }
                    }
                }
            }

            // Overrides live in the model's own materials and mesh flags, which a snapshot keeps: off before the memory
            // is copied or put back, so a state never holds one (it would stay on after its mod ended it), and on again
            // after. The colours are written again by this frame's frame().
            void stateLift() {
                unswapForSave();
                const f32 none[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                for (u32 i = 0; i < sHigh; i++) {
                    Inst& rInst = sInsts[i];
                    if (rInst.handle == 0) {
                        continue;
                    }
                    if (rInst.coloured && rInst.materials != nullptr) {
                        writeColours(i, none, true);
                    }
                    // The record of the game's values is read again from the memory there is then.
                    ::free(rInst.materials);
                    rInst.materials = nullptr;
                    rInst.materialCount = 0;
                    rInst.coloured = false;
                    for (u32 mesh = 0; rInst.hidden != nullptr && mesh < rInst.meshCount; mesh++) {
                        if ((rInst.hidden[mesh / 32u] & (1u << (mesh % 32u))) != 0) {
                            rInst.model->getMeshEntry(mesh)->offFlag(MeshEntry::Flag_ModHidden);
                        }
                    }
                }
            }

            void stateLay() {
                for (u32 i = 0; i < sHigh; i++) {
                    Inst& rInst = sInsts[i];
                    for (u32 mesh = 0; rInst.handle != 0 && rInst.hidden != nullptr && mesh < rInst.meshCount; mesh++) {
                        if ((rInst.hidden[mesh / 32u] & (1u << (mesh % 32u))) != 0) {
                            rInst.model->getMeshEntry(mesh)->onFlag(MeshEntry::Flag_ModHidden);
                        }
                    }
                }
            }

            void released(const void* pStart, const void* pEnd) {
                if (sLive == 0) {
                    return;
                }
                for (u32 i = 0; i < sHigh; i++) {
                    if (sInsts[i].handle != 0 && inRange(sInsts[i].actor, pStart, pEnd)) {
                        end(sInsts[i], "scene", false);
                    }
                }
            }

            const LumaServiceProvider* provider() {
                return &cProvider;
            }
        }  // namespace inst
    }  // namespace draw
}  // namespace luma
