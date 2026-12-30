// SPDX-License-Identifier: GPL-3.0-only
// The parts of the game an actor asks, for clipping_world.hpp: its flags, its state machine and its clipping are the
// game's own; sensors, sound, collision and effects answer only what the tests set.
#include "clipping_world.hpp"

#include "Game/LiveActor/ActorStateKeeper.hpp"
#include "Game/LiveActor/ClippingActorHolder.hpp"
#include "Game/LiveActor/ClippingActorInfo.hpp"
#include "Game/LiveActor/ClippingDirector.hpp"
#include "Game/LiveActor/ClippingGroupHolder.hpp"
#include "Game/LiveActor/ClippingJudge.hpp"
#include "Game/LiveActor/HitSensor.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/LiveActor/Spine.hpp"
#include "Game/LiveActor/ViewGroupCtrl.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/LumaViewport.hpp"
#include "Game/Util.hpp"
#include "Game/Util/PlacementId.hpp"

#include <math.h>
#include <new>
#include <stdlib.h>
#include <string.h>

const Vec gZeroVec = {0.0f, 0.0f, 0.0f};

// The leak checker of a sanitizer build is asked whether to look (its other checks stay): a scene's holders and an
// actor's state machine have no destructors, the scene's arena goes whole in the game, and these tests have no arena.
extern "C" int __lsan_is_turned_off() {
    return 1;
}

namespace ClippingWorld {
    State sState;

    namespace {
        const s32 cMaxActors = 16;
        LiveActor* sActors[cMaxActors];
        s32 sEffectLeft[cMaxActors];
        bool sInDrawLists[cMaxActors];
        bool sDrawsNothing[cMaxActors];
        s32 sActorNum = 0;
        ClippingDirector* sDirector = nullptr;
        Pos3f sView;
        Vec3f sEyeBefore;
        Vec3f sLookBefore;
        f32 sAspectBefore;
        const f32 cNearZ = 100.0f;
        const f32 cFarZ = 1000000.0f;

        s32 indexOf(const LiveActor* pActor) {
            for (s32 i = 0; i < sActorNum; i++) {
                if (sActors[i] == pActor) {
                    return i;
                }
            }
            return 0;
        }

        void unit(Vec3f* pVec) {
            const f32 length = sqrtf(pVec->dot(*pVec));
            pVec->set(pVec->x / length, pVec->y / length, pVec->z / length);
        }

        // The view matrix of a camera: its right, its up and against its look.
        void makeView() {
            Vec3f back(-sState.mLook.x, -sState.mLook.y, -sState.mLook.z);
            unit(&back);
            const Vec3f worldUp(0.0f, 1.0f, 0.0f);
            Vec3f right;
            right.cross(worldUp, back);
            unit(&right);
            Vec3f up;
            up.cross(back, right);
            const Vec3f* const rows[3] = {&right, &up, &back};
            for (s32 r = 0; r < 3; r++) {
                sView.mMtx[r][0] = rows[r]->x;
                sView.mMtx[r][1] = rows[r]->y;
                sView.mMtx[r][2] = rows[r]->z;
                sView.mMtx[r][3] = -rows[r]->dot(sState.mEye);
            }
        }

        // The picture's half angles: 16:9's height and wider from 16:9 on, 16:9's width and taller below it.
        bool isBallShown(const Vec3f& rEye, const Vec3f& rLook, f32 aspect, const Vec3f& rPos, f32 radius) {
            Vec3f front(rLook);
            unit(&front);
            const Vec3f worldUp(0.0f, 1.0f, 0.0f);
            Vec3f right;
            right.cross(front, worldUp);
            unit(&right);
            Vec3f up;
            up.cross(right, front);
            Vec3f to;
            to.sub(rPos, rEye);
            const f32 half = sState.mFovy * 3.14159265f / 360.0f;
            const f32 tanUp = aspect >= 16.0f / 9.0f ? tanf(half) : tanf(half) * (16.0f / 9.0f) / aspect;
            const f32 across = atanf(tanUp * aspect);
            const f32 high = atanf(tanUp);
            const f32 x = fabsf(to.dot(right));
            const f32 y = fabsf(to.dot(up));
            const f32 z = to.dot(front);
            // The ball against the two side planes and the two level ones, each at its angle from the look.
            return x * cosf(across) - z * sinf(across) < radius && y * cosf(high) - z * sinf(high) < radius && z > -radius;
        }

