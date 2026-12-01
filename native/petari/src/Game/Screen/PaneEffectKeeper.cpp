#include "Game/Screen/PaneEffectKeeper.hpp"
#include "Game/Effect/EffectSystemUtil.hpp"
#include "Game/Effect/MultiEmitter.hpp"
#include "Game/Effect/ParticleResourceHolder.hpp"
#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Util/HashUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include <algorithm>

PaneEffectKeeper::PaneEffectKeeper(LayoutActor* pActor, const LayoutManager* pManager, int myInt, const char* pName)
    : mHost(pActor), mName(pName), mEmitters() {
    if (pName == nullptr) {
        mName = pManager->mLayoutName;
    }

    s32 effectNum = MR::getParticleResourceHolder()->getAutoEffectNum(mName);
    mEmitters.init(myInt + effectNum);

    for (s32 idx = 0; idx < mEmitters.mCount; idx++) {
        mEmitters.mArray[idx] = nullptr;
    }
}

void PaneEffectKeeper::init(const LayoutActor* pActor, const EffectSystem* pSystem) {
    if (mName == nullptr) {
        return;
    }

    if (pSystem != nullptr) {
        MR::Effect::registerAutoEffectInfoGroup(this, pSystem, pActor, mName);
        return;
    }

    MR::Effect::registerAutoEffectInfoGroup(this, pActor, mName);
}

void PaneEffectKeeper::add(const char* pName1, const char* pName2, const char* pName3) {
    if (mHost->getLayoutManager()->isExistPaneMtxRef(pName1) == false) {
        mHost->createPaneMtxRef(pName1);
    }

    MultiEmitter* pEmitter = new MultiEmitter(pName2, mHost->getPaneMtxRef(pName1), Vec3f(0.0f, 0.0f, 0.0f));

    registerEffect(pEmitter, pName3);
}

MultiEmitter* PaneEffectKeeper::createEmitter(const char* pName) {
    MultiEmitter* pEmitter = find(pName);

    // An effect name the layout's effect list lacks (a mod's list) makes no emitter.
    if (pEmitter != nullptr) {
        pEmitter->createEmitter();
    }

    return pEmitter;
}

void PaneEffectKeeper::deleteEmitter(const char* pName) {
    MultiEmitter* pEmitter = find(pName);

    if (pEmitter != nullptr) {
        pEmitter->deleteEmitter();
    }
}

void PaneEffectKeeper::forceDeleteEmitter(const char* pName) {
    MultiEmitter* pEmitter = find(pName);

    if (pEmitter != nullptr) {
        pEmitter->forceDeleteEmitter();
    }
}

void PaneEffectKeeper::deleteEmitterAll() {
    for (s32 idx = 0; idx < mEmitters.mCount; idx++) {
        mEmitters.mArray[idx]->deleteEmitter();
    }
}

void PaneEffectKeeper::forceDeleteEmitterAll() {
    for (s32 idx = 0; idx < mEmitters.mCount; idx++) {
        mEmitters.mArray[idx]->forceDeleteEmitter();
    }
}

void PaneEffectKeeper::clear() {
    for (auto& item : mEmitters) {
        item->playCalcAndDeleteForeverEmitter();
    }
}

MultiEmitter* PaneEffectKeeper::getEmitter(const char* pName) const {
    return find(pName);
}

void PaneEffectKeeper::changeAnim() {
}

void PaneEffectKeeper::registerEffect(MultiEmitter* pEmitter, const char* pName) {
    if (pName != nullptr) {
        pEmitter->setName(pName);
    }

    mEmitters.push_back(pEmitter);
}

// By name and its full hash (P-204: two names with the same low 16 bits of their hash found the first).
MultiEmitter* PaneEffectKeeper::find(const char* pName) const {
    const u32 hash = MR::getHashCode(pName);
    for (MultiEmitter* const* pEmitter = mEmitters.begin(); pEmitter != mEmitters.end(); pEmitter++) {
        if ((*pEmitter)->isEqualName(pName, hash)) {
            return *pEmitter;
        }
    }

    return nullptr;
}
