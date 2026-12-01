#include "Game/Enemy/KameckBeamHolder.hpp"
#include "Game/Enemy/KameckBeam.hpp"
#include "Game/Enemy/KameckFireBall.hpp"
#include "Game/Enemy/KameckTurtle.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/NebulaArena.hpp"

namespace {
    // Made at load; more when every one is out.
    const s32 sMaxKameckBeam = 16;
    const s32 sMaxKameckFireBall = 16;
    const s32 sMaxKameckBeamTurtle = 16;

    KameckBeam* makeBeam() {
        NebulaArena::CurrentScope scope(Arenas::scene());
        KameckBeam* const pBeam = new KameckBeam("カメックビーム");
        pBeam->initWithoutIter();
        return pBeam;
    }

    KameckFireBall* makeFireBall() {
        NebulaArena::CurrentScope scope(Arenas::scene());
        KameckFireBall* const pFireBall = new KameckFireBall("カメックビーム用炎");
        pFireBall->initWithoutIter();
        pFireBall->makeActorDead();
        return pFireBall;
    }

    KameckTurtle* makeTurtle() {
        NebulaArena::CurrentScope scope(Arenas::scene());
        KameckTurtle* const pTurtle = new KameckTurtle("カメックビーム用カメ");
        pTurtle->initWithoutIter();
        pTurtle->makeActorDead();
        return pTurtle;
    }
};  // namespace

KameckBeamHolder::KameckBeamHolder() : DeriveActorGroup< KameckBeam >("カメックビーム管理", ::sMaxKameckBeam) {
    for (s32 i = 0; i < ::sMaxKameckBeam; i++) {
        registerActor(::makeBeam());
    }
}

KameckFireBallHolder::KameckFireBallHolder() : DeriveActorGroup< KameckFireBall >("カメック火の玉管理", ::sMaxKameckFireBall) {
    for (s32 i = 0; i < ::sMaxKameckFireBall; i++) {
        registerActor(::makeFireBall());
    }
}

KameckBeamTurtleHolder::KameckBeamTurtleHolder() : DeriveActorGroup< KameckTurtle >("カメックビーム用カメ管理", ::sMaxKameckBeamTurtle) {
    for (s32 i = 0; i < ::sMaxKameckBeamTurtle; i++) {
        registerActor(::makeTurtle());
    }
}

namespace MR {
    void createKameckBeamHolder() {
        MR::createSceneObj(SceneObj_KameckBeamHolder);
    }

    void createKameckFireBallHolder() {
        MR::createSceneObj(SceneObj_KameckFireBallHolder);
    }

    void createKameckBeamTurtleHolder() {
        MR::createSceneObj(SceneObj_KameckBeamTurtleHolder);
    }

    KameckBeam* startFollowKameckBeam(s32 beamKind, MtxPtr pMtx, f32 scale, const Vec3f& rWandLocalPos, KameckBeamEventListener* pEventListener) {
        KameckBeam* pBeam = getKameckBeam();

        if (pBeam == nullptr) {
            return nullptr;
        }

        pBeam->setBeamKind(beamKind);

        if (!pBeam->requestFollowWand(pMtx, scale)) {
            return nullptr;
        }

        pBeam->setWandLocalPosition(rWandLocalPos);
        pBeam->setEventListener(pEventListener);

        return pBeam;
    }

    KameckBeam* getKameckBeam() {
        return MR::getSceneObj< KameckBeamHolder >(SceneObj_KameckBeamHolder)->takeDeadMember(::makeBeam);
    }

    KameckFireBall* getKameckFireBall() {
        return MR::getSceneObj< KameckFireBallHolder >(SceneObj_KameckFireBallHolder)->takeDeadMember(::makeFireBall);
    }

    KameckTurtle* getKameckBeamTurtle() {
        return MR::getSceneObj< KameckBeamTurtleHolder >(SceneObj_KameckBeamTurtleHolder)->takeDeadMember(::makeTurtle);
    }
};  // namespace MR
