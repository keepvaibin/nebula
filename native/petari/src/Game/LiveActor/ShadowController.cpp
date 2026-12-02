#include "Game/LiveActor/ShadowController.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/ShadowDrawer.hpp"
#include "Game/Map/HitInfo.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/GravityUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MapUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/LumaCore.hpp"
#include "Game/System/NebulaHost.hpp"
#include <cstring>
#include <nebula_module.h>
#include "Game/Map/CollisionCategorizedKeeper.hpp"
#include "Game/Map/CollisionDirector.hpp"
#include "Game/Util/CollisionPartsFilter.hpp"
#include "Game/Gravity/PlanetGravityManager.hpp"
#include "Game/Scene/SceneObjHolder.hpp"

ShadowControllerHolder::ShadowControllerHolder()
    : NameObj("影管理"), mControllers(), mRequested()
#if defined(NEBULA_PLAIN_MODULE)
      ,
      mPassHits(nullptr), mPassHitRanges(0)
#endif
      ,
      mPass(0) {
    lumacore::setClass(this, lumacore::kClassId< ShadowControllerHolder >);
    mControllers.init(0x500);
    mRequested.init(0x400);
    MR::connectToScene(this, MR::MovementType_ShadowControllerHolder, MR::CalcAnimType_None, MR::DrawBufferType_None, MR::DrawType_None);
}

ShadowController::ShadowController(LiveActor* pActor, const char* pName)
    : mActor(pActor), mName(pName), mGroupName(""), mDrawer(), mProjectedSensor(), mCollisionPartsFilter(), mHostMtx(), mDropPos(), mDropMtx(),
      mDropOffset(0.0f, 0.0f, 0.0f), mDropDir(), mDropDirection(0.0f, -1.0f, 0.0f), mProjPos(), mProjNorm(), mProjectionPos(0.0f, 0.0f, 0.0f),
      mProjectionNormal(0.0f, 1.0f, 0.0f), mStartOffset(50.0f), mDropLength(), mCollisionCalc(CollisionCalc::On), mCollisionCount(),
      mDropGravity(DropGravity::None), mDropType(DropType::Map), mVisibility(Visibility::SyncHost), mIsProjected(), mIsRequested(),
      mIsFollowHostScale(), mIsValid(true)
#if defined(NEBULA_PLAIN_MODULE)
      ,
      mPassDraw(false), mPassProjected(false), mPassLate(false), mPassKept(false), mPassDiffer(false)
#endif
      ,
      mDrop() {
    MR::createSceneObj(SceneObj_ShadowControllerHolder);
    MR::addShadowController(this);
}

void ShadowControllerHolder::movement() {
    updateController();
}

void ShadowControllerHolder::initAfterPlacement() {
    const s32 count = mControllers.size();
    for (s32 i = 0; i < count; i++) {
        mControllers[i]->updateDirection();
        mControllers[i]->updateProjection();
    }
}

namespace {
    // The kept-steps diagnostic (P-140's proof, with P-152's in AreaObj.cpp): every kept drop's query made again and
    // compared. Read once, on the game thread before the first pass.
    s32 sCheckKept = -1;
    u32 sKeptDrops = 0;
    u32 sMadeDrops = 0;

    bool checkingKept() {
        if (sCheckKept < 0) {
            sCheckKept = NebulaHost::option(NEBULA_OPTION_CHECK_KEPT_STEPS) != 0 ? 1 : 0;
        }
        return sCheckKept != 0;
    }

    bool sameVec(const Vec3f& rA, const Vec3f& rB) {
        return memcmp(&rA, &rB, sizeof(Vec3f)) == 0;
    }

    // A shadow's answer in the diagnostic's counts, and its differ line.
    void countDrop(ShadowController* pShadow, bool kept, bool differ) {
        (kept ? sKeptDrops : sMadeDrops)++;
        if (differ) {
            nebula_log("[kept-steps] differ: the shadow %s of %s kept a drop its query does not find\n", pShadow->mName,
                       pShadow->mActor->mName);
        }
        if (sKeptDrops + sMadeDrops >= 1000u) {
            nebula_log("[kept-steps] shadow drops: %u kept, %u made\n", sKeptDrops, sMadeDrops);
            sKeptDrops = 0;
            sMadeDrops = 0;
        }
    }
}  // namespace

