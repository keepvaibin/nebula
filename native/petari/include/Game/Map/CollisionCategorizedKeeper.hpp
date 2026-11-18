#pragma once

#include "Game/Map/CollisionPartIndex.hpp"
#include "Game/Map/HitInfo.hpp"
#include "Game/NameObj/NameObj.hpp"
#include "Game/Util/Array.hpp"
#include <NebulaGpu.h>
#include <nebula_math.h>

class CollisionZone;
class CollisionParts;
class TriangleFilterBase;
class CollisionPartsFilterBase;

class CollisionCategorizedKeeper : public NameObj {
public:
    CollisionCategorizedKeeper(s32);

    virtual void movement() override;

    void addToZone(CollisionParts*, s32);
    void removeFromZone(CollisionParts*, s32);
    void addToGlobal(CollisionParts*);
    void removeFromGlobal(CollisionParts*);

    s32 checkStrikePoint(const Vec3f&, HitInfo*);
    s32 checkStrikeBall(const Vec3f&, f32, bool, const CollisionPartsFilterBase*, const TriangleFilterBase*);
    s32 checkStrikeBallWithThickness(const Vec3f&, f32, f32, const CollisionPartsFilterBase*, const TriangleFilterBase*);
    s32 checkStrikeLine(const Vec3f&, const Vec3f&, s32, const CollisionPartsFilterBase*, const TriangleFilterBase*);
    s32 collectStrikeBall(const Vec3f&, f32, bool, const CollisionPartsFilterBase*, const TriangleFilterBase*);
    s32 collectStrikeBallWithThickness(const Vec3f&, f32, f32, const CollisionPartsFilterBase*, const TriangleFilterBase*);
    s32 collectStrikeLine(const Vec3f&, const Vec3f&, s32, const CollisionPartsFilterBase*, const TriangleFilterBase*);
    // A line query into its caller's buffer of `room` hits: reads only the zones and their parts and writes nothing of
    // the keeper's, so worker threads may run it together while nothing moves or adds a part (P-146, G3.3). Returns the
    // hits made, in the keeper's query order; `room` of them: the buffer is full and more may have hit.
    s32 collectStrikeLine(HitInfo* pHits, s32 room, const Vec3f&, const Vec3f&, const CollisionPartsFilterBase*,
                          const TriangleFilterBase*);
    // collectStrikeLine into pHits; onlyRead: the parts' index is taken only as it was made, nothing written.
    s32 collectStrikeLineInto(HitInfo* pHits, s32 room, const Vec3f&, const Vec3f&, const CollisionPartsFilterBase*,
                              const TriangleFilterBase*, bool onlyRead);
    // Twice the room. The buffer it replaces is kept until the keeper's next movement: a result an earlier query gave
    // (getStrikeInfo) stays readable (P-241).
    void growHitInfo();
    u32 createAreaPolygonList(Triangle*, u32, const Vec3f&, const Vec3f&);
    u32 createAreaPolygonListArray(Triangle*, u32, Vec3f*, u32);
    bool isSphereOverlappingWithBox(const Vec3f&, const Vec3f&, const Vec3f&, f32);
    bool searchSameHostParts(CollisionParts**, CollisionParts*) const;
    HitInfo* getStrikeInfo(u32);
    CollisionZone* getZone(int);

    HitInfo* mHitInfoArray;
    s32 mHitInfoRoom;
    // Buffers growHitInfo replaced since the last movement (each half the next: never near the room's count).
    static const s32 cRetiredMost = 24;
    HitInfo* mRetiredHitInfo[cRetiredMost];
    s32 mRetiredNum;
    s32 mNumHits;
    s32 mPartsCount;
    MR::InlineVector< CollisionZone*, 32 > mZones;
    s32 mCategory;
    bool mZonesInitialized;
    bool mUpdateZoneBounds;
};

class CollisionZone {
public:
    CollisionZone(s32);

    void addParts(CollisionParts*);
    void calcMinMaxAndRadius();
    void calcMinMaxAndRadiusIfMoveOuter(CollisionParts*);
#if defined(NEBULA_PLAIN_MODULE)
    // Whether the part lies past the box shrunk by its radius: calcMinMaxAndRadiusIfMoveOuter's test.
    bool isMoveOuter(CollisionParts*) const;
#endif
    void addAndUpdateMinMax(Vec3f, Vec3f);
    void eraseParts(CollisionParts*);

    s32 mZoneID;
    MR::InlineVector< CollisionParts*, 512 > mParts;
    Vec3f mCenter;
    f32 mRadius;
    Vec3f mMin;
    Vec3f mMax;
#if defined(NEBULA_PLAIN_MODULE)
    // The parts by place (P-129), and the count of changes to them: a part taken or let go, or one that moved or
    // changed its radius.
    CollisionPartIndex mIndex;
    u32 mChanges;
#endif
};
