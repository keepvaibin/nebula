#pragma once

#include "Game/NameObj/NameObj.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Util/Array.hpp"
#include <nebula_geometry.hpp>

class CollisionCategorizedKeeper;
class HitInfo;
class CollisionPartsFilterBase;
class HitSensor;
class LiveActor;
class ShadowController;
class ShadowDrawer;

class ShadowControllerList {
public:
    ShadowControllerList(LiveActor*, u32);

    void addController(ShadowController*);
    u32 getControllerCount() const;
    ShadowController* getController(u32) const;
    ShadowController* getController(const char*) const;
    void resetCalcCount();
    void requestCalc();

    MR::Vector< MR::AssignableArray< ShadowController* > > mShadowList;
    LiveActor* mHost;
};

class ShadowControllerHolder : public NameObj {
public:
    ShadowControllerHolder();

    virtual ~ShadowControllerHolder() override;
    virtual void initAfterPlacement() override;
    virtual void movement() override;

    void updateController();

    MR::Vector< MR::AssignableArray< ShadowController* > > mControllers;
    MR::Vector< MR::AssignableArray< ShadowController* > > mRequested;  // this frame's, each once
#if defined(NEBULA_PLAIN_MODULE)
    // The workers' line-query rooms: one per range of the update pass, grown on the game thread before it.
    HitInfo* mPassHits;
    s32 mPassHitRanges;
#endif
    u32 mPass;  // the update passes made: a drop kept from the pass before is checked against the keepers' logs since
};

// Where an actor's shadow falls: a drop point and direction, and the projection a line along them finds.
class ShadowController {
public:
    // Projection by collision.
    enum class CollisionCalc : u8 { Off, On, Once };
    // The drop direction from gravity. The "once" forms of the game compute every frame as well (its count test never
    // passed), so they are these.
    enum class DropGravity : u8 { None, Gravity, ShadowGravity };
    enum class DropType : u8 { Map, WaterSurface };
    enum class Visibility : u8 {
        Always,        // its own, for a shadow that comes first (MeteorStrike)
        SyncHost,      // follows the actor
        UnlessHidden,  // apart from the actor's clipping, as a table asks; a character hidden is still not there
    };

    ShadowController(LiveActor*, const char*);

    void requestCalc();
    void update();
    void updateDirection();
    ShadowDrawer* getShadowDrawer();
    LiveActor* getHost() const;
    void setShadowDrawer(ShadowDrawer*);
    void getDropPos(Vec3f*) const;
    void getDropDir(Vec3f*) const;
    f32 getDropLength() const;
    void getProjectionPos(Vec3f*) const;
    void getProjectionNormal(Vec3f*) const;
    f32 getProjectionLength() const;
    bool isProjected() const;
    bool isDraw() const;
    bool isCalcCollision() const;
    bool isCalcGravity() const;
    bool isCalcShadowGravity() const;
    void setGroupName(const char*);
    void setDropPosPtr(const Vec3f*);
    void setDropPosMtxPtr(MtxPtr, const Vec3f&);
    void setDropPosFix(const Vec3f&);
    void setDropDirPtr(const Vec3f*);
    void setProjectionPtr(const Vec3f*, const Vec3f*);
    void setDropDirFix(const Vec3f&);
    void setDropLength(f32);
    void setDropStartOffset(f32);
    void setDropTypeNormal();
    void setDropTypeSurface();
    void setProjectionFix(const Vec3f&, const Vec3f&, bool);
    void onCalcCollision();
    void offCalcCollision();
    void onCalcCollisionOneTime();
    void onCalcDropGravity();
    void onCalcDropGravityOneTime();
    void offCalcDropGravity();
    void onCalcDropPrivateGravity();
    void onCalcDropPrivateGravityOneTime();
    void offCalcDropPrivateGravity();
    void setCollisionPartsFilter(CollisionPartsFilterBase*);
    void onFollowHostScale();
    void offFollowHostScale();
    bool isFollowHostScale() const;
    void onVisibleSyncHost();
    void offVisibleSyncHost();
    void offVisibleSyncHostUnlessHidden();
    void validate();
    void invalidate();