#if defined(NEBULA_PLAIN_MODULE)
namespace {
    // The requested shadows' first part on the worker threads: a range of the request list.
    struct ShadowPass {
        ShadowController* const* mRequested;
        CollisionCategorizedKeeper* mMap;
        CollisionCategorizedKeeper* mWater;
        HitInfo* mHits;
        u32 mPass;
    };

    // Shadows a worker takes at a time: a gravity search and a line query each.
    const u32 sPrepareGrain = 16;

    // The polygons a worker's line query takes; a line that meets more is queried on the game thread.
    const s32 sShadowRoom = 64;

    // A range starts at a multiple of the grain (nebula_game_api.h parallel_for), so it has a room of its own.
    void prepareShadows(void* pContext, u32 first, u32 last) {
        const ShadowPass* const pPass = static_cast< const ShadowPass* >(pContext);
        HitInfo* const pRoom = pPass->mHits + (first / ::sPrepareGrain) * ::sShadowRoom;
        for (u32 i = first; i < last; i++) {
            pPass->mRequested[i]->prepareUpdate(pPass->mMap, pPass->mWater, pRoom, ::sShadowRoom, pPass->mPass);
        }
    }
}  // namespace
#endif

// Every actor has moved: the shadows read the collision and gravities as the step left them.
void ShadowControllerHolder::updateController() {
    const s32 count = mRequested.size();
#if defined(NEBULA_PLAIN_MODULE)
    // Each requested shadow's draw test, direction and projection on the worker threads; then the rest in request
    // order on this one. A shadow's update reads nothing another's changes.
    CollisionDirector* const pDirector = MR::getCollisionDirector();
    const bool checking = ::checkingKept();
    if (count > 0) {
        const s32 ranges = static_cast< s32 >((static_cast< u32 >(count) + ::sPrepareGrain - 1) / ::sPrepareGrain);
        if (ranges > mPassHitRanges) {
            delete[] mPassHits;
            mPassHits = new (NebulaArena::findFromRoot(this), 0) HitInfo[ranges * ::sShadowRoom];
            mPassHitRanges = ranges;
        }
        // The workers' gravity searches read each gravity's bound; one made stale since is made again here first.
        if (MR::isExistSceneObj(SceneObj_PlanetGravityManager)) {
            MR::getSceneObj< PlanetGravityManager >(SceneObj_PlanetGravityManager)->refreshStaleBounds();
        }
        const ::ShadowPass pass = {&mRequested[0], pDirector->getCategoryKeeper(0), pDirector->getCategoryKeeper(2), mPassHits, mPass};
        NebulaHost::parallelFor(static_cast< u32 >(count), ::sPrepareGrain, &::prepareShadows, const_cast< ::ShadowPass* >(&pass));
    }
    for (s32 i = 0; i < count; i++) {
        ShadowController* const pShadow = mRequested[i];
        pShadow->finishUpdate();
        if (checking && pShadow->mPassDraw && (pShadow->mPassKept || pShadow->mPassProjected || pShadow->mPassLate)) {
            ::countDrop(pShadow, pShadow->mPassKept, pShadow->mPassDiffer);
        }
    }
#else
    CollisionDirector* const pDirector = MR::getCollisionDirector();
    if (::checkingKept()) {
        for (s32 i = 0; i < count; i++) {
            bool kept = false;
            bool made = false;
            mRequested[i]->updateChecked(pDirector->getCategoryKeeper(0), pDirector->getCategoryKeeper(2), mPass, &kept, &made);
            if (made) {
                ::countDrop(mRequested[i], kept, kept && mRequested[i]->isDropOther());
            }
        }
    } else {
        for (s32 i = 0; i < count; i++) {
            mRequested[i]->update();
        }
    }
#endif
    // The keepers' logs start again from this pass: the drops it found or kept are its own.
    pDirector->getCategoryKeeper(0)->clearMoveNotes();
    pDirector->getCategoryKeeper(2)->clearMoveNotes();
    mPass++;

    mRequested.clear();
}

ShadowControllerList::ShadowControllerList(LiveActor* pActor, u32 listCount) : mShadowList(), mHost(pActor) {
    mShadowList.init(listCount);
}

void ShadowControllerList::addController(ShadowController* pController) {
    mShadowList.push_back(pController);
}

u32 ShadowControllerList::getControllerCount() const {
    return mShadowList.size();
}

ShadowController* ShadowControllerList::getController(u32 idx) const {
    return mShadowList[idx];
}

