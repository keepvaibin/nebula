#include "Game/System/LumaContentModel.hpp"
#include "Game/System/LumaModEnum.hpp"

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/LodCtrl.hpp"
#include "Game/LiveActor/MirrorCamera.hpp"
#include "Game/LiveActor/ModelObj.hpp"
#include "Game/LiveActor/ModelManager.hpp"
#include "Game/LiveActor/PartsModel.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/ModelData.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/Material.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/LumaTable.hpp"
#include "Game/System/ResourceHolder.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/FixedPosition.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/JointUtil.hpp"
#include "Game/Util/LightUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/ModelUtil.hpp"
#include "Game/Util/PlayerUtil.hpp"
#include "Game/Util/Table.hpp"
#include <luma.h>
#include <luma_content_model.h>
#include <luma_draw.h>
#include <luma_modlog.h>
#include <luma_service_provider.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <nebula_math.h>
#include <nebula_module.h>
#include <cmath>
#include <cstring>

// The content.model service (docs/modding/how-tos/adding-models.md). Game thread throughout: the service's calls,
// the frame, the provider; NebulaArena::destroy is the scene end's, on the game thread as well.
//
// An attached model is the game's own PartsModel: an actor that draws a model with its host, made in the host's arena
// (so it goes with the host's scene), drawn by the game's draw buffers with the game's lights, hidden while its host is
// hidden or clipped (PartsModel::movement). It follows the host's base or one of its joints through the game's
// FixedPosition; a skeleton follow sets each joint's matrix from the host's joint of its name in the model's calc
// callback (Model::calc, after its own pose: a joint with no such name keeps its offset from its parent). A part made
// after the scene started connects as any late object (NameObjExecuteHolder::registerActor). A part whose handle ended
// is dead and is used again for the same host, model, follow and joint.
//
// Levels (models.md 6): the game draws an object's Low model where the level's view cube asks for its view group's far
// level (LodCtrl). An attached model is drawn with its host, so it takes its host's level: with a host whose LodCtrl
// has a far model and a model that has a Low archive (LodCtrlFunction::isExistLevel), the Low is a second part made
// with the base, following as the base does, alive exactly while the host's far model is (the host then hides
// its own model, and the base part with it). No Middle is drawn: the game draws none for any object.
//
// No cost with no mod: frame() and released() are one load each while no model was attached.

  // model.pose facts a handle writes, from its attach (harness only)

namespace luma {
    namespace content {
        namespace model {
            namespace {
                const u32 kMostModels = LUMA_CONTENT_MODEL_MOST * 16u;  // across mods
                // The placeholder model (references.md 4): Nebula's data/placeholder/model.gltf, an object archive in
                // the store.
                const char cPlaceholder[] = "NebulaPlaceholder";
                const u32 cMissingModelCode = 621;
                const u32 cMissingJointCode = 626;
                const u32 cMissingParamCode = 671;
                const u32 cMissingMaterialCode = 629;

                struct Part {
                    Part* next;        // every part, for reuse and release
                    LiveActor* host;
                    PartsModel* actor;
                    char* archive;     // the arena's copy
                    char* joint;       // the joint followed (the arena's copy); null: the base
                    u32 follow;        // LumaContentModelFollow
                    bool busy;         // an open handle uses it
                    // Skeleton follow: per joint of the model, the host's joint of its name (-1: none), its parent (-1:
                    // the root), the order parents first, and this frame's own pose before the host's replaces it.
                    const ModelData* hostData;
                    u32 joints;
                    s16* map;
                    s16* parent;
                    u16* order;
                    Mtx* own;
                    Part* low;              // the model's Low level, made with it; null: none
                    const LodCtrl* hostLod;  // the host's LodCtrl with its far model (with `low`)
                    f32 size[3];             // the actor's own scale: set_place's scale is times it
                    bool carried;            // skeleton follow: set_place has moved, turned or sized it by `carry`
                    Mtx carry;               // in the host's base space, on top of the host's pose
                    // set_texture: what the part holds, by material and map (null: a free entry).
                    struct Swapped {
                        const GameTexture* texture;
                        u16 material;
                        u8 map;
                        const LumaMod* mod;  // whose texture it is
                    } swaps[LUMA_CONTENT_MODEL_TEXTURES_MOST];
                    // set_joint_pose: joints a mod holds at a place of the world (mod null: a free entry).
                    struct Posed {
                        const LumaMod* mod;
                        u16 joint;
                        u16 depth;  // below the root: parents are written before their children
                        Mtx world;
                    } poses[LUMA_CONTENT_MODEL_POSES_MOST];
                    u32 posed;  // entries of `poses` in use
                };

                // What a mod asked of its model's look since it attached it, to ask again after a save state is put back
                // (stateRewound): the look lives in the scene's memory, which holds the capture's.
                struct Ask {
                    u8 kind;  // cAskParam, cAskVisible, cAskTexture
                    u8 slot;  // the texture map
                    bool on;
                    const LumaMod* mod;    // whose texture
                    LumaHandle texture;    // the mod's draw texture
                    char* material;        // malloc
                    char* param;           // malloc, set_param's alone
                    f32 rgba[4];
                };
                enum : u8 { cAskParam, cAskVisible, cAskTexture };

                struct Attached {
                    LumaHandle handle;  // 0: a free slot
                    const LumaMod* mod;
                    LiveActor* host;
                    Part* part;         // null: neither the model nor the placeholder is in the store: nothing shows
                    u32 frame;          // frames the frame has seen it
                    bool reused;        // its part was a dead one used again (harness fact)
                    s8 level;           // the level last written as a fact: -1 none yet, 0 the base, 1 Low
                    bool shared;        // other mods may change its look (share)
                    u8 shown;           // show's last ask: 0 none, 1 shown, 2 hidden
                    bool placed;        // set_place was asked: `place` is its last
                    LumaContentModelPose place;
                    Ask* asks;          // malloc, one for each material, parameter or map asked
                    u32 askCount;
                    u32 askRoom;
                };

                const LumaServiceKernel* sKernel = nullptr;
                Attached sAttached[kMostModels];
                u32 sHigh = 0;  // slots below are in use or were
                u32 sLive = 0;  // open handles
                LumaHandle sNextHandle = 0;
                Part* sParts = nullptr;

                // The player's parts (models.md 7): models of their own the game draws at the body's joints
                // (MarioActorDraw.cpp updates each at the body joint's matrix, MarioActor.cpp 1471; MarioActorShadow.cpp).
                struct PlayerPartRow {
                    const char* name;
                    const char* joint;
                };
                const PlayerPartRow cPlayerParts[] = {
                    {"MarioHandL", "HandL"},           {"MarioHandR", "HandR"},
                    {"IceMarioHandL", "HandL"},        {"IceMarioHandR", "HandR"},
                    {"InvincibleMarioHandL", "HandL"}, {"InvincibleMarioHandR", "HandR"},
                    {"MarioFace", "Face0"},             {"LuigiFace", "Face0"},
                    {"MarioShadow", ""},                {"LuigiShadow", ""},
                };
                const u32 cPlayerPartCount = sizeof(cPlayerParts) / sizeof(cPlayerParts[0]);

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

                // A CONTENT entry of the mod (references.md 6). The column keeps two names two entries.
                void sayContent(const LumaMod* pMod, u32 code, const char* pRow, u32 column, const char* pName0,
                                const char* pValue0, const char* pName1, const char* pValue1) {
                    LumaModLogEntry entry = {};
                    entry.size = sizeof(entry);
                    entry.source = LUMA_MODLOG_CONTENT;
                    entry.level = LUMA_MODLOG_ERROR;
                    entry.code = code;
                    entry.mod = sKernel->mod_id(pMod);
                    entry.file = "";
                    entry.column = column;
                    entry.names[0] = pName0;
                    entry.values[0] = pValue0;
                    entry.count = 1;
                    if (pName1 != nullptr) {
                        entry.names[1] = pName1;
                        entry.values[1] = pValue1;
                        entry.count = 2;
                    }
                    (void)luma::modlog::add(entry, pRow);
                }

                const char* modelNameOf(const LiveActor* pActor) {
                    if (const ResourceHolder* pHolder = MR::getModelResourceHolder(pActor); pHolder != nullptr) {
                        if (const char* pModel = pHolder->getModelName(); pModel != nullptr) {
                            return pModel;
                        }
                    }
                    return lumacore::classRow(lumacore::classOf(pActor)).name;
                }

                const char* followName(u32 follow) {
                    return follow == LUMA_CONTENT_MODEL_JOINT ? "joint" : follow == LUMA_CONTENT_MODEL_SKELETON ? "skeleton" : "actor";
                }

                bool inRange(const void* p, const void* pStart, const void* pEnd) {
                    const uintptr_t at = reinterpret_cast< uintptr_t >(p);
                    return at >= reinterpret_cast< uintptr_t >(pStart) && at < reinterpret_cast< uintptr_t >(pEnd);
                }

                bool sameText(const char* pA, const char* pB) {
                    if (pA == nullptr || pB == nullptr) {
                        return pA == pB;
                    }
                    return strcmp(pA, pB) == 0;
                }

                // A new model's level block (models.md 6): "<id>:<path>Middle" or "<id>:<path>Low" in the store beside
                // its base "<id>:<path>". It is a level of that model, not a model to attach. The endings are matched
                // with their capitals and need a name before them in the last segment, as the cook finds levels
                // (overlay.rs level_alone). A game archive's name (no ':') is never one: the game's own Low archives
                // are models.
                bool isLevelBlock(const char* pName) {
                    if (strchr(pName, ':') == nullptr) {
                        return false;
                    }
                    const size_t length = strlen(pName);
                    const char* const cEndings[] = {"Middle", "Low"};
                    for (const char* pEnding : cEndings) {
                        const size_t ending = strlen(pEnding);
                        if (length <= ending || strcmp(pName + length - ending, pEnding) != 0) {
                            continue;
                        }
                        const char before = pName[length - ending - 1];
                        if (before == ':' || before == '/') {
                            return false;
                        }
                        const MR::FormattedName base("%.*s", static_cast< int >(length - ending), pName);
                        return MR::isExistObjectOrLayoutArchive(pName) && MR::isExistObjectOrLayoutArchive(base.c_str());
                    }
                    return false;
                }

                char* copyText(const char* pText) {
                    if (pText == nullptr) {
                        return nullptr;
                    }
                    const size_t length = strlen(pText);
                    char* const pCopy = new char[length + 1];
                    memcpy(pCopy, pText, length + 1);
                    return pCopy;
                }

                // ---- Skeleton follow ----

                // What set_place does to a point of the world on a skeleton's model: base x carry x base^-1, the base being
                // the host's (the part's own, FixedPosition::calc: no offset, no scale). False: nothing to do.
                bool carriedBy(const Part* pPart, Model* pModel, Mtx out) {
                    Mtx inverse;
                    if (!pPart->carried || NebulaMtxInverse(pModel->getBaseTRMtx(), inverse) == 0) {
                        return false;
                    }
                    NebulaMtxConcat(pModel->getBaseTRMtx(), pPart->carry, out);
                    NebulaMtxConcat(out, inverse, out);
                    return true;
                }

                // Each joint takes the host's joint of its name; one with none keeps its offset from its parent (own
                // parent^-1 x own, under the parent's new matrix).
                void takeHostPose(Part* pPart, Model* pModel) {
                    const ModelManager* const pHostManager = pPart->host->mModelManager;
                    if (pHostManager == nullptr || MR::getModelData(pPart->host) != pPart->hostData) {
                        return;  // the host draws another model now (a form's): the part keeps its own pose
                    }
                    Model* const pHost = MR::getModel(pPart->host);
                    for (u32 k = 0; k < pPart->joints; k++) {
                        const u32 i = pPart->order[k];
                        NebulaMtxCopy(pModel->getAnmMtx(static_cast< int >(i)), pPart->own[i]);
                        const s16 hostJoint = pPart->map[i];
                        if (hostJoint >= 0) {
                            pModel->setAnmMtx(static_cast< int >(i), pHost->getAnmMtx(hostJoint));
                            continue;
                        }
                        const s16 parent = pPart->parent[i];
                        if (parent < 0) {
                            continue;  // the root with no name on the host stays on the host's base, as posed
                        }
                        Mtx inverse;
                        Mtx local;
                        Mtx moved;
                        if (NebulaMtxInverse(pPart->own[parent], inverse) == 0) {
                            continue;
                        }
                        NebulaMtxConcat(inverse, pPart->own[i], local);
                        NebulaMtxConcat(pModel->getAnmMtx(parent), local, moved);
                        pModel->setAnmMtx(static_cast< int >(i), moved);
                    }
                }

