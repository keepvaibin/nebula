#pragma once

// LumaCore's `draw.view` service (docs/modding/reference/services/draw.md; native/include/luma_draw_view.h): a mod's views of
// the scene from its own cameras into textures of its draw service. The harness facts draw.view.<h> and
// draw.view.end.<h>.

#include <luma_service_provider.h>
#include <nebula_geometry.hpp>
#include <luma_draw_view.h>

namespace luma {
    namespace draw {
        namespace view {
            // GameScene::draw3D, before the scene begins (the frame's poses, entry lists and lights are this frame's):
            // each live view drawn into its texture. One load while no view lives.
            void render();
            // GameScene::calcAnim, before the models take their poses (SceneFunction::executeCalcViewAndEntryList): the
            // main camera a mod holds (main_eye, main_rig on this frame's joints) into the scene's camera context. One
            // load while none is held.
            void mainCamera();
            // SceneFunction::executeMovementList, before the scene's cameras move (MovementType_Camera): the game's own
            // view, field of view and near plane back in the context, so its camera works from its own pose. One load
            // while none is held.
            void mainCameraBeforeGame();
            // SceneFunction::executeMovementList, right after the scene's cameras move, before anything reads them (the
            // pointer's camera, the view load, clipping, the player's stick directions): the held main camera, on the
            // poses the frame starts with. One load while none is held.
            void mainCameraAfterGame();
            // MR::getCameraWatchPos: the point the held main camera looks at while it is in the context (null: the
            // game's camera's own), so everything placed by the camera's watch point (sound emitters, the ocean ring,
            // a mod's read of the camera) follows the main camera as the view does.
            const Vec3f* mainWatchPos();
            // The player's camera rules (MarioActor::updateCameraInfo, M-068): true while the scene's context holds a
            // mod's main camera, with the game's own camera underneath in *pZdir and *pPos (as MR::getCamZdir and
            // MR::getCamPos read it); false: the context holds the game's own (nothing written).
            bool gameCamera(Vec3f* pZdir, Vec3f* pPos);
            // The main camera's cuts so far (Game/System/LumaMainCameraCuts.hpp): a change since a reader's last look is
            // a cut.
            u32 mainCuts();
            // NebulaArena::destroy: views following an actor in [pStart, pEnd) stop following (the camera stays); a
            // main rig on one gives the game its camera back at the next apply.
            void released(const void* pStart, const void* pEnd);
            // For svc.viewport: what rig refuses in `pCamera` (null: nothing; *pDead: its actor is dead), the camera a good
            // rig gives now (false: its actor is dead or lacks the joint) and the view matrix of a look (false: no look).
            const char* rigFaultOf(const LumaDrawViewCamera* pCamera, bool* pDead);
            bool rigEye(const LumaDrawViewCamera& rCamera, LumaDrawViewEye* pOut);
            bool lookView(Mtx out, const LumaDrawViewEye& rEye);
            // The service's provider, registered by luma::services::provideOwn.
            const LumaServiceProvider* provider();
        }  // namespace view
    }  // namespace draw
}  // namespace luma

namespace MR {
    // The JOINT rig's eye on Mario (tests/engine/rig-joint-eye, M-066): with his body scaled and his look offset set, the
    // eye on "Face0" against where his head is drawn (MarioActor::getRealPos), in thousandths of a unit (0: the same),
    // or 0xffffffff without a player.
    u32 checkRigJointEye();
}  // namespace MR
