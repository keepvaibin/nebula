#include "Game/System/LumaXr.hpp"

#include "Game/Camera/CameraContext.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Render/RenderTexture.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/ImageEffectLocalUtil.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaViewport.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"

#include <luma_modlog.h>
#include <luma_services.h>
#include <luma_xr.h>
#include <math.h>
#include <nebula_format.h>
#include <nebula_game_api.h>

// The xr service (luma_xr.h). Game thread throughout. The eyes are two of the split screen's views (LumaViewport), so
// everything a view draws an eye draws.

namespace luma {
    namespace xr {
        namespace {
            const f32 cPi = 3.14159265358979f;

            // In the runtime's space: metres, x right, y up, z back. q is x, y, z, w.
            struct Pose {
                f32 p[3];
                f32 q[4];
            };

            const LumaServiceKernel* sKernel = nullptr;
            const LumaMod* sMod = nullptr;  // whose session; null: none
            NebulaXrSample sSample;         // the newest the host located (ready 0: none yet)
            bool sCentred = false;          // sOrigin was taken from a located head
            Pose sOrigin;                   // the head at the last recenter, turned about the up axis alone
            f32 sScale = LUMA_XR_SCALE_FIRST;
            f32 sVignette = 0.0f;
            f32 sHudDistance = 2.0f;
            f32 sHudWidth = 1.6f;
            f32 sHudCurve = 0.5f;             // 0 flat, 1 a cylinder around the player
            u32 sHudAnchor = LUMA_XR_HUD_WORLD;
            f32 sHudFollow = 40.0f;           // degrees the head turns away before the panel follows; 180: never
            f32 sPanelPlace[3] = {};          // the head the panel hangs before, in the runtime's space
            f32 sPanelYaw = 0.0f;             // and the way it faced, radians about the up axis
            bool sFollowing = false;
            u32 sSteps = 0;
            GameTexture* sShade = nullptr;  // the vignette's picture

            // Before the runtime's first located frame: ahead, with the eyes together and a plain field of view.
            void rest(NebulaXrSample& rSample) {
                const f32 quarter = cPi / 4.0f;
                rSample.head_orientation[3] = 1.0f;
                for (u32 i = 0; i < 2; i++) {
                    rSample.eyes[i].orientation[3] = 1.0f;
                    for (u32 side = 0; side < 4; side++) {
                        rSample.eyes[i].fov[side] = quarter;
                    }
                    rSample.hands[i].tracked = 0;
                }
            }

            Pose poseOf(const float* pPlace, const float* pTurn) {
                const Pose pose = {{pPlace[0], pPlace[1], pPlace[2]}, {pTurn[0], pTurn[1], pTurn[2], pTurn[3]}};
                return pose;
            }

