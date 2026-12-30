#include "Game/Particle/EmitterManager.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Particle/EmitterCore.hpp"
#include "Game/Particle/ParticleCore.hpp"
#include "Game/Particle/ParticleChunk.hpp"
#include "Game/Particle/ParticleResources.hpp"
#include "Game/Particle/ParticleDraw.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MotionSignal.hpp"
#include "Game/System/NebulaHost.hpp"

void EmitterManager::addEmitters(u32 num) {
    EmitterCore* p_emtr_link = new (mHeap, 0) EmitterCore[num];

    for (u32 i = 0; i < num; i++) {
        p_emtr_link[i].mpNextEmtr = mpFreeEmtrs;
        mpFreeEmtrs = &p_emtr_link[i];
    }
}

// Out of free ones: as many again, for as long as the scene lasts.
void EmitterManager::growEmitters() {
    addEmitters(emtrNum);
    emtrNum *= 2;
}

ParticleChunk* EmitterManager::takeChunk() {
    ParticleChunk* pChunk = mpFreeChunks;
    if (pChunk != NULL) {
        mpFreeChunks = pChunk->mpNext;
    } else {
        pChunk = new (mHeap, 0) ParticleChunk();
    }
    pChunk->mpNext = NULL;
    return pChunk;
}

void EmitterManager::giveChunks(ParticleChunk* pFirst, ParticleChunk* pLast) {
    pLast->mpNext = mpFreeChunks;
    mpFreeChunks = pFirst;
}

namespace {
    // Chunks a worker's cache takes from the list at once.
    const u32 cChunkRefill = 4;
}  // namespace

ParticleChunk* EmitterManager::takeChunkOnWorker(EmitterWork* pWork) {
    if (pWork->mpChunkCache == NULL) {
        while (__atomic_test_and_set(&mChunkLock, __ATOMIC_ACQUIRE)) {
        }
        for (u32 i = 0; i < cChunkRefill; i++) {
            ParticleChunk* const pChunk = takeChunk();
            pChunk->mpNext = pWork->mpChunkCache;
            pWork->mpChunkCache = pChunk;
        }
        __atomic_clear(&mChunkLock, __ATOMIC_RELEASE);
    }
    ParticleChunk* const pChunk = pWork->mpChunkCache;
    pWork->mpChunkCache = pChunk->mpNext;
    pChunk->mpNext = NULL;
    return pChunk;
}

EmitterManager::EmitterManager(u32 i_emtrNum, NebulaArena* pHeap, u32 i_gidMax, u32 i_ridMax) {
    emtrNum = i_emtrNum;
    mpFreeChunks = NULL;
    mpFreeEmtrs = NULL;
    gidMax = i_gidMax;
    ridMax = i_ridMax;
    mHeap = pHeap;

    addEmitters(i_emtrNum);

    pEmtrUseList = new (pHeap, 0) EmitterList[gidMax];
    for (u32 i = 0; i < gidMax; i++) {
        pEmtrUseList[i].mpFirst = NULL;
        pEmtrUseList[i].mpLast = NULL;
    }
    pResMgrAry = new (pHeap, 0) ParticleResources*[ridMax];
    mpMadeCounts = new (pHeap, 0) u32*[ridMax];
    for (u32 i = 0; i < ridMax; i++) {
        pResMgrAry[i] = NULL;
        mpMadeCounts[i] = NULL;
    }
    mSceneSeed = 0;

    pWd = new (pHeap, 0) EmitterWork();
    mpBuckets = NULL;
    mBucketRoom = 0;
    mCalcStamp = 0;
    mChunkLock = false;
}

namespace {
    // splitmix64's output for the given state and step.
    u32 mixSeed(u64 state, u32 step) {
        u64 z = state + (u64(step) + 1u) * 0x9E3779B97F4A7C15ull;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return u32(z ^ (z >> 31));
    }
}  // namespace

namespace {
    // The groups from this one on are drawn on the screen, not in the scene.
    const u32 cScreenGroup = 6;
}  // namespace

