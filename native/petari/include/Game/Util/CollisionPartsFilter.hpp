#pragma once

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Map/CollisionParts.hpp"

class CollisionPartsFilterBase {
public:
    inline CollisionPartsFilterBase() {
    }

    virtual bool isInvalidParts(const CollisionParts*) const = 0;

    // Whether isInvalidParts answers by the part alone, the same at every step: a shadow keeps its drop only through
    // such a filter (P-140).
    virtual bool isFixed() const {
        return false;
    }
};

class CollisionPartsFilterSensor : public CollisionPartsFilterBase {
public:
    inline CollisionPartsFilterSensor(const HitSensor* pSensor) : mSensor(pSensor) {
    }

    virtual bool isInvalidParts(const CollisionParts* pParts) const override;

    virtual bool isFixed() const override {
        return true;
    }

    const HitSensor* mSensor;
};

class CollisionPartsFilterActor : public CollisionPartsFilterBase {
public:
    inline CollisionPartsFilterActor(const LiveActor* pActor) : mActor(pActor) {
    }

    virtual bool isInvalidParts(const CollisionParts* pParts) const override;

    virtual bool isFixed() const override {
        return true;
    }

    const LiveActor* mActor;
};
