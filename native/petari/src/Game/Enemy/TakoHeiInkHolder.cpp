#include "Game/Enemy/TakoHeiInkHolder.hpp"
#include "Game/Enemy/TakoHeiInk.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"

namespace {
    // Made at load; more when every one flies.
    const s32 sMaxTakoHeiInk = 16;

    TakoHeiInk* makeInk() {
        NebulaArena::CurrentScope scope(Arenas::scene());
        TakoHeiInk* const pInk = new TakoHeiInk("タコヘイ墨");
        pInk->initWithoutIter();
        return pInk;
    }
};  // namespace

TakoHeiInkHolder::TakoHeiInkHolder() : DeriveActorGroup< TakoHeiInk >("タコヘイ墨管理", ::sMaxTakoHeiInk) {
    for (s32 i = 0; i < ::sMaxTakoHeiInk; i++) {
        registerActor(::makeInk());
    }
}

namespace MR {
    void createTakoHeiInkHolder() {
        createSceneObj(SceneObj_TakoHeiInkHolder);
    }

    bool spurtTakoHeiInk(const Vec3f& rTrans, const Vec3f& rVelocity) {
        TakoHeiInk* pInk = MR::getSceneObj< TakoHeiInkHolder >(SceneObj_TakoHeiInkHolder)->takeDeadMember(::makeInk);
        pInk->start(rTrans, rVelocity, false);

        return true;
    }
};  // namespace MR