ShadowController* ShadowControllerList::getController(const char* pName) const {
    if (mShadowList.size() == 1) {
        return mShadowList[0];
    }

    for (u32 i = 0; i < mShadowList.size(); i++) {
        if (MR::isEqualString(pName, mShadowList[i]->mName)) {
            return mShadowList[i];
        }
    }

    return nullptr;
}

void ShadowControllerList::resetCalcCount() {
    for (u32 i = 0; i < mShadowList.size(); i++) {
        mShadowList[i]->mCollisionCount = 0;
    }
}

void ShadowControllerList::requestCalc() {
    for (u32 i = 0; i < mShadowList.size(); i++) {
        mShadowList[i]->requestCalc();
    }
}

void ShadowController::requestCalc() {
    if (!mIsRequested) {
        mIsRequested = true;
        MR::getSceneObj< ShadowControllerHolder >(SceneObj_ShadowControllerHolder)->mRequested.push_back(this);
    }
}

void ShadowController::update() {
    if (isDraw()) {
        updateDirection();
        updateProjection();
    }

    mIsRequested = false;
}

void ShadowController::updateDirection() {
    if (!isCalcGravity()) {
        return;
    }

    Vec3f position;
    getDropPos(&position);
    Vec3f previousDirection(mDropDirection);
    if (!isCalcShadowGravity() || !MR::calcDropShadowVectorOrZero(mActor, position, &mDropDirection, nullptr, 0)) {
        if (!MR::calcGravityVectorOrZero(mActor, position, &mDropDirection, nullptr, 0)) {
            mDropDirection = previousDirection;
        }
    }
}

void ShadowController::updateProjection() {
    if (!isCalcCollision()) {
        return;
    }

    // A query outside the passes' order: the next pass finds the drop again (finishUpdate keeps a late one's).
    mDrop.mHeld = false;
#if defined(NEBULA_PLAIN_MODULE)
    Triangle triangle;
    Vec3f position;
    Vec3f line;
    getDropLine(&position, &line);
#else
    Triangle triangle;
    Vec3f position;
    getDropPos(&position);
    Vec3f direction;
    getDropDir(&direction);
    position -= direction * mStartOffset;

    const Vec3f line = direction * (mDropLength + mStartOffset);
#endif
    if (mDropType == DropType::Map) {
        mIsProjected = MR::getFirstPolyOnLineToMap(&mProjectionPos, &triangle, position, line, mCollisionPartsFilter, nullptr);
    } else {
        mIsProjected = MR::getFirstPolyOnLineToWaterSurface(&mProjectionPos, &triangle, position, line, mCollisionPartsFilter, nullptr);
    }

    if (mIsProjected) {
        mProjectedSensor = triangle.getSensor();
        mProjectionNormal.set(*triangle.getNormal(0));
    } else {
        mProjectedSensor = nullptr;
    }

    if (mCollisionCalc == CollisionCalc::Once) {
        mCollisionCount++;
    }
}

#if defined(NEBULA_PLAIN_MODULE)
// On a worker thread: update's work, into this controller's fields. Reads its actor, the gravities and the collision,
// which nothing changes while the pass runs.
void ShadowController::prepareUpdate(CollisionCategorizedKeeper* pMap, CollisionCategorizedKeeper* pWater, HitInfo* pRoom, s32 room,
                                     u32 pass) {
    mPassDraw = isDraw();
    mPassProjected = false;
    mPassLate = false;
    mPassKept = false;
    mPassDiffer = false;
    if (!mPassDraw) {
        return;
    }
    updateDirection();
    if (!isCalcCollision()) {
        return;
    }
    CollisionCategorizedKeeper* const pKeeper = mDropType == DropType::Map ? pMap : pWater;
    Vec3f start;
    Vec3f line;
    getDropLine(&start, &line);
    if (isDropKept(pKeeper, start, line, pass)) {
        // The fields a query writes, as the last one wrote them.
        mIsProjected = mDrop.mProjected;
        if (mIsProjected) {
            mProjectionPos = mDrop.mPos;
            mProjectedSensor = mDrop.mSensor;
            mProjectionNormal = mDrop.mNormal;
        } else {
            mProjectedSensor = nullptr;
        }
        mDrop.mPass = pass;
        mPassKept = true;
        mPassProjected = true;
        if (::sCheckKept > 0) {
            // The kept-steps diagnostic: the query made again over the kept answer (a full room is left to the game
            // thread's query, which keeps its own).
            if (!projectInRoom(pKeeper, pRoom, room)) {
                mPassKept = false;
                mPassProjected = false;
                mPassLate = true;
                return;
            }
            mPassDiffer = isDropOther();
        }
        return;
    }
    mDrop.mHeld = false;
    mDrop.mStart = start;
    mDrop.mLine = line;
    mDrop.mKeeper = pKeeper;
    mDrop.mFilter = mCollisionPartsFilter;
    mDrop.mPass = pass;
    mDrop.mReshapes = pKeeper->mReshapes;
    mPassProjected = projectInRoom(pKeeper, pRoom, room);
    mPassLate = !mPassProjected;
    if (mPassProjected) {
        keepDrop();
    }
}