                // ---- Posed joints ----

                // `pJoint` and every joint below it moved by `rDelta`.
                void moveBelow(Model* pModel, Joint* pJoint, const Mtx& rDelta) {
                    Mtx moved;
                    NebulaMtxConcat(rDelta, pModel->getAnmMtx(static_cast< int >(pJoint->getJntNo())), moved);
                    pModel->setAnmMtx(static_cast< int >(pJoint->getJntNo()), moved);
                    for (Joint* pChild = pJoint->getChild(); pChild != nullptr; pChild = pChild->getYounger()) {
                        moveBelow(pModel, pChild, rDelta);
                    }
                }

                // The joints the mod holds put at their places, the higher ones first, each with all below it.
                void applyPoses(const Part* pPart, Model* pModel) {
                    const ModelData* const pData = pModel->getModelData();
                    u32 left = pPart->posed;
                    for (u32 depth = 0; left != 0 && depth < 0x10000u; depth++) {
                        for (const Part::Posed& rPosed : pPart->poses) {
                            if (rPosed.mod == nullptr || rPosed.depth != depth) {
                                continue;
                            }
                            left--;
                            Mtx inverse;
                            Mtx delta;
                            // A joint of no size (a clip's scale 0) has nothing to carry over: it alone is written.
                            if (NebulaMtxInverse(pModel->getAnmMtx(rPosed.joint), inverse) == 0) {
                                pModel->setAnmMtx(rPosed.joint, rPosed.world);
                                continue;
                            }
                            NebulaMtxConcat(rPosed.world, inverse, delta);
                            moveBelow(pModel, pData->getJointAt(rPosed.joint), delta);
                        }
                    }
                }

                // How far below `pFrom` the joint `joint` is (0: it is `pFrom`); -1: not below it.
                s32 depthOf(Joint* pFrom, u32 joint, s32 depth) {
                    for (Joint* p = pFrom; p != nullptr; p = depth == 0 ? nullptr : p->getYounger()) {
                        if (p->getJntNo() == joint) {
                            return depth;
                        }
                        const s32 found = depthOf(p->getChild(), joint, depth + 1);
                        if (found >= 0) {
                            return found;
                        }
                    }
                    return -1;
                }

                // Model::calc's callback, after the model's own pose: the host's pose, then set_place's on the whole of it.
                void followSkeleton(Model* pModel, u32 view) {
                    (void)view;
                    Part* const pPart = reinterpret_cast< Part* >(pModel->mUserArea);
                    if (pPart == nullptr) {
                        return;
                    }
                    if (pPart->map != nullptr) {
                        takeHostPose(pPart, pModel);
                        Mtx carry;
                        if (carriedBy(pPart, pModel, carry)) {
                            for (u32 i = 0; i < pModel->getModelData()->getJointCount(); i++) {
                                Mtx moved;
                                NebulaMtxConcat(carry, pModel->getAnmMtx(static_cast< int >(i)), moved);
                                pModel->setAnmMtx(static_cast< int >(i), moved);
                            }
                        }
                    }
                    if (pPart->posed != 0) {
                        applyPoses(pPart, pModel);
                    }
                }

                // The joints held by `pMod` (null: any mod's) given back.
                void dropPoses(Part* pPart, const LumaMod* pMod) {
                    for (Part::Posed& rPosed : pPart->poses) {
                        if (rPosed.mod != nullptr && (pMod == nullptr || rPosed.mod == pMod)) {
                            rPosed.mod = nullptr;
                            pPart->posed--;
                        }
                    }
                }

                // The tables followSkeleton reads, in the part's arena (the scope is open).
                void makeSkeletonTables(Part* pPart) {
                    const ModelData* const pData = MR::getModelData(pPart->actor);
                    const ModelData* const pHostData = MR::getModelData(pPart->host);
                    const u32 count = pData->getJointCount();
                    pPart->hostData = pHostData;
                    pPart->joints = count;
                    pPart->map = new s16[count];
                    pPart->parent = new s16[count];
                    pPart->order = new u16[count];
                    pPart->own = new Mtx[count];
                    for (u32 i = 0; i < count; i++) {
                        pPart->map[i] = static_cast< s16 >(pHostData->findJoint(pData->getJointName(i)));
                        pPart->parent[i] = -1;
                    }
                    // Parents first: a walk of the joint tree from joint 0 (children, then younger siblings), with the
                    // order array as its stack's output; joints the walk does not reach keep their own pose.
                    u32 placed = 0;
                    if (count != 0) {
                        pPart->order[placed++] = 0;
                        for (u32 k = 0; k < placed; k++) {
                            Joint* const pJoint = pData->getJointAt(pPart->order[k]);
                            for (Joint* pChild = pJoint->getChild(); pChild != nullptr && placed < count; pChild = pChild->getYounger()) {
                                const u32 child = pChild->getJntNo();
                                if (child < count && child != 0 && pPart->parent[child] < 0) {
                                    pPart->parent[child] = static_cast< s16 >(pPart->order[k]);
                                    pPart->order[placed++] = static_cast< u16 >(child);
                                }
                            }
                        }
                    }
                    pPart->joints = placed;
                }

                // ---- Parts ----

                // A part of `pArchive` drawn with `pHost`, in the open arena scope.
                Part* makePart(LiveActor* pHost, const char* pArchive, u32 follow, const char* pJoint, const Vec3f& rOffset,
                               const Vec3f& rTurn) {
                    Part* const pPart = new Part();
                    pPart->next = nullptr;
                    pPart->host = pHost;
                    pPart->archive = copyText(pArchive);
                    pPart->joint = copyText(pJoint);
                    pPart->follow = follow;
                    pPart->busy = false;
                    pPart->hostData = nullptr;
                    pPart->joints = 0;
                    pPart->map = nullptr;
                    pPart->parent = nullptr;
                    pPart->order = nullptr;
                    pPart->own = nullptr;
                    pPart->low = nullptr;
                    pPart->hostLod = nullptr;
                    memset(pPart->swaps, 0, sizeof(pPart->swaps));
                    memset(pPart->poses, 0, sizeof(pPart->poses));
                    pPart->posed = 0;
                    // With the player, its decorations' lists (after the player's pose); else the map objects' (after
                    // every enemy's, NPC's and object's pose: SceneFunction::executeCalcAnimList).
                    const int drawBuffer = pHost == MR::getPlayerDemoActor() ? static_cast< int >(MR::DrawBufferType_PlayerDecoration) : -1;
                    PartsModel* const pActor = new PartsModel(pHost, "LumaCore model", pPart->archive, nullptr, drawBuffer, false);
                    pPart->actor = pActor;
                    pPart->size[0] = pActor->mScale.x;
                    pPart->size[1] = pActor->mScale.y;
                    pPart->size[2] = pActor->mScale.z;
                    pPart->carried = false;
                    // The skeleton's callback before the part first appears: makeActorAppeared poses it at once
                    // (MR::resetPosition), and that pose is the one drawn the frame it is attached.
                    if (follow == LUMA_CONTENT_MODEL_SKELETON) {
                        makeSkeletonTables(pPart);
                        Model* const pModel = MR::getModel(pActor);
                        pModel->mUserArea = reinterpret_cast< uintptr_t >(pPart);
                        pModel->mCalcCallBack = followSkeleton;
                    }
                    pActor->initFixedPosition(rOffset, rTurn, pPart->joint);
                    pActor->initWithoutIter();
                    MR::initLightCtrl(pActor);
                    return pPart;
                }

                // A dead part for this host, model, follow and joint, or a new one, placed by `rOffset` and `rTurn`.
                // A part used again starts as a new one (M-089): every colour set_param writes (the registers and
                // constants of its own material copies) back to the model file's, so no earlier handle's, of this mod
                // or another, shows on the new one.
                void freshColours(PartsModel* pActor) {
                    Model* const pModel = MR::getModel(pActor);
                    if (pModel == nullptr) {
                        return;
                    }
                    const ModelData* const pData = pModel->getModelData();
                    for (u32 i = 0; i < pData->getMaterialCount(); i++) {
                        const Material* const pShared = pData->getMaterialAt(i);
                        Material* const pOwn = pModel->getMaterial(i);
                        if (pOwn == pShared) {
                            continue;  // never written: the file's own
                        }
                        for (u32 n = 0; n < 4; n++) {
                            pOwn->mSources.setRegister(n, pShared->mSources.getRegister(n));
                            pOwn->mSources.setConstant(n, pShared->mSources.getConstant(n));
                        }
                        pOwn->mSources.setMaterialColor(0, pShared->mSources.getMaterialColor(0));
                    }
                }

                // The textures a part holds (set_texture) let go: nothing of its materials shows them after.
                void dropSwaps(Part* pPart) {
                    for (Part::Swapped& rSwap : pPart->swaps) {
                        if (rSwap.texture == nullptr) {
                            continue;
                        }
                        if (pPart->actor != nullptr) {
                            if (Model* const pModel = MR::getModel(pPart->actor); pModel != nullptr) {
                                Material* const pOwn = pModel->getMaterial(rSwap.material);
                                if (pOwn->mSwap != nullptr) {
                                    pOwn->mSwap->mTexture[rSwap.map] = nullptr;
                                }
                            }
                        }
                        luma::draw::letGo(rSwap.texture);
                        rSwap.texture = nullptr;
                    }
                }

                // A part used again: everything a handle changed back to as it was attached.
                void freshPart(Part* pPart) {
                    PartsModel* const pActor = pPart->actor;
                    pActor->mScale.set(pPart->size[0], pPart->size[1], pPart->size[2]);
                    pPart->carried = false;
                    freshColours(pActor);
                    if (Model* const pModel = MR::getModel(pActor); pModel != nullptr) {
                        const ModelData* const pData = pModel->getModelData();
                        for (u32 i = 0; i < pData->getMaterialCount(); i++) {
                            pModel->getMeshEntry(pData->getMaterialAt(i)->getMesh()->getIndex())->offFlag(MeshEntry::Flag_ModHidden);
                        }
                    }
                }

                Part* partFor(LiveActor* pHost, const char* pArchive, u32 follow, const char* pJoint, const Vec3f& rOffset,
                              const Vec3f& rTurn, bool* pReused) {
                    *pReused = false;
                    for (Part* p = sParts; p != nullptr; p = p->next) {
                        if (!p->busy && p->host == pHost && p->follow == follow && strcmp(p->archive, pArchive) == 0 &&
                            sameText(p->joint, pJoint)) {
                            p->actor->mFixedPosition->mLocalTrans = rOffset;
                            p->actor->mFixedPosition->mLocalRotate = rTurn;
                            p->actor->makeActorAppeared();
                            MR::showModelIfHidden(p->actor);
                            freshPart(p);
                            if (p->low != nullptr) {
                                // Dead until the frame finds the host's far model drawn.
                                p->low->actor->mFixedPosition->mLocalTrans = rOffset;
                                p->low->actor->mFixedPosition->mLocalRotate = rTurn;
                                MR::showModelIfHidden(p->low->actor);
                                freshPart(p->low);
                            }
                            *pReused = true;
                            return p;
                        }
                    }
                    NebulaArena* pArena = NebulaArena::findFromRoot(pHost);
                    if (pArena == nullptr) {
                        pArena = NebulaArena::current();
                    }
                    const NebulaArena::CurrentScope scope(pArena);
                    Part* const pPart = makePart(pHost, pArchive, follow, pJoint, rOffset, rTurn);
                    // The Low level, only where the host can draw a far model: a host in no view group (the player, an
                    // object placed without one or made during play) draws its base at every place, and so does its part.
                    const LodCtrl* const pLod = LodCtrlFunction::findOf(pHost);
                    if (pLod != nullptr && pLod->mFarModel != nullptr && LodCtrlFunction::isExistLevel(pArchive, "Low")) {
                        const MR::FormattedName low("%sLow", pArchive);
                        Part* const pLow = makePart(pHost, low.c_str(), follow, pJoint, rOffset, rTurn);
                        // Drawn while the host hides its own model for its far one.
                        pLow->actor->mIsShownWhileHostHidden = true;
                        pLow->actor->makeActorDead();
                        pPart->low = pLow;
                        pPart->hostLod = pLod;
                    }
                    pPart->next = sParts;
                    sParts = pPart;
                    return pPart;
                }