        uint32_t option(void*, uint32_t what) {
            if (what == NEBULA_OPTION_CONSOLE_DISTANCE) {
                return sState.mConsoleDistance ? 1u : 0u;
            }
            return what == NEBULA_OPTION_RUN_ALL && sState.mRunAll ? 1u : 0u;
        }
    }  // namespace

    void begin() {
        sState = State();
        sActorNum = 0;
        sDirector = new ClippingDirector();
        sEyeBefore = sState.mEye;
        sLookBefore = sState.mLook;
        sAspectBefore = sState.mAspect;
    }

    void lookAt(const Vec3f& rAt) {
        sState.mLook.sub(rAt, sState.mEye);
    }

    bool isOnScreen(const Vec3f& rPos, f32 radius) {
        return isBallShown(sState.mEye, sState.mLook, sState.mAspect, rPos, radius) ||
               isBallShown(sEyeBefore, sLookBefore, sAspectBefore, rPos, radius);
    }

    bool isShown(const LiveActor* pActor) {
        return !pActor->mFlag.mIsHiddenModel;
    }

    bool isDrawn(const LiveActor* pActor) {
        const s32 index = indexOf(pActor);
        return sInDrawLists[index] && !sDrawsNothing[index] && !pActor->mFlag.mIsDead && isShown(pActor);
    }

    void drawsNothing(LiveActor* pActor) {
        sDrawsNothing[indexOf(pActor)] = true;
    }

    void step() {
        static Vec3f sEyeNow, sLookNow;
        static f32 sAspectNow = 0.0f;
        static const ClippingDirector* pScene = nullptr;
        if (pScene != sDirector) {
            pScene = sDirector;
            sEyeNow = sState.mEye;
            sLookNow = sState.mLook;
            sAspectNow = sState.mAspect;
        }
        sEyeBefore = sEyeNow;
        sLookBefore = sLookNow;
        sAspectBefore = sAspectNow;
        sEyeNow = sState.mEye;
        sLookNow = sState.mLook;
        sAspectNow = sState.mAspect;
        makeView();
        sDirector->movement();
        for (s32 i = 0; i < sActorNum; i++) {
            if (sEffectLeft[i] > 0) {
                sEffectLeft[i]--;
            }
            if (!sActors[i]->mFlag.mIsClipped && !sActors[i]->mFlag.mIsDead) {
                sActors[i]->movement();
                sActors[i]->mFlag.mHasPose = true;
            }
        }
    }
}  // namespace ClippingWorld

using namespace ClippingWorld;

extern "C" const NebulaHostServices* nebula_host(void) {
    static NebulaHostServices sHost;
    sHost.option = &option;
    return &sHost;
}

// The base classes.
NameObj::NameObj(const char* pName)
    : mName(pName), mMovementFlag(0), mLumaClass(0), mExecutorIdx(-1), mDrawSlot(0), mMotionEpoch(0), mListPlace{-1, -1, -1}, mDrawBufferPlace(-1),
      mNameHolder(nullptr), mHolderPlace(-1) {
}
NameObj::~NameObj() {
}
void NameObj::init(const TableIter&) {
}
void NameObj::initAfterPlacement() {
}
void NameObj::movement() {
}
void NameObj::draw() const {
}
void NameObj::calcAnim() {
}
void NameObj::calcViewAndEntry() {
}
void NameObj::initWithoutIter() {
    init(TableIter());
}
void lumacore::setClass(NameObj*, u32) {
}

LiveActor::ClipScope LiveActor::sClipScope = LiveActor::ClipScope_All;

