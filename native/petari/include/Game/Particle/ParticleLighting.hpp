#pragma once

#include <nebula_geometry.hpp>

#include "Game/AreaObj/AreaObj.hpp"
#include "Game/Map/LightZoneDataHolder.hpp"
#include "Game/Particle/ParticleSubstance.hpp"

class EffectSystem;

// The light where an emitter is, for its particles: the light of its area (the same as the actors there take) and how
// much of the key light the world about it lets through. Found once a step on the game thread; a draw only reads it.
struct ParticleLight {
    ParticleSubstance::Optics mOptics;
    f32 mKeyWay[3];   // toward the key light, in the world
    f32 mKeySeen;     // how much of it reaches the emitter, 0 to 1, as shown
    f32 mKeyGoal;     // and as last found
    f32 mKey[3];      // the key light, in linear light
    f32 mAmbient[3];  // the light from all about, in linear light
    bool mFound;      // a light has been found since the emitter was made
    bool mBubbles;    // made of bubbles
    bool mWhite;      // white smoke, steam or dust (ParticleSubstance::whiten)
    ZoneLightID mArea;
    AreaFindMemo mAreaFind;
};

namespace ParticleLighting {
    // A new emitter's: the effect of that name hash, made of `pRow`, no light found yet.
    void start(ParticleLight* pLight, const ParticleSubstanceData* pRow, u32 effect);
    // Every emitter's of the scene, once a step.
    void update(const EffectSystem* pSystem);
    // particle.hlsl's rows substance, key_way, key_light and ambient: sixteen numbers. `soft`: ParticleSubstance::softBy.
    void rows(const ParticleLight& rLight, u32 soft, f32* pOut);
}  // namespace ParticleLighting
