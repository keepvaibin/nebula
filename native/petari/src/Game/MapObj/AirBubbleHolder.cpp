#include "Game/MapObj/AirBubbleHolder.hpp"
#include "Game/MapObj/AirBubble.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Scene/ScenePools.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"

namespace {
    const s32 sCreateAirBubbleNum = 32;
};  // namespace

AirBubbleHolder::AirBubbleHolder(const char* pName) : DeriveActorGroup< AirBubble >(pName, ::sCreateAirBubbleNum) {
}

namespace {
    void growAirBubbles(void* pPool) {
        static_cast< AirBubbleHolder* >(pPool)->growSpare();
    }
}  // namespace

void AirBubbleHolder::appearAirBubble(const Vec3f& rTrans, s32 lifeTime) {
    AirBubble* pAirBubble = getDeadMember();
    if (pAirBubble == nullptr) {
        growSpare();
        pAirBubble = getDeadMember();
    }

    pAirBubble->appearMove(rTrans, lifeTime);
    ScenePools::ask(this, &growAirBubbles);
}

void AirBubbleHolder::growSpare() {
    if (getDeadMember() != nullptr) {
        return;
    }

    NebulaArena::CurrentScope scope(Arenas::scene());
    AirBubble* pAirBubble = new AirBubble("空気アワ(共用)");
    pAirBubble->initWithoutIter();
    pAirBubble->makeActorDead();
    registerActor(pAirBubble);
    pAirBubble->initAfterPlacement();
}

namespace MR {
    AirBubbleHolder* createAirBubbleHolder() {
        return static_cast< AirBubbleHolder* >(MR::createSceneObj(SceneObj_AirBubbleHolder));
    }

    void appearAirBubble(const Vec3f& rTrans, s32 lifeTime) {
        MR::getSceneObj< AirBubbleHolder >(SceneObj_AirBubbleHolder)->appearAirBubble(rTrans, lifeTime);
    }
};  // namespace MR

void AirBubbleHolder::init(const TableIter& /*rIter*/) {
    createAirBubbles();
}

void AirBubbleHolder::createAirBubbles() {
    NebulaArena::CurrentScope scope(Arenas::scene());
    for (s32 i = 0; i < ::sCreateAirBubbleNum; i++) {
        AirBubble* pAirBubble = new AirBubble("空気アワ(共用)");
        pAirBubble->initWithoutIter();
        pAirBubble->makeActorDead();
        registerActor(pAirBubble);
    }
}
