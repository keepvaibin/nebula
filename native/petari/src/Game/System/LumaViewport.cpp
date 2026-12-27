#include "Game/System/LumaViewport.hpp"

#include "Game/Camera/CameraContext.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/MirrorCamera.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/System/LumaDrawView.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaXr.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"

#include <luma_modlog.h>
#include <string.h>
#include <luma_services.h>
#include <luma_viewport.h>
#include <nebula_format.h>
#include <nebula_math.h>

// The viewport service (luma_viewport.h). Game thread throughout.
//
// The screen split is drawn whole: each view is the scene as GameScene draws it, under the view's camera in the scene's
// camera context (so the game's own code places particles, shadows, lights and effects for it) with the view's shape in
// the projection, over the whole frame; the frame is then copied and, once every view is drawn, the copies are drawn into
// the views' rects. So every screen effect works in a view as it does alone, and no renderer draws a part of a frame.
//
// No cost with no view: on() is one load.

namespace luma {
    namespace viewport {
        namespace {
            // Camera_Stereo: a headset's eye (svc.xr), in slot 0 the left and slot 1 the right; no viewport call takes it.
            enum CameraKind { Camera_Game, Camera_Eye, Camera_Rig, Camera_Stereo };

            struct View {
                LumaHandle handle;  // 0: free
                LumaViewportRect rect;
                u32 kind;
                LumaDrawViewEye eye;  // the camera in use (Camera_Eye; Camera_Rig: the rig's last)
                LumaDrawViewCamera rig;
                GameTexture* picture;  // the frame as drawn for this view; made at its first frame
                u32 drawn;
            };

            const LumaServiceKernel* sKernel = nullptr;
            View sViews[LUMA_VIEWPORTS_MOST];
            u32 sCount = 0;
            const LumaMod* sMod = nullptr;  // whose views
            LumaHandle sHud = 0;            // the view the game's HUD is drawn in; 0: the whole screen
            LumaHandle sCurrent = 0;        // the view being drawn
            LumaHandle sNext = 0;
            bool sStereo = false;                  // the two views are a headset's eyes
            GameTexture* sShown[2] = {};           // each eye's picture with the 2D over it
            s32 sEyeNow = -1;                      // the eye whose 2D is being drawn

            s32 refuse(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg, s32 status) {
                const char* args[2] = {pArg, nullptr};
                sKernel->report(pMod, pWhere, code, args, pArg != nullptr ? 1u : 0u);
                return status;
            }

            s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pWhat) {
                return refuse(pMod, pWhere, 101u, pWhat, LUMA_E_ARGUMENT);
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
                    return refuse(pMod, pWhere, 100u, nullptr, LUMA_E_THREAD);
                }
                return LUMA_OK;
            }

            s32 enterView(const LumaMod* pMod, const char* pWhere, LumaHandle handle, View** ppView) {
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                for (u32 i = 0; i < LUMA_VIEWPORTS_MOST; i++) {
                    if (handle != 0 && sViews[i].handle == handle && sMod == pMod && !sStereo) {
                        *ppView = &sViews[i];
                        return LUMA_OK;
                    }
                }
                return refuse(pMod, pWhere, 102u, nullptr, LUMA_E_HANDLE);
            }

            bool finite(f32 value) {
                return value == value && value - value == 0.0f;
            }

            bool finite3(const float* pValues) {
                return finite(pValues[0]) && finite(pValues[1]) && finite(pValues[2]);
            }

            bool goodRect(const LumaViewportRect& r) {
                const f32 slack = 1.0001f;  // thirds add up to a hair over 1
                return finite(r.x) && finite(r.y) && finite(r.w) && finite(r.h) && r.x >= 0.0f && r.y >= 0.0f &&
                       r.w >= LUMA_VIEWPORT_SIDE_LEAST && r.h >= LUMA_VIEWPORT_SIDE_LEAST && r.x + r.w <= slack &&
                       r.y + r.h <= slack;
            }

            f32 aspectOf(const LumaViewportRect& r) {
                return MR::getScreenAspect() * r.w / r.h;
            }