            // v turned by the unit quaternion q.
            void turn(const f32* q, const f32* v, f32* pOut) {
                const f32 t[3] = {2.0f * (q[1] * v[2] - q[2] * v[1]), 2.0f * (q[2] * v[0] - q[0] * v[2]),
                                  2.0f * (q[0] * v[1] - q[1] * v[0])};
                pOut[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
                pOut[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
                pOut[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
            }

            void multiply(const f32* a, const f32* b, f32* pOut) {
                pOut[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
                pOut[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
                pOut[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
                pOut[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
            }

            // The way the head faces about the up axis; false: it looks nearly straight up or down, which says none.
            bool headYaw(f32* pYaw) {
                const f32 forward[3] = {0.0f, 0.0f, -1.0f};
                f32 ahead[3];
                turn(sSample.head_orientation, forward, ahead);
                *pYaw = atan2f(-ahead[0], -ahead[2]);
                return ahead[0] * ahead[0] + ahead[2] * ahead[2] > 0.01f;
            }

            void panelFact() {
                if (luma::modlog::facts()) {
                    char json[128];
                    nebula_snprintf(json, sizeof(json), "{\"yaw\":%d,\"following\":%u,\"anchor\":%u,\"curve\":%u}",
                                    static_cast< s32 >(floorf(sPanelYaw * (180.0f / cPi) + 0.5f)), sFollowing ? 1u : 0u,
                                    sHudAnchor, static_cast< u32 >(sHudCurve * 100.0f + 0.5f));
                    luma::modlog::fact("xr.panel", json);
                }
            }

            // The panel in the room stays until the head has turned or gone far enough from it, then comes after it.
            void movePanel() {
                f32 yaw;
                const bool faced = headYaw(&yaw);
                f32 off = faced ? yaw - sPanelYaw : 0.0f;
                off -= floorf(off / (2.0f * cPi) + 0.5f) * (2.0f * cPi);  // the short way round
                f32 gone = 0.0f;
                for (u32 i = 0; i < 3; i++) {
                    const f32 d = sSample.head_position[i] - sPanelPlace[i];
                    gone += d * d;
                }
                const bool was = sFollowing;
                if (sHudFollow >= 180.0f) {
                    sFollowing = false;
                } else if (fabsf(off) > sHudFollow * (cPi / 180.0f) || gone > 0.5f * 0.5f) {
                    sFollowing = true;
                }
                if (sFollowing) {
                    const f32 part = 0.065f;  // of what is left, each step: 4 a second
                    sPanelYaw += off * part;
                    for (u32 i = 0; i < 3; i++) {
                        sPanelPlace[i] += (sSample.head_position[i] - sPanelPlace[i]) * part;
                    }
                    if (fabsf(off) < 2.0f * (cPi / 180.0f) && gone < 0.05f * 0.05f) {
                        sFollowing = false;
                    }
                }
                if (sFollowing != was || sSteps++ % 30u == 0u) {
                    panelFact();
                }
            }

            void recenterNow() {
                f32 yaw;
                (void)headYaw(&yaw);
                for (u32 i = 0; i < 3; i++) {
                    sOrigin.p[i] = sSample.head_position[i];
                    sPanelPlace[i] = sSample.head_position[i];
                }
                sPanelYaw = yaw;
                sFollowing = false;
                sOrigin.q[0] = 0.0f;
                sOrigin.q[1] = sinf(yaw * 0.5f);
                sOrigin.q[2] = 0.0f;
                sOrigin.q[3] = cosf(yaw * 0.5f);
            }

            // A pose of the runtime's space as a transform from its own axes into the game camera's view space (3x4).
            void viewPose(const Pose& rPose, f32 out[3][4]) {
                const f32 back[4] = {-sOrigin.q[0], -sOrigin.q[1], -sOrigin.q[2], sOrigin.q[3]};
                const f32 from[3] = {rPose.p[0] - sOrigin.p[0], rPose.p[1] - sOrigin.p[1], rPose.p[2] - sOrigin.p[2]};
                f32 place[3];
                turn(back, from, place);
                f32 q[4];
                multiply(back, rPose.q, q);
                for (u32 axis = 0; axis < 3; axis++) {
                    f32 unit[3] = {0.0f, 0.0f, 0.0f};
                    unit[axis] = 1.0f;
                    f32 turned[3];
                    turn(q, unit, turned);
                    for (u32 row = 0; row < 3; row++) {
                        out[row][axis] = turned[row];
                    }
                }
                for (u32 row = 0; row < 3; row++) {
                    out[row][3] = place[row] / sScale;
                }
            }

            // The world's view matrix of a thing at rPose: inverse(viewPose) * gameView.
            void poseView(const Pose& rPose, const Pos3f& rGameView, Mtx out) {
                f32 at[3][4];
                viewPose(rPose, at);
                for (u32 row = 0; row < 3; row++) {
                    for (u32 column = 0; column < 4; column++) {
                        f32 sum = 0.0f;
                        for (u32 k = 0; k < 3; k++) {
                            const f32 value = column == 3 ? rGameView.mMtx[k][3] - at[k][3] : rGameView.mMtx[k][column];
                            sum += at[k][row] * value;
                        }
                        out[row][column] = sum;
                    }
                }
            }

            // Place, forward and up in the world of a thing whose view matrix is rView.
            void worldOf(const Mtx rView, float* pPlace, float* pForward, float* pUp) {
                for (u32 i = 0; i < 3; i++) {
                    pPlace[i] = -(rView[0][i] * rView[0][3] + rView[1][i] * rView[1][3] + rView[2][i] * rView[2][3]);
                    pForward[i] = -rView[2][i];
                    pUp[i] = rView[1][i];
                }
            }

            // The host's newest located frame; false: the runtime ended the session.
            bool take() {
                NebulaXrSample sample = {};
                if (nebula_host()->xr_sample(nebula_host()->user, &sample) == 0) {
                    return false;
                }
                if (sample.ready == 0) {
                    rest(sample);
                }
                sSample = sample;
                if (!sCentred && sample.ready != 0) {
                    sCentred = true;
                    recenterNow();
                }
                return true;
            }

            void end() {
                if (sMod == nullptr) {
                    return;
                }
                nebula_host()->xr_stop(nebula_host()->user);
                sMod = nullptr;
                luma::viewport::closeStereo();
            }

            const Pos3f* gameView() {
                return MR::isExistSceneObj(SceneObj_CameraContext)
                           ? &MR::getSceneObj< CameraContext >(SceneObj_CameraContext)->getViewMtx()
                           : nullptr;
            }

            // ---- Calls ----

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

            // enter, then this mod's session.
            s32 enterSession(const LumaMod* pMod, const char* pWhere) {
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                return sMod == pMod ? LUMA_OK : LUMA_E_STATE;
            }

            bool within(f32 value, f32 least, f32 most) {
                return value >= least && value <= most;  // false for a NaN
            }

            int32_t svcAvailable(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "xr.available"); status != LUMA_OK) {
                    return status;
                }
                return nebula_host()->xr_present(nebula_host()->user) != 0 ? LUMA_OK : LUMA_E_ABSENT;
            }

            int32_t svcStart(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "xr.start"); status != LUMA_OK) {
                    return status;
                }
                if (sMod != nullptr) {
                    return sMod == pMod ? LUMA_OK : LUMA_E_STATE;
                }
                if (luma::viewport::on()) {
                    return LUMA_E_STATE;
                }
                if (nebula_host()->xr_start(nebula_host()->user) != 0) {
                    return LUMA_E_ABSENT;
                }
                sCentred = false;
                sScale = LUMA_XR_SCALE_FIRST;
                sVignette = 0.0f;
                sHudDistance = 2.0f;
                sHudWidth = 1.6f;
                sHudCurve = 0.5f;
                sHudAnchor = LUMA_XR_HUD_WORLD;
                sHudFollow = 40.0f;
                sOrigin = Pose{{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}};
                if (!take() || !luma::viewport::openStereo(pMod)) {
                    nebula_host()->xr_stop(nebula_host()->user);
                    return LUMA_E_ABSENT;
                }
                sMod = pMod;
                return LUMA_OK;
            }

            int32_t svcStop(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "xr.stop"); status != LUMA_OK) {
                    return status;
                }
                if (sMod == pMod) {
                    end();
                }
                return LUMA_OK;
            }

            int32_t svcRunning(const LumaMod* pMod) {
                if (const s32 status = enter(pMod, "xr.running"); status != LUMA_OK) {
                    return status;
                }
                return sMod == pMod ? LUMA_OK : LUMA_E_ABSENT;
            }

            int32_t svcRecenter(const LumaMod* pMod) {
                if (const s32 status = enterSession(pMod, "xr.recenter"); status != LUMA_OK) {
                    return status;
                }
                recenterNow();
                panelFact();
                return LUMA_OK;
            }

            int32_t svcSetWorldScale(const LumaMod* pMod, float metersPerUnit) {
                const char* const pWhere = "xr.set_world_scale";
                if (const s32 status = enterSession(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (!within(metersPerUnit, LUMA_XR_SCALE_LEAST, LUMA_XR_SCALE_MOST)) {
                    return badArgument(pMod, pWhere, "meters_per_unit");
                }
                sScale = metersPerUnit;
                return LUMA_OK;
            }

            int32_t svcSetVignette(const LumaMod* pMod, float strength) {
                const char* const pWhere = "xr.set_vignette";
                if (const s32 status = enterSession(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (!within(strength, 0.0f, 1.0f)) {
                    return badArgument(pMod, pWhere, "strength");
                }
                sVignette = strength;
                return LUMA_OK;
            }

            int32_t svcSetHud(const LumaMod* pMod, float distance, float width, float curve, uint32_t anchor, float followAngle) {
                const char* const pWhere = "xr.set_hud";
                if (const s32 status = enterSession(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (!within(distance, 0.5f, 10.0f)) {
                    return badArgument(pMod, pWhere, "distance");
                }
                if (!within(width, 0.2f, 10.0f)) {
                    return badArgument(pMod, pWhere, "width");
                }
                if (!within(curve, 0.0f, 1.0f)) {
                    return badArgument(pMod, pWhere, "curve");
                }
                if (anchor > LUMA_XR_HUD_HEAD) {
                    return badArgument(pMod, pWhere, "anchor");
                }
                if (!within(followAngle, LUMA_XR_HUD_FOLLOW_LEAST, 180.0f)) {
                    return badArgument(pMod, pWhere, "follow_angle");
                }
                sHudDistance = distance;
                sHudWidth = width;
                sHudCurve = curve;
                sHudAnchor = anchor;
                sHudFollow = followAngle;
                return LUMA_OK;
            }

            // The answer of head, hand and eye: *pOut zeroed when there is nothing to say.
            template < typename T >
            s32 answer(const LumaMod* pMod, const char* pWhere, T* pOut, const T& rValue, bool there) {
                const T zero = {};
                if (luma_value_out(sKernel, pMod, pOut, there ? rValue : zero) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return there ? LUMA_OK : LUMA_E_ABSENT;
            }

            int32_t svcHead(const LumaMod* pMod, LumaXrPose* pOut) {
                const char* const pWhere = "xr.head";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                const Pos3f* const pView = gameView();
                LumaXrPose pose = {};
                const bool there = sMod == pMod && pView != nullptr && sSample.ready != 0;
                if (there) {
                    Mtx view;
                    poseView(poseOf(sSample.head_position, sSample.head_orientation), *pView, view);
                    worldOf(view, pose.position, pose.forward, pose.up);
                }
                return answer(pMod, pWhere, pOut, pose, there);
            }

            int32_t svcHand(const LumaMod* pMod, uint32_t hand, LumaXrHand* pOut) {
                const char* const pWhere = "xr.hand";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (hand > LUMA_XR_RIGHT) {
                    return badArgument(pMod, pWhere, "hand");
                }
                const Pos3f* const pView = gameView();
                LumaXrHand out = {};
                const bool there = sMod == pMod && pView != nullptr && sSample.hands[hand].tracked != 0;
                if (there) {
                    const NebulaXrHand& rHand = sSample.hands[hand];
                    Mtx view;
                    poseView(poseOf(rHand.position, rHand.orientation), *pView, view);
                    worldOf(view, out.position, out.forward, out.up);
                    out.stick_x = rHand.stick[0];
                    out.stick_y = rHand.stick[1];
                    out.trigger = rHand.trigger;
                    out.grip = rHand.grip;
                    out.buttons = rHand.buttons;
                }
                return answer(pMod, pWhere, pOut, out, there);
            }

            int32_t svcEye(const LumaMod* pMod, uint32_t eye, LumaXrEye* pOut) {
                const char* const pWhere = "xr.eye";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (eye > LUMA_XR_RIGHT) {
                    return badArgument(pMod, pWhere, "eye");
                }
                const Pos3f* const pView = gameView();
                LumaXrEye out = {};
                const bool there = sMod == pMod && pView != nullptr && sSample.ready != 0;
                if (there) {
                    const NebulaXrEye& rEye = sSample.eyes[eye];
                    Mtx view;
                    poseView(poseOf(rEye.position, rEye.orientation), *pView, view);
                    worldOf(view, out.position, out.forward, out.up);
                    out.fov_left = rEye.fov[0] * (180.0f / cPi);
                    out.fov_right = rEye.fov[1] * (180.0f / cPi);
                    out.fov_up = rEye.fov[2] * (180.0f / cPi);
                    out.fov_down = rEye.fov[3] * (180.0f / cPi);
                }
                return answer(pMod, pWhere, pOut, out, there);
            }

            int32_t svcHaptic(const LumaMod* pMod, uint32_t hand, float amplitude, float seconds) {
                const char* const pWhere = "xr.haptic";
                if (const s32 status = enterSession(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (hand > LUMA_XR_RIGHT) {
                    return badArgument(pMod, pWhere, "hand");
                }
                if (!within(amplitude, 0.0f, 1.0f)) {
                    return badArgument(pMod, pWhere, "amplitude");
                }
                if (!(seconds > 0.0f && seconds <= LUMA_XR_HAPTIC_MOST)) {
                    return badArgument(pMod, pWhere, "seconds");
                }
                nebula_host()->xr_haptic(nebula_host()->user, hand, amplitude, seconds);
                if (luma::modlog::facts()) {
                    char json[96];
                    nebula_snprintf(json, sizeof(json), "{\"hand\":%u,\"amplitude\":%u,\"ms\":%u}", hand,
                                    static_cast< u32 >(amplitude * 100.0f + 0.5f), static_cast< u32 >(seconds * 1000.0f + 0.5f));
                    luma::modlog::fact("xr.haptic", json);
                }
                return LUMA_OK;
            }

            const LumaXrService cTable = {
                {sizeof(LumaXrService), LUMA_XR_MAJOR, LUMA_XR_MINOR},
                svcAvailable,
                svcStart,
                svcStop,
                svcRunning,
                svcRecenter,
                svcSetWorldScale,
                svcSetVignette,
                svcSetHud,
                svcHead,
                svcHand,
                svcEye,
                svcHaptic,
            };

            void modGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                if (sMod == pMod) {
                    end();
                }
            }

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_XR_NAME,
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

            // The tangents of an eye's four sides.
            void tangents(u32 eye, f32* pLeft, f32* pRight, f32* pUp, f32* pDown) {
                const NebulaXrEye& rEye = sSample.eyes[eye];
                *pLeft = tanf(rEye.fov[0]);
                *pRight = tanf(rEye.fov[1]);
                *pUp = tanf(rEye.fov[2]);
                *pDown = tanf(rEye.fov[3]);
            }

            // A point of the panel, `u` across and `v` up from its middle (-0.5 to 0.5), in the runtime's space.
            void panelPoint(f32 u, f32 v, f32* pOut) {
                const f32 height = sHudWidth / MR::getScreenAspect();
                f32 local[3] = {u * sHudWidth, v * height, -sHudDistance};
                if (sHudCurve > 0.001f) {
                    // Bent about an upright axis; at 1 the axis runs through the head, its width kept along the arc.
                    const f32 radius = sHudDistance / sHudCurve;
                    f32 arc = sHudWidth / radius;
                    arc = arc > 1.5f * cPi ? 1.5f * cPi : arc;
                    local[0] = radius * sinf(u * arc);
                    local[2] = -(sHudDistance - radius + radius * cosf(u * arc));
                }
                const f32* pPlace = sPanelPlace;
                const f32 upright[4] = {0.0f, sinf(sPanelYaw * 0.5f), 0.0f, cosf(sPanelYaw * 0.5f)};
                const f32* pTurn = upright;
                if (sHudAnchor == LUMA_XR_HUD_HEAD) {
                    pPlace = sSample.head_position;
                    pTurn = sSample.head_orientation;
                }
                turn(pTurn, local, pOut);
                for (u32 i = 0; i < 3; i++) {
                    pOut[i] += pPlace[i];
                }
            }
        }  // namespace

        bool running() {
            return sMod != nullptr;
        }

        u32 serial() {
            return sSample.ready != 0 ? sSample.serial : 0u;
        }

        bool step() {
            if (sMod == nullptr) {
                return false;
            }
            if (sKernel->mod_live(sMod) == 0 || !take()) {
                end();
                return false;
            }
            movePanel();
            return true;
        }

        void lens(u32 eye, const Pos3f& rGameView, Lens* pOut) {
            const NebulaXrEye& rEye = sSample.eyes[eye];
            f32 left, right, up, down;
            tangents(eye, &left, &right, &up, &down);
            Mtx view;
            poseView(poseOf(rEye.position, rEye.orientation), rGameView, view);
            pOut->view.setInline(view);
            pOut->fovY = 2.0f * atanf((up + down) * 0.5f) * (180.0f / cPi);
            pOut->aspect = (left + right) / (up + down);
            pOut->shiftX = -(right - left) / (right + left);
            pOut->shiftY = -(up - down) / (up + down);
        }

        void clipLens(u32 eye, const Pos3f& rGameView, Lens* pOut) {
            lens(eye, rGameView, pOut);
            f32 left, right, up, down;
            tangents(eye, &left, &right, &up, &down);
            const f32 across = left > right ? left : right;
            const f32 tall = up > down ? up : down;
            pOut->fovY = 2.0f * atanf(tall) * (180.0f / cPi);
            pOut->aspect = across / tall;
            pOut->shiftX = 0.0f;
            pOut->shiftY = 0.0f;
        }

        void panel(u32 eye, const GameTexture* pAdd, const GameTexture* pThrough) {
            const NebulaXrEye& rEye = sSample.eyes[eye];
            f32 left, right, up, down;
            tangents(eye, &left, &right, &up, &down);
            // The eye's own projection, off centre as its lens is, in metres.
            const f32 nearZ = 0.05f;
            const f32 farZ = 100.0f;
            Mtx44 projection = {};
            projection[0][0] = 2.0f / (left + right);
            projection[0][2] = (right - left) / (right + left);
            projection[1][1] = 2.0f / (up + down);
            projection[1][2] = (up - down) / (up + down);
            projection[2][2] = -nearZ / (farZ - nearZ);
            projection[2][3] = -(farZ * nearZ) / (farZ - nearZ);
            projection[3][2] = -1.0f;
            // Upright strips across it, their corners in the eye's space.
            const u32 cStrips = 48;
            const f32 back[4] = {-rEye.orientation[0], -rEye.orientation[1], -rEye.orientation[2], rEye.orientation[3]};
            f32 corners[cStrips + 1][2][3];
            for (u32 i = 0; i <= cStrips; i++) {
                for (u32 row = 0; row < 2; row++) {
                    f32 point[3];
                    panelPoint(static_cast< f32 >(i) / cStrips - 0.5f, row == 0 ? 0.5f : -0.5f, point);
                    for (u32 k = 0; k < 3; k++) {
                        point[k] -= rEye.position[k];
                    }
                    turn(back, point, corners[i][row]);
                }
            }
            Frame::View view = Frame::View::whole();
            view.perspective(projection, nearZ, farZ, 2.0f * atanf((up + down) * 0.5f) * (180.0f / cPi));
            Frame::useView(view);
            // What the 2D lets through of the picture behind it, then what it shows.
            for (u32 pass = 0; pass < 2; pass++) {
                SiteMaterial material;
                material.init(NEBULA_SHADER_TEX_CONST_ALPHA, pass == 0 ? SiteMaterial::BLEND_OPAQUE : SiteMaterial::BLEND_ADD,
                              NEBULA_COMPARE_ALWAYS, false, NEBULA_CULL_NONE);
                if (pass == 0) {
                    material.setBlend(NEBULA_FACTOR_DST_COLOR, NEBULA_FACTOR_ZERO);
                }
                material.setColor(0, 255, 255, 255, 255);
                material.setTexture(0, pass == 0 ? pThrough : pAdd);
                material.mState.alpha_write = false;
                TypedDraw site = TypedDraw::eyeSpace(material, cIdentityMtx);
                VertexPT* pVertex = site.vertices< VertexPT >(NEBULA_PRIMITIVE_QUADS, cStrips * 4);
                for (u32 i = 0; i < cStrips; i++) {
                    for (u32 corner = 0; corner < 4; corner++) {
                        const u32 column = i + (corner == 1 || corner == 2 ? 1 : 0);
                        const u32 row = corner >= 2 ? 1 : 0;
                        pVertex->x = corners[column][row][0];
                        pVertex->y = corners[column][row][1];
                        pVertex->z = corners[column][row][2];
                        pVertex->s = static_cast< f32 >(column) / cStrips;
                        pVertex->t = static_cast< f32 >(row);
                        pVertex++;
                    }
                }
            }
        }

        void vignette() {
            if (sVignette <= 0.0f) {
                return;
            }
            if (sShade == nullptr) {
                const u32 cSide = 64;
                sShade = new GameTexture(cSide, cSide, NEBULA_TEXTURE_LINEAR_RGBA8);
                u8* const pImage = sShade->image();
                for (u32 y = 0; y < cSide; y++) {
                    for (u32 x = 0; x < cSide; x++) {
                        const f32 across = (x + 0.5f) / (cSide / 2.0f) - 1.0f;
                        const f32 down = (y + 0.5f) / (cSide / 2.0f) - 1.0f;
                        f32 t = (sqrtf(across * across + down * down) - 0.55f) / 0.55f;
                        t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
                        u8* const p = pImage + (y * cSide + x) * 4;
                        p[0] = p[1] = p[2] = 0;
                        p[3] = static_cast< u8 >(t * t * (3.0f - 2.0f * t) * 255.0f + 0.5f);
                    }
                }
                RenderTexture::rewritten(pImage, cSide * cSide * 4);
                sShade->setSampling(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR, NEBULA_FILTER_LINEAR);
            }
            MR::setDefaultViewportAndScissor();
            ImageEffectLocalUtil::setupDrawTexture();
            ImageEffectLocalUtil::drawTexture(sShade, static_cast< u8 >(sVignette * 255.0f + 0.5f),
                                              static_cast< ImageEffectLocalUtil::ETexDrawType >(2));
        }

        void released(const void* pStart, const void* pEnd) {
            if (sShade >= pStart && sShade < pEnd) {
                sShade = nullptr;
            }
        }

        const LumaServiceProvider* provider() {
            return &cProvider;
        }
    }  // namespace xr
}  // namespace luma
