#include "Game/System/LumaDrawView.hpp"
#include "Game/System/LumaModEnum.hpp"
#include "Game/Player/Mario.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Player/MarioActor.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include <nebula_game_api.h>
#include <nebula_module.h>

#include "Game/Camera/CameraContext.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaMii.hpp"
#include "Game/System/LumaMainCameraCuts.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/Util/ActorMovementUtil.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/JointUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/MtxUtil.hpp"
#include <luma_draw_view.h>
#include <luma_modlog.h>
#include <luma_services.h>
#include <nebula_format.h>
#include <nebula_math.h>
#include <cstring>

// The size luma_draw_view.h states for 1.3: a mod built against it passes this.
static_assert(sizeof(LumaDrawViewStage) == 276, "LumaDrawViewStage 1.3 is 276 bytes");

// The draw.view service (docs/modding/reference/services/draw.md). Game thread throughout: the calls, the provider, render
// (GameScene::draw3D, before the scene) and released (NebulaArena::destroy).
//
// A view is a slot of one table across mods: its size, clear colour, camera (fixed, or following an actor) and a target
// texture of the draw service (LumaDraw adoptTarget: the mod's texture, drawn with draw.image and draw.billboard). Each
// frame, before the scene begins, a live view with a camera is drawn into its target: the frame's target pass, the
// view's projection, and the scene's model lists (SceneFunction's draw-buffer lists, opaque then translucent) with
// ModelSys::mViewOverride its camera, so every scene pose makes a block under the view's camera (Model::poseBlock) and
// the game's lights load in the view's eye space (the camera context's view is the view's while it draws). Everything is
// put back after: the camera context's view, ModelSys's view and role, projection, viewport and scissor.
//
// No cost with no mod: render() and released() are one load each while no view lives.

namespace luma {
    namespace draw {
        namespace view {
            namespace {
                const u32 kMost = LUMA_DRAW_VIEWS_ALL_MOST;
                const u32 kFactFrames = 120;   // frames a view is told as a fact (harness)
                const u32 cMissingCode = 101;  // Service.Argument names what is wrong (no rows of its own)

                struct View {
                    LumaHandle handle;  // 0: a free slot
                    const LumaMod* mod;
                    LumaHandle texture;  // the draw service's target texture
                    u32 width;
                    u32 height;
                    LumaColor clear;
                    bool on;
                    bool hasCamera;
                    Mtx view;            // eye from world
                    f32 fovY;
                    LiveActor* follow;   // the rig's actor; null: a fixed camera
                    u32 rig;             // with an actor: LUMA_DRAW_VIEW_RIG_FOLLOW, _JOINT or _WORLD
                    Vec3f offset;        // FOLLOW: the eye from the actor in its axes (x side, y up, z front); WORLD: world axes
                    char joint[32];      // JOINT: the joint's name
                    f32 nearZ;           // the near plane; 0: the game's (MR::getRenderNearZ)
                    u32 drawn;           // frames drawn
                    bool black;          // its target has a picture: the first black one, or one drawn
                    u32 facts;
                    // 1.3, stage: the one model it shows instead of the scene (staged), turned, zoomed, its fov and colour.
                    bool staged;
                    char model[LUMA_DRAW_VIEW_MODEL_NAME_MOST];
                    f32 turn[3];
                    f32 zoom;
                    f32 stageFov;
                    LumaColor colour;
                };

                const LumaServiceKernel* sKernel = nullptr;
                View sViews[kMost];
                // main_eye: the mod holding the main camera (null: none), its view (eye from world) and field of view;
                // the game's own view and field of view under it (taken from the scene's camera context whenever its
                // view is not the one last set, so a held scene keeps the game's last), the context they belong to.
                const LumaMod* sMainMod = nullptr;
                Pos3f sMainView;
                f32 sMainFov = 45.0f;
                Pos3f sApplied;
                Pos3f sGameView;
                f32 sGameFov = 45.0f;
                const CameraContext* sGameContext = nullptr;
                // The game's own camera under the mod's view, as MR::getCamZdir and MR::getCamPos read it: taken with
                // sGameView, for the player's camera rules (gameCamera).
                Vec3f sGameZdir;
                Vec3f sGamePos;
                // The main camera's cuts (M-068).
                MainCuts sCuts;
                // main_rig: the rig (its actor's pose read at each apply; a null actor: it left the game), the mod's look
                // and up (none: the rig's), the eye moved `ahead` along the look, the main near plane (0: the game's).
                // The point the held main camera looks at (main_eye's at, a rig's actor place or joint look) and whether
                // the held camera is in the context now (from its apply after the game's camera moves until the game's
                // own view goes back before the next): MR::getCameraWatchPos reads it then.
                Vec3f sMainAt;
                bool sMainApplied = false;
                bool sMainOnRig = false;
                LumaDrawViewCamera sMainRig;
                bool sMainHasLook = false;
                Vec3f sMainLook;
                Vec3f sMainUp;
                f32 sMainAhead = 0.0f;
                f32 sMainNear = 0.0f;
                // The field of view and near plane set last (a change from them is the game's own) and the game's own.
                f32 sAppliedFov = 0.0f;
                f32 sAppliedNear = 0.0f;
                f32 sGameNear = 100.0f;
                u32 sHigh = 0;
                u32 sLive = 0;
                LumaHandle sNextHandle = 0;

                void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0, const char* pArg1) {
                    const char* args[2] = {pArg0, pArg1};
                    u32 count = 0;
                    while (count < 2 && args[count] != nullptr) {
                        count++;
                    }
                    sKernel->report(pMod, pWhere, code, args, count);
                }

                s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pWhat) {
                    report(pMod, pWhere, cMissingCode, pWhat, nullptr);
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
                        report(pMod, pWhere, 100u, nullptr, nullptr);
                        return LUMA_E_THREAD;
                    }
                    return LUMA_OK;
                }