            CameraContext* cameraContext() {
                return MR::isExistSceneObj(SceneObj_CameraContext) ? MR::getSceneObj< CameraContext >(SceneObj_CameraContext)
                                                                  : nullptr;
            }

            // A rig's camera as its actor stands now; without it (dead, gone, no such joint) the last stays.
            void follow(View& rView) {
                if (rView.kind != Camera_Rig) {
                    return;
                }
                LumaDrawViewEye now;
                if (luma::draw::view::rigEye(rView.rig, &now)) {
                    rView.eye = now;
                }
            }

            void end(View& rView) {
                if (rView.handle == sHud) {
                    sHud = 0;
                }
                delete rView.picture;
                rView = View();
                sCount--;
                if (sCount == 0) {
                    sMod = nullptr;
                    MotionSignal::cameraCut();  // the whole screen again: nothing blends from a view
                }
            }

            void fact(const View& rView, u32 slot) {
                char key[32];
                nebula_snprintf(key, sizeof(key), "viewport.%u", slot);
                char json[160];
                nebula_snprintf(json, sizeof(json), "{\"views\":%u,\"camera\":%u,\"aspect\":%u,\"drawn\":%u,\"hud\":%u}",
                                sCount, rView.kind, static_cast< u32 >(aspectOf(rView.rect) * 1000.0f + 0.5f), rView.drawn,
                                rView.handle == sHud ? 1u : 0u);
                luma::modlog::fact(key, json);
            }

            // The frame cleared to black and the far depth under the whole picture's view, as a frame starts.
            void clearFrame() {
                Mtx44 projection;
                NebulaMtxOrtho(projection, 0.0f, NebulaFrameClock::cScreenLines, 0.0f, MR::getScreenWidth(), 0.0f, 1.0f);
                Frame::View view = Frame::View::whole();
                view.orthographic(projection);
                Frame::useView(view);
                Frame::clearFrame(0x000000FFu, NEBULA_CLEAR_COLOR | NEBULA_CLEAR_DEPTH | NEBULA_CLEAR_STENCIL);
            }

            // ---- Calls ----

            s32 copyRect(const LumaMod* pMod, const char* pWhere, const LumaViewportRect* pGiven, LumaViewportRect* pOut) {
                if (pGiven == nullptr || sKernel->copy_in(pMod, pOut, pGiven, sizeof(*pOut)) != LUMA_OK || !goodRect(*pOut)) {
                    return badArgument(pMod, pWhere, "rect");
                }
                return LUMA_OK;
            }

            int32_t svcAdd(const LumaMod* pMod, const LumaViewportRect* pRect, LumaViewportRegion* pOut) {
                const char* const pWhere = "viewport.add";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                LumaViewportRect rect;
                if (const s32 status = copyRect(pMod, pWhere, pRect, &rect); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (sStereo || (sCount != 0 && sMod != pMod)) {
                    return LUMA_E_STATE;  // one mod splits the screen at a time, and a headset's eyes are the screen's
                }
                for (u32 i = 0; i < LUMA_VIEWPORTS_MOST; i++) {
                    if (sViews[i].handle == 0) {
                        sViews[i] = View();
                        sViews[i].handle = ++sNext;
                        sViews[i].rect = rect;
                        sMod = pMod;
                        sCount++;
                        (void)luma_value_out(sKernel, pMod, pOut, sViews[i].handle);
                        return LUMA_OK;
                    }
                }
                char most[8];
                nebula_snprintf(most, sizeof(most), "%u", LUMA_VIEWPORTS_MOST);
                return refuse(pMod, pWhere, 104u, most, LUMA_E_LIMIT);
            }

            int32_t svcSetRect(const LumaMod* pMod, LumaViewportRegion view, const LumaViewportRect* pRect) {
                const char* const pWhere = "viewport.set_rect";
                View* pView = nullptr;
                if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                    return status;
                }
                LumaViewportRect rect;
                if (const s32 status = copyRect(pMod, pWhere, pRect, &rect); status != LUMA_OK) {
                    return status;
                }
                pView->rect = rect;
                return LUMA_OK;
            }

