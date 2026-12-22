// Stand-ins for what the effect files of effect_scale_tests.cpp call besides each other: an actor's keeper gives the
// test's one effect and makes its emitters anew (as EffectSystem::createSingleEmitter does for a one-time one), and what
// the test never reaches aborts.
#include "effect_scale_world.hpp"
#include "Game/Effect/EffectSystemUtil.hpp"
#include "Game/Effect/MultiEmitter.hpp"
#include "Game/Effect/MultiEmitterCallBack.hpp"
#include "Game/Effect/ParticleEmitter.hpp"
#include "Game/Effect/SingleEmitter.hpp"
#include "Game/LiveActor/EffectKeeper.hpp"
#include "Game/Map/HitInfo.hpp"
#include "Game/AreaObj/LightAreaHolder.hpp"
#include "Game/Particle/EmitterCore.hpp"
#include "Game/Particle/EmitterManager.hpp"
#include "Game/Particle/ParticleCore.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Screen/PaneEffectKeeper.hpp"
#include "Game/System/NebulaMods.hpp"
#include "Game/Util/ActorSensorUtil.hpp"
#include "Game/Util/MapUtil.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/Util/MtxUtil.hpp"
#include <cmath>
#include <cstdlib>

EffectWorld sWorld;

// The keeper and the effect.
MultiEmitter::MultiEmitter(const char*, const Vec3f* pTranslation, const Vec3f* pRotation, const Vec3f* pScale, const Vec3f& rOffset)
    : mCallBack(new MultiEmitterCallBack(this, pTranslation, pRotation, pScale, rOffset)), mParticleCallBack(), mSyncBck(), mAutoInfo(),
      mLightAffect(), mHash(), mName(), mCreateOnUnclipped(), mForceDeleteOnClipped() {
}

MultiEmitter* EffectKeeper::createEmitter(const char*) {
    MultiEmitter* const pEffect = sWorld.mEffect;
    for (s32 i = 0; i < pEffect->mEmitters.size(); i++) {
        ParticleEmitter* const pEmitter = pEffect->mEmitters[i].mEmitter;
        if (sWorld.mContinuous && sWorld.mMade) {
            continue;  // one still at work stays as it is
        }
        pEmitter->mEmitter->init(nullptr, sWorld.mResource, 1);
        pEmitter->mEmitter->mpEmtrCallBack = pEffect->mCallBack;
    }
    sWorld.mMade = true;
    return pEffect;
}

MultiEmitter* EffectKeeper::getEmitterOrNone(const char*) const {
    return sWorld.mEffect;
}

SingleEmitter* MultiEmitter::getValidEmitter(s32 idx) {
    return idx < mEmitters.size() && mEmitters[idx].isValid() ? &mEmitters[idx] : nullptr;
}

void MultiEmitter::setBaseScale(f32 scale) {
    mCallBack->setBaseScale(scale);
}

SingleEmitter::SingleEmitter() : mEmitter(), mResourceId(), mGroupId(), mSpawn(SINGLE_EMITTER_ONE_TIME_SPAWN) {
}

bool SingleEmitter::isValid() const {
    return mEmitter != nullptr && mEmitter->mEmitter != nullptr;
}

namespace NebulaMods {
    bool sWanted[NEBULA_MOD_EVENT_COUNT];
    void dispatch(NebulaModEvent, s32, void*, const char*) {
        abort();
    }
}  // namespace NebulaMods

namespace Frame {
    u32 newSlot() {
        return 0;
    }
}  // namespace Frame

namespace MotionSignal {
    void emitterInit(EmitterCore*) {
    }
}  // namespace MotionSignal

namespace MR {
    bool isNearZero(f32 value, f32 tolerance) {
        return std::fabs(value) < tolerance;
    }
    bool isNearZero(const Vec3f& rVec, f32 tolerance) {
        return std::fabs(rVec.x) < tolerance && std::fabs(rVec.y) < tolerance && std::fabs(rVec.z) < tolerance;
    }
    namespace Effect {
        bool isEffect2D(const MultiEmitter*) {
            return false;
        }
    }  // namespace Effect
}  // namespace MR

ZoneLightID::ZoneLightID() {
}

// Not reached.
Triangle::Triangle() {
    abort();
}
void EffectKeeper::addEffect(const char*, LiveActor*) {
    abort();
}
void EffectKeeper::changeEffectName(const char*, const char*) {
    abort();
}
void EffectKeeper::deleteEmitter(const char*) {
    abort();
}
void EffectKeeper::deleteEmitterAll() {
    abort();
}
void EffectKeeper::forceDeleteEmitter(const char*) {
    abort();
}
void EffectKeeper::forceDeleteEmitterAll() {
    abort();
}
MultiEmitter* EffectKeeper::getEmitter(const char*) const {
    abort();
}
MultiEmitter* PaneEffectKeeper::getEmitter(const char*) const {
    abort();
}
void EffectKeeper::initAfterPlacementForAttributeEffect(MtxPtr) {
    abort();
}
bool EffectKeeper::isRegisteredEmitter(const char*) const {
    abort();
}
void EffectKeeper::offDraw() {
    abort();
}
void EffectKeeper::onDraw() {
    abort();
}
void EffectKeeper::updateFloorCode(const Triangle*) {
    abort();
}
void MultiEmitter::createEmitterWithCallBack(MultiEmitterCallBackBase*) {
    abort();
}
bool MultiEmitter::isValid() const {
    abort();
}
void MultiEmitter::onCreateSyncClipping() {
    abort();
}
void MultiEmitter::onForceDeleteSyncClipping() {
    abort();
}
void MultiEmitter::setHostMtx(MtxPtr) {
    abort();
}
void MultiEmitter::setHostSRT(const Vec3f*, const Vec3f*, const Vec3f*) {
    abort();
}
void EmitterManager::giveChunks(ParticleChunk*, ParticleChunk*) {
    abort();
}
ParticleChunk* EmitterManager::takeChunk() {
    abort();
}
ParticleChunk* EmitterManager::takeChunkOnWorker(EmitterWork*) {
    abort();
}
void ParticleCore::init_p(EmitterWork*) {
    abort();
}
void ParticleCore::init_c(EmitterWork*, ParticleCore*) {
    abort();
}
namespace MR {
    void normalize(Vec3f*) {
        abort();
    }
    void calcPosBetweenSensors(Vec3f*, const HitSensor*, const HitSensor*, f32) {
        abort();
    }
    bool getFirstPolyOnLineToMap(Vec3f*, Triangle*, const Vec3f&, const Vec3f&) {
        abort();
    }
    void makeMtxUpNoSupportPos(Pos3f*, const Vec3f&, const Vec3f&) {
        abort();
    }
    namespace Effect {
        void addEffectSyncBck(MultiEmitter*, const ModelManager*, const char*) {
            abort();
        }
        void initEffectSyncBck(EffectKeeper*, const ModelManager*, const char*, const char*, s32, f32, f32) {
            abort();
        }
        void requestMovementOffAllLoopEmitters() {
            abort();
        }
        void requestMovementOn(EffectKeeper*) {
            abort();
        }
        void requestMovementOnAllEmitters() {
            abort();
        }
    }  // namespace Effect
}  // namespace MR