                View* viewOf(const LumaMod* pMod, LumaHandle handle) {
                    if (handle == 0) {
                        return nullptr;
                    }
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sViews[i].handle == handle) {
                            return sViews[i].mod == pMod ? &sViews[i] : nullptr;
                        }
                    }
                    return nullptr;
                }

                s32 enterView(const LumaMod* pMod, const char* pWhere, LumaHandle handle, View** ppView) {
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    *ppView = viewOf(pMod, handle);
                    if (*ppView == nullptr) {
                        report(pMod, pWhere, 102u, nullptr, nullptr);
                        return LUMA_E_HANDLE;
                    }
                    return LUMA_OK;
                }

                bool finite(f32 value) {
                    return value == value && value - value == 0.0f;
                }

                bool finite3(const LumaDrawVec3* pPoint) {
                    return pPoint != nullptr && finite(pPoint->x) && finite(pPoint->y) && finite(pPoint->z);
                }

                bool fovOk(f32 fovY) {
                    return finite(fovY) && fovY > LUMA_DRAW_VIEW_FOV_LEAST && fovY < LUMA_DRAW_VIEW_FOV_MOST;
                }

                // The camera at `eye` looking at `at`, `up` its up: false when the look is zero or along up.
                bool lookAt(Mtx out, const Vec3f& rEye, const Vec3f& rAt, const Vec3f& rUp) {
                    const f32 lx = rAt.x - rEye.x, ly = rAt.y - rEye.y, lz = rAt.z - rEye.z;
                    const f32 look = lx * lx + ly * ly + lz * lz;
                    const f32 up = rUp.x * rUp.x + rUp.y * rUp.y + rUp.z * rUp.z;
                    if (!(look > 1e-6f) || !(up > 1e-12f)) {
                        return false;
                    }
                    // |look x up|^2 against |look|^2 |up|^2: under a thousandth of a degree apart is along it.
                    const f32 cx = ly * rUp.z - lz * rUp.y, cy = lz * rUp.x - lx * rUp.z, cz = lx * rUp.y - ly * rUp.x;
                    if (!(cx * cx + cy * cy + cz * cz > 1e-10f * look * up)) {
                        return false;
                    }
                    const Point3d eye = {rEye.x, rEye.y, rEye.z};
                    const Point3d target = {rAt.x, rAt.y, rAt.z};
                    const Vec upVec = {rUp.x, rUp.y, rUp.z};
                    NebulaMtxLookAt(out, &eye, &upVec, &target);
                    return true;
                }

                // Whether `pName` is a joint of the actor's model (a model it has).
                bool hasJoint(const LiveActor* pActor, const char* pName) {
                    return pActor->mModelManager != nullptr && MR::isExistJoint(pActor, pName);
                }

                // A rig's eye on an actor this frame (FOLLOW, JOINT, WORLD): false for a joint the model lacks.
                bool actorEye(const LiveActor* pActor, u32 rig, const Vec3f& rOffset, const char* pJoint, Vec3f* pEye,
                              Vec3f* pAt, Vec3f* pUp) {
                    Vec3f side, front;
                    // An actor with no model has no matrix of its own: the way it is turned.
                    Mtx turned;
                    MtxPtr pBase = pActor->getBaseMtx();
                    if (pBase == nullptr) {
                        MR::makeMtxRotate(turned, pActor->mRotation);
                        pBase = turned;
                    }
                    side.set(pBase[0][0], pBase[1][0], pBase[2][0]);
                    pUp->set(pBase[0][1], pBase[1][1], pBase[2][1]);
                    front.set(pBase[0][2], pBase[1][2], pBase[2][2]);
                    const Vec3f& rPlace = pActor->mPosition;
                    if (rig == LUMA_DRAW_VIEW_RIG_JOINT) {
                        if (!hasJoint(pActor, pJoint)) {
                            return false;
                        }
                        // Mario places his joints with his body's scale and his look offset (MarioActor::getRealMtx,
                        // M-066): the eye where his head is drawn.
                        Mtx realMtx;
                        MtxPtr pJointMtx = MR::getJointMtx(pActor, pJoint);
                        if (lumacore::isA(lumacore::classOf(pActor), lumacore::kClassId< MarioActor >)) {
                            static_cast< const MarioActor* >(pActor)->getRealMtx(realMtx, pJoint);
                            pJointMtx = realMtx;
                        }
                        pEye->set(pJointMtx[0][3], pJointMtx[1][3], pJointMtx[2][3]);
                        pAt->set(pEye->x + front.x * 100.0f, pEye->y + front.y * 100.0f, pEye->z + front.z * 100.0f);
                        return true;
                    }
                    if (rig == LUMA_DRAW_VIEW_RIG_WORLD) {
                        pEye->set(rPlace.x + rOffset.x, rPlace.y + rOffset.y, rPlace.z + rOffset.z);
                    } else {
                        pEye->set(rPlace.x + side.x * rOffset.x + pUp->x * rOffset.y + front.x * rOffset.z,
                                  rPlace.y + side.y * rOffset.x + pUp->y * rOffset.y + front.y * rOffset.z,
                                  rPlace.z + side.z * rOffset.x + pUp->z * rOffset.y + front.z * rOffset.z);
                    }
                    pAt->set(rPlace);
                    return true;
                }

                // A followed actor's camera this frame: false once it is dead (the camera stays as it was).
                bool followNow(View& rView) {
                    LiveActor* const pActor = rView.follow;
                    if (MR::isDead(pActor)) {
                        rView.follow = nullptr;
                        return false;
                    }
                    Vec3f eye, at, up;
                    if (!actorEye(pActor, rView.rig, rView.offset, rView.joint, &eye, &at, &up)) {
                        return rView.hasCamera;  // the joint gone with a changed model: last frame's camera
                    }
                    Mtx view;
                    if (!lookAt(view, eye, at, up)) {
                        return rView.hasCamera;  // the eye straight over its up this frame: last frame's camera
                    }
                    NebulaMtxCopy(view, rView.view);
                    rView.hasCamera = true;
                    return true;
                }

                void viewFact(const View& rView, bool drawn) {
                    char key[48];
                    nebula_snprintf(key, sizeof(key), "draw.view.%llu", static_cast< unsigned long long >(rView.handle));
                    char mod[160];
                    luma::modlog::jsonString(mod, sizeof(mod), sKernel->mod_id(rView.mod));
                    char json[200];
                    nebula_snprintf(json, sizeof(json), "{\"mod\":%s,\"w\":%u,\"h\":%u,\"drawn\":%u,\"follow\":%u,\"frames\":%u}",
                                    mod, rView.width, rView.height, drawn ? 1u : 0u, rView.follow != nullptr ? 1u : 0u,
                                    rView.drawn);
                    luma::modlog::fact(key, json);
                }

                void end(View& rView, const char* pWhy) {
                    luma::draw::dropTarget(rView.mod, rView.texture);
                    if (luma::modlog::facts()) {
                        char key[48];
                        nebula_snprintf(key, sizeof(key), "draw.view.end.%llu", static_cast< unsigned long long >(rView.handle));
                        char json[48];
                        nebula_snprintf(json, sizeof(json), "{\"why\":\"%s\"}", pWhy);
                        luma::modlog::fact(key, json);
                    }
                    rView = View();
                    sLive--;
                    while (sHigh > 0 && sViews[sHigh - 1].handle == 0) {
                        sHigh--;
                    }
                }

                // One view into its target: the scene's model lists under its camera, everything put back after.
                void drawView(View& rView, GameTexture* pTarget) {
                    const u32 before = Frame::viewId();
                    Mtx sceneView;
                    NebulaMtxCopy(ModelSys::mViewMtx, sceneView);
                    const u32 sceneRole = ModelSys::mViewRole;
                    Pos3f contextView;
                    contextView.set(MR::getCameraViewMtx());

                    Frame::targetBeginPixels(pTarget->image(), rView.width, rView.height, rView.clear);
                    Mtx44 perspective;
                    const f32 nearZ = rView.nearZ > 0.0f ? rView.nearZ : MR::getRenderNearZ();
                    NebulaMtxPerspective(perspective, rView.fovY,
                                         static_cast< f32 >(rView.width) / static_cast< f32 >(rView.height), nearZ, MR::getFarZ());
                    Frame::View view = Frame::View::whole();
                    view.perspective(perspective, nearZ, MR::getFarZ(), rView.fovY);
                    Frame::useView(view);
                    NebulaMtxCopy(rView.view, ModelSys::mViewMtx);
                    ModelSys::mViewRole = NEBULA_CAMERA_OTHER;
                    ModelSys::mViewOverride = rView.view;
                    Pos3f viewPos;
                    viewPos.setInline(rView.view);
                    MR::setCameraViewMtx(viewPos);  // the lights load in the view's eye space (LightFunction)
                    Frame::setPassAlpha(true);

                    CategoryList::drawOpa(MR::DrawBufferType_ClippedMapParts);
                    SceneFunction::executeDrawBufferListNormalOpaBeforeVolumeShadow();
                    SceneFunction::executeDrawBufferListNormalOpaBeforeSilhouette();
                    Frame::setPassAlpha(false);  // as GameScene::draw3D from its main opaque lists on
                    SceneFunction::executeDrawBufferListNormalOpa();
                    SceneFunction::executeDrawListOpa();  // the draw-type lists: the player (DrawType_Player), plants, fur
                    SceneFunction::executeDrawBufferListNormalXlu();
                    SceneFunction::executeDrawListXlu();
                    luma::mii::drawFaded(true);

                    ModelSys::mViewOverride = nullptr;
                    MR::setCameraViewMtx(contextView);
                    NebulaMtxCopy(sceneView, ModelSys::mViewMtx);
                    ModelSys::mViewRole = sceneRole;
                    // The view's picture is opaque: the game writes its own destination alpha in these lists (setPassAlpha,
                    // the silhouettes' and the bloom's masks), which is no picture's coverage, so it is read as one.
                    Frame::targetEnd(pTarget->image(), NEBULA_TARGET_RGB);
                    Frame::useViewId(before);
                }

                // A staged view (1.3) into its target: the model alone at the middle, turned about its middle, the
                // camera on +Z looking at it, fitted to its bound over the zoom; everything put back after.
                void drawStaged(View& rView, GameTexture* pTarget) {
                    Vec middle;
                    f32 radius = 1.0f;
                    if (!luma::draw::stageBound(rView.model, &middle, &radius)) {
                        return;  // the scene lost it: the texture keeps its last picture
                    }
                    const u32 before = Frame::viewId();
                    Mtx sceneView;
                    NebulaMtxCopy(ModelSys::mViewMtx, sceneView);
                    const u32 sceneRole = ModelSys::mViewRole;
                    Pos3f contextView;
                    contextView.set(MR::getCameraViewMtx());

                    // The model: its middle to the origin, then turned (base = turn x translate(-middle)).
                    Mtx base;
                    MR::makeMtxRotate(base, rView.turn[0], rView.turn[1], rView.turn[2]);
                    for (u32 r = 0; r < 3; r++) {
                        base[r][3] = -(base[r][0] * middle.x + base[r][1] * middle.y + base[r][2] * middle.z);
                    }
                    // The camera: the bound's sphere fills the picture's height at zoom 1.
                    const f32 fovY = rView.stageFov;
                    const f32 half = 0.5f * fovY * (3.14159265f / 180.0f);
                    const f32 distance = radius / sinf(half) / rView.zoom;
                    const f32 nearZ = distance - radius > distance * 0.01f ? distance - radius : distance * 0.01f;
                    const f32 farZ = distance + radius * 2.0f;
                    Mtx view;
                    (void)lookAt(view, Vec3f(0.0f, 0.0f, distance), Vec3f(0.0f, 0.0f, 0.0f), Vec3f(0.0f, 1.0f, 0.0f));

                    Frame::targetBeginPixels(pTarget->image(), rView.width, rView.height, rView.clear);
                    Mtx44 perspective;
                    NebulaMtxPerspective(perspective, fovY, static_cast< f32 >(rView.width) / static_cast< f32 >(rView.height), nearZ,
                                         farZ);
                    Frame::View frameView = Frame::View::whole();
                    frameView.perspective(perspective, nearZ, farZ, fovY);
                    Frame::useView(frameView);
                    NebulaMtxCopy(view, ModelSys::mViewMtx);
                    ModelSys::mViewRole = NEBULA_CAMERA_OTHER;
                    ModelSys::mViewOverride = view;
                    Pos3f viewPos;
                    viewPos.setInline(view);
                    MR::setCameraViewMtx(viewPos);
                    Frame::setPassAlpha(false);

                    (void)luma::draw::stageDraw(rView.model, base, rView.colour);

                    ModelSys::mViewOverride = nullptr;
                    MR::setCameraViewMtx(contextView);
                    NebulaMtxCopy(sceneView, ModelSys::mViewMtx);
                    ModelSys::mViewRole = sceneRole;
                    Frame::targetEnd(pTarget->image(), NEBULA_TARGET_RGB);
                    Frame::useViewId(before);
                }

                // A view with no camera yet: its target cleared once to opaque black, the picture it shows until drawn.
                void blackOut(View& rView, GameTexture* pTarget) {
                    Frame::targetBeginPixels(pTarget->image(), rView.width, rView.height, 0x000000FFu);
                    Frame::targetEnd(pTarget->image(), NEBULA_TARGET_RGB);
                    rView.black = true;
                }

                // ---- Calls ----

                int32_t svcCreate(const LumaMod* pMod, uint32_t w, uint32_t h, LumaColor clear, LumaDrawViewRegion* pOut) {
                    const char* const pWhere = "draw.view.create";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    if (w == 0 || w > LUMA_DRAW_VIEW_SIDE_MOST) {
                        return badArgument(pMod, pWhere, "w");
                    }
                    if (h == 0 || h > LUMA_DRAW_VIEW_SIDE_MOST) {
                        return badArgument(pMod, pWhere, "h");
                    }
                    if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                    u32 own = 0;
                    u32 slot = kMost;
                    for (u32 i = 0; i < kMost; i++) {
                        if (sViews[i].handle == 0) {
                            if (slot == kMost) {
                                slot = i;
                            }
                        } else if (sViews[i].mod == pMod) {
                            own++;
                        }
                    }
                    if (own >= LUMA_DRAW_VIEWS_MOST || slot == kMost) {
                        char most[16];
                        nebula_snprintf(most, sizeof(most), "%u", own >= LUMA_DRAW_VIEWS_MOST ? LUMA_DRAW_VIEWS_MOST : kMost);
                        report(pMod, pWhere, 104u, most, nullptr);
                        return LUMA_E_LIMIT;
                    }
                    // Past what 1.3 allowed, the card is asked first: a view took 27 bytes a pixel of it when measured (four of
                    // 2048 x 2048: 427 MB), asked as 28.
                    if (w > 1024u || h > 1024u || own >= 2u) {
                        const NebulaHostServices* const pHost = nebula_host();
                        const bool asks = pHost->size >= offsetof(NebulaHostServices, video_free_bytes) + sizeof(pHost->video_free_bytes) &&
                                          pHost->video_free_bytes != nullptr;
                        const u64 need = static_cast< u64 >(w) * h * 28u;
                        if (asks && pHost->video_free_bytes(pHost->user) < need) {
                            char text[24];
                            nebula_snprintf(text, sizeof(text), "%llu bytes", static_cast< unsigned long long >(need));
                            report(pMod, pWhere, 104u, text, nullptr);
                            return LUMA_E_LIMIT;  // as with no texture room
                        }
                    }
                    LumaHandle texture = 0;
                    GameTexture* const pTarget = GameTexture::createPixelTarget(w, h);
                    if (const s32 status = luma::draw::adoptTarget(pMod, pWhere, pTarget, w, h, &texture); status != LUMA_OK) {
                        return status;  // reported, the target deleted
                    }
                    View& rView = sViews[slot];
                    rView = View();
                    rView.handle = ++sNextHandle;
                    rView.mod = pMod;
                    rView.texture = texture;
                    rView.width = w;
                    rView.height = h;
                    rView.clear = clear;
                    rView.on = true;
                    rView.fovY = 45.0f;
                    if (slot >= sHigh) {
                        sHigh = slot + 1;
                    }
                    sLive++;
                    (void)luma_value_out(sKernel, pMod, pOut, rView.handle);
                    return LUMA_OK;
                }

                int32_t svcCamera(const LumaMod* pMod, LumaDrawViewRegion view, const LumaDrawVec3* pEyeGiven,
                                  const LumaDrawVec3* pAtGiven, const LumaDrawVec3* pUpGiven, float fovY) {
                    const char* const pWhere = "draw.view.camera";
                    View* pView = nullptr;
                    if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's points through the kernel (M-029).
                    LumaDrawVec3 pEyeCopy;
                    const LumaDrawVec3* const pEye = pEyeGiven != nullptr ? &pEyeCopy : nullptr;
                    if (pEyeGiven != nullptr && sKernel->copy_in(pMod, &pEyeCopy, pEyeGiven, sizeof(pEyeCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "eye");
                    }
                    LumaDrawVec3 pAtCopy;
                    const LumaDrawVec3* const pAt = pAtGiven != nullptr ? &pAtCopy : nullptr;
                    if (pAtGiven != nullptr && sKernel->copy_in(pMod, &pAtCopy, pAtGiven, sizeof(pAtCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "at");
                    }
                    LumaDrawVec3 pUpCopy;
                    const LumaDrawVec3* const pUp = pUpGiven != nullptr ? &pUpCopy : nullptr;
                    if (pUpGiven != nullptr && sKernel->copy_in(pMod, &pUpCopy, pUpGiven, sizeof(pUpCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "up");
                    }
                    if (!finite3(pEye) || !finite3(pAt) || !finite3(pUp)) {
                        return badArgument(pMod, pWhere, !finite3(pEye) ? "eye" : !finite3(pAt) ? "at" : "up");
                    }
                    if (!fovOk(fovY)) {
                        return badArgument(pMod, pWhere, "fov_y");
                    }
                    Mtx camera;
                    if (!lookAt(camera, Vec3f(pEye->x, pEye->y, pEye->z), Vec3f(pAt->x, pAt->y, pAt->z),
                                Vec3f(pUp->x, pUp->y, pUp->z))) {
                        return badArgument(pMod, pWhere, "up");
                    }
                    NebulaMtxCopy(camera, pView->view);
                    pView->fovY = fovY;
                    pView->follow = nullptr;
                    pView->nearZ = 0.0f;
                    pView->hasCamera = true;
                    pView->staged = false;
                    return LUMA_OK;
                }

                // A fixed text field ended inside its room.
                template < size_t N >
                bool ended(const char (&rText)[N]) {
                    for (size_t i = 0; i < N; i++) {
                        if (rText[i] == 0) {
                            return true;
                        }
                    }
                    return false;
                }

                int32_t svcStage(const LumaMod* pMod, LumaDrawViewRegion view, const LumaDrawViewStage* pStageGiven) {
                    const char* const pWhere = "draw.view.stage";
                    View* pView = nullptr;
                    if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                        return status;
                    }
                    if (pStageGiven == nullptr) {
                        pView->staged = false;
                        return LUMA_OK;
                    }
                    u32 size = 0;
                    if (luma_struct_size(sKernel, pMod, pStageGiven, &size) != LUMA_OK || size < sizeof(LumaDrawViewStage)) {
                        char foundText[16];
                        char expectedText[16];
                        nebula_snprintf(foundText, sizeof(foundText), "%u", size);
                        nebula_snprintf(expectedText, sizeof(expectedText), "%u", static_cast< u32 >(sizeof(LumaDrawViewStage)));
                        const char* args[3] = {"LumaDrawViewStage", foundText, expectedText};
                        sKernel->report(pMod, pWhere, 103u, args, 3);
                        return LUMA_E_ARGUMENT;
                    }
                    LumaDrawViewStage stage;
                    if (sKernel->copy_in(pMod, &stage, pStageGiven, sizeof(stage)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "stage");
                    }
                    if (!ended(stage.model) || stage.model[0] == 0) {
                        return badArgument(pMod, pWhere, "model");
                    }
                    if (!finite(stage.turn[0]) || !finite(stage.turn[1]) || !finite(stage.turn[2])) {
                        return badArgument(pMod, pWhere, "turn");
                    }
                    if (!finite(stage.zoom) || stage.zoom < LUMA_DRAW_VIEW_ZOOM_LEAST || stage.zoom > LUMA_DRAW_VIEW_ZOOM_MOST) {
                        return badArgument(pMod, pWhere, "zoom");
                    }
                    if (stage.fov_y != 0.0f && !fovOk(stage.fov_y)) {
                        return badArgument(pMod, pWhere, "fov_y");
                    }
                    if (const s32 status = luma::draw::stageModel(pMod, pWhere, stage.model); status != LUMA_OK) {
                        return status;
                    }
                    memcpy(pView->model, stage.model, sizeof(pView->model));
                    pView->turn[0] = stage.turn[0];
                    pView->turn[1] = stage.turn[1];
                    pView->turn[2] = stage.turn[2];
                    pView->zoom = stage.zoom;
                    pView->stageFov = stage.fov_y != 0.0f ? stage.fov_y : 30.0f;
                    pView->colour = stage.colour;
                    pView->staged = true;
                    return LUMA_OK;
                }

                int32_t svcFollow(const LumaMod* pMod, LumaDrawViewRegion view, LumaActor actor, const LumaDrawVec3* pOffsetGiven,
                                  float fovY) {
                    const char* const pWhere = "draw.view.follow";
                    View* pView = nullptr;
                    if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                        return status;
                    }
                    // The mod's actor and offset through the scene's actor list and the kernel (M-029).
                    LumaDrawVec3 pOffsetCopy;
                    const LumaDrawVec3* const pOffset = pOffsetGiven != nullptr ? &pOffsetCopy : nullptr;
                    if (pOffsetGiven != nullptr && sKernel->copy_in(pMod, &pOffsetCopy, pOffsetGiven, sizeof(pOffsetCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "offset");
                    }
                    LiveActor* const pActor = lumacore::liveActorOf(actor);
                    if (pActor == nullptr || !lumacore::isA(lumacore::classOf(pActor), lumacore::kClassId< LiveActor >) ||
                        MR::isDead(pActor)) {
                        return badArgument(pMod, pWhere, "actor");
                    }
                    if (!finite3(pOffset) || !(pOffset->x * pOffset->x + pOffset->y * pOffset->y + pOffset->z * pOffset->z > 1e-6f)) {
                        return badArgument(pMod, pWhere, "offset");
                    }
                    if (!fovOk(fovY)) {
                        return badArgument(pMod, pWhere, "fov_y");
                    }
                    pView->follow = pActor;
                    pView->rig = LUMA_DRAW_VIEW_RIG_FOLLOW;
                    pView->offset = Vec3f(pOffset->x, pOffset->y, pOffset->z);
                    pView->joint[0] = '\0';
                    pView->nearZ = 0.0f;
                    pView->fovY = fovY;
                    pView->staged = false;
                    (void)followNow(*pView);  // the camera from now (an eye over its up: the next frame's)
                    return LUMA_OK;
                }

                bool finiteArray(const float* pValues) {
                    return finite(pValues[0]) && finite(pValues[1]) && finite(pValues[2]);
                }

                // A rig checked: null, or the name of the field out of range (reported by the caller). A dead actor is
                // `*pDead` (not a mistake: it ended), checked last.
                const char* rigFault(const LumaDrawViewCamera* pCamera, bool* pDead) {
                    *pDead = false;
                    if (pCamera == nullptr) {
                        return "camera";
                    }
                    if (modEnum(pCamera->rig) > static_cast< u32 >(LUMA_DRAW_VIEW_RIG_WORLD)) {
                        return "rig";
                    }
                    if (!fovOk(pCamera->fov_y)) {
                        return "fov_y";
                    }
                    if (pCamera->rig == LUMA_DRAW_VIEW_RIG_FIXED) {
                        if (!finiteArray(pCamera->eye) || !finiteArray(pCamera->at) || !finiteArray(pCamera->up)) {
                            return !finiteArray(pCamera->eye) ? "eye" : !finiteArray(pCamera->at) ? "at" : "up";
                        }
                        Mtx camera;
                        if (!lookAt(camera, Vec3f(pCamera->eye[0], pCamera->eye[1], pCamera->eye[2]),
                                    Vec3f(pCamera->at[0], pCamera->at[1], pCamera->at[2]),
                                    Vec3f(pCamera->up[0], pCamera->up[1], pCamera->up[2]))) {
                            return "up";
                        }
                        return nullptr;
                    }
                    // pCamera is the kernel's copy (M-029); its actor one of the scene's.
                    LiveActor* const pActor = lumacore::liveActorOf(pCamera->actor);
                    if (pActor == nullptr || !lumacore::isA(lumacore::classOf(pActor), lumacore::kClassId< LiveActor >)) {
                        return "actor";
                    }
                    if (pCamera->rig == LUMA_DRAW_VIEW_RIG_JOINT) {
                        // The joint's name ends inside its 32 bytes and is not empty. (A loop, not memchr: the game
                        // module links no C library, and smg_game_plain.dll did not link with it; int0400.)
                        bool ends = false;
                        for (unsigned i = 0; i < sizeof(pCamera->joint); i++) {
                            if (pCamera->joint[i] == '\0') {
                                ends = true;
                                break;
                            }
                        }
                        if (!ends || pCamera->joint[0] == '\0') {
                            return "joint";
                        }
                        if (!finite(pCamera->near_z) || !(pCamera->near_z > 0.0f)) {
                            return "near_z";
                        }
                    } else {
                        const float* const pOffset = pCamera->offset;
                        if (!finiteArray(pOffset) ||
                            !(pOffset[0] * pOffset[0] + pOffset[1] * pOffset[1] + pOffset[2] * pOffset[2] > 1e-6f)) {
                            return "offset";
                        }
                    }
                    if (MR::isDead(pActor)) {
                        *pDead = true;
                        return nullptr;
                    }
                    if (pCamera->rig == LUMA_DRAW_VIEW_RIG_JOINT && !hasJoint(pActor, pCamera->joint)) {
                        return "joint";
                    }
                    return nullptr;
                }

                int32_t svcRig(const LumaMod* pMod, LumaDrawViewRegion view, const LumaDrawViewCamera* pCameraGiven) {
                    const char* const pWhere = "draw.view.rig";
                    View* pView = nullptr;
                    if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                        return status;
                    }
                    LumaDrawViewCamera pCameraCopy;
                    const LumaDrawViewCamera* const pCamera = pCameraGiven != nullptr ? &pCameraCopy : nullptr;
                    if (pCameraGiven != nullptr && sKernel->copy_in(pMod, &pCameraCopy, pCameraGiven, sizeof(pCameraCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "camera");
                    }
                    bool dead = false;
                    if (const char* const pFault = rigFault(pCamera, &dead); pFault != nullptr) {
                        return badArgument(pMod, pWhere, pFault);
                    }
                    if (dead) {
                        return badArgument(pMod, pWhere, "actor");  // as follow: a view never starts on a dead actor
                    }
                    pView->fovY = pCamera->fov_y;
                    pView->staged = false;
                    if (pCamera->rig == LUMA_DRAW_VIEW_RIG_FIXED) {
                        (void)lookAt(pView->view, Vec3f(pCamera->eye[0], pCamera->eye[1], pCamera->eye[2]),
                                     Vec3f(pCamera->at[0], pCamera->at[1], pCamera->at[2]),
                                     Vec3f(pCamera->up[0], pCamera->up[1], pCamera->up[2]));  // checked in rigFault
                        pView->follow = nullptr;
                        pView->nearZ = 0.0f;
                        pView->hasCamera = true;
                        return LUMA_OK;
                    }
                    pView->follow = static_cast< LiveActor* >(pCamera->actor);
                    pView->rig = static_cast< u32 >(pCamera->rig);
                    pView->offset = Vec3f(pCamera->offset[0], pCamera->offset[1], pCamera->offset[2]);
                    memcpy(pView->joint, pCamera->joint, sizeof(pView->joint));  // NUL inside, checked
                    pView->nearZ = pCamera->rig == LUMA_DRAW_VIEW_RIG_JOINT ? pCamera->near_z : 0.0f;
                    (void)followNow(*pView);
                    return LUMA_OK;
                }

                int32_t svcEyeOf(const LumaMod* pMod, const LumaDrawViewCamera* pCameraGiven, LumaDrawViewEye* pOut) {
                    const char* const pWhere = "draw.view.eye_of";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                    LumaDrawViewCamera pCameraCopy;
                    const LumaDrawViewCamera* const pCamera = pCameraGiven != nullptr ? &pCameraCopy : nullptr;
                    if (pCameraGiven != nullptr && sKernel->copy_in(pMod, &pCameraCopy, pCameraGiven, sizeof(pCameraCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "camera");
                    }
                    bool dead = false;
                    if (const char* const pFault = rigFault(pCamera, &dead); pFault != nullptr) {
                        return badArgument(pMod, pWhere, pFault);
                    }
                    if (dead) {
                        return LUMA_E_STATE;
                    }
                    Vec3f eye, at, up;
                    if (pCamera->rig == LUMA_DRAW_VIEW_RIG_FIXED) {
                        eye.set(pCamera->eye[0], pCamera->eye[1], pCamera->eye[2]);
                        at.set(pCamera->at[0], pCamera->at[1], pCamera->at[2]);
                        up.set(pCamera->up[0], pCamera->up[1], pCamera->up[2]);
                    } else {
                        (void)actorEye(static_cast< LiveActor* >(pCamera->actor), static_cast< u32 >(pCamera->rig),
                                       Vec3f(pCamera->offset[0], pCamera->offset[1], pCamera->offset[2]), pCamera->joint, &eye,
                                       &at, &up);  // the joint checked in rigFault
                    }
                    const LumaDrawViewEye answer = {{eye.x, eye.y, eye.z}, {at.x, at.y, at.z}, {up.x, up.y, up.z}, pCamera->fov_y};
                    (void)luma_value_out(sKernel, pMod, pOut, answer);
                    return LUMA_OK;
                }

                int32_t svcTexture(const LumaMod* pMod, LumaDrawViewRegion view, LumaDrawTexture* pOut) {
                    const char* const pWhere = "draw.view.texture";
                    View* pView = nullptr;
                    if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                        return status;
                    }
                    if (luma_value_out(sKernel, pMod, pOut, pView->texture) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "out");
                    }
                    return LUMA_OK;
                }

                int32_t svcSetOn(const LumaMod* pMod, LumaDrawViewRegion view, int32_t on) {
                    View* pView = nullptr;
                    if (const s32 status = enterView(pMod, "draw.view.set_on", view, &pView); status != LUMA_OK) {
                        return status;
                    }
                    pView->on = on != 0;
                    return LUMA_OK;
                }

                int32_t svcRelease(const LumaMod* pMod, LumaDrawViewRegion view) {
                    View* pView = nullptr;
                    if (const s32 status = enterView(pMod, "draw.view.release", view, &pView); status != LUMA_OK) {
                        return status;
                    }
                    end(*pView, "released");
                    return LUMA_OK;
                }

                CameraContext* cameraContext() {
                    return MR::isExistSceneObj(SceneObj_CameraContext)
                               ? MR::getSceneObj< CameraContext >(SceneObj_CameraContext)
                               : nullptr;
                }

                // The main camera given back: the game's last view, field of view and near plane, in the same scene's
                // context.
                void mainGiveBack() {
                    if (sCuts.givenBack()) {
                        MotionSignal::cameraCut();  // the game's own view again: nothing blends from the mod's
                    }
                    CameraContext* const pContext = cameraContext();
                    if (pContext != nullptr && pContext == sGameContext) {
                        MR::setCameraViewMtx(sGameView);
                        pContext->setFovy(sGameFov);
                        pContext->setNearZ(sGameNear);
                    }
                    sMainMod = nullptr;
                    sGameContext = nullptr;
                    sMainApplied = false;
                    sMainOnRig = false;
                    sMainNear = 0.0f;
                }

                // The main rig's camera now into sMainView: false once its actor is dead or has left the game (the
                // game's camera then). A joint the model lost (a changed model) or an eye straight along its up keeps
                // the last view.
                bool mainRigNow() {
                    Vec3f eye, at, up;
                    if (sMainRig.rig == LUMA_DRAW_VIEW_RIG_FIXED) {
                        eye.set(sMainRig.eye[0], sMainRig.eye[1], sMainRig.eye[2]);
                        at.set(sMainRig.at[0], sMainRig.at[1], sMainRig.at[2]);
                        up.set(sMainRig.up[0], sMainRig.up[1], sMainRig.up[2]);
                    } else {
                        const LiveActor* const pActor = static_cast< const LiveActor* >(sMainRig.actor);
                        if (pActor == nullptr || MR::isDead(pActor)) {
                            return false;
                        }
                        if (!actorEye(pActor, static_cast< u32 >(sMainRig.rig),
                                      Vec3f(sMainRig.offset[0], sMainRig.offset[1], sMainRig.offset[2]), sMainRig.joint, &eye,
                                      &at, &up)) {
                            return true;
                        }
                    }
                    f32 lx = at.x - eye.x, ly = at.y - eye.y, lz = at.z - eye.z;
                    const f32 reach = __builtin_sqrtf(lx * lx + ly * ly + lz * lz);  // the eye to the point looked at
                    if (sMainHasLook) {
                        lx = sMainLook.x;
                        ly = sMainLook.y;
                        lz = sMainLook.z;
                        up.set(sMainUp.x, sMainUp.y, sMainUp.z);
                    }
                    const f32 length = __builtin_sqrtf(lx * lx + ly * ly + lz * lz);
                    if (!(length > 1e-6f)) {
                        return true;
                    }
                    lx /= length;
                    ly /= length;
                    lz /= length;
                    eye.set(eye.x + lx * sMainAhead, eye.y + ly * sMainAhead, eye.z + lz * sMainAhead);
                    Mtx camera;
                    if (lookAt(camera, eye, Vec3f(eye.x + lx * 100.0f, eye.y + ly * 100.0f, eye.z + lz * 100.0f), up)) {
                        sMainView.setInline(camera);
                        // The rig's point when the rig looks (unturned, not moved ahead); else as far along the look.
                        sMainAt.set(eye.x + lx * reach, eye.y + ly * reach, eye.z + lz * reach);
                    }
                    return true;
                }

                // The held main camera into the scene's context: its view, field of view and near plane (the game's
                // own when the mod gives none), the game's own taken first from whatever it changed since the last set.
                void mainApply() {
                    CameraContext* const pContext = cameraContext();
                    if (pContext == nullptr) {
                        return;
                    }
                    if (sMainOnRig && !mainRigNow()) {
                        mainGiveBack();  // the rig's actor died or left the game: the game's camera, as on null
                        return;
                    }
                    const bool fresh = pContext != sGameContext;
                    const Pos3f& rNow = MR::getCameraViewMtx();
                    if (fresh || memcmp(&rNow, &sApplied, sizeof(Pos3f)) != 0) {
                        sGameView.set(rNow);  // the game moved its camera since: that is its own now
                        sGameZdir = MR::getCamZdir();
                        sGamePos = MR::getCamPos();
                    }
                    if (fresh) {
                        (void)sCuts.asked(sMainMod);  // a new scene's context: the held view there is a cut
                    }
                    if (fresh || pContext->mFovy != sAppliedFov) {
                        sGameFov = pContext->mFovy;
                    }
                    if (fresh || pContext->mNearZ != sAppliedNear) {
                        sGameNear = pContext->mNearZ;  // the game's own (its first-person camera sets one)
                    }
                    sGameContext = pContext;
                    MR::setCameraViewMtx(sMainView);
                    pContext->setFovy(sMainFov);
                    pContext->setNearZ(sMainNear > 0.0f ? sMainNear : sGameNear);
                    sApplied.set(sMainView);
                    sAppliedFov = pContext->mFovy;
                    sAppliedNear = pContext->mNearZ;
                    sMainApplied = true;
                    if (sCuts.shownNow()) {
                        MotionSignal::cameraCut();  // nothing blends into this view
                    }
                }

                int32_t svcMainEye(const LumaMod* pMod, const LumaDrawViewEye* pEyeGiven) {
                    const char* const pWhere = "draw.view.main_eye";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    LumaDrawViewEye pEyeCopy;
                    const LumaDrawViewEye* const pEye = pEyeGiven != nullptr ? &pEyeCopy : nullptr;
                    if (pEyeGiven != nullptr && sKernel->copy_in(pMod, &pEyeCopy, pEyeGiven, sizeof(pEyeCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "eye");
                    }
                    if (pEye == nullptr) {
                        if (sMainMod == pMod) {
                            mainGiveBack();
                        }
                        return LUMA_OK;
                    }
                    if (!finiteArray(pEye->eye) || !finiteArray(pEye->at) || !finiteArray(pEye->up)) {
                        return badArgument(pMod, pWhere, !finiteArray(pEye->eye) ? "eye" : !finiteArray(pEye->at) ? "at" : "up");
                    }
                    if (!fovOk(pEye->fov_y)) {
                        return badArgument(pMod, pWhere, "fov_y");
                    }
                    Mtx camera;
                    if (!lookAt(camera, Vec3f(pEye->eye[0], pEye->eye[1], pEye->eye[2]), Vec3f(pEye->at[0], pEye->at[1], pEye->at[2]),
                                Vec3f(pEye->up[0], pEye->up[1], pEye->up[2]))) {
                        return badArgument(pMod, pWhere, "up");
                    }
                    sMainView.setInline(camera);
                    sMainAt.set(pEye->at[0], pEye->at[1], pEye->at[2]);
                    sMainFov = pEye->fov_y;
                    sCuts.held(pMod);
                    sMainMod = pMod;
                    sMainOnRig = false;
                    sMainNear = 0.0f;
                    return LUMA_OK;
                }

                f32 length3(const float* pValues) {
                    return __builtin_sqrtf(pValues[0] * pValues[0] + pValues[1] * pValues[1] + pValues[2] * pValues[2]);
                }

                int32_t svcMainRig(const LumaMod* pMod, const LumaDrawViewCamera* pCameraGiven, const LumaDrawViewLook* pLookGiven) {
                    const char* const pWhere = "draw.view.main_rig";
                    if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                        return status;
                    }
                    LumaDrawViewCamera pCameraCopy;
                    const LumaDrawViewCamera* const pCamera = pCameraGiven != nullptr ? &pCameraCopy : nullptr;
                    if (pCameraGiven != nullptr && sKernel->copy_in(pMod, &pCameraCopy, pCameraGiven, sizeof(pCameraCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "camera");
                    }
                    LumaDrawViewLook pLookCopy;
                    const LumaDrawViewLook* const pLook = pLookGiven != nullptr ? &pLookCopy : nullptr;
                    if (pLookGiven != nullptr && sKernel->copy_in(pMod, &pLookCopy, pLookGiven, sizeof(pLookCopy)) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "look");
                    }
                    if (pCamera == nullptr) {
                        if (sMainMod == pMod) {
                            mainGiveBack();
                        }
                        return LUMA_OK;
                    }
                    bool dead = false;
                    if (const char* const pFault = rigFault(pCamera, &dead); pFault != nullptr) {
                        return badArgument(pMod, pWhere, pFault);
                    }
                    if (dead) {
                        return badArgument(pMod, pWhere, "actor");  // as rig: a main camera never starts on a dead actor
                    }
                    if (pLook != nullptr) {
                        if (!finiteArray(pLook->look) || !(length3(pLook->look) > 1e-6f)) {
                            return badArgument(pMod, pWhere, "look");
                        }
                        if (!finiteArray(pLook->up) || !(length3(pLook->up) > 1e-6f)) {
                            return badArgument(pMod, pWhere, "up");
                        }
                        Mtx along;
                        if (!lookAt(along, Vec3f(0.0f, 0.0f, 0.0f), Vec3f(pLook->look[0], pLook->look[1], pLook->look[2]),
                                    Vec3f(pLook->up[0], pLook->up[1], pLook->up[2]))) {
                            return badArgument(pMod, pWhere, "up");  // along the look
                        }
                        if (!finite(pLook->ahead) || pLook->ahead < 0.0f || pLook->ahead > LUMA_DRAW_VIEW_AHEAD_MOST) {
                            return badArgument(pMod, pWhere, "ahead");
                        }
                    }
                    sMainRig = *pCamera;  // the joint's name ends inside its bytes (rigFault)
                    sMainHasLook = pLook != nullptr;
                    if (sMainHasLook) {
                        sMainLook.set(pLook->look[0], pLook->look[1], pLook->look[2]);
                        sMainUp.set(pLook->up[0], pLook->up[1], pLook->up[2]);
                    }
                    sMainAhead = sMainHasLook ? pLook->ahead : 0.0f;
                    sMainFov = pCamera->fov_y;
                    sMainNear = pCamera->rig == LUMA_DRAW_VIEW_RIG_JOINT ? pCamera->near_z : 0.0f;
                    sMainOnRig = true;
                    sCuts.held(pMod);
                    sMainMod = pMod;
                    (void)mainRigNow();  // the view from the poses now; worked out again at each apply
                    return LUMA_OK;
                }

                int32_t svcMainCut(const LumaMod* pMod) {
                    if (const s32 status = enter(pMod, "draw.view.main_cut"); status != LUMA_OK) {
                        return status;
                    }
                    return sCuts.asked(pMod) ? LUMA_OK : LUMA_E_STATE;
                }

                const LumaDrawViewService cTable = {
                    {sizeof(LumaDrawViewService), LUMA_DRAW_VIEW_MAJOR, LUMA_DRAW_VIEW_MINOR},
                    svcCreate,
                    svcCamera,
                    svcFollow,
                    svcTexture,
                    svcSetOn,
                    svcRelease,
                    svcRig,
                    svcEyeOf,
                    svcMainEye,
                    svcMainRig,
                    svcMainCut,
                    svcStage,
                };

                // ---- The provider ----

                void modGone(void* pUser, const LumaMod* pMod) {
                    (void)pUser;
                    if (sMainMod == pMod) {
                        mainGiveBack();
                    }
                    for (u32 i = 0; i < sHigh; i++) {
                        if (sViews[i].handle != 0 && sViews[i].mod == pMod) {
                            end(sViews[i], "mod");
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
                    LUMA_DRAW_VIEW_NAME,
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

            void mainCamera() {
                if (sMainMod != nullptr) {
                    mainApply();
                }
            }

            void mainCameraBeforeGame() {
                if (sMainMod == nullptr) {
                    return;
                }
                sMainApplied = false;  // the game's camera works on its own watch point too
                CameraContext* const pContext = cameraContext();
                if (pContext == nullptr || pContext != sGameContext) {
                    return;
                }
                // What is still the main camera's goes back to the game's own; what the game changed since stays.
                if (memcmp(&MR::getCameraViewMtx(), &sApplied, sizeof(Pos3f)) == 0) {
                    MR::setCameraViewMtx(sGameView);
                }
                if (pContext->mFovy == sAppliedFov) {
                    pContext->setFovy(sGameFov);
                }
                if (pContext->mNearZ == sAppliedNear) {
                    pContext->setNearZ(sGameNear);
                }
            }

            void mainCameraAfterGame() {
                if (sMainMod != nullptr) {
                    mainApply();
                }
            }

            const Vec3f* mainWatchPos() {
                return sMainApplied && sMainMod != nullptr ? &sMainAt : nullptr;
            }

            bool gameCamera(Vec3f* pZdir, Vec3f* pPos) {
                if (sMainMod == nullptr || !sCuts.shown() || cameraContext() != sGameContext) {
                    return false;
                }
                *pZdir = sGameZdir;
                *pPos = sGamePos;
                return true;
            }

            u32 mainCuts() {
                return sCuts.count();
            }

            void render() {
                if (sLive == 0) {
                    return;
                }
                const bool facts = luma::modlog::facts();
                for (u32 i = 0; i < sHigh; i++) {
                    View& rView = sViews[i];
                    if (rView.handle == 0) {
                        continue;
                    }
                    if (rView.follow != nullptr) {
                        (void)followNow(rView);
                    }
                    GameTexture* const pTarget = luma::draw::targetOf(rView.mod, rView.texture);
                    const bool drawn = rView.on && (rView.hasCamera || rView.staged) && pTarget != nullptr && sKernel->mod_live(rView.mod) != 0;
                    if (drawn && rView.staged) {
                        drawStaged(rView, pTarget);
                        rView.drawn++;
                        rView.black = true;
                    } else if (drawn) {
                        drawView(rView, pTarget);
                        rView.drawn++;
                        rView.black = true;
                    } else if (!rView.black && pTarget != nullptr && sKernel->mod_live(rView.mod) != 0) {
                        blackOut(rView, pTarget);
                    }
                    if (facts && rView.facts < kFactFrames) {
                        rView.facts++;
                        viewFact(rView, drawn);
                    }
                }
            }

            void released(const void* pStart, const void* pEnd) {
                // The main rig's actor gone with its memory: the next apply gives the game its camera back.
                if (sMainOnRig && sMainRig.actor != nullptr && inRange(sMainRig.actor, pStart, pEnd)) {
                    sMainRig.actor = nullptr;
                }
                if (sLive == 0) {
                    return;
                }
                for (u32 i = 0; i < sHigh; i++) {
                    if (sViews[i].handle != 0 && sViews[i].follow != nullptr && inRange(sViews[i].follow, pStart, pEnd)) {
                        sViews[i].follow = nullptr;
                    }
                }
            }

            const char* rigFaultOf(const LumaDrawViewCamera* pCamera, bool* pDead) {
                return rigFault(pCamera, pDead);
            }

            bool rigEye(const LumaDrawViewCamera& rCamera, LumaDrawViewEye* pOut) {
                Vec3f eye, at, up;
                if (rCamera.rig == LUMA_DRAW_VIEW_RIG_FIXED) {
                    eye.set(rCamera.eye[0], rCamera.eye[1], rCamera.eye[2]);
                    at.set(rCamera.at[0], rCamera.at[1], rCamera.at[2]);
                    up.set(rCamera.up[0], rCamera.up[1], rCamera.up[2]);
                } else {
                    const LiveActor* const pActor = static_cast< const LiveActor* >(rCamera.actor);
                    if (pActor == nullptr || MR::isDead(pActor) ||
                        !actorEye(pActor, static_cast< u32 >(rCamera.rig),
                                  Vec3f(rCamera.offset[0], rCamera.offset[1], rCamera.offset[2]), rCamera.joint, &eye, &at, &up)) {
                        return false;
                    }
                }
                *pOut = {{eye.x, eye.y, eye.z}, {at.x, at.y, at.z}, {up.x, up.y, up.z}, rCamera.fov_y};
                return true;
            }

            bool lookView(Mtx out, const LumaDrawViewEye& rEye) {
                return lookAt(out, Vec3f(rEye.eye[0], rEye.eye[1], rEye.eye[2]), Vec3f(rEye.at[0], rEye.at[1], rEye.at[2]),
                              Vec3f(rEye.up[0], rEye.up[1], rEye.up[2]));
            }

            const LumaServiceProvider* provider() {
                return &cProvider;
            }
        }  // namespace view
    }  // namespace draw
}  // namespace luma

namespace MR {
    u32 checkRigJointEye() {
        MarioActor* const pMario = MR::isExistSceneObj(SceneObj_MarioHolder) ? MarioAccess::getPlayerActor() : nullptr;
        if (pMario == nullptr || !MR::isExistJoint(pMario, "Face0")) {
            return 0xffffffffu;
        }
        const Mtx34f scaleBefore = pMario->mBaseScaleMtx;
        const Vec3f lookBefore = pMario->mMario->mLookOfs;
        // A squash and a look offset, as a crushing or a step down gives him.
        pMario->mBaseScaleMtx.mMtx[0][0] *= 1.3f;
        pMario->mBaseScaleMtx.mMtx[1][1] *= 0.6f;
        pMario->mBaseScaleMtx.mMtx[2][2] *= 1.3f;
        pMario->mMario->mLookOfs.set(0.0f, -25.0f, 10.0f);
        Vec3f eye, at, up;
        const Vec3f none(0.0f, 0.0f, 0.0f);
        const bool found = luma::draw::view::actorEye(pMario, LUMA_DRAW_VIEW_RIG_JOINT, none, "Face0", &eye, &at, &up);
        Vec3f drawn;
        pMario->getRealPos("Face0", &drawn);
        pMario->mBaseScaleMtx = scaleBefore;
        pMario->mMario->mLookOfs = lookBefore;
        const Vec3f apart(eye.x - drawn.x, eye.y - drawn.y, eye.z - drawn.z);
        const f32 off = found ? apart.length() : 1.0e6f;
        nebula_log("rig joint eye: %.3f from the drawn head\n", off);
        return static_cast< u32 >(off * 1000.0f + 0.5f);
    }
}  // namespace MR
