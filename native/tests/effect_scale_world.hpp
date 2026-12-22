// The one effect of effect_scale_tests.cpp, shared with its stand-ins (effect_scale_stubs.cpp).
#pragma once

class MultiEmitter;
class ParticleResource;

struct EffectWorld {
    MultiEmitter* mEffect = nullptr;
    ParticleResource* mResource = nullptr;
    bool mContinuous = false;  // an effect that goes on: asked for again, its emitters stay as they are
    bool mMade = false;
};

extern EffectWorld sWorld;
