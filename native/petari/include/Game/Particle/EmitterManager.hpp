#pragma once

#include <nebula_geometry.hpp>
#include "Game/Particle/ParticleCamera.hpp"

class EmitterCallBack;
class ParticleCallBack;
class EmitterCore;
class ParticleResources;
class ParticleCore;
struct ParticleChunk;
class NebulaArena;
struct EmitterWork;

// A group's live emitters, oldest first: calc and draw go in that order.
struct EmitterList {
    EmitterCore* mpFirst;
    EmitterCore* mpLast;
};

class EmitterManager {
public:
    EmitterManager(u32 emitterCount, NebulaArena* pHeap, u32 groupCount, u32 resourceCount);
    // An emitter of the resource manager's resource in the group: null when the manager has no such resource; a group
    // or manager past the ones made is the caller's fault and refused.
    EmitterCore* createSimpleEmitterID(Vec3f const&, u32 resourceId, u32 groupId, u32 resourceManagerId, EmitterCallBack*,
                                       ParticleCallBack*);
    void calc(u32);
    void draw(ParticleCamera const*, u32);
    void forceDeleteEmitter(EmitterCore*);
    void entryResourceManager(ParticleResources*, u32);
    // Starts the emitters' seeds over: each emitter's seed comes from the scene, its resource and how many emitters of that
    // resource the scene made before it, so emitters added or removed elsewhere leave its particles as they were.
    void startScene(u32 sceneSeed);
    void calcYBBCam();
    ParticleResources* getResourceManager(u32 res_mgr_id) const {
        return res_mgr_id < ridMax ? pResMgrAry[res_mgr_id] : nullptr;
    }
    void addEmitters(u32);
    void growEmitters();
    // A chunk of free particle slots for an emitter (a new one when none is free), and an emitter's chunks back.
    ParticleChunk* takeChunk();
    void giveChunks(ParticleChunk* pFirst, ParticleChunk* pLast);
    // A worker's chunk: from its work record's cache, which takes a few at a time from the list under the lock.
    ParticleChunk* takeChunkOnWorker(EmitterWork* pWork);

    // A resource's emitters in the workers' pass (G3.5).
    struct CalcBucket {
        EmitterCore* mpFirst;
        EmitterCore* mpLast;
        ParticleChunk* mpCache;  // what a worker's cache had left when it finished, for the list
    };

public:
    // Live emitters by group, and the free ones (a stack through mpNextEmtr).
    EmitterList* pEmtrUseList;
    EmitterCore* mpFreeEmtrs;
    ParticleChunk* mpFreeChunks;
    ParticleResources** pResMgrAry;
    // Emitters made this scene, by resource manager and resource.
    u32** mpMadeCounts;
    u32 mSceneSeed;
    EmitterWork* pWd;
    // The workers' pass: the buckets' room, how many a calc made, the calcs counted (a bucket's stamp), and the lock of
    // the chunk list while workers take from it.
    CalcBucket* mpBuckets;
    u32 mBucketRoom;
    u32 mCalcStamp;
    bool mChunkLock;  // taken with __atomic_test_and_set, given back with __atomic_clear
    u32 emtrNum;
    u32 gidMax;
    u32 ridMax;
    NebulaArena* mHeap;
};
