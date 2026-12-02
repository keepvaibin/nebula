#include "Game/AreaObj/AreaObjFollower.hpp"
#include "Game/AreaObj/AreaObj.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include <cstring>

AreaObjFollower::AreaObjFollower(AreaObj* pObj, const TableIter& rIter) : BaseMatrixFollower(rIter), mObj(pObj) {
    mFollowMtx.identity();
    mObj->setFollowMtx(&mFollowMtx);
}

// The area's volume moves with its matrix: a new matrix tells the area's manager, as a change of the flag does.
void AreaObjFollower::update() {
    if (MR::isDead(static_cast< LiveActor* >(getFollowTargetActor())) || !isValid()) {
        mObj->setFollowValid(false);
    } else {
        Pos3f matrix(mFollowMtx);
        calcFollowMatrix(&matrix);
        if (memcmp(&matrix, &mFollowMtx, sizeof(Pos3f)) != 0) {
            mFollowMtx = matrix;
            mObj->noteChange();
        }

        mObj->setFollowValid(true);
    }
}

namespace MR {
    bool addBaseMatrixFollowerAreaObj(AreaObj* pObj, const TableIter& rIter) {
        if (!MR::isValidFollowID(rIter)) {
            return false;
        }

        AreaObjFollower* follower = new AreaObjFollower(pObj, rIter);

        MR::addBaseMatrixFollower(follower);

        return true;
    }
};  // namespace MR