LiveActorFlag::LiveActorFlag()
    : mIsDead(true), mIsStoppedAnim(false), mIsNoCalcAnim(false), mIsNoCalcView(false), mIsHiddenModel(false), mIsNoBind(false), mIsCalcGravity(false),
      mIsClipped(false), mIsInvalidClipping(false), mIsDrawnClipped(false), mHasPose(false), mPosesOwnJoints(false) {
}

LiveActor::LiveActor(const char* pName)
    : NameObj(pName), mPosition(0.0f, 0.0f, 0.0f), mRotation(0.0f, 0.0f, 0.0f), mScale(1.0f, 1.0f, 1.0f), mVelocity(0.0f, 0.0f, 0.0f),
      mGravity(0.0f, -1.0f, 0.0f), mModelManager(nullptr), mAnimKeeper(nullptr), mSpine(nullptr), mSensorKeeper(nullptr), mBinder(nullptr),
      mRailRider(nullptr), mEffectKeeper(nullptr), mSoundObject(nullptr), mFlag(), mShadowControllerList(nullptr), mCollisionParts(nullptr),
      mStageSwitchCtrl(nullptr), mStarPointerTarget(nullptr), mActorLightCtrl(nullptr), mCameraCtrl(nullptr) {
    sActors[sActorNum] = this;
    sInDrawLists[sActorNum] = false;
    sDrawsNothing[sActorNum] = false;
    sEffectLeft[sActorNum++] = 0;
    sDirector->registerActor(this);
}
void LiveActor::init(const TableIter&) {
}
void LiveActor::movement() {
    mSpine->update();
    control();
}
void LiveActor::calcAnim() {
}
void LiveActor::calcViewAndEntry() {
}
void LiveActor::appear() {
    makeActorAppeared();
}
void LiveActor::makeActorAppeared() {
    mFlag.mIsDead = false;
    sInDrawLists[indexOf(this)] = true;
    MR::addToClippingTarget(this);
}
void LiveActor::kill() {
    makeActorDead();
}
void LiveActor::makeActorDead() {
    mFlag.mIsDead = true;
    MR::removeFromClippingTarget(this);
}
bool LiveActor::receiveMessage(u32, HitSensor*, HitSensor*) {
    return false;
}
bool LiveActor::receiveMsgApart(HitSensor*, HitSensor*) {
    return false;
}
void LiveActor::attackSensor(HitSensor*, HitSensor*) {
}
void LiveActor::calcAndSetBaseMtx() {
}
MtxPtr LiveActor::getBaseMtx() const {
    return nullptr;
}
MtxPtr LiveActor::getTakingMtx() const {
    return nullptr;
}
// Stops and starts again as LiveActor.cpp's do: an effect stopped by clipping is over.
void LiveActor::startClipped() {
    mFlag.mIsClipped = true;
    mFlag.mIsDrawnClipped = sClipScope == ClipScope_Run;
    if (sClipScope != ClipScope_Run) {
        sEffectLeft[indexOf(this)] = 0;
        sInDrawLists[indexOf(this)] = false;
    }
}
void LiveActor::endClipped() {
    mFlag.mIsDrawnClipped = sClipScope == ClipScope_Seen;
    if (sClipScope != ClipScope_Seen) {
        mFlag.mIsClipped = false;
    }
    if (sClipScope != ClipScope_Run) {
        sInDrawLists[indexOf(this)] = true;
    }
}
void LiveActor::prepareDrawClipped() {
}
void LiveActor::setNerve(const Nerve* pNerve) {
    mSpine->setNerve(pNerve);
}
bool LiveActor::isNerve(const Nerve* pNerve) const {
    return mSpine->getCurrentNerve() == pNerve;
}
s32 LiveActor::getNerveStep() const {
    return mSpine->mStep;
}
void LiveActor::initNerve(const Nerve* pNerve) {
    mSpine = new Spine(this, pNerve);
}
HitSensor* LiveActor::getSensor(const char*) const {
    static HitSensor* spBody = nullptr;
    if (spBody == nullptr) {
        spBody = static_cast< HitSensor* >(calloc(1, sizeof(HitSensor)));
    }
    return spBody;
}
void LiveActor::initModelManagerWithAnm(const char*, const char*, bool) {
}
void LiveActor::initHitSensor(int) {
}
void LiveActor::initBinder(f32, f32, u32) {
}
void LiveActor::initEffectKeeper(int, const char*) {
}
void LiveActor::initSound(int, bool) {
}
void Nerve::executeOnEnd(Spine*) const {
}
ActorStateKeeper::ActorStateKeeper() {
}
void ActorStateKeeper::startState(const Nerve*) {
}
void ActorStateKeeper::endState(const Nerve*) {
}
bool HitSensor::isType(u32) const {
    return false;
}

