#pragma once

#include "Game/NameObj/NameObj.hpp"

class ClippingActorHolder;
class ClippingGroupHolder;
class ClippingJudge;
class LiveActor;
class LodCtrl;

class ClippingDirector : public NameObj {
public:
    ClippingDirector();

    virtual void movement() override;

    void endInitActorSystemInfo();
    void registerActor(LiveActor*);
    void initActorSystemInfo(LiveActor*, const TableIter&);
    void joinToGroupClipping(LiveActor*, const TableIter&, int capacity);
    void entryLodCtrl(LodCtrl*, const TableIter&);

    ClippingJudge* mJudge;
    ClippingActorHolder* mActorHolder;
    ClippingGroupHolder* mGroupHolder;
};

namespace MR {
    ClippingDirector* getClippingDirector();
    void addToClippingTarget(LiveActor*);
    void removeFromClippingTarget(LiveActor*);
    // For an actor whose look neither a model of its own nor its steps say: a group of flowers that passes startClipped and
    // endClipped on to its members, a cocoon whose strands its init has placed. In view it stays drawn past its distance,
    // as scenery does (ClippingActorInfo::isDrawnWhileClipped), whether it has run or not.
    void setDrawnPastDistance(LiveActor*);
};  // namespace MR
