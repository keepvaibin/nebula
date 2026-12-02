#include "Game/Effect/SyncBckEffectInfo.hpp"
#include "Game/Animation/XanimePlayer.hpp"
#include "Game/Animation/XanimeResource.hpp"
#include "Game/Util/StringUtil.hpp"

SyncBckEffectInfo::BckResourceInfo::BckResourceInfo(const XanimePlayer* pPlayer, const char* pName) : mName(pName), mResource() {
    mResource = static_cast< Clip* >(pPlayer->mResourceTable->findResMotion(pName));
}

// A clip the model lacks (a name a mod's effect table gives) is not a looping one (P-258).
bool SyncBckEffectInfo::BckResourceInfo::isLoop() const {
    return mResource != nullptr &&
           (mResource->getAttribute() == FrameCtrl::EMode_LOOP || mResource->getAttribute() == FrameCtrl::EMode_LOOP_REVERSE);
}

SyncBckEffectInfo::SyncBckEffectInfo(const XanimePlayer* pPlayer, const char* pName, s32 capacity, f32 startFrame, f32 endFrame, bool continueAnimEnd)
    : mBckResources(), mCount(), mStartFrame(startFrame), mEndFrame(endFrame), mContinueAnimEnd(continueAnimEnd),
      mCapacity(capacity > 0 ? capacity : 1) {
    mBckResources = new BckResourceInfo*[mCapacity];
    addBck(pPlayer, pName);
}

void SyncBckEffectInfo::addBck(const XanimePlayer* pPlayer, const char* pName) {
    if (mCount == mCapacity) {
        BckResourceInfo** pGrown = new BckResourceInfo*[mCapacity * 2];
        for (s32 i = 0; i < mCount; i++) {
            pGrown[i] = mBckResources[i];
        }
        delete[] mBckResources;
        mBckResources = pGrown;
        mCapacity *= 2;
    }
    BckResourceInfo* pInfo = new BckResourceInfo(pPlayer, pName);
    const s32 index = mCount++;
    mBckResources[index] = pInfo;
}

bool SyncBckEffectInfo::isRegisteredBck(const char* pName) const {
    if (pName == nullptr) {
        return false;
    }

    for (BckResourceInfo** pInfo = mBckResources; pInfo != mBckResources + mCount; pInfo++) {
        if (MR::isEqualStringCase(pName, (*pInfo)->mName)) {
            return true;
        }
    }

    return false;
}

bool SyncBckEffectInfo::isBckLoop(const char* pName) const {
    if (pName == nullptr) {
        return false;
    }

    BckResourceInfo* pResource = nullptr;

    for (BckResourceInfo** pInfo = mBckResources; pInfo != mBckResources + mCount; pInfo++) {
        if (MR::isEqualStringCase((*pInfo)->mName, pName)) {
            pResource = *pInfo;
            break;
        }
    }

    if (pResource == nullptr) {
        return false;
    }

    return pResource->isLoop();
}

namespace MR {
    namespace Effect {
        bool isExistSyncBckDeleteFrame(const SyncBckEffectInfo* pInfo) {
            const f32 endFrame = pInfo->mEndFrame;
            return 0.0f <= endFrame;
        }
    };  // namespace Effect
};  // namespace MR