// Clipping's surroundings: no view group and no planet.
ClippingDirector::ClippingDirector() : NameObj("clipping"), mJudge(new ClippingJudge("judge")), mActorHolder(nullptr), mGroupHolder(nullptr) {
    sDirector = this;
    mActorHolder = new ClippingActorHolder();
    mGroupHolder = new ClippingGroupHolder();
}
void ClippingDirector::movement() {
    mJudge->movement();
    mActorHolder->movement();
    mGroupHolder->movement();
}
void ClippingDirector::registerActor(LiveActor* pActor) {
    static ViewGroupCtrlDataEntry sNoGroup = {};
    mActorHolder->registerActor(pActor);
    mActorHolder->find(pActor)->mViewGroup = &sNoGroup;
}
void ClippingDirector::joinToGroupClipping(LiveActor* pActor, const TableIter& rIter, int capacity) {
    mGroupHolder->createAndAdd(mActorHolder->startGroupClipping(pActor, rIter), rIter, capacity);
}
ViewGroupCtrl::ViewGroupCtrl() {
}
void ViewGroupCtrl::update() {
}
void ViewGroupCtrl::initActorInfo(ClippingActorInfo*, s32) {
}
void ViewGroupCtrl::initViewGroup(ClippingActorInfoList*) {
}
void ViewGroupCtrl::initMadeDuringPlay(ClippingActorInfo*) {
}
void ViewGroupCtrl::startInitViewGroupTable() {
}
void ViewGroupCtrl::endInitViewGroupTable() {
}
void ViewGroupCtrl::entryLodCtrl(LodCtrl*, const TableIter&) {
}
NebulaArena* NebulaArena::sRoot = nullptr;
NebulaArena* NebulaArena::findFromRoot(void*) {
    return nullptr;
}
void* operator new[](size_t size, NebulaArena*, int) {
    return malloc(size);
}

namespace MR {
    ClippingDirector* getClippingDirector() {
        return sDirector;
    }
    void addToClippingTarget(LiveActor* pActor) {
        sDirector->mActorHolder->addToClippingTarget(pActor);
    }
    void removeFromClippingTarget(LiveActor* pActor) {
        sDirector->mActorHolder->removeFromClippingTarget(pActor);
    }
    PlacementId createPlacementIdFromClippingGroupId(const TableIter&) {
        PlacementId id;
        id.mId = sState.mPlacement.mClippingGroup;
        id.mZoneID = 0;
        return id;
    }
    bool getPlacementViewGroupID(const TableIter&, s32*) {
        return false;
    }
    bool isMovementPlanet(const NameObj*) {
        return false;
    }
    bool isDrawnFarWhenClipped(const NameObj* pObj, bool hasRun) {
        return hasRun && !sDrawsNothing[indexOf(static_cast< const LiveActor* >(pObj))];
    }
    void setDrawnPastDistance(LiveActor* pActor) {
        sDirector->mActorHolder->find(pActor)->mIsDrawnPastDistance = true;
    }
    const Pos3f& getCameraViewMtx() {
        return sView;
    }
    f32 getAspect() {
        return sState.mAspect;
    }
    f32 getFovy() {
        return sState.mFovy;
    }
    f32 getNearZ() {
        return cNearZ;
    }
    f32 getFarZ() {
        return cFarZ;
    }
    bool isSubjectiveCameraOnForObjClipping() {
        return false;
    }

