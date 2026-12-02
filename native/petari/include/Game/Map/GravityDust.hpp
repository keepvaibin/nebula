#pragma once

#include "Game/Effect/MultiEmitterParticleCallBack.hpp"

class LiveActor;

class GravityDustParticleCallBack : public MultiEmitterParticleCallBack {
public:
    GravityDustParticleCallBack(const LiveActor* pActor);

    virtual void execute(EmitterCore* pEmitter, ParticleCore* pParticle) override;
    // It asks the gravity at each particle (game code): its emitters calculate on the game thread.
    virtual bool isOwnEmitterOnly() const override {
        return false;
    }

    const LiveActor* mActor;
};