            int32_t svcSetEye(const LumaMod* pMod, LumaViewportRegion view, const LumaDrawViewEye* pGiven) {
                const char* const pWhere = "viewport.set_eye";
                View* pView = nullptr;
                if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                    return status;
                }
                LumaDrawViewEye eye;
                if (pGiven == nullptr || sKernel->copy_in(pMod, &eye, pGiven, sizeof(eye)) != LUMA_OK || !finite3(eye.eye) || !finite3(eye.at) ||
                    !finite3(eye.up)) {
                    return badArgument(pMod, pWhere, "eye");
                }
                if (!finite(eye.fov_y) || !(eye.fov_y > LUMA_DRAW_VIEW_FOV_LEAST && eye.fov_y < LUMA_DRAW_VIEW_FOV_MOST)) {
                    return badArgument(pMod, pWhere, "fov_y");
                }
                Mtx look;
                if (!luma::draw::view::lookView(look, eye)) {
                    return badArgument(pMod, pWhere, "up");
                }
                pView->eye = eye;
                pView->kind = Camera_Eye;
                return LUMA_OK;
            }

            int32_t svcSetRig(const LumaMod* pMod, LumaViewportRegion view, const LumaDrawViewCamera* pGiven) {
                const char* const pWhere = "viewport.set_rig";
                View* pView = nullptr;
                if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                    return status;
                }
                LumaDrawViewCamera camera;
                if (pGiven == nullptr || sKernel->copy_in(pMod, &camera, pGiven, sizeof(camera)) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "camera");
                }
                bool dead = false;
                if (const char* const pFault = luma::draw::view::rigFaultOf(&camera, &dead); pFault != nullptr) {
                    return badArgument(pMod, pWhere, pFault);
                }
                LumaDrawViewEye now;
                if (dead || !luma::draw::view::rigEye(camera, &now)) {
                    return badArgument(pMod, pWhere, "actor");
                }
                Mtx look;
                if (!luma::draw::view::lookView(look, now)) {
                    return badArgument(pMod, pWhere, "up");
                }
                pView->rig = camera;
                pView->eye = now;
                pView->kind = Camera_Rig;
                return LUMA_OK;
            }

            int32_t svcGameCamera(const LumaMod* pMod, LumaViewportRegion view) {
                View* pView = nullptr;
                if (const s32 status = enterView(pMod, "viewport.game_camera", view, &pView); status != LUMA_OK) {
                    return status;
                }
                pView->kind = Camera_Game;
                return LUMA_OK;
            }

            int32_t svcSetHud(const LumaMod* pMod, LumaViewportRegion view, int32_t on) {
                View* pView = nullptr;
                if (const s32 status = enterView(pMod, "viewport.set_hud", view, &pView); status != LUMA_OK) {
                    return status;
                }
                if (on != 0) {
                    sHud = view;
                } else if (sHud == view) {
                    sHud = 0;
                }
                return LUMA_OK;
            }

            int32_t svcArea(const LumaMod* pMod, LumaViewportRegion view, LumaViewportArea* pOut) {
                const char* const pWhere = "viewport.area";
                View* pView = nullptr;
                if (const s32 status = enterView(pMod, pWhere, view, &pView); status != LUMA_OK) {
                    return status;
                }
                const f32 across = static_cast< f32 >(MR::getScreenWidth());
                const f32 down = static_cast< f32 >(NebulaFrameClock::cScreenLines);
                const LumaViewportArea area = {pView->rect.x * across, pView->rect.y * down, pView->rect.w * across,
                                           pView->rect.h * down};
                if (luma_value_out(sKernel, pMod, pOut, area) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            int32_t svcCurrent(const LumaMod* pMod, LumaViewportRegion* pOut) {
                const char* const pWhere = "viewport.current";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                const LumaHandle current = sMod == pMod ? sCurrent : 0;
                if (luma_value_out(sKernel, pMod, pOut, current) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return current != 0 ? LUMA_OK : LUMA_E_ABSENT;
            }

            int32_t svcRemove(const LumaMod* pMod, LumaViewportRegion view) {
                View* pView = nullptr;
                if (const s32 status = enterView(pMod, "viewport.remove", view, &pView); status != LUMA_OK) {
                    return status;
                }
                end(*pView);
                return LUMA_OK;
            }

            const LumaViewportService cTable = {
                {sizeof(LumaViewportService), LUMA_VIEWPORT_MAJOR, LUMA_VIEWPORT_MINOR},
                svcAdd,
                svcSetRect,
                svcSetEye,
                svcSetRig,
                svcGameCamera,
                svcSetHud,
                svcArea,
                svcCurrent,
                svcRemove,
            };

            void modGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                if (sMod != pMod || sStereo) {
                    return;  // the eyes go with xr's session
                }
                for (u32 i = 0; i < LUMA_VIEWPORTS_MOST; i++) {
                    if (sViews[i].handle != 0) {
                        end(sViews[i]);
                    }
                }
            }

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_VIEWPORT_NAME,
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

            // One view's scene, the whole frame, under its camera; the frame then kept in the view's picture.
            void drawView(View& rView, CameraContext* pContext, const Pos3f& rGameView, f32 gameFov, f32 gameNear,
                          void (*pDraw)(const void*), const void* pScene) {
                follow(rView);
                pContext->setViewMtx(rGameView);
                pContext->mFovy = gameFov;
                pContext->mNearZ = gameNear;
                Mtx camera;
                const bool eyes = rView.kind == Camera_Stereo;
                const bool own = eyes || (rView.kind != Camera_Game && luma::draw::view::lookView(camera, rView.eye));
                f32 aspect = aspectOf(rView.rect);
                if (eyes) {
                    luma::xr::Lens lens;
                    luma::xr::lens(static_cast< u32 >(&rView - sViews), rGameView, &lens);
                    pContext->setViewMtx(lens.view);
                    memcpy(camera, lens.view.mMtx, sizeof(camera));
                    pContext->mFovy = lens.fovY;
                    aspect = lens.aspect;
                    CameraContext::sViewShiftX = lens.shiftX;
                    CameraContext::sViewShiftY = lens.shiftY;
                } else if (own) {
                    Pos3f view;
                    view.setInline(camera);
                    pContext->setViewMtx(view);
                    pContext->mFovy = rView.eye.fov_y;
                    if (rView.kind == Camera_Rig && rView.rig.rig == LUMA_DRAW_VIEW_RIG_JOINT) {
                        pContext->mNearZ = rView.rig.near_z;
                    }
                }
                CameraContext::sViewAspect = aspect;
                pContext->updateProjectionMtx();
                if (MR::isExistMirrorCamera()) {
                    MR::getMirrorCamera()->movement();  // the mirror from this view's camera
                }
                // Every pose drawn takes a block under this camera (Model::poseBlock): the poses' own views are the
                // game camera's, taken when they were calculated.
                ModelSys::mViewOverride = own ? camera : nullptr;
                ModelSys::mViewOverrideRole = NEBULA_CAMERA_SCENE;
                sCurrent = rView.handle;
                pDraw(pScene);
                sCurrent = 0;
                ModelSys::mViewOverride = nullptr;
                ModelSys::mViewOverrideRole = NEBULA_CAMERA_OTHER;
                if (rView.picture == nullptr) {
                    rView.picture = GameTexture::createTarget(1.0f, 1.0f);
                    rView.picture->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
                }
                CameraContext::sViewShiftX = 0.0f;
                CameraContext::sViewShiftY = 0.0f;
                Frame::copyFrame(rView.picture->image(), false);
                rView.drawn++;
            }
        }  // namespace

        bool on() {
            return sCount != 0;
        }

        bool openStereo(const LumaMod* pMod) {
            if (sCount != 0) {
                return false;
            }
            const LumaViewportRect halves[2] = {{0.0f, 0.0f, 0.5f, 1.0f}, {0.5f, 0.0f, 0.5f, 1.0f}};
            for (u32 i = 0; i < 2; i++) {
                sViews[i] = View();
                sViews[i].handle = ++sNext;
                sViews[i].rect = halves[i];
                sViews[i].kind = Camera_Stereo;
                sCount++;
            }
            sMod = pMod;
            sStereo = true;
            return true;
        }

        void closeStereo() {
            if (!sStereo) {
                return;
            }
            sStereo = false;
            for (u32 i = 0; i < 2; i++) {
                delete sShown[i];
                sShown[i] = nullptr;
                end(sViews[i]);
            }
        }

        bool stereo() {
            return sStereo;
        }

        void stereoCompose(void (*pLayer)(const void*), const void* pScene) {
            for (u32 i = 0; i < 2; i++) {
                const View& rView = sViews[i];
                if (rView.picture == nullptr) {
                    continue;
                }
                clearFrame();
                MR::setDefaultViewportAndScissor();
                ImageEffectLocalUtil::setupDrawTexture();
                ImageEffectLocalUtil::drawTexture(rView.picture, 255, static_cast< ImageEffectLocalUtil::ETexDrawType >(0));
                sEyeNow = static_cast< s32 >(i);
                pLayer(pScene);
                sEyeNow = -1;
                luma::xr::vignette();
                if (sShown[i] == nullptr) {
                    sShown[i] = GameTexture::createTarget(1.0f, 1.0f);
                    sShown[i]->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
                }
                Frame::copyEye(sShown[i]->image(), i, luma::xr::serial());
            }
            clearFrame();
            for (u32 i = 0; i < 2; i++) {
                if (sShown[i] == nullptr) {
                    continue;
                }
                const View& rView = sViews[i];
                MR::setDefaultViewportAndScissor();
                ImageEffectLocalUtil::setupDrawTexture();
                Frame::View place = Frame::view();
                // The eye's picture whole in its half, the screen's shape kept.
                place.viewport(rView.rect.x, 0.25f, rView.rect.w, 0.5f, 0.0f, 1.0f);
                place.scissor(rView.rect.x, 0.25f, rView.rect.w, 0.5f);
                Frame::useView(place);
                ImageEffectLocalUtil::drawTexture(sShown[i], 255, static_cast< ImageEffectLocalUtil::ETexDrawType >(0));
                if (luma::modlog::facts() && rView.drawn <= 600 && rView.drawn % 50 == 1) {
                    char key[16];
                    nebula_snprintf(key, sizeof(key), "xr.eye.%u", i);
                    char json[96];
                    nebula_snprintf(json, sizeof(json), "{\"drawn\":%u,\"serial\":%u}", rView.drawn, luma::xr::serial());
                    luma::modlog::fact(key, json);
                }
            }
            MR::setDefaultViewportAndScissor();
        }

        void render(void (*pDraw)(const void*), const void* pScene) {
            CameraContext* const pContext = cameraContext();
            if (sStereo) {
                (void)luma::xr::step();  // a lost session closes the eyes
            }
            if (pContext == nullptr || sCount == 0) {
                pDraw(pScene);
                return;
            }
            const Pos3f gameView = pContext->getViewMtx();
            const f32 gameFov = pContext->mFovy;
            const f32 gameNear = pContext->mNearZ;
            MotionSignal::cameraCut();  // the list's views are not one camera's next picture
            Frame::splitViews();
            bool first = true;
            for (u32 i = 0; i < LUMA_VIEWPORTS_MOST; i++) {
                View& rView = sViews[i];
                if (rView.handle == 0 || sKernel->mod_live(sMod) == 0) {
                    continue;
                }
                if (!first) {
                    clearFrame();  // the frame starts with a clear; so does each view after the first
                }
                first = false;
                drawView(rView, pContext, gameView, gameFov, gameNear, pDraw, pScene);
            }
            CameraContext::sViewAspect = 0.0f;
            pContext->setViewMtx(gameView);
            pContext->mFovy = gameFov;
            pContext->mNearZ = gameNear;
            pContext->updateProjectionMtx();
            MR::loadViewMtx();
            if (MR::isExistMirrorCamera()) {
                MR::getMirrorCamera()->movement();
            }

            if (sStereo) {
                return;  // stereoCompose draws the screen, from GameScene's 2D
            }
            // The views into their rects, black between them.
            clearFrame();
            for (u32 i = 0; i < LUMA_VIEWPORTS_MOST; i++) {
                const View& rView = sViews[i];
                if (rView.handle == 0 || rView.picture == nullptr) {
                    continue;
                }
                MR::setDefaultViewportAndScissor();
                ImageEffectLocalUtil::setupDrawTexture();
                Frame::View place = Frame::view();
                place.viewport(rView.rect.x, rView.rect.y, rView.rect.w, rView.rect.h, 0.0f, 1.0f);
                place.scissor(rView.rect.x, rView.rect.y, rView.rect.w, rView.rect.h);
                Frame::useView(place);
                ImageEffectLocalUtil::drawTexture(rView.picture, 255, static_cast< ImageEffectLocalUtil::ETexDrawType >(0));
                if (luma::modlog::facts() && rView.drawn <= 120) {
                    fact(rView, i);
                }
            }
            MR::setDefaultViewportAndScissor();
        }

        u32 clipViews(ClipView* pOut, u32 room) {
            u32 count = 0;
            const CameraContext* const pContext = sCount != 0 ? cameraContext() : nullptr;
            if (pContext == nullptr) {
                return 0;
            }
            for (u32 i = 0; i < LUMA_VIEWPORTS_MOST && count < room; i++) {
                View& rView = sViews[i];
                if (rView.handle == 0) {
                    continue;
                }
                follow(rView);
                ClipView& rOut = pOut[count];
                rOut.aspect = aspectOf(rView.rect);
                Mtx camera;
                if (rView.kind == Camera_Stereo) {
                    luma::xr::Lens lens;
                    luma::xr::clipLens(i, pContext->getViewMtx(), &lens);
                    rOut.view.set(lens.view);
                    rOut.fovY = lens.fovY;
                    rOut.aspect = lens.aspect;
                    rOut.place = MR::getCamPos();
                } else if (rView.kind != Camera_Game && luma::draw::view::lookView(camera, rView.eye)) {
                    rOut.view.setInline(camera);
                    rOut.fovY = rView.eye.fov_y;
                    rOut.place.set(rView.eye.eye[0], rView.eye.eye[1], rView.eye.eye[2]);
                    if (rView.kind == Camera_Rig && rView.rig.rig != LUMA_DRAW_VIEW_RIG_FIXED) {
                        rOut.place.set(rView.eye.at[0], rView.eye.at[1], rView.eye.at[2]);  // the actor's place
                    }
                } else {
                    rOut.view.set(pContext->getViewMtx());
                    rOut.fovY = pContext->mFovy;
                    rOut.place = MR::getCamPos();
                }
                count++;
            }
            return count;
        }

        bool hudWindow(f32* pX, f32* pY, f32* pW, f32* pH) {
            if (sEyeNow >= 0) {
                luma::xr::hudWindow(static_cast< u32 >(sEyeNow), pX, pY, pW, pH);
                return true;
            }
            if (sHud == 0) {
                return false;
            }
            for (u32 i = 0; i < LUMA_VIEWPORTS_MOST; i++) {
                const View& rView = sViews[i];
                if (rView.handle == sHud) {
                    // The screen's own shape inside the rect, at its middle.
                    const f32 size = rView.rect.w < rView.rect.h ? rView.rect.w : rView.rect.h;
                    *pX = rView.rect.x + (rView.rect.w - size) * 0.5f;
                    *pY = rView.rect.y + (rView.rect.h - size) * 0.5f;
                    *pW = size;
                    *pH = size;
                    return true;
                }
            }
            return false;
        }

        void released(const void* pStart, const void* pEnd) {
            luma::xr::released(pStart, pEnd);
            for (u32 i = 0; i < 2; i++) {
                if (sShown[i] >= pStart && sShown[i] < pEnd) {
                    sShown[i] = nullptr;
                }
            }
            if (sCount == 0) {
                return;
            }
            for (u32 i = 0; i < LUMA_VIEWPORTS_MOST; i++) {
                View& rView = sViews[i];
                if (rView.handle == 0) {
                    continue;
                }
                if (rView.kind == Camera_Rig && rView.rig.actor >= pStart && rView.rig.actor < pEnd) {
                    rView.kind = Camera_Eye;  // its actor's memory goes: the camera stays where it was
                }
                if (rView.picture >= pStart && rView.picture < pEnd) {
                    rView.picture = nullptr;  // made again at the next frame
                }
            }
        }

        const LumaServiceProvider* provider() {
            return &cProvider;
        }
    }  // namespace viewport
}  // namespace luma