    // The actor's flags and clipping, as LiveActorUtil.cpp has them.
    bool isClipped(const LiveActor* pActor) {
        return pActor->mFlag.mIsClipped;
    }
    bool isInvalidClipping(const LiveActor* pActor) {
        return pActor->mFlag.mIsInvalidClipping;
    }
    void validateClipping(LiveActor* pActor) {
        if (pActor->mFlag.mIsInvalidClipping) {
            sDirector->mActorHolder->validateClipping(pActor);
        }
    }
    void invalidateClipping(LiveActor* pActor) {
        if (pActor->mFlag.mIsInvalidClipping) {
            if (pActor->mFlag.mIsClipped) {
                pActor->endClipped();
            }
        } else {
            sDirector->mActorHolder->invalidateClipping(pActor);
        }
    }
    void setGroupClipping(LiveActor* pActor, const TableIter& rIter, int capacity) {
        sDirector->joinToGroupClipping(pActor, rIter, capacity);
    }
    void setClippingFar200m(LiveActor* pActor) {
        sDirector->mActorHolder->setFarClipLevel(pActor, 5);
    }
    bool isSeen(const LiveActor* pActor) {
        if (!sDirector->mJudge->isRunAll()) {
            return !pActor->mFlag.mIsClipped;
        }
        return pActor->mFlag.mIsInvalidClipping || sDirector->mActorHolder->find(pActor)->isSeen();
    }
    bool isOutOfPicture(const LiveActor* pActor) {
        return sDirector->mActorHolder->find(pActor)->isOutOfPicture();
    }
    bool isDead(const LiveActor* pActor) {
        return pActor->mFlag.mIsDead;
    }
    bool isHiddenModel(const LiveActor* pActor) {
        return pActor->mFlag.mIsHiddenModel;
    }
    bool isNoEntryDrawBuffer(const LiveActor* pActor) {
        return pActor->mFlag.mIsHiddenModel;
    }
    void showModel(LiveActor* pActor) {
        pActor->mFlag.mIsHiddenModel = false;
    }
    void hideModel(LiveActor* pActor) {
        pActor->mFlag.mIsHiddenModel = true;
    }
    void onBind(LiveActor* pActor) {
        pActor->mFlag.mIsNoBind = false;
    }
    void offBind(LiveActor* pActor) {
        pActor->mFlag.mIsNoBind = true;
    }
    void onCalcGravity(LiveActor* pActor) {
        pActor->mFlag.mIsCalcGravity = true;
    }
    void offCalcGravity(LiveActor* pActor) {
        pActor->mFlag.mIsCalcGravity = false;
    }
    bool isStep(const LiveActor* pActor, s32 step) {
        return pActor->getNerveStep() == step;
    }
    bool isFirstStep(const LiveActor* pActor) {
        return pActor->getNerveStep() == 0;
    }
    bool isLessStep(const LiveActor* pActor, s32 step) {
        return pActor->getNerveStep() < step;
    }

    // The placement.
    void initDefaultPos(LiveActor* pActor, const TableIter&) {
        pActor->mPosition.set(sState.mPlacement.mPos);
    }
    bool getPlacementArg0NoInit(const TableIter&, bool* pOut) {
        *pOut = sState.mPlacement.mArg0;
        return true;
    }
    bool getPlacementArg1NoInit(const TableIter&, bool* pOut) {
        *pOut = sState.mPlacement.mArg1;
        return true;
    }
    bool getPlacementArg2NoInit(const TableIter&, bool*) {
        return false;
    }
    bool getPlacementClippingGroupID(const TableIter&, s32* pOut) {
        *pOut = sState.mPlacement.mClippingGroup;
        return *pOut >= 0;
    }

