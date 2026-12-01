#include "Game/MapObj/ClipAreaDropHolder.hpp"
#include "Game/MapObj/ClipAreaDrop.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"

namespace {
    // Made at load; more when every one shows.
    const s32 sMaxClipAreaDrop = 32;

    ClipAreaDrop* makeDrop() {
        NebulaArena::CurrentScope scope(Arenas::scene());
        ClipAreaDrop* pClipAreaDrop = new ClipAreaDrop("クリップエリアのしずく");
        pClipAreaDrop->initWithoutIter();
        return pClipAreaDrop;
    }
};  // namespace

ClipAreaDropHolder::ClipAreaDropHolder() : DeriveActorGroup< ClipAreaDrop >("クリップエリアのしずく管理", ::sMaxClipAreaDrop) {
    for (s32 i = 0; i < ::sMaxClipAreaDrop; i++) {
        registerActor(::makeDrop());
    }
}

namespace MR {
    NameObj* createClipAreaDropHolder() {
        return MR::createSceneObj(SceneObj_ClipAreaDropHolder);
    }

    ClipAreaDrop* getDeadClipAreaDrop() {
        return MR::getSceneObj< ClipAreaDropHolder >(SceneObj_ClipAreaDropHolder)->takeDeadMember(::makeDrop);
    }

    bool appearClipAreaDrop(const Vec3f& rPos, f32 baseSize) {
        ClipAreaDrop* pClipAreaDrop = getDeadClipAreaDrop();

        if (pClipAreaDrop == nullptr) {
            return false;
        }

        pClipAreaDrop->mPosition.set(rPos);
        pClipAreaDrop->setBaseSize(baseSize);
        pClipAreaDrop->appear();

        return true;
    }
};  // namespace MR