EmitterCore* EmitterManager::createSimpleEmitterID(Vec3f const& pos, u32 resID, u32 group_id, u32 res_mgr_id,
                                                         EmitterCallBack* emtrCB, ParticleCallBack* ptclCB) {
    // P-192: the group and manager indexed their tables with no bound and the manager was read with no null check.
    if (group_id >= gidMax || res_mgr_id >= ridMax || pResMgrAry[res_mgr_id] == NULL) {
        NEBULA_PANIC("a particle emitter in group %u of %u, resource manager %u of %u (%s)", group_id, gidMax, res_mgr_id, ridMax,
                     res_mgr_id < ridMax ? "none entered" : "past the managers");
    }
    ParticleResource* pRes = pResMgrAry[res_mgr_id]->getResource(resID);

    if (pRes == NULL) {
    } else {
        if (mpFreeEmtrs == NULL) {
            growEmitters();
        }

        EmitterCore* emtr = mpFreeEmtrs;
        mpFreeEmtrs = emtr->mpNextEmtr;
        EmitterList& list = pEmtrUseList[group_id];
        emtr->mpPrevEmtr = list.mpLast;
        emtr->mpNextEmtr = NULL;
        if (list.mpLast != NULL) {
            list.mpLast->mpNextEmtr = emtr;
        } else {
            list.mpFirst = emtr;
        }
        list.mpLast = emtr;
        // The disc's seeds as made: manager and resource in the low 32 bits (P-188's packing is R4.4's).
        const u64 resource = (u64(mSceneSeed) << 32) | (u64(res_mgr_id) << 16) | resID;
        emtr->init(this, pRes, mixSeed(resource, mpMadeCounts[res_mgr_id][resID]++));
        emtr->mpEmtrCallBack = emtrCB;
        emtr->mWorkerStamp = 0;  // a freed emitter made again in the walk is calculated there
        emtr->mpPtclCallBack = ptclCB;
        emtr->mGroupID = group_id;
        emtr->mResMgrID = res_mgr_id;
        emtr->mEffectName = MotionSignal::emitterName(emtr);
        ParticleLighting::start(&emtr->mLight, pResMgrAry[res_mgr_id]->substanceOf(emtr->mEffectName), emtr->mEffectName);
        emtr->mGlobalTrs.set(pos);
        return emtr;
    }

    return NULL;
}

#if defined(NEBULA_PLAIN_MODULE)
namespace {
    // Fewer emitters without callbacks than this in a group: the pass is not worth its start.
    const u32 cWorkerEmitters = 16;

    // An emitter whose callbacks, if any, touch only it (EmitterCallBack::isOwnEmitterOnly): the game's follow of its
    // host and its colours do; game code that asks more of the game stays on the game thread.
    bool isOnWorker(const EmitterCore* pEmitter) {
        return (pEmitter->mpEmtrCallBack == NULL || pEmitter->mpEmtrCallBack->isOwnEmitterOnly()) &&
               (pEmitter->mpPtclCallBack == NULL || pEmitter->mpPtclCallBack->isOwnEmitterOnly());
    }

    struct CalcPass {
        EmitterManager* mpManager;
        EmitterManager::CalcBucket* mpBuckets;
    };

    // A worker's buckets: each its resource's emitters in list order, with a work record of the worker's own (the
    // manager's, as the camera left it) and its chunk cache.
    void calcBuckets(void* pContext, u32 first, u32 last) {
        const CalcPass* const pPass = static_cast< const CalcPass* >(pContext);
        EmitterWork work = *pPass->mpManager->pWd;
        work.mOnWorker = true;
        work.mpChunkCache = NULL;
        for (u32 b = first; b < last; b++) {
            for (EmitterCore* pEmitter = pPass->mpBuckets[b].mpFirst; pEmitter != NULL; pEmitter = pEmitter->mpNextJob) {
                pEmitter->mWorkerDone = pEmitter->mpRes->calc(&work, pEmitter);
            }
        }
        pPass->mpBuckets[first].mpCache = work.mpChunkCache;
    }
}  // namespace
#endif