#endif

#if !defined(NEBULA_PLAIN_MODULE)
void ShadowController::updateChecked(CollisionCategorizedKeeper* pMap, CollisionCategorizedKeeper* pWater, u32 pass, bool* pKept,
                                     bool* pMade) {
    mIsRequested = false;
    if (!isDraw()) {
        return;
    }
    updateDirection();
    if (!isCalcCollision()) {
        return;
    }
    CollisionCategorizedKeeper* const pKeeper = mDropType == DropType::Map ? pMap : pWater;
    Vec3f start;
    Vec3f line;
    getDropLine(&start, &line);
    *pKept = isDropKept(pKeeper, start, line, pass);
    *pMade = true;
    // The query, always (its answer is the game's); the memo then holds it, as the plain module's pass would. A kept drop
    // is compared with the fields before the memo is written (the caller asks isDropOther after: keepDrop runs only for
    // a drop that was not kept, so a kept memo stays as it was).
    updateProjection();
    if (*pKept) {
        mDrop.mHeld = true;
        mDrop.mPass = pass;
        return;
    }
    mDrop.mStart = start;
    mDrop.mLine = line;
    mDrop.mKeeper = pKeeper;
    mDrop.mFilter = mCollisionPartsFilter;
    mDrop.mPass = pass;
    mDrop.mReshapes = pKeeper->mReshapes;
    keepDrop();
}
#endif

bool ShadowController::isDropOther() const {
    return mIsProjected != mDrop.mProjected ||
           (mIsProjected && (!::sameVec(mProjectionPos, mDrop.mPos) || !::sameVec(mProjectionNormal, mDrop.mNormal) ||
                             mProjectedSensor != mDrop.mSensor));
}

void ShadowController::getDropLine(Vec3f* pStart, Vec3f* pLine) const {
    getDropPos(pStart);
    Vec3f direction;
    getDropDir(&direction);
    *pStart -= direction * mStartOffset;
    *pLine = direction * (mDropLength + mStartOffset);
}

bool ShadowController::isDropKept(CollisionCategorizedKeeper* pKeeper, const Vec3f& rStart, const Vec3f& rLine, u32 pass) {
    return mDrop.mHeld && mCollisionCalc == CollisionCalc::On && mDrop.mPass + 1 == pass && mDrop.mKeeper == pKeeper &&
           mDrop.mFilter == mCollisionPartsFilter && (mCollisionPartsFilter == nullptr || mCollisionPartsFilter->isFixed()) &&
           ::sameVec(mDrop.mStart, rStart) && ::sameVec(mDrop.mLine, rLine) && pKeeper->isLineStill(rStart, rLine, mDrop.mReshapes);
}

void ShadowController::keepDrop() {
    mDrop.mProjected = mIsProjected;
    mDrop.mPos = mProjectionPos;
    mDrop.mNormal = mProjectionNormal;
    mDrop.mSensor = mProjectedSensor;
    mDrop.mHeld = true;
}

#if defined(NEBULA_PLAIN_MODULE)
// updateProjection's query and choice (MapUtil's first polygon on a line) into the worker's room: false when the line met
// at least `room` polygons, nothing written.
bool ShadowController::projectInRoom(CollisionCategorizedKeeper* pKeeper, HitInfo* pRoom, s32 room) {
    HitInfo* const hits = pRoom;
    Vec3f position;
    Vec3f line;
    getDropLine(&position, &line);
    const s32 count = pKeeper->collectStrikeLine(hits, room, position, line, mCollisionPartsFilter, nullptr);
    if (count >= room) {
        return false;
    }

    f32 minDistance = 1000000.0f;
    s32 nearest = -1;
    for (s32 i = 0; i < count; i++) {
        if (minDistance > hits[i].mDepth) {
            nearest = i;
            minDistance = hits[i].mDepth;
        }
    }

    mIsProjected = nearest != -1;
    if (mIsProjected) {
        mProjectionPos = hits[nearest].mHitPos;
        mProjectedSensor = hits[nearest].mParentTriangle.getSensor();
        mProjectionNormal.set(*hits[nearest].mParentTriangle.getNormal(0));
    } else {
        mProjectedSensor = nullptr;
    }
    return true;
}

