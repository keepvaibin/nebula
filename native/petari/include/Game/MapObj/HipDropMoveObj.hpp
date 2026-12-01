#pragma once

#include "Game/LiveActor/LiveActor.hpp"
#include "Game/MapObj/StageEffectDataTable.hpp"
#include <nebula_geometry.hpp>

class HipDropMoveObj : public LiveActor {
public:
    HipDropMoveObj(const char* pName);

    virtual void init(const TableIter&) override;
    virtual bool receiveMsgPlayerAttack(u32, HitSensor*, HitSensor*) override;
    virtual void moveStart() {};
    virtual void moving() {};
    virtual void moveEnd() {};
    virtual bool isEndMove() const;

    void exeWait();
    void exeMove();
    void exeDone();

    const char* mModelName;
    // mModelName's stage effects, found at init (P-189).
    MR::StageEffectData mStageEffect;
};

class HipDropDemoMoveObj : public HipDropMoveObj {
public:
    HipDropDemoMoveObj(const char* pName);

    virtual void moveStart() override;
    virtual void moving() override;

    Mtx34f mMtx;
};