    // Where the actor is.
    bool isInDeath(const LiveActor*, const Vec3f&) {
        return sState.mInDeath;
    }
    bool isInWater(const LiveActor*, const Vec3f&) {
        return sState.mInWater;
    }
    bool isBindedWall(const LiveActor*) {
        return sState.mWallBreaks;
    }
    bool sendMsgEnemyAttack(HitSensor*, HitSensor*) {
        return sState.mWallBreaks;
    }
    bool isDemoActive() {
        return sState.mDemo;
    }

    // An effect lasts its steps.
    MultiEmitter* emitEffect(LiveActor* pActor, const char*) {
        sEffectLeft[indexOf(pActor)] = sState.mEffectSteps;
        return nullptr;
    }
    bool isEffectValid(const LiveActor* pActor, const char*) {
        return sEffectLeft[indexOf(pActor)] > 0;
    }
    void deleteEffect(LiveActor*, const char*) {
    }
    void deleteEffectAll(LiveActor* pActor) {
        sEffectLeft[indexOf(pActor)] = 0;
    }
    void setEffectHostMtx(LiveActor*, const char*, MtxPtr) {
    }

    // Not part of any test here.
    HitSensor* addHitSensor(LiveActor*, const char*, u32, u32, f32, const Vec3f&) {
        return nullptr;
    }
    void validateHitSensors(LiveActor*) {
    }
    void invalidateHitSensors(LiveActor*) {
    }
    void clearHitSensors(LiveActor*) {
    }
    void calcGravity(LiveActor*) {
    }
    bool calcVelocityAreaMoveOnGround(Vec3f*, const LiveActor*) {
        return false;
    }
    void connectToSceneNoSilhouettedMapObjStrongLight(LiveActor*) {
    }
    void initLightCtrl(LiveActor*) {
    }
    void initShadowVolumeCylinder(LiveActor*, f32) {
    }
    void initShadowVolumeSphere(LiveActor*, f32) {
    }
    void setShadowDropLength(LiveActor*, const char*, f32) {
    }
    bool tryRegisterDemoCast(LiveActor*, const TableIter&) {
        return false;
    }
    const Vec3f* getGroundNormal(const LiveActor*) {
        static const Vec3f sUp(0.0f, 1.0f, 0.0f);
        return &sUp;
    }
    const Vec3f* getWallNormal(const LiveActor*) {
        static const Vec3f sSide(1.0f, 0.0f, 0.0f);
        return &sSide;
    }
    HitSensor* getGroundSensor(const LiveActor*) {
        return nullptr;
    }
    HitSensor* getRoofSensor(const LiveActor*) {
        return nullptr;
    }
    HitSensor* getWallSensor(const LiveActor*) {
        return nullptr;
    }
    bool isBindedGround(const LiveActor*) {
        return false;
    }
    bool isBindedGroundIce(const LiveActor*) {
        return false;
    }
    bool isBindedGroundWater(const LiveActor*) {
        return false;
    }
    bool isBindedRoof(const LiveActor*) {
        return false;
    }
    bool isOnGround(const LiveActor*) {
        return true;
    }
    Vec3f* getPlayerVelocity() {
        static Vec3f sNone(0.0f, 0.0f, 0.0f);
        return &sNone;
    }
    bool isPlayerHipDropFalling() {
        return false;
    }
    bool isSensorPlayer(const HitSensor*) {
        return false;
    }
    bool isStarPieceCounterStop() {
        return false;
    }
    bool isMsgHitmarkEmit(u32) {
        return false;
    }
    bool isMsgInvincibleAttack(u32) {
        return false;
    }
    bool isMsgPlayerHipDrop(u32) {
        return false;
    }
    bool isMsgPlayerHitAll(u32) {
        return true;
    }
    bool isMsgPlayerKick(u32) {
        return false;
    }
    bool isMsgPlayerSpinAttack(u32) {
        return true;
    }
    bool isMsgPlayerTrample(u32) {
        return false;
    }
    bool isMsgStarPieceReflect(u32) {
        return false;
    }
    bool sendMsgAwayJump(HitSensor*, HitSensor*) {
        return false;
    }
    bool sendMsgPush(HitSensor*, HitSensor*) {
        return false;
    }
    bool sendMsgToEnemyAttackBlow(HitSensor*, HitSensor*) {
        return false;
    }
    bool isSameDirection(const Vec3f&, const Vec3f&, f32) {
        return false;
    }
    void makeMtxTR(MtxPtr pOut, const LiveActor*) {
        memset(pOut, 0, sizeof(f32) * 12);
        pOut[0][0] = pOut[1][1] = pOut[2][2] = 1.0f;
    }
    void makeMtxUpFrontPos(Pos3f* pOut, const Vec3f&, const Vec3f&, const Vec3f&) {
        pOut->identity();
    }
    void makeMtxUpNoSupport(Pos3f* pOut, const Vec3f&) {
        pOut->identity();
    }
    void makeMtxUpNoSupportPos(Pos3f* pOut, const Vec3f&, const Vec3f&) {
        pOut->identity();
    }
    bool normalizeOrZero(const Vec3f& rIn, Vec3f* pOut) {
        const f32 length = sqrtf(rIn.dot(rIn));
        if (length < 1e-6f) {
            pOut->set(0.0f, 0.0f, 0.0f);
            return true;
        }
        pOut->set(rIn.x / length, rIn.y / length, rIn.z / length);
        return false;
    }
    bool normalizeOrZero(Vec3f* pVec) {
        return normalizeOrZero(Vec3f(*pVec), pVec);
    }
    void normalize(Vec3f* pVec) {
        normalizeOrZero(pVec);
    }
    f32 vecKillElement(const Vec3f& rIn, const Vec3f& rAxis, Vec3f* pOut) {
        const f32 along = rIn.dot(rAxis);
        pOut->set(rIn.x - along * rAxis.x, rIn.y - along * rAxis.y, rIn.z - along * rAxis.z);
        return along;
    }
    void setBaseTRMtx(LiveActor*, const Pos3f&) {
    }
    SoundHandle* startSound(const LiveActor*, const char*, s32, s32) {
        return nullptr;
    }
    SoundHandle* startLevelSound(const LiveActor*, const char*, s32, s32, s32) {
        return nullptr;
    }
    void releaseSoundHandle(const LiveActor*, const char*) {
    }
    void stopScene(s32) {
    }
}  // namespace MR

