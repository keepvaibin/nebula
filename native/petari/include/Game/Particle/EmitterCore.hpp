#pragma once

#include <nebula_geometry.hpp>
#include "Game/Particle/EmitterDynamics.hpp"
#include "Game/Particle/EmitterCallBack.hpp"
#include "Game/Particle/ParticleLighting.hpp"
#include "Game/Particle/ParticleList.hpp"
#include "Game/Particle/ParticleMath.hpp"
#include "Game/Particle/ParticleRandom.hpp"
#include "Game/Particle/ParticleResource.hpp"
#include <stdint.h>

class ParticleResources;
class EmitterCore;
class SingleEmitter;
struct ParticleChunk;
class EmitterManager;
class ParticleCallBack;

struct EmitterWork {
    struct VolumeCalcData {
        Vec3f mVolumePos;
        Vec3f mVelOmni;
        Vec3f mVelAxis;
    };

    EmitterCore* mpEmtr;
    ParticleResource* mpRes;
    ParticleResources* mpResMgr;
    VolumeCalcData mVolumeCalcData;
    f32 mVolumeSize;
    f32 mVolumeMinRad;
    f32 mVolumeSweep;
    s32 mEmitCount;
    s32 mVolumeEmitIdx;
    Mtx mDirectionMtx;
    Mtx mRotationMtx;
    Mtx mGlobalRot;
    Mtx mGlobalSR;
    Vec3f mEmitterPos;
    Vec3f mGlobalScl;
    Vec3f mGlobalEmtrDir;
    Vec3f mPublicScale;
    Vec3f mGlobalPos;
    Vec2f mGlobalPtclScl;
    Vec2f mPivot;
    Mtx mYBBCamMtx;
    Mtx mPosCamMtx;
    Mtx mPrjMtx;
    ParticleList* mpAlivePtcl;
    ParticleSlot* mpCurNode;
    s32 mVolumeAngleNum;
    s32 mVolumeAngleMax;
    s32 mVolumeX;
    s32 mDivNumber;
    f32 mScaleAnm;
    u32 mDirType;
    u32 mRotType;
    u32 mPlaneType;
    u32 mListType;
    u32 mPrjType;
    s16 mClrKeyFrame;
    u8 mDrawCount;
    // A worker's calc (G3.5): its emitters' new chunks come from this cache, refilled from the manager's list under its
    // lock. Off a worker both stay null and false, and a chunk comes from the list itself.
    bool mOnWorker;
    ParticleChunk* mpChunkCache;
};

enum {
    EmitterStatus_StopEmit = 0x01,
    EmitterStatus_StopCalc = 0x02,
    EmitterStatus_StopDraw = 0x04,
    EmitterStatus_EnableDeleteEmitter = 0x08,
    EmitterStatus_FirstEmit = 0x10,
    EmitterStatus_RateStepEmit = 0x20,
    EmitterStatus_Immortal = 0x40,
};

class EmitterCore {
public:
    EmitterCore();
    void init(EmitterManager*, ParticleResource*, u32 seed);
    // Every slot free again (no live particles): the chunks back to the manager.
    void releaseChunks();
    bool processTillStartFrame();
    bool processTermination();
    void calcEmitterGlobalPosition(Vec3f*) const;
    void deleteAllParticle();
    // A new particle of the calc whose work record is given (the manager's, or a worker's).
    ParticleCore* createChild(EmitterWork*, ParticleCore*);
    ParticleCore* createParticle(EmitterWork*);

    void initStatus(u32 status) {
        mStatus = status;
    }
    void setStatus(u32 status) {
        mStatus |= status;
    }
    void clearStatus(u32 status) {
        mStatus &= ~status;
    }
    u32 checkStatus(u32 status) const {
        return (mStatus & status);
    }
    /* SMG1 change -- returns u32 instead of bool */
    u32 checkFlag(u32 flag) const {
        return (mpRes->getDyn()->getFlag() & flag);
    }
    u32 getResourceManagerID() const {
        return mResMgrID;
    }
    u32 getGroupID() const {
        return mGroupID;
    }
    u8 getDrawTimes() const {
        return mDrawTimes;
    }
    f32 getRate() const {
        return mRate;
    }
    void setRate(f32 rate) {
        mRate = rate;
    }
    void setDirectionalSpeed(f32 i_speed) {
        mDirSpeed = i_speed;
    }
    void setGlobalRTMatrix(const Mtx m) {
        ParticleMath::splitRT(m, mGlobalRot, &mGlobalTrs);
    }
    void setGlobalSRTMatrix(const Mtx m) {
        ParticleMath::splitSRT(m, mGlobalRot, &mGlobalScl, &mGlobalTrs);
        mGlobalPScl.set(mGlobalScl.x, mGlobalScl.y);
    }
    void setGlobalTranslation(f32 x, f32 y, f32 z) {
        mGlobalTrs.set(x, y, z);
    }
    void setGlobalTranslation(const Vec3f& trs) {
        mGlobalTrs.set(trs);
    }
    void setGlobalRotation(const Vec3< s16 >& rot) {
        ParticleMath::xyzRotateMtx(rot.x, rot.y, rot.z, mGlobalRot);
    }
    void setGlobalPrmColor(u8 r, u8 g, u8 b) {
        mGlobalPrmClr.r = r;
        mGlobalPrmClr.g = g;
        mGlobalPrmClr.b = b;
    }
    void setGlobalEnvColor(u8 r, u8 g, u8 b) {
        mGlobalEnvClr.r = r;
        mGlobalEnvClr.g = g;
        mGlobalEnvClr.b = b;
    }
    void setLifeTime(s16 lifetime) {
        mLifeTime = lifetime;
    }
    void setEaseIn(f32 share) {
        mEaseIn = share;
    }