    void updateProjection();
#if defined(NEBULA_PLAIN_MODULE)
    // A step's update in two parts (P-040, G3.3): prepareUpdate for every requested shadow on the worker threads (its
    // draw test, direction and projection, each into its own fields), then finishUpdate on the game thread in request
    // order (a projection whose line met more polygons than the worker's room, and the counts).
    void prepareUpdate(CollisionCategorizedKeeper* pMap, CollisionCategorizedKeeper* pWater, HitInfo* pRoom, s32 room, u32 pass);
    void finishUpdate();
    bool projectInRoom(CollisionCategorizedKeeper* pKeeper, HitInfo* pRoom, s32 room);
#else
    // The step's update with the kept-steps diagnostic (P-140's proof in this module, which keeps no drop: every query is
    // made, as a mod's hook sees it): the drop the plain module would keep is compared with the one the query finds.
    void updateChecked(CollisionCategorizedKeeper* pMap, CollisionCategorizedKeeper* pWater, u32 pass, bool* pKept, bool* pMade);
#endif
    // The drop's line as both queries take it: from the drop point less the start offset, along the drop direction.
    void getDropLine(Vec3f* pStart, Vec3f* pLine) const;
    // Whether the pass `pass` keeps the drop the pass before found (P-140; DropMemo).
    bool isDropKept(CollisionCategorizedKeeper* pKeeper, const Vec3f& rStart, const Vec3f& rLine, u32 pass);
    // The projection as the fields hold it after a query: what the next pass may keep.
    void keepDrop();
    // Whether the fields hold another drop than the memo's.
    bool isDropOther() const;

    LiveActor* mActor;
    const char* mName;
    const char* mGroupName;
    ShadowDrawer* mDrawer;
    HitSensor* mProjectedSensor;
    CollisionPartsFilterBase* mCollisionPartsFilter;
    MtxPtr mHostMtx;  // the last matrix setDropPosMtxPtr gave; the drawers orient by it
    // The drop point: *mDropPos, else mDropOffset in *mDropMtx, else mDropOffset itself.
    const Vec3f* mDropPos;
    MtxPtr mDropMtx;
    Vec3f mDropOffset;
    const Vec3f* mDropDir;  // else mDropDirection
    Vec3f mDropDirection;
    const Vec3f* mProjPos;   // else mProjectionPos
    const Vec3f* mProjNorm;  // else mProjectionNormal
    Vec3f mProjectionPos;
    Vec3f mProjectionNormal;
    f32 mStartOffset;
    f32 mDropLength;
    CollisionCalc mCollisionCalc;
    u32 mCollisionCount;  // projections since CollisionCalc::Once was set
    DropGravity mDropGravity;
    DropType mDropType;
    Visibility mVisibility;
    bool mIsProjected;
    bool mIsRequested;
    bool mIsFollowHostScale;
    bool mIsValid;
#if defined(NEBULA_PLAIN_MODULE)
    // What prepareUpdate did: it draws; it projected (the count to take); its line needs the game thread's query; it
    // kept the drop the pass before found; with the kept-steps diagnostic, the query made again found another.
    bool mPassDraw;
    bool mPassProjected;
    bool mPassLate;
    bool mPassKept;
    bool mPassDiffer;
#endif

    // The last line query of an update pass (P-140): its line, keeper and filter, the pass and the keeper's count of
    // changes then, and what it found. The next pass keeps the answer while the line, keeper and filter are the same,
    // the filter answers by the part alone, and nothing the keeper logged since touches the line.
    struct DropMemo {
        DropMemo() : mKeeper(nullptr), mFilter(nullptr), mPass(0), mReshapes(0), mSensor(nullptr), mProjected(false), mHeld(false) {
        }

        Vec3f mStart;
        Vec3f mLine;
        CollisionCategorizedKeeper* mKeeper;
        const CollisionPartsFilterBase* mFilter;
        u32 mPass;
        u32 mReshapes;
        Vec3f mPos;
        Vec3f mNormal;
        HitSensor* mSensor;
        bool mProjected;
        bool mHeld;
    };
    DropMemo mDrop;
};

namespace MR {
    void addShadowController(ShadowController*);
    void requestCalcActorShadowAppear(LiveActor*);
    void requestCalcActorShadow(LiveActor*);
};  // namespace MR