// On the game thread, in request order.
void ShadowController::finishUpdate() {
    if (mPassLate) {
        // The pass's own query, on this thread: its answer is kept as a worker's would be (prepareUpdate noted its line).
        const DropMemo asked = mDrop;
        updateProjection();
        mDrop = asked;
        keepDrop();
    } else if (mPassProjected && mCollisionCalc == CollisionCalc::Once) {
        mCollisionCount++;
    }
    mIsRequested = false;
}
#endif

ShadowDrawer* ShadowController::getShadowDrawer() {
    return mDrawer;
}

LiveActor* ShadowController::getHost() const {
    return mActor;
}

void ShadowController::setShadowDrawer(ShadowDrawer* pDrawer) {
    mDrawer = pDrawer;
    pDrawer->setShadowController(this);
}

void ShadowController::getDropPos(Vec3f* pOut) const {
    if (mDropPos != nullptr) {
        pOut->set(*mDropPos);
    } else if (mDropMtx != nullptr) {
        NebulaMtxMultVec(mDropMtx, (const Vec*)&mDropOffset, (Vec*)pOut);
    } else {
        pOut->set(mDropOffset);
    }
}

void ShadowController::getDropDir(Vec3f* pOut) const {
    pOut->set(mDropDir != nullptr ? *mDropDir : mDropDirection);
}

f32 ShadowController::getDropLength() const {
    return mDropLength;
}

void ShadowController::getProjectionPos(Vec3f* pOut) const {
    pOut->set(mProjPos != nullptr ? *mProjPos : mProjectionPos);
}

void ShadowController::getProjectionNormal(Vec3f* pOut) const {
    pOut->set(mProjNorm != nullptr ? *mProjNorm : mProjectionNormal);
}

// -1 with no projection; 0 when the projection is behind the drop point.
f32 ShadowController::getProjectionLength() const {
    if (!mIsProjected) {
        return -1.0f;
    }

    Vec3f position;
    getDropPos(&position);
    Vec3f direction;
    getDropDir(&direction);
    Vec3f difference(mProjectionPos);
    difference -= position;
    if (direction.dot(difference) < 0.0f) {
        return 0.0f;
    }

    return position.distance(mProjectionPos);
}

bool ShadowController::isProjected() const {
    return mIsProjected;
}

bool ShadowController::isDraw() const {
    if (!mIsValid) {
        return false;
    }

    // An actor that isn't there has no shadow, whatever its table says: the hungry Lumas of the Observatory wait dead until
    // their time comes, and their tables keep the shadow apart from the actor.
    if (mActor->mFlag.mIsDead) {
        return false;
    }

    switch (mVisibility) {
    case Visibility::Always:
        return true;
    case Visibility::UnlessHidden:
        return !mActor->mFlag.mIsHiddenModel;
    case Visibility::SyncHost:
        break;
    }

    return MR::isValidDraw(mActor);
}

bool ShadowController::isCalcCollision() const {
    switch (mCollisionCalc) {
    case CollisionCalc::Off:
        return false;
    case CollisionCalc::Once:
        return mCollisionCount < 1;
    case CollisionCalc::On:
        break;
    }

    return true;
}

bool ShadowController::isCalcGravity() const {
    return mDropGravity != DropGravity::None;
}

bool ShadowController::isCalcShadowGravity() const {
    return mDropGravity == DropGravity::ShadowGravity;
}

void ShadowController::setGroupName(const char* pName) {
    mGroupName = pName;
}

void ShadowController::setDropPosPtr(const Vec3f* pDropPos) {
    mDropPos = pDropPos;
    mDropMtx = nullptr;
}

void ShadowController::setDropPosMtxPtr(MtxPtr pMtx, const Vec3f& rOffset) {
    mHostMtx = pMtx;
    mDropPos = nullptr;
    mDropMtx = pMtx;
    mDropOffset.set(rOffset);
}