                Attached* attachedOf(const LumaMod* pMod, LumaHandle handle) {
                    if (handle == 0) {
                        return nullptr;
                    }
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sAttached[i].handle == handle) {
                            return sAttached[i].mod == pMod ? &sAttached[i] : nullptr;
                        }
                    }
                    return nullptr;
                }

                // The handle for a call that changes the model's look: the mod's own, or one shared.
                Attached* lookOf(const LumaMod* pMod, LumaHandle handle) {
                    for (u32 i = 0; handle != 0 && i < sHigh; i++) {
                        if (sAttached[i].handle == handle) {
                            return sAttached[i].mod == pMod || sAttached[i].shared ? &sAttached[i] : nullptr;
                        }
                    }
                    return nullptr;
                }

                // ---- Facts (harness only) ----

                // The registers and constants of the part's material copies that are not the model file's (harness).
                u32 keptColours(const Part* pPart) {
                    if (pPart == nullptr) {
                        return 0;
                    }
                    Model* const pModel = MR::getModel(pPart->actor);
                    if (pModel == nullptr) {
                        return 0;
                    }
                    const ModelData* const pData = pModel->getModelData();
                    u32 kept = 0;
                    for (u32 i = 0; i < pData->getMaterialCount(); i++) {
                        const Material* const pShared = pData->getMaterialAt(i);
                        const Material* const pOwn = pModel->getMaterial(i);
                        for (u32 n = 0; pOwn != pShared && n < 4; n++) {
                            kept += memcmp(pOwn->mSources.getRegister(n), pShared->mSources.getRegister(n), 4 * sizeof(f32)) != 0 ? 1u : 0u;
                            kept += memcmp(pOwn->mSources.getConstant(n), pShared->mSources.getConstant(n), 4 * sizeof(f32)) != 0 ? 1u : 0u;
                        }
                    }
                    return kept;
                }