void EmitterManager::calc(u32 group_id) {
    if (group_id >= gidMax) {
        NEBULA_PANIC("particle group %u calculated, of %u", group_id, gidMax);
    }
    mCalcStamp++;
#if defined(NEBULA_PLAIN_MODULE)
    // G3.5: the emitters whose calc reads and writes only the emitter, its particles, its resource and the work record
    // (no callback, or callbacks that touch only it) first, on the workers, a resource's emitters on one thread in list
    // order. Then the walk below in list order on this thread: it calculates the rest (a callback that calls game code)
    // and frees every finished emitter, so the frees, and any emitter a callback makes, go as they did.
    u32 buckets = 0;
    u32 jobs = 0;
    for (EmitterCore* emtr = pEmtrUseList[group_id].mpFirst; emtr != NULL; emtr = emtr->mpNextEmtr) {
        if (::isOnWorker(emtr)) {
            jobs++;
        }
    }
    if (jobs >= cWorkerEmitters) {
        if (mBucketRoom < jobs) {
            // As many again, for as long as the scene lasts (as the emitters grow).
            mBucketRoom = jobs * 2;
            mpBuckets = new (mHeap, 0) CalcBucket[mBucketRoom];
        }
        for (EmitterCore* emtr = pEmtrUseList[group_id].mpFirst; emtr != NULL; emtr = emtr->mpNextEmtr) {
            if (!::isOnWorker(emtr)) {
                continue;
            }
            ParticleResource* const pRes = emtr->mpRes;
            if (pRes->mBucketStamp != mCalcStamp) {
                pRes->mBucketStamp = mCalcStamp;
                pRes->mBucket = buckets++;
                mpBuckets[pRes->mBucket].mpFirst = NULL;
                mpBuckets[pRes->mBucket].mpCache = NULL;
            }
            CalcBucket& bucket = mpBuckets[pRes->mBucket];
            if (bucket.mpFirst == NULL) {
                bucket.mpFirst = emtr;
            } else {
                bucket.mpLast->mpNextJob = emtr;
            }
            bucket.mpLast = emtr;
            emtr->mpNextJob = NULL;
            emtr->mWorkerStamp = mCalcStamp;
        }
        const CalcPass pass = {this, mpBuckets};
        NebulaHost::parallelFor(buckets, 1, &calcBuckets, const_cast< CalcPass* >(&pass));
        for (u32 b = 0; b < buckets; b++) {
            ParticleChunk* const pFirst = mpBuckets[b].mpCache;
            if (pFirst != NULL) {
                ParticleChunk* pLast = pFirst;
                while (pLast->mpNext != NULL) {
                    pLast = pLast->mpNext;
                }
                giveChunks(pFirst, pLast);
            }
        }
    }
#endif
    EmitterCore* pNext = NULL;
    for (EmitterCore* emtr = pEmtrUseList[group_id].mpFirst; emtr != NULL; emtr = pNext) {
        pNext = emtr->mpNextEmtr;

        const bool done = emtr->mWorkerStamp == mCalcStamp ? emtr->mWorkerDone : emtr->mpRes->calc(pWd, emtr);
        if (done && !emtr->checkStatus(0x200))
            forceDeleteEmitter(emtr);
    }
}

void EmitterManager::calcYBBCam() {
    Vec3f axis(0.0f, pWd->mPosCamMtx[1][1], pWd->mPosCamMtx[2][1]);
    if (!MR::isNearZero(axis)) {
        MR::normalize(&axis);
        pWd->mYBBCamMtx[0][0] = 1.0f;
        pWd->mYBBCamMtx[0][1] = 0.0f;
        pWd->mYBBCamMtx[0][2] = 0.0f;
        pWd->mYBBCamMtx[0][3] = pWd->mPosCamMtx[0][3];
        pWd->mYBBCamMtx[1][0] = 0.0f;
        pWd->mYBBCamMtx[1][1] = axis.y;
        pWd->mYBBCamMtx[1][2] = -axis.z;
        pWd->mYBBCamMtx[1][3] = pWd->mPosCamMtx[1][3];
        pWd->mYBBCamMtx[2][0] = 0.0f;
        pWd->mYBBCamMtx[2][1] = axis.z;
        pWd->mYBBCamMtx[2][2] = axis.y;
        pWd->mYBBCamMtx[2][3] = pWd->mPosCamMtx[2][3];
    }
}

