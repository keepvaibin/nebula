#include "Game/Screen/IconComet.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Screen/AssistMarks.hpp"
#include "Game/System/LumaCore.hpp"

namespace NrvIconComet {
    NEW_NERVE(IconCometNrvWait, IconComet, Wait);
};  // namespace NrvIconComet

IconComet::IconComet() : LayoutActor("コメットアイコン", true) {
    lumacore::setClass(this, lumacore::kClassId< IconComet >);
}

void IconComet::init(const TableIter& /*rIter*/) {
    initLayoutManager("IconComet", 1);
    initNerve(GET_NERVE(IconComet, IconCometNrvWait));
}

bool IconComet::appearIfLanding(const char* pStageName) {
    if (!MR::isGalaxyCometLandInStage(pStageName)) {
        return false;
    }

    appearByCometNameId(MR::getEncounterGalaxyCometNameId(pStageName));

    return true;
}

void IconComet::appearByCometNameId(int id) {
    mCometId = id;
    MR::setCometAnimFromId(this, id, 0);
    AssistMarks::comet(this, id);
    LayoutActor::appear();
}

void IconComet::exeWait() {
    AssistMarks::comet(this, mCometId);
}