// The judge counts a split screen's views beside the game camera's: the one a test sets (mView), or none.
namespace luma::viewport {
    bool on() {
        return ClippingWorld::sState.mView;
    }
    u32 clipViews(ClipView* pOut, u32 room) {
        const ClippingWorld::State& rState = ClippingWorld::sState;
        if (!rState.mView || room == 0) {
            return 0;
        }
        Vec3f back(-rState.mViewLook.x, -rState.mViewLook.y, -rState.mViewLook.z);
        back.scale(1.0f / sqrtf(back.dot(back)));
        const Vec3f worldUp(0.0f, 1.0f, 0.0f);
        Vec3f right;
        right.cross(worldUp, back);
        right.scale(1.0f / sqrtf(right.dot(right)));
        Vec3f up;
        up.cross(back, right);
        const Vec3f* const rows[3] = {&right, &up, &back};
        for (s32 r = 0; r < 3; r++) {
            pOut->view.mMtx[r][0] = rows[r]->x;
            pOut->view.mMtx[r][1] = rows[r]->y;
            pOut->view.mMtx[r][2] = rows[r]->z;
            pOut->view.mMtx[r][3] = -rows[r]->dot(rState.mViewEye);
        }
        pOut->fovY = rState.mFovy;
        pOut->aspect = rState.mAspect * 0.5f;
        pOut->place = rState.mViewEye;
        return 1;
    }
}  // namespace luma::viewport

// No mod's display has a camera here.
namespace luma::display {
    bool cameras() {
        return false;
    }
    u32 clipViews(viewport::ClipView*, u32) {
        return 0;
    }
}  // namespace luma::display
