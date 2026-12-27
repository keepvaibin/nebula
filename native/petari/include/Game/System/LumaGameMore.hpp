#pragma once

#include <luma_game.h>
#include <luma_service_provider.h>

// The game service's 1.2 functions (luma_game.h): runtime changes of what the mod's start set, the file's progress,
// warp and the random state (LumaGameRuntime.cpp), and runtime colliders (LumaGameColliders.cpp). LumaGame.cpp puts them
// in the service's table and tells them when a mod or the scene goes.
namespace luma {
    namespace game {
        void setKernel(const LumaServiceKernel* pKernel);
        void modGone(const LumaMod* pMod);
        // For svc.state, around a restore of the world (as the other services' functions of these names).
        u64 stateMark();
        void stateRewinding(u64 mark);
        void stateRewound();
        void sceneGone();
        // The colliders asked for since the last step go into the stage, from CollisionDirector::movement.
        void applyColliders();

        // game.change_object's word for NebulaMods::objectBecomes: true when a running change covers `pName` there,
        // *ppBecomes the name to make (null: nothing).
        // *ppOwner (when asked) the mod whose change it is.
        bool runtimeObjectChange(s32 where, const char* pName, const char** ppBecomes, const LumaMod** ppOwner = nullptr);

        namespace more {
            extern const LumaServiceKernel* sKernel;
            s32 enter(const LumaMod* pMod, const char* pWhere);
            s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pName);
            void report(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg0);
            bool textIn(const LumaMod* pMod, const char* pText, char* pOut, u32 cap);
            bool isGalaxy(const char* pName);
            bool inStage();
            void removeColliders(const LumaMod* pMod);
            void forgetColliders();
            u64 colliderStateMark();
            void colliderStateRewinding(u64 mark);
            void colliderStateRewound();
            void applyColliders();

            int32_t changeObject(const LumaMod* mod, uint32_t where, const char* object, const char* becomes);
            int64_t objectChange(const LumaMod* mod, uint32_t where, const char* object, char* out, uint64_t size);
            int32_t changeEventFlag(const LumaMod* mod, const LumaGameFlag* flag);
            int32_t eventFlag(const LumaMod* mod, const char* name, LumaGameFlag* out);
            int32_t changeCometSchedule(const LumaMod* mod, uint32_t dome, const LumaGameComet* comets, uint32_t count);
            int32_t cometSchedule(const LumaMod* mod, uint32_t dome, LumaGameComet* out, uint32_t capacity, uint32_t* count);
            int32_t progress(const LumaMod* mod, LumaGameProgress* out);
            int32_t powerStar(const LumaMod* mod, const char* galaxy, uint32_t star, uint32_t* out);
            int32_t setPowerStar(const LumaMod* mod, const char* galaxy, uint32_t star, uint32_t on);
            int32_t setGrandStar(const LumaMod* mod, uint32_t number, uint32_t on);
            int32_t setGreenStar(const LumaMod* mod, uint32_t number, uint32_t on);
            int32_t setOpenDomes(const LumaMod* mod, uint32_t count);
            int32_t storyFlag(const LumaMod* mod, const char* name, uint32_t* out);
            int32_t setStoryFlag(const LumaMod* mod, const char* name, uint32_t on);
            int32_t setLuigiUnlocked(const LumaMod* mod, uint32_t on);
            int32_t warp(const LumaMod* mod, const char* stage, uint32_t scenario, uint32_t spawn);
            int32_t seedRandom(const LumaMod* mod, uint32_t seed);
            int32_t randomState(const LumaMod* mod, uint32_t* out);
            int32_t addCollider(const LumaMod* mod, const LumaGameColliderDesc* desc, LumaGameCollider* out);
            int32_t moveCollider(const LumaMod* mod, LumaGameCollider collider, const float position[3], const float rotation[3]);
            int32_t removeCollider(const LumaMod* mod, LumaGameCollider collider);
        }
    }
}
