#include "Game/Util/TextString.hpp"
#include "Game/Screen/GalaxyMapGalaxyPlain.hpp"
#include "Game/Screen/GalaxyNamePlate.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/LumaCore.hpp"

#ifdef __cplusplus
extern "C" {
};
#endif

GalaxyMapGalaxyPlain::GalaxyMapGalaxyPlain(const LayoutActor* pHost)
    : LayoutActor("Galaxy情報簡易表示", true), mHost(pHost), mPaneName(), mNamePlate(), mGalaxyName(), mIsShow() {
    lumacore::setClass(this, lumacore::kClassId< GalaxyMapGalaxyPlain >);
}

void GalaxyMapGalaxyPlain::show(const char* pGalaxyName, const char* pPaneName) {
    appear();

    mPaneName = pPaneName;
    mGalaxyName.clear();
    if (!MR::isOnGameEventFlagGalaxyOpen(pGalaxyName)) {
        mGalaxyName.addCode(u'?');
    } else {
        // The name and a space, then the complete picture, or two pictures and the stars got in the number font.
        mGalaxyName.addRuns(MR::getGalaxyNameShortOnCurrentLanguage(pGalaxyName));
        mGalaxyName.addCode(u' ');

        if (MR::isStarComplete(pGalaxyName)) {
            mGalaxyName.addTag(MessageTagGroup_Picture, static_cast< u16 >(u'P' - u'0'), nullptr, 0);
        } else {
            mGalaxyName.addTag(MessageTagGroup_Picture, static_cast< u16 >(u'7' - u'0'), nullptr, 0);
            mGalaxyName.addTag(MessageTagGroup_Picture, static_cast< u16 >(u'@' - u'0'), nullptr, 0);

            // An s32's sign and digits, and the terminator.
            char16_t figures[12];
            const int figureNum = MR::formatText(figures, ARRAY_SIZE(figures), u"%d", MR::getPowerStarNumSucceed(pGalaxyName));
            mGalaxyName.addTag(MessageTagGroup_Font, 0, reinterpret_cast< const u16* >(figures), static_cast< u32 >(figureNum));
        }
    }

    mIsShow = true;
}

void GalaxyMapGalaxyPlain::adjustTransInScreen() {
    Box2f galaxyNameBox;
    MR::calcTextBoxRectRecursive(&galaxyNameBox, mNamePlate, "GalaxyName");

    Vec2f paneTrans;
    MR::copyPaneTrans(&paneTrans, mHost, mPaneName);

    Vec2f plateTrans(paneTrans);

    if (galaxyNameBox.i.x < MR::getScreenMargin()) {
        plateTrans.x += -(galaxyNameBox.i.x - MR::getScreenMargin());
    }

    if ((MR::getScreenWidth() - MR::getScreenMargin()) < galaxyNameBox.f.x) {
        plateTrans.x += (MR::getScreenWidth() - MR::getScreenMargin()) - galaxyNameBox.f.x;
    }

    mNamePlate->setTrans(plateTrans);
}

void GalaxyMapGalaxyPlain::init(const TableIter& /*rIter*/) {
    mNamePlate = new GalaxyNamePlate(nullptr, false);
    mNamePlate->initWithoutIter();
    mNamePlate->setShowBalloonNozzle(false);
}

void GalaxyMapGalaxyPlain::appear() {
    LayoutActor::appear();
}

void GalaxyMapGalaxyPlain::kill() {
    LayoutActor::kill();
    mNamePlate->kill();
}

void GalaxyMapGalaxyPlain::movement() {
    LayoutActor::movement();
    mNamePlate->movement();
}

void GalaxyMapGalaxyPlain::calcAnim() {
    LayoutActor::calcAnim();
    mNamePlate->calcAnim();

    if (MR::isExecuteCalcAnimLayout(mNamePlate)) {
        adjustTransInScreen();
        mNamePlate->calcAnim();
    }
}

void GalaxyMapGalaxyPlain::draw() const {
    if (!MR::isDead(this)) {
        mNamePlate->draw();
    }
}

void GalaxyMapGalaxyPlain::show(const TextRuns& rGalaxyName, const char* pPaneName) {
    appear();

    mPaneName = pPaneName;

    mGalaxyName.clear();
    mGalaxyName.addRuns(rGalaxyName);

    mIsShow = true;
}

void GalaxyMapGalaxyPlain::control() {
    if (mPaneName != nullptr) {
        MR::setLayoutScalePosAtPaneScaleTrans(mNamePlate, mHost, mPaneName);
    }

    if (mIsShow) {
        mNamePlate->show(mGalaxyName.view(), true);
    }

    mIsShow = false;
}