                // Kept out of line: its texts (about 1.6 KiB) inlined into svcAttach would take that frame past 4 KiB, which
                // needs a stack probe the module does not have (native/CMakeLists.txt); the players' profiled link inlines it.
                __attribute__((noinline)) void attachFact(const Attached& rAttached, const char* pName, u32 follow, const char* pJoint, bool placeholder) {
                    char mod[160];
                    char name[300];
                    char joint[160];
                    luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(rAttached.mod));
                    luma::modlog::jsonString(name, sizeof(name), pName);
                    luma::modlog::jsonString(joint, sizeof(joint), pJoint != nullptr ? pJoint : "");
                    const Part* const pPart = rAttached.part;
                    char json[1024];
                    nebula_snprintf(json, sizeof(json),
                                    "{\"mod\":%s,\"model\":%s,\"follow\":\"%s\",\"joint\":%s,\"placeholder\":%s,\"drawn\":%s,\"joints\":%u,"
                                    "\"mapped\":%u,\"reused\":%s,\"kept_colours\":%u,\"levels\":[%s]}",
                                    mod, name, followName(follow), joint, placeholder ? "true" : "false", pPart != nullptr ? "true" : "false",
                                    pPart != nullptr ? MR::getModelData(pPart->actor)->getJointCount() : 0u, [pPart]() {
                                        u32 mapped = 0;
                                        for (u32 i = 0; pPart != nullptr && pPart->map != nullptr && i < pPart->joints; i++) {
                                            mapped += pPart->map[pPart->order[i]] >= 0 ? 1u : 0u;
                                        }
                                        return mapped;
                                    }(),
                                    rAttached.reused ? "true" : "false", keptColours(pPart),
                                    pPart != nullptr && pPart->low != nullptr ? "\"Low\"" : "");
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "model.attach.%llu", static_cast< unsigned long long >(rAttached.handle));
                    luma::modlog::fact(key, json);
                }

                // Where the model stands against what it follows (joint 0 of the model against the host's joint or base),
                // the largest distance between a skeleton's joints and the host's of their names, whether it is shown.
                void poseFact(const Attached& rAttached) {
                    const Part* const pPart = rAttached.part;
                    Model* const pModel = MR::getModel(pPart->actor);
                    const MtxPtr root = pModel->getAnmMtx(0);
                    Vec3f hostAt;
                    if (pPart->joint != nullptr) {
                        const MtxPtr m = MR::getJointMtx(pPart->host, pPart->joint);
                        hostAt.set(m[0][3], m[1][3], m[2][3]);
                    } else {
                        const MtxPtr m = pPart->host->getBaseMtx();
                        if (m != nullptr) {
                            hostAt.set(m[0][3], m[1][3], m[2][3]);
                        } else {
                            hostAt = pPart->host->mPosition;
                        }
                    }
                    f32 worst = 0.0f;
                    // How far the joints reach from the base along its axes, the model's over the host's: set_place's scale.
                    f32 reach[3] = {};
                    f32 hostReach[3] = {};
                    if (pPart->map != nullptr && MR::getModelData(pPart->host) == pPart->hostData) {
                        Model* const pHost = MR::getModel(pPart->host);
                        Mtx carry;
                        const bool carried = carriedBy(pPart, pModel, carry);
                        const MtxPtr base = pModel->getBaseTRMtx();
                        for (u32 k = 0; k < pPart->joints; k++) {
                            const u32 i = pPart->order[k];
                            if (pPart->map[i] < 0) {
                                continue;
                            }
                            const MtxPtr a = pModel->getAnmMtx(static_cast< int >(i));
                            Mtx b;
                            if (carried) {
                                NebulaMtxConcat(carry, pHost->getAnmMtx(pPart->map[i]), b);
                            } else {
                                NebulaMtxCopy(pHost->getAnmMtx(pPart->map[i]), b);
                            }
                            const MtxPtr h = pHost->getAnmMtx(pPart->map[i]);
                            for (u32 axis = 0; axis < 3; axis++) {
                                f32 own = 0.0f;
                                f32 its = 0.0f;
                                for (u32 row = 0; row < 3; row++) {
                                    own += (a[row][3] - base[row][3]) * base[row][axis];
                                    its += (h[row][3] - base[row][3]) * base[row][axis];
                                }
                                reach[axis] = fabsf(own) > reach[axis] ? fabsf(own) : reach[axis];
                                hostReach[axis] = fabsf(its) > hostReach[axis] ? fabsf(its) : hostReach[axis];
                            }
                            const f32 dx = a[0][3] - b[0][3];
                            const f32 dy = a[1][3] - b[1][3];
                            const f32 dz = a[2][3] - b[2][3];
                            const f32 d = sqrtf(dx * dx + dy * dy + dz * dz);
                            worst = d > worst ? d : worst;
                        }
                    }
                    const f32 gx = root[0][3] - hostAt.x;
                    const f32 gy = root[1][3] - hostAt.y;
                    const f32 gz = root[2][3] - hostAt.z;
                    const f32 gap = sqrtf(gx * gx + gy * gy + gz * gz);
                    const bool shown = !pPart->actor->mIsDead && !MR::isDead(pPart->actor) && !MR::isHiddenModel(pPart->actor);
                    f32 times[3];
                    for (u32 axis = 0; axis < 3; axis++) {
                        times[axis] = hostReach[axis] > 1.0f ? reach[axis] / hostReach[axis] : 0.0f;
                    }
                    char json[416];
                    nebula_snprintf(json, sizeof(json),
                                    "{\"frame\":%u,\"at\":[%.3f,%.3f,%.3f],\"host_at\":[%.3f,%.3f,%.3f],\"gap\":%.4f,\"worst\":%.4f,"
                                    "\"wide\":%.4f,\"tall\":%.4f,\"deep\":%.4f,\"shown\":%s}",
                                    rAttached.frame, static_cast< double >(root[0][3]), static_cast< double >(root[1][3]),
                                    static_cast< double >(root[2][3]), static_cast< double >(hostAt.x), static_cast< double >(hostAt.y),
                                    static_cast< double >(hostAt.z), static_cast< double >(gap), static_cast< double >(worst), static_cast< double >(times[0]),
                                    static_cast< double >(times[1]), static_cast< double >(times[2]), shown ? "true" : "false");
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "model.pose.%llu", static_cast< unsigned long long >(rAttached.handle));
                    luma::modlog::fact(key, json);
                }

                // The handle ends: why is "detach", "actor", "scene" or "mod". `stop`: the part stops drawing (not at a
                // scene's end, whose memory is going).
                void end(Attached& rAttached, const char* pWhy, bool stop) {
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "model.end.%llu", static_cast< unsigned long long >(rAttached.handle));
                        char json[48];
                        nebula_snprintf(json, sizeof(json), "{\"why\":\"%s\"}", pWhy);
                        luma::modlog::fact(key, json);
                    }
                    if (Part* const pPart = rAttached.part; pPart != nullptr) {
                        if (stop && !MR::isDead(pPart->actor)) {
                            pPart->actor->makeActorDead();
                        }
                        if (stop && pPart->low != nullptr && !MR::isDead(pPart->low->actor)) {
                            pPart->low->actor->makeActorDead();
                        }
                        dropSwaps(pPart);
                        dropPoses(pPart, nullptr);
                        if (pPart->low != nullptr) {
                            dropSwaps(pPart->low);
                            dropPoses(pPart->low, nullptr);
                        }
                        pPart->busy = false;
                    }
                    for (u32 i = 0; i < rAttached.askCount; i++) {
                        ::free(rAttached.asks[i].material);
                        ::free(rAttached.asks[i].param);
                    }
                    ::free(rAttached.asks);
                    rAttached = Attached();
                    sLive--;
                    while (sHigh > 0 && sAttached[sHigh - 1].handle == 0) {
                        sHigh--;
                    }
                }

                char* copyOf(const char* pText) {
                    const size_t bytes = strlen(pText) + 1;
                    char* const pCopy = static_cast< char* >(::malloc(bytes));
                    if (pCopy != nullptr) {
                        memcpy(pCopy, pText, bytes);
                    }
                    return pCopy;
                }

                // The record of this ask: the one of the same kind, material and parameter or map, else a new one. Null:
                // no memory (the look is then not asked again after a save state).
                Ask* askOf(Attached& rAttached, u8 kind, const char* pMaterial, const char* pParam, u32 slot) {
                    for (u32 i = 0; i < rAttached.askCount; i++) {
                        Ask& rAsk = rAttached.asks[i];
                        if (rAsk.kind == kind && rAsk.slot == slot && strcmp(rAsk.material, pMaterial) == 0 &&
                            (pParam == nullptr || strcmp(rAsk.param, pParam) == 0)) {
                            return &rAsk;
                        }
                    }
                    if (rAttached.askCount == rAttached.askRoom) {
                        const u32 room = rAttached.askRoom == 0 ? 4u : rAttached.askRoom * 2u;
                        Ask* const pAsks = static_cast< Ask* >(::realloc(rAttached.asks, room * sizeof(Ask)));
                        if (pAsks == nullptr) {
                            return nullptr;
                        }
                        rAttached.asks = pAsks;
                        rAttached.askRoom = room;
                    }
                    Ask ask = {};
                    ask.kind = kind;
                    ask.slot = static_cast< u8 >(slot);
                    ask.material = copyOf(pMaterial);
                    ask.param = pParam != nullptr ? copyOf(pParam) : nullptr;
                    if (ask.material == nullptr || (pParam != nullptr && ask.param == nullptr)) {
                        ::free(ask.material);
                        ::free(ask.param);
                        return nullptr;
                    }
                    rAttached.asks[rAttached.askCount] = ask;
                    return &rAttached.asks[rAttached.askCount++];
                }

                void showParts(Part* pPart, bool on) {
                    for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        if (on) {
                            MR::showModelIfHidden(p->actor);
                        } else {
                            MR::hideModelIfShown(p->actor);
                        }
                    }
                }

                // The host's level this frame: the Low part alive exactly while the host's far model is (LodCtrl::update makes
                // it appear for the view cube's far level), drawn when the host is in view as any part; the base part is
                // hidden with the host meanwhile (PartsModel::movement). A fact when it changes.
                void followLevel(Attached& rAttached, bool facts) {
                    const Part* const pPart = rAttached.part;
                    const ModelObj* const pFar = pPart->hostLod->mFarModel;
                    const bool far = !MR::isDead(pFar);
                    PartsModel* const pLow = pPart->low->actor;
                    if (far && MR::isDead(pLow)) {
                        pLow->makeActorAppeared();
                    } else if (!far && !MR::isDead(pLow)) {
                        pLow->makeActorDead();
                    }
                    const s8 level = far ? 1 : 0;
                    if (facts && level != rAttached.level) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "model.level.%llu", static_cast< unsigned long long >(rAttached.handle));
                        char json[64];
                        nebula_snprintf(json, sizeof(json), "{\"frame\":%u,\"level\":\"%s\"}", rAttached.frame, far ? "Low" : "base");
                        luma::modlog::fact(key, json);
                    }
                    rAttached.level = level;
                }

                bool writeColour(LiveActor* pActor, const char* pName, const char* pMaterial, const char* pParam, const float* pRgba);

                // ---- The service ----

                int32_t svcAttach(const LumaMod* pMod, LumaActor actor, LumaModelName nameGiven, LumaContentModelFollow follow,
                                  const char* pJointGiven, const LumaPlace* pPlaceGiven, LumaContentModel* pOut) {
                    const char* const pWhere = "content.model.attach";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's actor, texts, place and out through the scene's actor list and the kernel (M-029).
                    char nameText[1024];
                    const char* const name = nameGiven != nullptr ? nameText : nullptr;
                    if (nameGiven != nullptr && luma_text_in(sKernel, pMod, nameGiven, nameText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "model", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    char pJointText[1024];
                    const char* const pJoint = pJointGiven != nullptr ? pJointText : nullptr;
                    if (pJointGiven != nullptr && luma_text_in(sKernel, pMod, pJointGiven, pJointText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "joint", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    LumaPlace pPlaceCopy = {};
                    const LumaPlace* const pPlace = pPlaceGiven != nullptr ? &pPlaceCopy : nullptr;
                    if (pPlaceGiven != nullptr) {
                        uint32_t pPlaceSize = 0;
                        if (luma_struct_size(sKernel, pMod, pPlaceGiven, &pPlaceSize) != LUMA_OK ||
                            luma_struct_in(sKernel, pMod, pPlaceGiven, pPlaceSize, &pPlaceCopy) != LUMA_OK) {
                            report(pMod, pWhere, 101u, "place", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                        // A place that is no number would put the model nowhere (set_place asks the same).
                        for (u32 i = 0; i < 3; i++) {
                            if (!std::isfinite(pPlaceCopy.offset[i]) || !std::isfinite(pPlaceCopy.turn[i])) {
                                report(pMod, pWhere, 101u, "place", nullptr, nullptr);
                                return LUMA_E_ARGUMENT;
                            }
                        }
                    }
                    LiveActor* const pHost = lumacore::liveActorOf(actor);
                    const u32 followed = modEnum(follow);
                    const char* pWrong = pHost == nullptr                                    ? "actor"
                                         : name == nullptr || name[0] == 0                   ? "model"
                                         : followed > LUMA_CONTENT_MODEL_SKELETON            ? "follow"
                                         : luma_out_ready(sKernel, pMod, pOut) != LUMA_OK    ? "out"
                                                                                              : nullptr;
                    if (pWrong == nullptr && (!lumacore::isA(lumacore::classOf(pHost), lumacore::kClassId< LiveActor >) ||
                                              MR::isDead(pHost) || pHost->mModelManager == nullptr)) {
                        pWrong = "actor";
                    }
                    if (pWrong == nullptr && isLevelBlock(name)) {
                        pWrong = "model";
                    }
                    if (pWrong != nullptr) {
                        report(pMod, pWhere, 101u, pWrong, nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (pPlace != nullptr && pPlace->size < sizeof(LumaPlace)) {
                        char found[16];
                        char expected[16];
                        nebula_snprintf(found, sizeof(found), "%u", pPlace->size);
                        nebula_snprintf(expected, sizeof(expected), "%u", static_cast< u32 >(sizeof(LumaPlace)));
                        report(pMod, pWhere, 103u, "LumaPlace", found, expected);
                        return LUMA_E_ARGUMENT;
                    }
                    u32 open = 0;
                    u32 slot = kMostModels;
                    for (u32 i = 0; i < kMostModels; i++) {
                        if (sAttached[i].handle == 0) {
                            if (slot == kMostModels) {
                                slot = i;
                            }
                            if (i >= sHigh) {
                                break;
                            }
                        } else if (sAttached[i].mod == pMod) {
                            open++;
                        }
                    }
                    if (open >= LUMA_CONTENT_MODEL_MOST || slot == kMostModels) {
                        char text[16];
                        nebula_snprintf(text, sizeof(text), "%u", open >= LUMA_CONTENT_MODEL_MOST ? LUMA_CONTENT_MODEL_MOST : kMostModels);
                        report(pMod, pWhere, 104u, text, nullptr, nullptr);
                        return LUMA_E_LIMIT;
                    }

                    // The model (references.md 4): a name in no store has the placeholder in its place.
                    const char* pArchive = name;
                    bool placeholder = false;
                    if (!MR::isExistModelArchive(name)) {
                        sayContent(pMod, cMissingModelCode, "Content.MissingModel", MR::getHashCode(name), "found", name, nullptr, nullptr);
                        placeholder = true;
                        pArchive = MR::isExistModelArchive(cPlaceholder) ? cPlaceholder : nullptr;
                        if (pArchive == nullptr) {
                            nebula_log("content.model: the placeholder model %s is not in the store; nothing shows for %s\n", cPlaceholder,
                                       name);
                        }
                    }

                    // The joint (Content.MissingJoint: the base).
                    const char* pFollowed = nullptr;
                    if (followed == LUMA_CONTENT_MODEL_JOINT && pJoint != nullptr && pJoint[0] != 0) {
                        if (MR::getModelData(pHost)->findJoint(pJoint) >= 0) {
                            pFollowed = pJoint;
                        } else {
                            char column[200];
                            nebula_snprintf(column, sizeof(column), "%s/%s", name, pJoint);
                            sayContent(pMod, cMissingJointCode, "Content.MissingJoint", MR::getHashCode(column), "model", modelNameOf(pHost),
                                       "found", pJoint);
                        }
                    }
                    Vec3f offset(0.0f, 0.0f, 0.0f);
                    Vec3f turn(0.0f, 0.0f, 0.0f);
                    if (pPlace != nullptr && followed != LUMA_CONTENT_MODEL_SKELETON) {
                        offset.set(pPlace->offset[0], pPlace->offset[1], pPlace->offset[2]);
                        turn.set(pPlace->turn[0], pPlace->turn[1], pPlace->turn[2]);
                    }

                    Attached& rAttached = sAttached[slot];
                    rAttached = Attached();
                    rAttached.handle = ++sNextHandle;
                    rAttached.mod = pMod;
                    rAttached.host = pHost;
                    rAttached.level = -1;
                    if (pArchive != nullptr) {
                        Part* const pPart = partFor(pHost, pArchive, followed, pFollowed, offset, turn, &rAttached.reused);
                        pPart->busy = true;
                        rAttached.part = pPart;
                    }
                    if (slot >= sHigh) {
                        sHigh = slot + 1;
                    }
                    sLive++;
                    if (luma::modlog::facts()) {
                        attachFact(rAttached, placeholder ? cPlaceholder : name, followed, pJoint, placeholder);
                    }
                    (void)luma_value_out(sKernel, pMod, pOut, rAttached.handle);
                    return LUMA_OK;
                }

                int32_t svcDetach(const LumaMod* pMod, LumaContentModel model) {
                    const char* const pWhere = "content.model.detach";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    Attached* const pAttached = attachedOf(pMod, model);
                    if (pAttached == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    end(*pAttached, "detach", true);
                    return LUMA_OK;
                }

                int32_t svcShow(const LumaMod* pMod, LumaContentModel model, bool on) {
                    const char* const pWhere = "content.model.show";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    Attached* const pAttached = lookOf(pMod, model);
                    if (pAttached == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    showParts(pAttached->part, on);
                    pAttached->shown = on ? 1 : 2;
                    return LUMA_OK;
                }

                int32_t svcPlayerParts(const LumaMod* pMod, LumaPlayerPart* pParts, uint32_t count, uint32_t* pTotal) {
                    const char* const pWhere = "content.model.player_parts";
                    if (pMod == nullptr || sKernel->mod_id(pMod) == nullptr) {
                        sKernel->unknown_mod(pWhere);
                        return LUMA_E_ARGUMENT;
                    }
                    if (sKernel->mod_live(pMod) == 0) {
                        return LUMA_E_CANCELLED;
                    }
                    if (count != 0 && pParts == nullptr) {
                        report(pMod, pWhere, 101u, "parts", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    // Each of the mod's parts through the kernel (M-029): its size read, the two names written.
                    for (u32 i = 0; i < count; i++) {
                        uint32_t size = 0;
                        if (luma_struct_size(sKernel, pMod, &pParts[i], &size) != LUMA_OK) {
                            report(pMod, pWhere, 101u, "parts", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                        if (size < sizeof(LumaPlayerPart)) {
                            char found[16];
                            char expected[16];
                            nebula_snprintf(found, sizeof(found), "%u", size);
                            nebula_snprintf(expected, sizeof(expected), "%u", static_cast< u32 >(sizeof(LumaPlayerPart)));
                            report(pMod, pWhere, 103u, "LumaPlayerPart", found, expected);
                            return LUMA_E_ARGUMENT;
                        }
                    }
                    if (pTotal != nullptr && luma_out_ready(sKernel, pMod, pTotal) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "total", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    for (u32 i = 0; i < count && i < cPlayerPartCount; i++) {
                        const char* const names[2] = {cPlayerParts[i].name, cPlayerParts[i].joint};
                        if (sKernel->copy_out(pMod, &pParts[i].name, names, sizeof(names)) != LUMA_OK) {
                            report(pMod, pWhere, 101u, "parts", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                    }
                    if (pTotal != nullptr) {
                        (void)luma_value_out(sKernel, pMod, pTotal, uint32_t(cPlayerPartCount));
                    }
                    return LUMA_OK;
                }

                // Content.MissingParam (references.md 6): the model, the parameter and its material.
                void sayMissingParam(const LumaMod* pMod, const char* pModel, const char* pMaterial, const char* pParam) {
                    char column[300];
                    nebula_snprintf(column, sizeof(column), "%s/%s/%s", pModel, pMaterial, pParam);
                    LumaModLogEntry entry = {};
                    entry.size = sizeof(entry);
                    entry.source = LUMA_MODLOG_CONTENT;
                    entry.level = LUMA_MODLOG_ERROR;
                    entry.code = cMissingParamCode;
                    entry.mod = sKernel->mod_id(pMod);
                    entry.file = "";
                    entry.column = MR::getHashCode(column);
                    entry.names[0] = "model";
                    entry.values[0] = pModel;
                    entry.names[1] = "found";
                    entry.values[1] = pParam;
                    entry.names[2] = "material";
                    entry.values[2] = pMaterial;
                    entry.count = 3;
                    (void)luma::modlog::add(entry, "Content.MissingParam");
                }

                // The place (0 to 6: the registers 0-2, the constant colours 3-6) the cook's
                // <model>.params gives the material's parameter; -1: none (no file, not the cook's table, no row).
                s32 paramPlace(const ResourceHolder* pHolder, const char* pModel, const char* pMaterial, const char* pParam) {
                    char file[300];
                    nebula_snprintf(file, sizeof(file), "%s.params", pModel);
                    u32 length = 0;
                    const void* const pFile = luma::holderFile(pHolder, file, &length);
                    if (pFile == nullptr || !luma::tableFits(pFile, length)) {  // every cell inside the file (M-088)
                        return -1;
                    }
                    ::Table table;
                    table.attach(pFile);
                    const s32 materialColumn = table.searchItemInfo("material");
                    const s32 paramColumn = table.searchItemInfo("param");
                    const s32 placeColumn = table.searchItemInfo("register");
                    if (materialColumn < 0 || paramColumn < 0 || placeColumn < 0 || table.getColumnKind("material") != TableKind_Text ||
                        table.getColumnKind("param") != TableKind_Text || table.getColumnKind("register") != TableKind_Int) {
                        return -1;
                    }
                    const int rows = table.getNumEntries();
                    for (int r = 0; r < rows; r++) {
                        const char* pRowMaterial = nullptr;
                        const char* pRowParam = nullptr;
                        s32 place = -1;
                        if (table.getValueFast(r, materialColumn, &pRowMaterial) && table.getValueFast(r, paramColumn, &pRowParam) &&
                            strcmp(pRowMaterial, pMaterial) == 0 && strcmp(pRowParam, pParam) == 0 &&
                            table.getValueFast(r, placeColumn, &place)) {
                            return place >= 0 && place <= 6 ? place : -1;
                        }
                    }
                    return -1;
                }

                // The parameter written into the actor's own copy of the material (Model::ownMaterial: the same model file's
                // others keep theirs). The place written, or -1: the model `pName` has no such material or parameter.
                s32 writeParam(LiveActor* pActor, const char* pName, const char* pMaterial, const char* pParam, const float* pRgba) {
                    Model* const pModel = MR::getModel(pActor);
                    const s32 place = paramPlace(MR::getModelResourceHolder(pActor), pName, pMaterial, pParam);
                    const ModelData* const pData = pModel->getModelData();
                    u32 index = pData->getMaterialCount();
                    for (u32 i = 0; i < pData->getMaterialCount(); i++) {
                        if (strcmp(pData->getMaterialName(i), pMaterial) == 0) {
                            index = i;
                            break;
                        }
                    }
                    if (place < 0 || index == pData->getMaterialCount()) {
                        return -1;
                    }
                    for (u32 i = index + 1; i < pData->getMaterialCount(); i++) {
                        if (strcmp(pData->getMaterialName(i), pMaterial) == 0) {
                            Material* const pNext = pModel->ownMaterial(i);
                            if (place < 3) {
                                pNext->mSources.setRegister(static_cast< u32 >(place), pRgba);
                            } else {
                                pNext->mSources.setConstant(static_cast< u32 >(place - 3), pRgba);
                            }
                        }
                    }
                    Material* const pOwn = pModel->ownMaterial(index);
                    // The floats as given (R3.11): not rounded to 255ths, not held to the console's register ranges.
                    f32 color[4];
                    for (u32 c = 0; c < 4; c++) {
                        color[c] = pRgba[c];
                    }
                    if (place < 3) {
                        pOwn->mSources.setRegister(static_cast< u32 >(place), color);
                    } else {
                        pOwn->mSources.setConstant(static_cast< u32 >(place - 3), color);
                    }
                    return place;
                }

                // set_param's write on a part and its Low level. False: the part's model has no such material or parameter.
                bool paramOnParts(Part* pPart, const char* pMaterial, const char* pParam, const float* pRgba, s32* pPlace) {
                    // The part's model and its archive (a model that shows nothing has neither).
                    LiveActor* const pActor = pPart != nullptr ? pPart->actor : nullptr;
                    const ResourceHolder* const pHolder = pActor != nullptr ? MR::getModelResourceHolder(pActor) : nullptr;
                    Model* const pModel = pActor != nullptr ? MR::getModel(pActor) : nullptr;
                    const char* const pName = pHolder != nullptr ? pHolder->getModelName() : nullptr;
                    if (pModel == nullptr || pName == nullptr) {
                        return false;
                    }
                    s32 place = writeParam(pActor, pName, pMaterial, pParam, pRgba);
                    const bool colour = place < 0 && writeColour(pActor, pPart->archive, pMaterial, pParam, pRgba);
                    if (place < 0 && !colour) {
                        return false;
                    }
                    *pPlace = place;
                    // The Low level takes the same value where its own model has that material and parameter.
                    if (const Part* const pLow = pPart->low; pLow != nullptr) {
                        const ResourceHolder* const pLowHolder = MR::getModelResourceHolder(pLow->actor);
                        if (pLowHolder != nullptr && pLowHolder->getModelName() != nullptr) {
                            if (colour) {
                                (void)writeColour(pLow->actor, pLow->archive, pMaterial, pParam, pRgba);
                            } else {
                                (void)writeParam(pLow->actor, pLowHolder->getModelName(), pMaterial, pParam, pRgba);
                            }
                        }
                    }
                    return true;
                }

                int32_t svcSetParam(const LumaMod* pMod, LumaContentModel model, const char* pMaterialGiven,
                                    const char* pParamGiven, const float* pRgbaGiven) {
                    const char* const pWhere = "content.model.set_param";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's texts and colour through the kernel (M-029).
                    char pMaterialText[1024];
                    const char* const pMaterial = pMaterialGiven != nullptr ? pMaterialText : nullptr;
                    if (pMaterialGiven != nullptr && luma_text_in(sKernel, pMod, pMaterialGiven, pMaterialText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "material", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    char pParamText[1024];
                    const char* const pParam = pParamGiven != nullptr ? pParamText : nullptr;
                    if (pParamGiven != nullptr && luma_text_in(sKernel, pMod, pParamGiven, pParamText) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "param", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    float rgba[4];
                    const float* const pRgba = pRgbaGiven != nullptr ? rgba : nullptr;
                    if (pRgbaGiven != nullptr && sKernel->copy_in(pMod, rgba, pRgbaGiven, sizeof(rgba)) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "rgba", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    Attached* const pAttached = lookOf(pMod, model);
                    if (pAttached == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    const char* pWrong = pMaterial == nullptr ? "material" : pParam == nullptr ? "param" : pRgba == nullptr ? "rgba" : nullptr;
                    for (u32 i = 0; pWrong == nullptr && i < 4; i++) {
                        if (!std::isfinite(pRgba[i])) {
                            pWrong = "rgba";
                        }
                    }
                    if (pWrong != nullptr) {
                        report(pMod, pWhere, 101u, pWrong, nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    s32 place = -1;
                    if (!paramOnParts(pAttached->part, pMaterial, pParam, pRgba, &place)) {
                        LiveActor* const pActor = pAttached->part != nullptr ? pAttached->part->actor : nullptr;
                        const ResourceHolder* const pHolder = pActor != nullptr ? MR::getModelResourceHolder(pActor) : nullptr;
                        const char* const pName = pHolder != nullptr ? pHolder->getModelName() : nullptr;
                        sayMissingParam(pMod, pName != nullptr ? pName : "-", pMaterial, pParam);
                        return LUMA_E_NOT_FOUND;
                    }
                    if (Ask* const pAsk = askOf(*pAttached, cAskParam, pMaterial, pParam, 0); pAsk != nullptr) {
                        for (u32 i = 0; i < 4; i++) {
                            pAsk->rgba[i] = pRgba[i];
                        }
                    }
                    if (luma::modlog::facts()) {
                        char material[160];
                        char param[160];
                        luma::modlog::jsonString(material, sizeof(material), pMaterial);
                        luma::modlog::jsonString(param, sizeof(param), pParam);
                        char json[512];
                        nebula_snprintf(json, sizeof(json),
                                        "{\"material\":%s,\"param\":%s,\"register\":%d,\"rgba\":[%.4f,%.4f,%.4f,%.4f]}",
                                        material, param, place, static_cast< double >(pRgba[0]), static_cast< double >(pRgba[1]),
                                        static_cast< double >(pRgba[2]), static_cast< double >(pRgba[3]));
                        char key[64];
                        nebula_snprintf(key, sizeof(key), "content.model.param.%llu",
                                        static_cast< unsigned long long >(pAttached->handle));
                        luma::modlog::fact(key, json);
                    }
                    return LUMA_OK;
                }

                // ---- 1.2: place, materials, textures, joints ----

                // The handle's attached model, or null after the report.
                Attached* openOf(const LumaMod* pMod, const char* pWhere, LumaHandle handle) {
                    Attached* const pAttached = lookOf(pMod, handle);
                    if (pAttached == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                    }
                    return pAttached;
                }

                // A pose's size as the mod was built: false after the report.
                bool poseSize(const LumaMod* pMod, const char* pWhere, const LumaContentModelPose* pPose, const char* pName) {
                    uint32_t size = 0;
                    if (pPose == nullptr || luma_struct_size(sKernel, pMod, pPose, &size) != LUMA_OK) {
                        report(pMod, pWhere, 101u, pName, nullptr, nullptr);
                        return false;
                    }
                    if (size < sizeof(LumaContentModelPose)) {
                        char found[16];
                        char expected[16];
                        nebula_snprintf(found, sizeof(found), "%u", size);
                        nebula_snprintf(expected, sizeof(expected), "%u", static_cast< u32 >(sizeof(LumaContentModelPose)));
                        report(pMod, pWhere, 103u, "LumaContentModelPose", found, expected);
                        return false;
                    }
                    return true;
                }

                // set_place's on a part and its Low level (numbers already checked).
                void placeParts(Part* pPart, const LumaContentModelPose& place) {
                    // A skeleton's model has the host's pose, not a place of its own: the place goes on top of that pose, about
                    // the host's base (followSkeleton). The place it was attached at changes no number of it.
                    const bool still = place.pos[0] == 0.0f && place.pos[1] == 0.0f && place.pos[2] == 0.0f && place.rot[0] == 0.0f &&
                                       place.rot[1] == 0.0f && place.rot[2] == 0.0f && place.scale[0] == 1.0f && place.scale[1] == 1.0f &&
                                       place.scale[2] == 1.0f;
                    Pos3f carry;  // composed as the other follows' places are (FixedPosition::calc)
                    carry.identity();
                    carry.setRotate(Vec3f(place.rot[0], place.rot[1], place.rot[2]) * PI_180);
                    carry.setTrans(Vec3f(place.pos[0], place.pos[1], place.pos[2]));
                    for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        if (p->follow == LUMA_CONTENT_MODEL_SKELETON) {
                            NebulaMtxCopy(carry.toMtxPtr(), p->carry);
                            for (u32 row = 0; row < 3; row++) {
                                for (u32 axis = 0; axis < 3; axis++) {
                                    p->carry[row][axis] *= place.scale[axis];
                                }
                            }
                            p->carried = !still;
                            continue;
                        }
                        p->actor->mFixedPosition->mLocalTrans.set(place.pos[0], place.pos[1], place.pos[2]);
                        p->actor->mFixedPosition->mLocalRotate.set(place.rot[0], place.rot[1], place.rot[2]);
                        p->actor->mScale.set(p->size[0] * place.scale[0], p->size[1] * place.scale[1], p->size[2] * place.scale[2]);
                    }
                }

                int32_t svcSetPlace(const LumaMod* pMod, LumaContentModel model, const LumaContentModelPose* pGiven) {
                    const char* const pWhere = "content.model.set_place";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    if (!poseSize(pMod, pWhere, pGiven, "place")) {
                        return LUMA_E_ARGUMENT;
                    }
                    LumaContentModelPose place = {};
                    if (luma_struct_in(sKernel, pMod, pGiven, sizeof(place), &place) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "place", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    Attached* const pAttached = openOf(pMod, pWhere, model);
                    if (pAttached == nullptr) {
                        return LUMA_E_HANDLE;
                    }
                    for (u32 i = 0; i < 3; i++) {
                        if (!std::isfinite(place.pos[i]) || !std::isfinite(place.rot[i]) || !std::isfinite(place.scale[i])) {
                            report(pMod, pWhere, 101u, "place", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                    }
                    Part* const pPart = pAttached->part;
                    if (pPart == nullptr) {
                        return LUMA_OK;  // a model that shows nothing has no place to show it at
                    }
                    placeParts(pPart, place);
                    pAttached->placed = true;
                    pAttached->place = place;
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "model.place.%llu", static_cast< unsigned long long >(pAttached->handle));
                        char json[200];
                        nebula_snprintf(json, sizeof(json), "{\"pos\":[%.2f,%.2f,%.2f],\"rot\":[%.2f,%.2f,%.2f],\"scale\":[%.3f,%.3f,%.3f]}",
                                        static_cast< double >(place.pos[0]), static_cast< double >(place.pos[1]),
                                        static_cast< double >(place.pos[2]), static_cast< double >(place.rot[0]),
                                        static_cast< double >(place.rot[1]), static_cast< double >(place.rot[2]),
                                        static_cast< double >(place.scale[0]), static_cast< double >(place.scale[1]),
                                        static_cast< double >(place.scale[2]));
                        luma::modlog::fact(key, json);
                    }
                    return LUMA_OK;
                }

                // Content.MissingMaterial: the model and the material it lacks.
                void sayMissingMaterial(const LumaMod* pMod, const char* pModel, const char* pMaterial) {
                    char column[300];
                    nebula_snprintf(column, sizeof(column), "%s/%s", pModel, pMaterial);
                    sayContent(pMod, cMissingMaterialCode, "Content.MissingMaterial", MR::getHashCode(column), "model", pModel, "found",
                               pMaterial);
                }

                // The materials of the part's model with the name (a glTF material is one for each mesh that has it):
                // the first at or past `from`, or the count.
                u32 materialNamed(const ModelData* pData, const char* pName, u32 from) {
                    for (u32 i = from; i < pData->getMaterialCount(); i++) {
                        if (strcmp(pData->getMaterialName(i), pName) == 0) {
                            return i;
                        }
                    }
                    return pData->getMaterialCount();
                }

                // Every mesh of the named material, on a part and its Low level, shown or hidden.
                void materialOnParts(Part* pPart, const char* material, bool on) {
                    for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        Model* const pOf = MR::getModel(p->actor);
                        const ModelData* const pData = pOf->getModelData();
                        for (u32 i = materialNamed(pData, material, 0); i < pData->getMaterialCount(); i = materialNamed(pData, material, i + 1)) {
                            MeshEntry* const pEntry = pOf->getMeshEntry(pData->getMaterialAt(i)->getMesh()->getIndex());
                            if (on) {
                                pEntry->offFlag(MeshEntry::Flag_ModHidden);
                            } else {
                                pEntry->onFlag(MeshEntry::Flag_ModHidden);
                            }
                        }
                    }
                }

                int32_t svcSetMaterialVisible(const LumaMod* pMod, LumaContentModel model, const char* pMaterialGiven, bool on) {
                    const char* const pWhere = "content.model.set_material_visible";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    char material[1024];
                    if (pMaterialGiven == nullptr || luma_text_in(sKernel, pMod, pMaterialGiven, material) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "material", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    Attached* const pAttached = openOf(pMod, pWhere, model);
                    if (pAttached == nullptr) {
                        return LUMA_E_HANDLE;
                    }
                    Part* const pPart = pAttached->part;
                    Model* const pModel = pPart != nullptr ? MR::getModel(pPart->actor) : nullptr;
                    if (pModel == nullptr || materialNamed(pModel->getModelData(), material, 0) == pModel->getModelData()->getMaterialCount()) {
                        sayMissingMaterial(pMod, pPart != nullptr ? modelNameOf(pPart->actor) : "-", material);
                        return LUMA_E_NOT_FOUND;
                    }
                    materialOnParts(pPart, material, on);
                    if (Ask* const pAsk = askOf(*pAttached, cAskVisible, material, nullptr, 0); pAsk != nullptr) {
                        pAsk->on = on;
                    }
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "model.visible.%llu", static_cast< unsigned long long >(pAttached->handle));
                        char name[160];
                        luma::modlog::jsonString(name, sizeof(name), material);
                        char json[240];
                        nebula_snprintf(json, sizeof(json), "{\"material\":%s,\"on\":%s}", name, on ? "true" : "false");
                        luma::modlog::fact(key, json);
                    }
                    return LUMA_OK;
                }

                // The part's map shows `pTexture` (held once for it). False: no room, or no memory.
                bool swapIn(Part* pPart, u32 material, u32 map, const LumaMod* pMod, LumaHandle texture) {
                    Part::Swapped* pEntry = nullptr;
                    for (Part::Swapped& rSwap : pPart->swaps) {
                        if (rSwap.texture != nullptr && rSwap.material == material && rSwap.map == map) {
                            pEntry = &rSwap;
                            break;
                        }
                        if (rSwap.texture == nullptr && pEntry == nullptr) {
                            pEntry = &rSwap;
                        }
                    }
                    if (pEntry == nullptr) {
                        return false;
                    }
                    Model* const pModel = MR::getModel(pPart->actor);
                    Material* const pOwn = pModel->ownMaterial(material);
                    if (pOwn->mSwap == nullptr) {
                        pOwn->mSwap = new (NebulaArena::findFromRoot(pModel), 0) Material::TextureSwap();
                        memset(pOwn->mSwap, 0, sizeof(*pOwn->mSwap));
                    }
                    const GameTexture* const pTexture = luma::draw::hold(pMod, texture);
                    if (pTexture == nullptr) {
                        return false;
                    }
                    if (pEntry->texture != nullptr) {
                        luma::draw::letGo(pEntry->texture);
                    }
                    pEntry->texture = pTexture;
                    pEntry->material = static_cast< u16 >(material);
                    pEntry->map = static_cast< u8 >(map);
                    pEntry->mod = pMod;
                    pOwn->mSwap->mTexture[map] = pTexture;
                    pOwn->mSwap->mFileIndex[map] = pOwn->getTextureIndex(map);
                    return true;
                }

                // The mod's texture on map `slot` of every material of the name, on a part and its Low level; *pDone how
                // many took it. False: a part holds as many textures as it can.
                bool textureOnParts(Part* pPart, const char* material, u32 slot, const LumaMod* pMod, LumaDrawTexture texture,
                                    u32* pDone) {
                    for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        const ModelData* const pData = MR::getModel(p->actor)->getModelData();
                        for (u32 i = materialNamed(pData, material, 0); i < pData->getMaterialCount();
                             i = materialNamed(pData, material, i + 1)) {
                            if (!MR::getModel(p->actor)->getMaterial(i)->usesMap(slot)) {
                                continue;
                            }
                            if (!swapIn(p, i, slot, pMod, texture)) {
                                return false;
                            }
                            (*pDone)++;
                        }
                    }
                    return true;
                }

                int32_t svcSetTexture(const LumaMod* pMod, LumaContentModel model, const char* pMaterialGiven, uint32_t slot,
                                      LumaDrawTexture texture) {
                    const char* const pWhere = "content.model.set_texture";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    char material[1024];
                    if (pMaterialGiven == nullptr || luma_text_in(sKernel, pMod, pMaterialGiven, material) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "material", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (slot >= 8) {
                        report(pMod, pWhere, 101u, "slot", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    Attached* const pAttached = openOf(pMod, pWhere, model);
                    if (pAttached == nullptr) {
                        return LUMA_E_HANDLE;
                    }
                    // The texture is the mod's: held for the call to know (and let go at once).
                    const GameTexture* const pProbe = luma::draw::hold(pMod, texture);
                    if (pProbe == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    luma::draw::letGo(pProbe);
                    Part* const pPart = pAttached->part;
                    Model* const pModel = pPart != nullptr ? MR::getModel(pPart->actor) : nullptr;
                    if (pModel == nullptr || materialNamed(pModel->getModelData(), material, 0) == pModel->getModelData()->getMaterialCount()) {
                        sayMissingMaterial(pMod, pPart != nullptr ? modelNameOf(pPart->actor) : "-", material);
                        return LUMA_E_NOT_FOUND;
                    }
                    u32 done = 0;
                    if (!textureOnParts(pPart, material, slot, pMod, texture, &done)) {
                        char most[16];
                        nebula_snprintf(most, sizeof(most), "%u", LUMA_CONTENT_MODEL_TEXTURES_MOST);
                        report(pMod, pWhere, 104u, most, nullptr, nullptr);
                        return LUMA_E_LIMIT;
                    }
                    if (done != 0) {
                        if (Ask* const pAsk = askOf(*pAttached, cAskTexture, material, nullptr, slot); pAsk != nullptr) {
                            pAsk->mod = pMod;
                            pAsk->texture = texture;
                        }
                    }
                    if (done != 0 && luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "model.texture.%llu", static_cast< unsigned long long >(pAttached->handle));
                        char name[160];
                        luma::modlog::jsonString(name, sizeof(name), material);
                        char json[240];
                        nebula_snprintf(json, sizeof(json), "{\"material\":%s,\"slot\":%u,\"materials\":%u}", name, slot, done);
                        luma::modlog::fact(key, json);
                    }
                    return done != 0 ? LUMA_OK : LUMA_E_NOT_FOUND;
                }

                // A joint's world matrix as a pose: the turn as MR::makeMtxRotate composes it (Z x Y x X), the scale the
                // columns' lengths.
                void poseOf(const MtxPtr m, LumaContentModelPose* pOut) {
                    const f32 cDegrees = 57.29577951308232f;
                    f32 r[3][3];
                    for (u32 c = 0; c < 3; c++) {
                        const f32 length = sqrtf(m[0][c] * m[0][c] + m[1][c] * m[1][c] + m[2][c] * m[2][c]);
                        pOut->scale[c] = length;
                        pOut->pos[c] = m[c][3];
                        for (u32 row = 0; row < 3; row++) {
                            r[row][c] = length > 0.0f ? m[row][c] / length : (row == c ? 1.0f : 0.0f);
                        }
                    }
                    const f32 sinY = -r[2][0] < -1.0f ? -1.0f : -r[2][0] > 1.0f ? 1.0f : -r[2][0];
                    pOut->rot[1] = asinf(sinY) * cDegrees;
                    if (sinY < 0.9999f && sinY > -0.9999f) {
                        pOut->rot[0] = atan2f(r[2][1], r[2][2]) * cDegrees;
                        pOut->rot[2] = atan2f(r[1][0], r[0][0]) * cDegrees;
                    } else {
                        pOut->rot[0] = atan2f(sinY > 0.0f ? r[0][1] : -r[0][1], r[1][1]) * cDegrees;
                        pOut->rot[2] = 0.0f;
                    }
                }

                int32_t svcJointPose(const LumaMod* pMod, LumaActor actor, const char* pJointGiven, LumaContentModelPose* pOut) {
                    const char* const pWhere = "content.model.joint_pose";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    char joint[1024];
                    if (pJointGiven == nullptr || luma_text_in(sKernel, pMod, pJointGiven, joint) != LUMA_OK || joint[0] == 0) {
                        report(pMod, pWhere, 101u, "joint", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    LiveActor* const pActor = lumacore::liveActorOf(actor);
                    if (pActor == nullptr || !lumacore::isA(lumacore::classOf(pActor), lumacore::kClassId< LiveActor >) ||
                        MR::isDead(pActor) || pActor->mModelManager == nullptr) {
                        report(pMod, pWhere, 101u, "actor", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    if (!poseSize(pMod, pWhere, pOut, "out")) {
                        return LUMA_E_ARGUMENT;
                    }
                    if (MR::getModelData(pActor)->findJoint(joint) < 0) {
                        return LUMA_E_NOT_FOUND;
                    }
                    LumaContentModelPose pose = {};
                    poseOf(MR::getJointMtx(pActor, joint), &pose);
                    // Past the mod's own size field.
                    if (sKernel->copy_out(pMod, &pOut->pos, &pose.pos, sizeof(pose) - sizeof(pose.size)) != LUMA_OK) {
                        report(pMod, pWhere, 101u, "out", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    return LUMA_OK;
                }

                int32_t svcShare(const LumaMod* pMod, LumaContentModel model) {
                    const char* const pWhere = "content.model.share";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    Attached* const pAttached = attachedOf(pMod, model);
                    if (pAttached == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    pAttached->shared = true;
                    return LUMA_OK;
                }

                // ---- glTF colours (set_param, 1.2) ----

                // "base_color", "alpha" or "emissive" written into the model's own copy of every material of the name.
                // False: the model is not a mod's, or none of them has that value.
                bool writeColour(LiveActor* pActor, const char* pName, const char* pMaterial, const char* pParam, const float* pRgba) {
                    const bool base = strcmp(pParam, "base_color") == 0;
                    const bool alpha = strcmp(pParam, "alpha") == 0;
                    const bool glow = strcmp(pParam, "emissive") == 0;
                    // A mod's own cooked model: the resource "Luma/<mod id>/<name>".
                    if (strncmp(pName, "Luma/", 5) != 0 || (!base && !alpha && !glow)) {
                        return false;
                    }
                    Model* const pModel = MR::getModel(pActor);
                    const ModelData* const pData = pModel->getModelData();
                    bool done = false;
                    for (u32 i = materialNamed(pData, pMaterial, 0); i < pData->getMaterialCount(); i = materialNamed(pData, pMaterial, i + 1)) {
                        const Material* const pShared = pData->getMaterialAt(i);
                        // A glTF material's glow is constant colour 1, its factor constant colour 0 where the mesh has
                        // colours of its own (gltf.rs), else material colour 0.
                        if (glow && !pShared->readsSource(NEBULA_SOURCE_CONSTANT, 1)) {
                            continue;
                        }
                        if (alpha && !pShared->isTranslucent() &&
                            (pShared->mFile->form_count == 0 || pShared->getForm(0)->alpha_mode == NEBULA_FORM_ALPHA_NONE)) {
                            continue;
                        }
                        const bool coloured = (pShared->getMesh()->mFile->attributes & NEBULA_MESH_COLOR0) != 0;
                        Material* const pOwn = pModel->ownMaterial(i);
                        f32 value[4];
                        const f32* const pNow = glow     ? pOwn->mSources.getConstant(1)
                                                : coloured ? pOwn->mSources.getConstant(0)
                                                           : pOwn->mSources.getMaterialColor(0);
                        for (u32 c = 0; c < 4; c++) {
                            value[c] = pNow[c];
                        }
                        if (alpha) {
                            value[3] = pRgba[0];
                        } else {
                            value[0] = pRgba[0];
                            value[1] = pRgba[1];
                            value[2] = pRgba[2];
                        }
                        if (glow) {
                            pOwn->mSources.setConstant(1, value);
                        } else if (coloured) {
                            pOwn->mSources.setConstant(0, value);
                        } else {
                            pOwn->mSources.setMaterialColor(0, value);
                        }
                        done = true;
                    }
                    return done;
                }

                int32_t svcSetJointPose(const LumaMod* pMod, LumaContentModel model, const char* pJointGiven,
                                        const LumaContentModelPose* pGiven) {
                    const char* const pWhere = "content.model.set_joint_pose";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    char joint[1024];
                    joint[0] = 0;
                    if (pJointGiven != nullptr &&
                        (luma_text_in(sKernel, pMod, pJointGiven, joint) != LUMA_OK || joint[0] == 0)) {
                        report(pMod, pWhere, 101u, "joint", nullptr, nullptr);
                        return LUMA_E_ARGUMENT;
                    }
                    LumaContentModelPose pose = {};
                    if (pGiven != nullptr) {
                        if (pJointGiven == nullptr) {
                            report(pMod, pWhere, 101u, "joint", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                        if (!poseSize(pMod, pWhere, pGiven, "pose")) {
                            return LUMA_E_ARGUMENT;
                        }
                        if (luma_struct_in(sKernel, pMod, pGiven, sizeof(pose), &pose) != LUMA_OK) {
                            report(pMod, pWhere, 101u, "pose", nullptr, nullptr);
                            return LUMA_E_ARGUMENT;
                        }
                        // Within the world's bounds: a place no matrix of the game holds is a mistake, not a pose.
                        for (u32 i = 0; i < 3; i++) {
                            if (!(std::fabs(pose.pos[i]) <= 1.0e7f) || !std::isfinite(pose.rot[i]) || !(std::fabs(pose.scale[i]) <= 1.0e4f)) {
                                report(pMod, pWhere, 101u, "pose", nullptr, nullptr);
                                return LUMA_E_ARGUMENT;
                            }
                        }
                    }
                    Attached* const pAttached = openOf(pMod, pWhere, model);
                    if (pAttached == nullptr) {
                        return LUMA_E_HANDLE;
                    }
                    Part* const pPart = pAttached->part;
                    if (pPart == nullptr) {
                        return pGiven == nullptr ? LUMA_OK : LUMA_E_NOT_FOUND;
                    }
                    Mtx world;
                    if (pGiven != nullptr) {
                        Pos3f at;  // composed as joint_pose reads it (Z x Y x X), then the scale of each axis
                        at.identity();
                        at.setRotate(Vec3f(pose.rot[0], pose.rot[1], pose.rot[2]) * PI_180);
                        at.setTrans(Vec3f(pose.pos[0], pose.pos[1], pose.pos[2]));
                        NebulaMtxCopy(at.toMtxPtr(), world);
                        for (u32 row = 0; row < 3; row++) {
                            for (u32 axis = 0; axis < 3; axis++) {
                                world[row][axis] *= pose.scale[axis];
                            }
                        }
                    }
                    bool found = false;
                    for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        Model* const pModel = MR::getModel(p->actor);
                        if (pModel == nullptr) {
                            continue;
                        }
                        if (pJointGiven == nullptr) {
                            dropPoses(p, nullptr);
                            found = true;
                        } else {
                            const s32 index = pModel->getModelData()->findJoint(joint);
                            if (index < 0) {
                                continue;  // the far model may have fewer joints
                            }
                            found = true;
                            Part::Posed* pEntry = nullptr;
                            Part::Posed* pFree = nullptr;
                            for (Part::Posed& rPosed : p->poses) {
                                if (rPosed.mod != nullptr && rPosed.joint == index) {
                                    pEntry = &rPosed;
                                } else if (rPosed.mod == nullptr && pFree == nullptr) {
                                    pFree = &rPosed;
                                }
                            }
                            if (pGiven == nullptr) {
                                if (pEntry != nullptr) {
                                    pEntry->mod = nullptr;
                                    p->posed--;
                                }
                            } else {
                                if (pEntry == nullptr) {
                                    if (pFree == nullptr) {
                                        report(pMod, pWhere, 104u, "16", nullptr, nullptr);
                                        return LUMA_E_LIMIT;
                                    }
                                    const s32 depth = depthOf(pModel->getModelData()->getJointAt(0), static_cast< u32 >(index), 0);
                                    pEntry = pFree;
                                    pEntry->joint = static_cast< u16 >(index);
                                    pEntry->depth = static_cast< u16 >(depth < 0 ? 0 : depth);
                                    p->posed++;
                                }
                                pEntry->mod = pMod;
                                NebulaMtxCopy(world, pEntry->world);
                            }
                        }
                        // The callback while joints are held; a skeleton's model has it for good.
                        if (p->follow != LUMA_CONTENT_MODEL_SKELETON) {
                            pModel->mUserArea = reinterpret_cast< uintptr_t >(p);
                            pModel->mCalcCallBack = p->posed != 0 ? followSkeleton : nullptr;
                        }
                    }
                    if (!found) {
                        char column[1400];
                        nebula_snprintf(column, sizeof(column), "%s/%s", pPart->archive, joint);
                        sayContent(pMod, cMissingJointCode, "Content.MissingJoint", MR::getHashCode(column), "model", pPart->archive,
                                   "found", joint);
                        return LUMA_E_NOT_FOUND;
                    }
                    if (luma::modlog::facts() && pJointGiven != nullptr) {
                        char key[64];
                        nebula_snprintf(key, sizeof(key), "model.joint.%llu", static_cast< unsigned long long >(pAttached->handle));
                        char json[160];
                        nebula_snprintf(json, sizeof(json), "{\"posed\":%u,\"pos\":[%.2f,%.2f,%.2f]}", pPart->posed,
                                        static_cast< double >(pose.pos[0]), static_cast< double >(pose.pos[1]),
                                        static_cast< double >(pose.pos[2]));
                        luma::modlog::fact(key, json);
                    }
                    return LUMA_OK;
                }

                const LumaContentModelService cTable = {
                    {sizeof(LumaContentModelService), LUMA_CONTENT_MODEL_MAJOR, LUMA_CONTENT_MODEL_MINOR},
                    svcAttach,
                    svcDetach,
                    svcShow,
                    svcPlayerParts,
                    svcSetParam,
                    svcSetPlace,
                    svcSetMaterialVisible,
                    svcSetTexture,
                    svcJointPose,
                    svcShare,
                    svcSetJointPose,
                };

                // ---- The provider ----

                // The mod's stop (or its taking out): its models stop drawing.
                void modGone(void* pUser, const LumaMod* pMod) {
                    (void)pUser;
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sAttached[i].handle != 0 && sAttached[i].mod == pMod) {
                            end(sAttached[i], "mod", true);
                        }
                    }
                    for (u32 i = 0; i < sHigh; i++) {
                        for (u32 n = 0; n < sAttached[i].askCount; n++) {
                            if (sAttached[i].asks[n].kind == cAskTexture && sAttached[i].asks[n].mod == pMod) {
                                sAttached[i].asks[n].texture = 0;
                            }
                        }
                    }
                    // Its joints and textures on models others share.
                    for (Part* pPart = sParts; pPart != nullptr; pPart = pPart->next) {
                        for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                            if (p->posed != 0) {
                                dropPoses(p, pMod);
                            }
                            for (Part::Swapped& rSwap : p->swaps) {
                                if (rSwap.texture == nullptr || rSwap.mod != pMod) {
                                    continue;
                                }
                                if (Model* const pModel = MR::getModel(p->actor); pModel != nullptr) {
                                    if (Material* const pOwn = pModel->getMaterial(rSwap.material); pOwn->mSwap != nullptr) {
                                        pOwn->mSwap->mTexture[rSwap.map] = nullptr;
                                    }
                                }
                                luma::draw::letGo(rSwap.texture);
                                rSwap.texture = nullptr;
                            }
                        }
                    }
                }

                void registered(void* pUser, const LumaServiceKernel* pKernel) {
                    (void)pUser;
                    sKernel = pKernel;
                }

                const LumaServiceProvider cProvider = {
                    sizeof(LumaServiceProvider),
                    LUMA_CONTENT_MODEL_NAME,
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

            void frame() {
                if (sLive == 0) {
                    return;
                }
                const bool facts = luma::modlog::facts();
                for (u32 i = 0; i < sHigh; i++) {
                    Attached& rAttached = sAttached[i];
                    if (rAttached.handle == 0) {
                        continue;
                    }
                    if (MR::isDead(rAttached.host)) {
                        end(rAttached, "actor", true);
                        continue;
                    }
                    if (rAttached.part != nullptr && rAttached.part->low != nullptr) {
                        followLevel(rAttached, facts);
                    }
                    // Held joints' callback again each frame: a restored state may have put an old one back.
                    if (Part* const pPart = rAttached.part;
                        pPart != nullptr && pPart->posed != 0 && pPart->follow != LUMA_CONTENT_MODEL_SKELETON) {
                        Model* const pModel = MR::getModel(pPart->actor);
                        pModel->mUserArea = reinterpret_cast< uintptr_t >(pPart);
                        pModel->mCalcCallBack = followSkeleton;
                    }
                    if (facts && rAttached.part != nullptr && rAttached.frame < static_cast< u32 >(120)) {
                        poseFact(rAttached);
                    }
                    rAttached.frame++;
                }
            }

            // ---- svc.state (LumaState.cpp): a restore puts the game back, not what the mods made ----

            u64 stateMark() {
                return sNextHandle;
            }

            namespace {
                // The mods' textures on a part's materials, off (on: false) or on again. The swap table stays.
                void laySwaps(Part* pPart, bool on) {
                    Model* const pModel = pPart->actor != nullptr ? MR::getModel(pPart->actor) : nullptr;
                    if (pModel == nullptr) {
                        return;
                    }
                    for (const Part::Swapped& rSwap : pPart->swaps) {
                        if (rSwap.texture == nullptr) {
                            continue;
                        }
                        if (Material* const pOwn = pModel->getMaterial(rSwap.material); pOwn->mSwap != nullptr) {
                            pOwn->mSwap->mTexture[rSwap.map] = on ? rSwap.texture : nullptr;
                        }
                    }
                }

                void layAllSwaps(bool on) {
                    for (Part* pPart = sParts; pPart != nullptr; pPart = pPart->next) {
                        for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                            laySwaps(p, on);
                        }
                    }
                }
            }  // namespace

            // Around a capture: the snapshot's materials name no texture of a mod's, which the mod may free before the
            // restore; stateRewound sets what is asked then.
            namespace {
                // The joints mods hold now, kept from stateLift to stateRewound: the memory put back holds the capture's,
                // with those of a mod taken out since (on a model another mod shares, nobody could drop them).
                struct HeldPoses {
                    HeldPoses* next;
                    Part* part;
                    u32 posed;
                    Part::Posed poses[LUMA_CONTENT_MODEL_POSES_MOST];
                };
                HeldPoses* sHeld = nullptr;

                void dropHeld() {
                    while (sHeld != nullptr) {
                        HeldPoses* const pNext = sHeld->next;
                        delete sHeld;
                        sHeld = pNext;
                    }
                }

                void holdPoses() {
                    dropHeld();
                    const NebulaArena::CurrentScope scope(NebulaArena::kept());
                    for (Part* pPart = sParts; pPart != nullptr; pPart = pPart->next) {
                        for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                            if (p->posed == 0) {
                                continue;
                            }
                            HeldPoses* const pHeld = new HeldPoses();
                            pHeld->next = sHeld;
                            pHeld->part = p;
                            pHeld->posed = p->posed;
                            memcpy(pHeld->poses, p->poses, sizeof(p->poses));
                            sHeld = pHeld;
                        }
                    }
                }

                void putPoses() {
                    for (Part* pPart = sParts; pPart != nullptr; pPart = pPart->next) {
                        for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                            memset(p->poses, 0, sizeof(p->poses));
                            p->posed = 0;
                            for (const HeldPoses* pHeld = sHeld; pHeld != nullptr; pHeld = pHeld->next) {
                                if (pHeld->part == p) {
                                    memcpy(p->poses, pHeld->poses, sizeof(p->poses));
                                    p->posed = pHeld->posed;
                                }
                            }
                        }
                    }
                }
            }  // namespace

            void stateLift() {
                holdPoses();
                layAllSwaps(false);
            }

            void stateLay() {
                dropHeld();
                layAllSwaps(true);
            }

            // Before the game's memory is put back: what was attached since `mark` comes off, and the textures mods set go.
            void stateRewinding(u64 mark) {
                for (u32 i = 0; i < sHigh; i++) {
                    Attached& rAttached = sAttached[i];
                    if (rAttached.handle > mark) {
                        end(rAttached, "restore", true);
                    } else if (rAttached.handle != 0 && rAttached.part != nullptr) {
                        dropSwaps(rAttached.part);
                        if (rAttached.part->low != nullptr) {
                            dropSwaps(rAttached.part->low);
                        }
                    }
                }
            }

            // After: each part is as the table has it now, whatever it was when the state was taken.
            void stateRewound() {
                putPoses();
                for (Part* pPart = sParts; pPart != nullptr; pPart = pPart->next) {
                    bool used = false;
                    for (u32 i = 0; i < sHigh; i++) {
                        used = used || (sAttached[i].handle != 0 && sAttached[i].part == pPart);
                    }
                    pPart->busy = used;
                    for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        memset(p->swaps, 0, sizeof(p->swaps));  // let go before the memory was put back
                    }
                    if (used && MR::isDead(pPart->actor)) {
                        pPart->actor->makeActorAppeared();
                    } else if (!used) {
                        if (!MR::isDead(pPart->actor)) {
                            pPart->actor->makeActorDead();
                        }
                        if (pPart->low != nullptr && !MR::isDead(pPart->low->actor)) {
                            pPart->low->actor->makeActorDead();
                        }
                    }
                }
                // The memory held each part's look of the capture: back to as attached, then what was asked since.
                for (u32 i = 0; i < sHigh; i++) {
                    Attached& rAttached = sAttached[i];
                    Part* const pPart = rAttached.handle != 0 ? rAttached.part : nullptr;
                    if (pPart == nullptr) {
                        continue;
                    }
                    for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        freshPart(p);
                    }
                    if (rAttached.placed) {
                        placeParts(pPart, rAttached.place);
                    }
                    for (u32 n = 0; n < rAttached.askCount; n++) {
                        const Ask& rAsk = rAttached.asks[n];
                        if (rAsk.kind == cAskParam) {
                            s32 place = -1;
                            (void)paramOnParts(pPart, rAsk.material, rAsk.param, rAsk.rgba, &place);
                        } else if (rAsk.kind == cAskVisible) {
                            materialOnParts(pPart, rAsk.material, rAsk.on);
                        } else if (rAsk.texture != 0) {
                            u32 done = 0;
                            (void)textureOnParts(pPart, rAsk.material, rAsk.slot, rAsk.mod, rAsk.texture, &done);
                        }
                    }
                    if (rAttached.shown != 0) {
                        showParts(pPart, rAttached.shown == 1);
                    }
                }
            }

            namespace {
                // Added to a mesh's number (NebulaFrameItem::part) in the mirror's picture: the scene's draw of the mesh
                // keeps its own, so neither a picture between two steps nor the tracer takes one for the other.
                const u32 cMirrorPart = 0x800;

                // Whether the part shows in the mirror's picture: drawn in the scene, and not wholly behind the glass
                // (one held at places of the world is left to the mirror's near plane).
                bool inMirror(const Part& rPart) {
                    const PartsModel* const pActor = rPart.actor;
                    if (pActor == nullptr || pActor->mIsDead || MR::isDead(pActor) || MR::isHiddenModel(pActor) ||
                        MR::isNoEntryDrawBuffer(pActor) || MR::getModel(pActor) == nullptr) {
                        return false;
                    }
                    const f32 distance = MR::getDistanceToMirror(pActor->mPosition);
                    if (distance >= 0.0f || rPart.posed != 0) {
                        return true;
                    }
                    f32 radius = 0.0f;
                    MR::calcModelBoundingRadius(&radius, pActor);
                    return distance >= -radius;
                }

                // Its meshes of one kind, in the model's order, as its draw buffer draws them (DrawBufferShapeDrawer::draw).
                void drawMirrored(const Part& rPart, bool translucent) {
                    Model* const pModel = MR::getModel(rPart.actor);
                    const ModelData* const pData = pModel->getModelData();
                    if (rPart.host == MR::getPlayerDemoActor()) {
                        MR::loadLightPlayer();
                    } else {
                        MR::loadLight(MR::LightType_Planet);
                        MR::loadActorLight(rPart.actor);
                    }
                    for (u32 i = 0; i < pData->getMaterialCount(); i++) {
                        Material* const pShared = pData->getMaterialAt(i);
                        MeshEntry* const pEntry = pModel->getMeshEntry(pShared->getMesh()->getIndex());
                        if (pShared->isTranslucent() != translucent || pEntry->mMesh->isHidden() || pEntry->isHidden()) {
                            continue;
                        }
                        MaterialDraw draw(pShared);
                        if (pEntry->mMaterial != pShared) {
                            draw.sendOwn(pEntry->mMaterial, pShared);
                        }
                        const u32 item = Frame::itemCount();
                        draw.draw(pModel, pEntry->mMesh);
                        if (Frame::itemCount() == item + 1) {
                            Frame::itemAt(item).part |= cMirrorPart;
                        }
                    }
                }
            }  // namespace

            void drawMirror(bool translucent) {
                if (sParts == nullptr) {
                    return;
                }
                // The poses are the scene's, taken under its own camera: the blocks made here take the mirror's in its
                // place and are not kept (Model::poseBlock), so the scene's draws find the models as they were.
                const f32 (*const pOverride)[4] = ModelSys::mViewOverride;
                const u32 overrideRole = ModelSys::mViewOverrideRole;
                ModelSys::mViewOverride = MR::getMirrorCameraViewMtx();
                ModelSys::mViewOverrideRole = NEBULA_CAMERA_MIRROR;
                for (const Part* pPart = sParts; pPart != nullptr; pPart = pPart->next) {
                    if (!pPart->busy) {
                        continue;
                    }
                    for (const Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                        if (inMirror(*p)) {
                            drawMirrored(*p, translucent);
                        }
                    }
                }
                ModelSys::mViewOverride = pOverride;
                ModelSys::mViewOverrideRole = overrideRole;
            }

            void released(const void* pStart, const void* pEnd) {
                // A part made since a capture goes before it is put back: its poses with it.
                for (HeldPoses* pHeld = sHeld; pHeld != nullptr; pHeld = pHeld->next) {
                    if (inRange(pHeld->part, pStart, pEnd)) {
                        pHeld->part = nullptr;
                    }
                }
                if (sParts == nullptr && sLive == 0) {
                    return;
                }
                for (u32 i = 0; i < sHigh; i++) {
                    Attached& rAttached = sAttached[i];
                    if (rAttached.handle != 0 && (inRange(rAttached.host, pStart, pEnd) ||
                                                  (rAttached.part != nullptr && inRange(rAttached.part, pStart, pEnd)))) {
                        end(rAttached, "scene", false);
                    }
                }
                Part** ppLink = &sParts;
                while (*ppLink != nullptr) {
                    Part* const pPart = *ppLink;
                    if (inRange(pPart, pStart, pEnd) || inRange(pPart->host, pStart, pEnd)) {
                        *ppLink = pPart->next;
                        for (Part* p = pPart; p != nullptr; p = p == pPart ? pPart->low : nullptr) {
                            for (const Part::Swapped& rSwap : p->swaps) {
                                luma::draw::letGo(rSwap.texture);  // the model goes with the scene: nothing to reset
                            }
                        }
                    } else {
                        ppLink = &pPart->next;
                    }
                }
            }

            LiveActor* actorOf(const LumaMod* pMod, LumaHandle handle) {
                if (sLive == 0) {
                    return nullptr;
                }
                const Attached* const pAttached = attachedOf(pMod, handle);
                if (pAttached == nullptr) {
                    return nullptr;
                }
                return pAttached->part != nullptr ? static_cast< LiveActor* >(pAttached->part->actor) : pAttached->host;
            }

            LiveActor* partOf(const LumaMod* pMod, LumaHandle handle, bool* pOpen) {
                const Attached* const pAttached = sLive == 0 ? nullptr : attachedOf(pMod, handle);
                *pOpen = pAttached != nullptr;
                return pAttached != nullptr && pAttached->part != nullptr ? static_cast< LiveActor* >(pAttached->part->actor)
                                                                          : nullptr;
            }

            const char* inStore(const LumaMod* pMod, const char* pName, const char* pOwn) {
                if (MR::isEqualString(pName, pOwn) || MR::isExistModelArchive(pName)) {
                    return pName;
                }
                if (pMod != nullptr && sKernel != nullptr) {
                    sayContent(pMod, cMissingModelCode, "Content.MissingModel", MR::getHashCode(pName), "found", pName, nullptr, nullptr);
                } else {
                    nebula_log("mods: there is no model %s to show for %s; the placeholder is drawn\n", pName, pOwn);
                }
                return MR::isExistModelArchive(cPlaceholder) ? cPlaceholder : pOwn;
            }

            const LumaServiceProvider* provider() { return &cProvider; }
        }
    }
}