    void setGlobalScale(const Vec3f& scale) {
        mGlobalScl.set(scale);
        mGlobalPScl.set(scale.x, scale.y);
    }
    void setDirection(const Vec3f& direction) {
        mLocalDir.set(direction);
    }

    void setLocalScale(const Vec3f& scale) {
        mLocalScl.set(scale);
    }

    f32 get_r_f() {
        return mRndm.get_rndm_f();
    }
    f32 get_r_zp() {
        return mRndm.get_rndm_zp();
    }
    f32 get_r_zh() {
        return mRndm.get_rndm_zh();
    }
    s16 get_r_ss() {
        return mRndm.get_rndm_ss();
    }

    void stopCreateParticle() {
        setStatus(EmitterStatus_StopEmit);
    }
    void becomeInvalidEmitter() {
        stopCreateParticle();
        mMaxFrame = 1;
    }

    void stopCalcEmitter() {
        setStatus(EmitterStatus_StopCalc);
    }
    void playCalcEmitter() {
        clearStatus(EmitterStatus_StopCalc);
    }
    void stopDrawParticle() {
        setStatus(EmitterStatus_StopDraw);
    }
    void playDrawParticle() {
        clearStatus(EmitterStatus_StopDraw);
    }

    // The emitter's owner (EffectSystemUtil's SingleEmitter), held as what it is (P-149).
    SingleEmitter* getUserWork() const {
        return mpUserWork;
    }
    void setUserWork(SingleEmitter* pUserWork) {
        mpUserWork = pUserWork;
    }
    u32 getParticleNumber() const {
        return mAlivePtclBase.getNum() + mAlivePtclChld.getNum();
    }
    bool isEnableDeleteEmitter() const {
        return checkStatus(EmitterStatus_EnableDeleteEmitter) && getParticleNumber() == 0;
    }
    void setParticleCallBackPtr(ParticleCallBack* cb) {
        mpPtclCallBack = cb;
    }
    EmitterCallBack* getEmitterCallBackPtr() const {
        return mpEmtrCallBack;
    }
    u32 getAge() const {
        return mTick;
    }

    void setMaxFrame(s32 maxFrame) {
        mMaxFrame = maxFrame;
    }

public:
    Vec3f mLocalScl;
    Vec3f mLocalTrs;
    Vec3f mLocalDir;
    s32 mMaxFrame;
    f32 mRate;
    f32 mVolumeSweep;
    f32 mVolumeMinRad;
    f32 mAwayFromCenterSpeed;
    f32 mAwayFromAxisSpeed;
    f32 mDirSpeed;
    f32 mSpread;
    f32 mRndmDirSpeed;
    f32 mAirResist;
    Vec3< s16 > mLocalRot;
    s16 mLifeTime;
    u16 mVolumeSize;
    u8 mRateStep;
    // Its neighbours in its group's list (EmitterManager); the next free one while it is free.
    EmitterCore* mpPrevEmtr;
    EmitterCore* mpNextEmtr;
    Mtx mGlobalRot;
    Vec3f mGlobalScl;
    Vec3f mGlobalTrs;
    Vec2f mGlobalPScl;
    // This emission's own scale (MR::emitEffectWithScale), on top of its host's and its effect's; 1 when none was asked.
    f32 mEmitScale;
    // The share of a particle's life in which it grows and brightens to its full size and alpha; 0: full at once.
    f32 mEaseIn;
    NebulaColor8 mGlobalPrmClr;
    NebulaColor8 mGlobalEnvClr;
    SingleEmitter* mpUserWork;
    // P-149: the draw's rotation and direction (ParticleResource::calcWorkData_d), made at the first draw of a game
    // frame and kept for the frame's other draws.
    Mtx mDrawRot;
    Vec3f mDrawDir;
    u32 mDrawWorkFrame;
    bool mDrawWorkMade;
    ParticleRandom mRndm;
    ParticleList mAlivePtclBase;
    ParticleList mAlivePtclChld;
    // This emitter's free slots, and the chunks they and its live particles are in (from the manager; back to it when
    // the emitter goes).
    ParticleList mPtclPool;
    ParticleChunk* mpChunks;
    ParticleChunk* mpLastChunk;
    EmitterManager* mpEmtrMgr;
    ParticleResource* mpRes;
    EmitterCallBack* mpEmtrCallBack;
    ParticleCallBack* mpPtclCallBack;
    u32 mStatus;
    f32 mEmitCount;
    f32 mScaleOut;
    u32 mTick;
    s16 mWaitTime;
    s32 mRateStepTimer;
    NebulaColor8 mPrmClr;
    NebulaColor8 mEnvClr;
    u8 mDrawTimes;
    u32 mTexAnmIdx;  // a place in the resource's texture list
    u32 mGroupID;
    u32 mResMgrID;
    u32 mDrawSlot;  // names its draws from frame to frame
    u32 mEffectName;  // its effect's name for its draws (MotionSignal::emitterName), set when it is made
    u32 mMotionEpoch;  // counts the pooled emitter's effects (MotionSignal)
    ParticleLight mLight;  // what its particles are made of and the light where it is
    // The workers' pass (G3.5): the calc it was handed to (the manager's count), the next emitter of its resource's
    // bucket, and its calc's answer.
    u32 mWorkerStamp;
    EmitterCore* mpNextJob;
    bool mWorkerDone;
};

enum {
    ParticleStatus_Invisible = 0x08,
};