void ShadowController::setDropPosFix(const Vec3f& rPos) {
    mDropOffset.set(rPos);
    mDropPos = nullptr;
    mDropMtx = nullptr;
}

void ShadowController::setDropDirPtr(const Vec3f* pDropDir) {
    mDropDir = pDropDir;
    mDropGravity = DropGravity::None;
}

void ShadowController::setProjectionPtr(const Vec3f* pPosition, const Vec3f* pNormal) {
    mProjPos = pPosition;
    mProjNorm = pNormal;
    mCollisionCalc = CollisionCalc::Off;
    mIsProjected = true;
    mProjectedSensor = nullptr;
}

void ShadowController::setDropDirFix(const Vec3f& rDirection) {
    mDropDirection.set(rDirection);
    mDropDir = nullptr;
    mDropGravity = DropGravity::None;
}

void ShadowController::setDropLength(f32 len) {
    mDropLength = len;
}

void ShadowController::setDropStartOffset(f32 offs) {
    mStartOffset = offs;
}

void ShadowController::setDropTypeNormal() {
    mDropType = DropType::Map;
}

void ShadowController::setDropTypeSurface() {
    mDropType = DropType::WaterSurface;
}

void ShadowController::setProjectionFix(const Vec3f& rPosition, const Vec3f& rNormal, bool projected) {
    mProjectionPos.set(rPosition);
    mProjectionNormal.set(rNormal);
    mIsProjected = projected;
    mProjectedSensor = nullptr;
}

void ShadowController::onCalcCollision() {
    mCollisionCalc = CollisionCalc::On;
}

void ShadowController::offCalcCollision() {
    mCollisionCalc = CollisionCalc::Off;
}

void ShadowController::onCalcCollisionOneTime() {
    mCollisionCalc = CollisionCalc::Once;
    mCollisionCount = 0;
}

void ShadowController::onCalcDropGravity() {
    mDropDirection.set(0.0f, 1.0f, 0.0f);
    mDropDir = nullptr;
    mDropGravity = DropGravity::Gravity;
}

void ShadowController::onCalcDropGravityOneTime() {
    onCalcDropGravity();
}

void ShadowController::offCalcDropGravity() {
    mDropGravity = DropGravity::None;
}

void ShadowController::onCalcDropPrivateGravity() {
    mDropDirection.set(0.0f, 1.0f, 0.0f);
    mDropDir = nullptr;
    mDropGravity = DropGravity::ShadowGravity;
}

void ShadowController::onCalcDropPrivateGravityOneTime() {
    onCalcDropPrivateGravity();
}

void ShadowController::offCalcDropPrivateGravity() {
    mDropGravity = DropGravity::None;
}

void ShadowController::setCollisionPartsFilter(CollisionPartsFilterBase* pBase) {
    mCollisionPartsFilter = pBase;
}

void ShadowController::onFollowHostScale() {
    mIsFollowHostScale = true;
}

void ShadowController::offFollowHostScale() {
    mIsFollowHostScale = false;
}

bool ShadowController::isFollowHostScale() const {
    return mIsFollowHostScale;
}

void ShadowController::onVisibleSyncHost() {
    mVisibility = Visibility::SyncHost;
}

void ShadowController::offVisibleSyncHost() {
    mVisibility = Visibility::Always;
}

void ShadowController::offVisibleSyncHostUnlessHidden() {
    mVisibility = Visibility::UnlessHidden;
}

void ShadowController::validate() {
    mIsValid = true;
}

void ShadowController::invalidate() {
    mIsValid = false;
}

namespace MR {
    void addShadowController(ShadowController* pController) {
        getSceneObj< ShadowControllerHolder >(SceneObj_ShadowControllerHolder)->mControllers.push_back(pController);
    }

    void requestCalcActorShadowAppear(LiveActor* pActor) {
        if (!isInitializeStatePlacementSomething()) {
            if (pActor->mShadowControllerList) {
                pActor->mShadowControllerList->resetCalcCount();
            }

            requestCalcActorShadow(pActor);
        }
    }

    void requestCalcActorShadow(LiveActor* pActor) {
        if (pActor->mShadowControllerList) {
            pActor->mShadowControllerList->requestCalc();
        }
    }
};  // namespace MR

ShadowControllerHolder::~ShadowControllerHolder() {
#if defined(NEBULA_PLAIN_MODULE)
    delete[] mPassHits;
#endif
}
