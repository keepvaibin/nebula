#pragma once

#include "Game/Particle/ParticleCore.hpp"

class MultiEmitterParticleCallBack : public ParticleCallBack {
public:
    MultiEmitterParticleCallBack();

    virtual ~MultiEmitterParticleCallBack() override {
    }

    // This class does nothing in a calc; a subclass that does says its own.
    virtual bool isOwnEmitterOnly() const override {
        return true;
    }
};
