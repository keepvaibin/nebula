#pragma once

// LumaCore's `draw.inst` service (docs/modding/reference/services/draw.md; native/include/luma_draw_inst.h): a mod's overrides
// of one actor's drawn model: colours, a material's colour by name, parts hidden, a drawn scale. The harness facts
// draw.inst.of, draw.inst and draw.inst.end.

#include <luma_service_provider.h>
#include <NebulaGpu.h>
#include <nebula_frame_list.h>
#include "Game/Render/FrameList.hpp"

class LiveActor;
class Model;
struct ModelPose;

namespace luma {
    namespace draw {
        namespace inst {
            // GameScene::calcAnim, after the game's animation, view and entry lists: the overrides onto this frame's
            // materials and draw poses. One load while no override lives.
            void frame();
            // svc.state (LumaState.cpp): the newest handle so far; before a restore end what is newer; after it match the game to the table.
            u64 stateMark();
            void stateRewinding(u64 mark);
            // Around a capture and a restore: the overrides' marks on the models off, then on again.
            void stateLift();
            void stateLay();
            // NebulaArena::destroy: overrides of actors in [pStart, pEnd) end, never touched again.
            // Before svc.state copies the game's memory: the overrides' textures come off the materials (the next frame puts
            // them on again), so no saved copy holds a texture that may be freed before it is loaded.
            void unswapForSave();
            void released(const void* pStart, const void* pEnd);
            // Mario and Luigi are drawn by more than the one model an override holds: the light gives their materials its
            // own colour, and their hands and face are models of their own. MarioActor asks these as it draws.
            // rColour, a colour of the light he takes, times the colour of the mods' overrides of pPlayer.
            void playerColour(const LiveActor* pPlayer, NebulaColor8& rColour);
            // Whether a mod hid the joint pJoint of pPlayer's body, which a model of its own hangs from.
            bool playerPartHidden(const LiveActor* pPlayer, const char* pJoint);
            // pPose, made this frame, drawn at the scale of the mods' overrides of pPlayer about pBase.
            void playerScale(const LiveActor* pPlayer, ModelPose* pPose, const float (*pBase)[4]);
            // While it lives, the lights draws take are in the colour of the mods' overrides of the player: his materials
            // take their colour from their vertices, so the light is where a colour of him holds. By the player, around
            // what he draws himself; by a model the draw buffers draw, around one mesh (Boo's skin), with the ambient.
            class PlayerLight {
            public:
                explicit PlayerLight(const LiveActor* pPlayer);
                explicit PlayerLight(const Model* pModel);
                ~PlayerLight();
                PlayerLight(const PlayerLight&) = delete;
                PlayerLight& operator=(const PlayerLight&) = delete;

            private:
                NebulaFrameLight mSaved[Frame::cTintedLights];
                unsigned mStamps[Frame::cTintedLights];
                unsigned mCount;
                float mAmbient[4];  // the ambient as it was, when mAmbientTinted
                bool mAmbientTinted;
            };
            // The service's provider, registered by luma::services::provideOwn.
            const LumaServiceProvider* provider();
        }
    }
}
