#include "Game/Particle/ParticleLighting.hpp"
#include "Game/Effect/EffectSystem.hpp"
#include "Game/Map/LightDataHolder.hpp"
#include "Game/Map/LightDirector.hpp"
#include "Game/Map/LightFunction.hpp"
#include "Game/Particle/EmitterCore.hpp"
#include "Game/Particle/EmitterManager.hpp"
#include "Game/Render/LookChoices.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/Util/MapUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/SceneUtil.hpp"

namespace {
    // The key light is asked again whether the world hides it every this many steps, each emitter at its own step.
    const u32 cShadowSteps = 8;
    // How far toward the light the world is asked, and from how far off the emitter's own place (the ground under it).
    const f32 cShadowWay = 5000.0f;
    const f32 cShadowFrom = 30.0f;
    // What is shown goes over to what was found in about this many steps.
    const f32 cShadowFollow = 1.0f / 12.0f;

    bool hasLights() {
        if (!MR::isExistSceneObj(SceneObj_LightDirector)) {
            return false;
        }
        const LightDirector* const pDirector = MR::getSceneObj< LightDirector >(SceneObj_LightDirector);
        // Not only the holders: a scene whose director has not read its zones' lights yet (the galaxy choice's) has no zone table.
        return pDirector->mAreaHolder != nullptr && pDirector->mDataHolder != nullptr && pDirector->mZoneDataHolder != nullptr &&
               pDirector->mZoneDataHolder->mZoneInfo != nullptr;
    }

    void find(EmitterCore* pEmitter, u32 step) {
        ParticleLight& rLight = pEmitter->mLight;
        const Vec3f& rPlace = pEmitter->mGlobalTrs;
        const bool first = !rLight.mFound;
        LightFunction::tryFindNewAreaLightID(rPlace, &rLight.mArea, &rLight.mAreaFind);
        const AreaLightInfo* const pArea = LightFunction::getAreaLightInfo(rLight.mArea);
        if (pArea == nullptr) {
            return;
        }
        const ActorLightInfo& rInfo = pArea->mStrongLight;
        const u8 key[3] = {rInfo.mInfo0.mColor.r, rInfo.mInfo0.mColor.g, rInfo.mInfo0.mColor.b};
        const u8 fill[3] = {rInfo.mInfo1.mColor.r, rInfo.mInfo1.mColor.g, rInfo.mInfo1.mColor.b};
        const u8 ambient[3] = {rInfo.mColor.r, rInfo.mColor.g, rInfo.mColor.b};
        ParticleSubstance::lightsOf(key, fill, ambient, rLight.mKey, rLight.mAmbient);

        Vec3f way;
        LightFunction::calcLightWorldPos(&way, rInfo.mInfo0);
        way.sub(rPlace);
        const f32 length = way.length();
        if (length > 1.0f) {
            rLight.mKeyWay[0] = way.x / length;
            rLight.mKeyWay[1] = way.y / length;
            rLight.mKeyWay[2] = way.z / length;
        }

        // A key light that follows the camera stands for no thing in the world: nothing there hides it.
        if (rInfo.mInfo0.mIsFollowCamera || rLight.mOptics.mScatter <= 0.0f) {
            rLight.mKeyGoal = 1.0f;
        } else if (first || (step + pEmitter->mDrawSlot / 2) % cShadowSteps == 0) {
            const Vec3f unit(rLight.mKeyWay[0], rLight.mKeyWay[1], rLight.mKeyWay[2]);
            const f32 reach = length < cShadowWay ? length : cShadowWay;
            const Vec3f from(rPlace.x + unit.x * cShadowFrom, rPlace.y + unit.y * cShadowFrom, rPlace.z + unit.z * cShadowFrom);
            rLight.mKeyGoal = MR::isExistMapCollision(from, Vec3f(unit.x * reach, unit.y * reach, unit.z * reach)) ? 0.0f : 1.0f;
        }
        const f32 left = rLight.mKeyGoal - rLight.mKeySeen;
        rLight.mKeySeen = first ? rLight.mKeyGoal : left > cShadowFollow ? rLight.mKeySeen + cShadowFollow
                                                : left < -cShadowFollow ? rLight.mKeySeen - cShadowFollow
                                                                        : rLight.mKeyGoal;
        if (rLight.mWhite && LookChoices::whitensSmoke(NebulaHost::option(NEBULA_OPTION_LOOK))) {
            ParticleSubstance::whiten(rLight.mKey, rLight.mAmbient, rLight.mKeySeen);
        }
        rLight.mFound = true;
    }
}  // namespace

void ParticleLighting::start(ParticleLight* pLight, const ParticleSubstanceData* pRow, u32 effect) {
    pLight->mOptics = ParticleSubstance::opticsOf(pRow);
    if (ParticleSubstance::isGalaxyChoicePuff(effect) && MR::isEqualStageName("AstroDome")) {
        pLight->mOptics = ParticleSubstance::asPainted(pLight->mOptics);
    }
    pLight->mKeyWay[0] = pLight->mKeyWay[2] = 0.0f;
    pLight->mKeyWay[1] = 1.0f;
    pLight->mKeySeen = pLight->mKeyGoal = 1.0f;
    for (u32 c = 0; c < 3; c++) {
        pLight->mKey[c] = 0.0f;
        pLight->mAmbient[c] = 1.0f;
    }
    pLight->mFound = false;
    pLight->mBubbles = pRow != nullptr && pRow->mSubstance == ParticleSubstance::Kind_Bubbles;
    pLight->mWhite = ParticleSubstance::isWhite(pRow);
    pLight->mArea.clear();
    pLight->mAreaFind = AreaFindMemo();
}

void ParticleLighting::update(const EffectSystem* pSystem) {
    if (!Frame::effectLight() || !::hasLights()) {
        return;
    }
    const u32 step = NebulaFrameClock::count();
    const EmitterManager* const pManager = pSystem->mEmitterManager;
    // The groups of the 3D scene: 6 to 8 are the screen's.
    for (u32 group = 0; group < 6 && group < pManager->gidMax; group++) {
        for (EmitterCore* pEmitter = pManager->pEmtrUseList[group].mpFirst; pEmitter != nullptr; pEmitter = pEmitter->mpNextEmtr) {
            if (pEmitter->getParticleNumber() != 0 || !pEmitter->mLight.mFound) {
                ::find(pEmitter, step);
            }
        }
    }
}

void ParticleLighting::rows(const ParticleLight& rLight, u32 soft, f32* pOut) {
    pOut[0] = rLight.mOptics.mGain;
    // Where no light has been found (the screen's effects, a scene without lights) it is as painted.
    pOut[1] = rLight.mFound ? rLight.mOptics.mScatter : 0.0f;
    pOut[2] = rLight.mOptics.mAsymmetry;
    pOut[3] = rLight.mOptics.mFade;
    for (u32 c = 0; c < 3; c++) {
        pOut[4 + c] = rLight.mKeyWay[c];
        pOut[8 + c] = rLight.mKey[c];
        pOut[12 + c] = rLight.mAmbient[c];
    }
    pOut[7] = rLight.mKeySeen;
    pOut[11] = 0.0f;
    pOut[15] = static_cast< f32 >(soft);
}
