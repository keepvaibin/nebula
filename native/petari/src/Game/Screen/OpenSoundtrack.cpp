#include "Game/Screen/OpenSoundtrack.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Screen/NebulaMenuFocus.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/NerveUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"

namespace {
    NEW_NERVE(OpenSoundtrackNrvHidden, OpenSoundtrack, Hidden);
    NEW_NERVE(OpenSoundtrackNrvAppear, OpenSoundtrack, Appear);
    NEW_NERVE(OpenSoundtrackNrvWait, OpenSoundtrack, Wait);
    NEW_NERVE(OpenSoundtrackNrvPress, OpenSoundtrack, Press);
    NEW_NERVE(OpenSoundtrackNrvEnd, OpenSoundtrack, End);
};  // namespace

OpenSoundtrack::OpenSoundtrack(const char* pName)
    : LayoutActor(pName, true), mButtonPane(nullptr), mIsPointing(false), mIsSelected(false) {
    MR::connectToSceneLayout(this);
}

void OpenSoundtrack::init(const TableIter& /*rIter*/) {
    initLayoutManager("OpenSoundtrack", 1);
    initNerve(GET_NERVE_ANON(OpenSoundtrackNrvHidden));

    MR::setTextBoxLayoutMessageRecursive(this, "TxtOpen", "ZZZ_Layout_OpenSoundtrackTxtOpen");
    MR::fitReplacedTextRecursive(this, "TxtOpen");

    mButtonPane = MR::getPane(this, "PicOST");
    if (mButtonPane == nullptr) {
        mButtonPane = MR::getPane(this, "Button");
    }

    kill();
}

void OpenSoundtrack::appear() {
    mIsPointing = false;
    mIsSelected = false;
    LayoutActor::appear();
    setNerve(GET_NERVE_ANON(OpenSoundtrackNrvAppear));
}

void OpenSoundtrack::disappear() {
    if (!MR::isDead(this) && !isNerve(GET_NERVE_ANON(OpenSoundtrackNrvEnd)) && !isNerve(GET_NERVE_ANON(OpenSoundtrackNrvPress))) {
        setNerve(GET_NERVE_ANON(OpenSoundtrackNrvEnd));
    }
}

bool OpenSoundtrack::isPointing() const {
    return mIsPointing;
}

bool OpenSoundtrack::isSelected() const {
    return mIsSelected;
}

const Ui::Pane* OpenSoundtrack::getButtonPane() const {
    return mButtonPane;
}

void OpenSoundtrack::control() {
    if (!isNerve(GET_NERVE_ANON(OpenSoundtrackNrvAppear)) && !isNerve(GET_NERVE_ANON(OpenSoundtrackNrvWait))) {
        mIsPointing = false;
        return;
    }

    if (mButtonPane != nullptr) {
        NebulaMenuFocus::offerPane(this, mButtonPane);
    }

    bool pointingNow = false;
    if (NebulaMenuFocus::isActive()) {
        pointingNow = NebulaMenuFocus::isTargetFocused(this);
    } else if (mButtonPane != nullptr) {
        pointingNow = MR::isStarPointerPointingPane(this, mButtonPane, "PicOST", 0, true, "弱");
    }

    if (pointingNow && !mIsPointing) {
        MR::startSystemSE("SE_SY_BUTTON_CURSOR_ON");
    }
    mIsPointing = pointingNow;

    const f32 targetScale = mIsPointing ? 1.1f : 1.0f;
    if (MR::getPane(this, "Button") != nullptr) {
        MR::setPaneScale(this, targetScale * 0.75f, targetScale, "Button");
    }

    if (MR::isPressedMap(PLAYER_1) || (mIsPointing && MR::testPointerMenuPadDecideTrigger())) {
        mIsSelected = true;
        MR::startSystemSE("SE_SY_GALAXY_SELECTED");
        setNerve(GET_NERVE_ANON(OpenSoundtrackNrvPress));
    }
}

void OpenSoundtrack::exeHidden() {
}

void OpenSoundtrack::exeAppear() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "appear", 0);
    }
    MR::setNerveAtAnimStopped(this, GET_NERVE_ANON(OpenSoundtrackNrvWait), 0);
}

void OpenSoundtrack::exeWait() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "wait", 0);
    }
}

void OpenSoundtrack::exePress() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "press", 0);
    }
    if (MR::isAnimStopped(this, 0)) {
        setNerve(GET_NERVE_ANON(OpenSoundtrackNrvHidden));
        kill();
    }
}

void OpenSoundtrack::exeEnd() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(this, "end", 0);
    }
    MR::killAtAnimStopped(this, 0);
}