void EmitterManager::draw(ParticleCamera const* drawInfo, u32 group_id) {
    if (group_id >= gidMax) {
        NEBULA_PANIC("particle group %u drawn, of %u", group_id, gidMax);
    }
    drawInfo->getCamMtx(pWd->mPosCamMtx);
    drawInfo->getPrjMtx(pWd->mPrjMtx);
    calcYBBCam();
    ParticleDraw::camera(pWd->mPosCamMtx);

    u32 count = 0;
    for (EmitterCore* emtr = pEmtrUseList[group_id].mpFirst; emtr != NULL; emtr = emtr->mpNextEmtr) {
        count += emtr->checkStatus(0x04) || emtr->getParticleNumber() == 0 ? 0 : 1;
    }
    if (count < 2 || group_id >= cScreenGroup || !Frame::effectLight()) {
        for (EmitterCore* emtr = pEmtrUseList[group_id].mpFirst; emtr != NULL; emtr = emtr->mpNextEmtr) {
            if (!emtr->checkStatus(0x04)) {
                pWd->mpResMgr = pResMgrAry[emtr->mResMgrID];
                emtr->mpRes->draw(pWd, emtr);
            }
        }
        return;
    }
    // With the effects' light on, the effect farthest from the eye goes first. The emitters of one effect are at one
    // place and keep their order.
    EmitterCore** const pEmitters = Frame::alloc< EmitterCore* >(count);
    f32* const pDepths = Frame::alloc< f32 >(count);
    u32* const pOrder = Frame::alloc< u32 >(count * 2);
    const f32* const pView = pWd->mPosCamMtx[2];
    u32 at = 0;
    for (EmitterCore* emtr = pEmtrUseList[group_id].mpFirst; emtr != NULL; emtr = emtr->mpNextEmtr) {
        if (!emtr->checkStatus(0x04) && emtr->getParticleNumber() != 0) {
            pEmitters[at] = emtr;
            pDepths[at++] = -(pView[0] * emtr->mGlobalTrs.x + pView[1] * emtr->mGlobalTrs.y + pView[2] * emtr->mGlobalTrs.z);
        }
    }
    ParticleMotion::farthestFirst(pDepths, count, pOrder, pOrder + count);
    for (u32 i = 0; i < count; i++) {
        EmitterCore* const emtr = pEmitters[pOrder[i]];
        pWd->mpResMgr = pResMgrAry[emtr->mResMgrID];
        emtr->mpRes->draw(pWd, emtr);
    }
}

void EmitterManager::forceDeleteEmitter(EmitterCore* emtr) {
    emtr->deleteAllParticle();
    emtr->releaseChunks();
    emtr->setStatus(0x300);
    EmitterList& list = pEmtrUseList[emtr->getGroupID()];
    if (emtr->mpPrevEmtr != NULL) {
        emtr->mpPrevEmtr->mpNextEmtr = emtr->mpNextEmtr;
    } else {
        list.mpFirst = emtr->mpNextEmtr;
    }
    if (emtr->mpNextEmtr != NULL) {
        emtr->mpNextEmtr->mpPrevEmtr = emtr->mpPrevEmtr;
    } else {
        list.mpLast = emtr->mpPrevEmtr;
    }
    emtr->mpPrevEmtr = NULL;
    emtr->mpNextEmtr = mpFreeEmtrs;
    mpFreeEmtrs = emtr;
}

void EmitterManager::entryResourceManager(ParticleResources* resMgr, u32 resMgrID) {
    if (resMgrID >= ridMax || resMgr == NULL) {
        NEBULA_PANIC("particle resource manager %u entered, of %u", resMgrID, ridMax);
    }
    pResMgrAry[resMgrID] = resMgr;
    mpMadeCounts[resMgrID] = new (mHeap, 0) u32[resMgr->mUserIndexCount];
    for (u32 i = 0; i < resMgr->mUserIndexCount; i++) {
        mpMadeCounts[resMgrID][i] = 0;
    }
}

void EmitterManager::startScene(u32 sceneSeed) {
    mSceneSeed = sceneSeed;
    for (u32 id = 0; id < ridMax; id++) {
        if (pResMgrAry[id] != NULL) {
            for (u32 i = 0; i < pResMgrAry[id]->mUserIndexCount; i++) {
                mpMadeCounts[id][i] = 0;
            }
        }
    }
}
