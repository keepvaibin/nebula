#include "Game/Screen/TitleSequenceProduct.hpp"
#include "Game/Screen/LayoutCoreUtil.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaAchievementToast.hpp"
#include "Game/Screen/NebulaLauncher.hpp"
#include "Game/Screen/NebulaMenuFocus.hpp"
#include "Game/Screen/NebulaPaneKit.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/Screen/OpenSoundtrack.hpp"
#include "Game/Screen/SoundtrackMenu.hpp"
#include "Game/Sound/OstStreamPlayer.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/Ui/PaneUnits.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/Util/TextString.hpp"
#include <Game/Ui/TextBox.hpp>
#include "Game/LiveActor/Nerve.hpp"
#include "Game/System/GameDataFunction.hpp"
#include "Game/Util/PlayerInputUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/NerveUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/TriggerChecker.hpp"
#include <Game/Ui/Layout.hpp>
#include <cstring>
#include <nebula_module.h>
#include "Game/System/NebulaHost.hpp"
#include "Game/System/LumaUi.hpp"

namespace {
    const s32 sPressABAppearFrame = 25;

    // The version label, in screen units (NebulaUi::readScreen): its text's size, its right and bottom margins (the
    // capitals' bottom), its colour as red, green, blue, alpha, how opaque it is at most, and the share of the way its
    // opacity moves to the target each frame.
    const f32 cVersionSize = 15.0f;
    const f32 cVersionRight = 24.0f;
    const f32 cVersionBottom = 20.0f;
    const u32 cVersionColor = 0xDCE6FFFFu;
    const f32 cVersionOpacity = 0.7f;
    const f32 cVersionFollow = 0.15f;
    const u32 cVersionRoom = 96;  // units its text box holds: "v<version> " and a mod's badge (ui 1.4, 64 at most)

    // A prompt box the layout lacks (a mod's layout, or one that is not a text box) takes no room.
    // A touch screen on the device (any platform): the title starts on A or B, which a tap gives, and says so; without
    // one, on any button but HOME.
    bool hasTouchScreen() {
        return NebulaHost::option(NEBULA_OPTION_TOUCH_POINTER) != 0;
    }

    void growPromptRoom(LayoutActor* pLayout, const char* pPaneName, u32 length) {
        Ui::TextBox* pTextBox = Ui::PaneCast< Ui::TextBox >(MR::getPane(pLayout, pPaneName));

        if (pTextBox != nullptr) {
            pTextBox->GrowTextRoom(length);
        }
    }

    void syncOpenSoundtrackPos(OpenSoundtrack* pOpenSoundtrack, const LayoutActor* pLogoLayout) {
        if (pOpenSoundtrack == nullptr) {
            return;
        }
        if (pLogoLayout != nullptr && MR::getPane(pLogoLayout, "OpenSoundtrack") != nullptr) {
            MR::setLayoutPosAtPaneTrans(pOpenSoundtrack, pLogoLayout, "OpenSoundtrack");
        } else if (Ui::Pane* pRoot = MR::getRootPane(pOpenSoundtrack)) {
            // In 608x456 authored units (scaled by 4/3 horizontally on 16:9), x=-240 maps to -320
            // (inside the [-405, +405] 16:9 frame) and y=+165 sits cleanly in the upper-left corner.
            pRoot->mTranslate.x = -240.0f;
            pRoot->mTranslate.y = 165.0f;
        }
    }
};  // namespace

namespace TitleSequenceProductSub {
    void makeTapPrompt(TextRunBuffer* pPrompt, const TextRuns& rText) {
        pPrompt->clear();
        bool placed = false;
        for (u32 r = 0; r < rText.mRunNum; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            if (rRun.mKind != MessageRunKind_Text) {
                pPrompt->addRecord(rText, rText.getTag(rRun));
                continue;
            }
            for (u32 i = 0; i < rRun.mCount; i++) {
                const char32_t code = rText.getText(rRun)[i];
                if (!placed && code == U'■') {
                    pPrompt->addTag(MessageTagGroup_Picture, 0, nullptr, 0);
                    placed = true;
                } else {
                    pPrompt->addCode(code);
                }
            }
        }
    }

    LogoLayout::LogoLayout() : SimpleLayout("ロゴ", "TitleLogo", 2, -1) {
        initEffectKeeper(1, "TitleLogo", nullptr);
        kill();
    }
};  // namespace TitleSequenceProductSub

namespace {
    NEW_NERVE(TitleSequenceProductBgmPrepare, TitleSequenceProduct, BgmPrepare);
    NEW_NERVE(TitleSequenceProductLogoFadein, TitleSequenceProduct, LogoFadein);
    NEW_NERVE(TitleSequenceProductLogoWait, TitleSequenceProduct, LogoWait);
    NEW_NERVE(TitleSequenceProductLogoDisplay, TitleSequenceProduct, LogoDisplay);
    NEW_NERVE(TitleSequenceProductSoundtrack, TitleSequenceProduct, Soundtrack);
    NEW_NERVE(TitleSequenceProductUpdateNotice, TitleSequenceProduct, UpdateNotice);
    NEW_NERVE(TitleSequenceProductDecide, TitleSequenceProduct, Decide);
    NEW_NERVE(TitleSequenceProductDead, TitleSequenceProduct, Dead);
};  // namespace

TitleSequenceProduct::TitleSequenceProduct()
    : NerveExecutor(""), mLogoLayout(nullptr), mPressStartLayout(nullptr), mAButtonChecker(nullptr),
      mBButtonChecker(nullptr), mVersionLayout(nullptr), mVersionKit(nullptr), mVersionRoot(nullptr), mVersionText(nullptr),
      mVersionAlpha(0.0f), mVersionBadge(0), mOpenSoundtrack(nullptr), mSoundtrackMenu(nullptr) {
    initNerve(GET_NERVE_ANON(TitleSequenceProductBgmPrepare));

    mLogoLayout = new TitleSequenceProductSub::LogoLayout();
    mPressStartLayout = new SimpleLayout("Press[A][B]", "PressStart", 1, -1);
    mPressStartLayout->initWithoutIter();
    if (::hasTouchScreen()) {
        // "Press A or tap the screen": one thumb starts the game. The game's own tag for A, whichever device shows it.
        MR::Text16 promptText;
        NebulaUi::getText(promptText, "PressATap");
        TextRunBuffer source;
        source.addUnits(promptText.c_str());
        TextRunBuffer prompt;
        TitleSequenceProductSub::makeTapPrompt(&prompt, source.view());
        // The layout's boxes hold the prompt they ship with, or the room it needs.
        MR::Text16 promptCharacters;
        const u32 promptLength = MR::getPlainText(promptCharacters, prompt.view());
        growPromptRoom(mPressStartLayout, "TxtStart", promptLength);
        growPromptRoom(mPressStartLayout, "ShaStart", promptLength);
        MR::setTextBoxMessageRecursive(mPressStartLayout, "PressAB", prompt.view());
    } else {
        MR::Text16 prompt;
        NebulaUi::getText(prompt, "PressAnyStart");
        const u32 promptLength = static_cast< u32 >(MR::textLength(prompt.c_str()));
        growPromptRoom(mPressStartLayout, "TxtStart", promptLength);
        growPromptRoom(mPressStartLayout, "ShaStart", promptLength);
        MR::setTextBoxMessageRecursive(mPressStartLayout, "PressAB", prompt.c_str());
    }
    mAButtonChecker = new TriggerChecker();
    mBButtonChecker = new TriggerChecker();
    if (MR::isExistLayoutArchive("OpenSoundtrack") && MR::isExistLayoutArchive("SoundtrackMenu") &&
        MR::isExistLayoutArchive("SoundtrackItem")) {
        mOpenSoundtrack = new OpenSoundtrack("OpenSoundtrack");
        mOpenSoundtrack->initWithoutIter();
        mSoundtrackMenu = new SoundtrackMenu("SoundtrackMenu");
        mSoundtrackMenu->initWithoutIter();
    }
    initVersion();
}

// "v" and the version (NEBULA_VERSION), in the message font, from the information window's text pane.
void TitleSequenceProduct::initVersion() {
    mVersionLayout = new SimpleLayout("NebulaVersion", "InformationWindow", 1, -1);
    mVersionLayout->initWithoutIter();
    LayoutManager* pManager = mVersionLayout->getLayoutManager();
    static const char cLayoutName[] = "NebulaVersion";
    delete[] pManager->mLayoutName;
    pManager->mLayoutName = new char[sizeof(cLayoutName)];
    memcpy(pManager->mLayoutName, cLayoutName, sizeof(cLayoutName));
    mVersionKit = new NebulaPaneKit();
    NebulaUi::Kits kits = {mVersionKit, mVersionKit, nullptr};
    Ui::Pane* pRoot = pManager->mLayout != nullptr ? pManager->mLayout->mpRootPane : nullptr;
    if (pRoot != nullptr && mVersionKit->init(pManager->mLayoutHolder, "InformationWindow", pManager->mLayout)) {
        for (Ui::Pane* pChild : pRoot->GetChildList()) {
            pChild->SetVisible(false);
        }
        mVersionRoot = NebulaUi::makeScreenRoot(pRoot, "VerRoot");
        mVersionText = mVersionRoot != nullptr ? NebulaUi::makeText(kits, mVersionRoot, "VerText", cVersionRoom) : nullptr;
    }
    if (mVersionText == nullptr) {
        // The game's own layout lacks a pane (a damaged store, a mod's layout): the title shows without it.
        nebula_log("TitleSequenceProduct: a layout or pane is missing; the title shows no version\n");
        mVersionLayout->kill();
        mVersionLayout = nullptr;
        return;
    }
    setVersionText();
    NebulaUi::setInfluencedAlphaRecursive(mVersionRoot, 0);
    mVersionRoot->SetAlphaByte(0);
    mVersionLayout->kill();
}

// "v<version>", and a mod's badge after it in its colour (ui 1.4 set_title_badge; the newest set shows).
void TitleSequenceProduct::setVersionText() {
    mVersionBadge = luma::ui::panels::badgeRevision();
    char16_t text[cVersionRoom];
    u32 length = 0;
    text[length++] = u'v';
    for (const char* p = NEBULA_VERSION; *p != 0 && length + 1 < cVersionRoom; p++) {
        text[length++] = static_cast< char16_t >(*p);
    }
    char16_t badge[LUMA_UI_BADGE_MOST + 1];
    u32 colour = 0;
    if (luma::ui::panels::badge(badge, LUMA_UI_BADGE_MOST + 1, &colour) && length + 1 < cVersionRoom) {
        text[length++] = u' ';
        for (u32 i = 0; badge[i] != 0 && length + 1 < cVersionRoom; i++) {
            text[length++] = badge[i];
        }
    }
    text[length] = 0;
    const u32 shown = colour != 0u ? colour : cVersionColor;
    // Its right edge and the capitals' middle on its place (anchor 5: the middle of the right side).
    NebulaUi::setTextStyle(mVersionText, cVersionSize, shown, shown, 5);
    NebulaUi::setText(mVersionText, text);
}

// The label's place at the screen's bottom right (the screen's shape may change) and its opacity toward `target`.
void TitleSequenceProduct::stepVersion(f32 target) {
    // The prompt's last word reaches the screenshot's card's place in the longer languages.
    const Ui::TextBox* const pPrompt = Ui::PaneCast< Ui::TextBox >(MR::getPane(mPressStartLayout, "TxtStart"));
    if (pPrompt != nullptr && !MR::isDead(mPressStartLayout)) {
        NebulaScreenshotToast::addStanding(pPrompt, pPrompt->mFontSize.height * NebulaUi::cCapTop);
    }
    if (mVersionLayout == nullptr) {
        return;
    }
    if (mVersionBadge != luma::ui::panels::badgeRevision()) {
        setVersionText();
    }
    mVersionAlpha += (target - mVersionAlpha) * cVersionFollow;
    if (mVersionAlpha < 0.004f) {
        mVersionAlpha = target > 0.0f ? mVersionAlpha : 0.0f;
    }
    const bool shown = mVersionAlpha > 0.0f;
    if (shown && MR::isDead(mVersionLayout)) {
        mVersionLayout->appear();
    } else if (!shown && !MR::isDead(mVersionLayout)) {
        mVersionLayout->kill();
    }
    if (!shown) {
        return;
    }
    f32 screenWidth;
    f32 screenHeight;
    NebulaUi::readScreen(&screenWidth, &screenHeight);
    const f32 capsMiddle = -screenHeight * 0.5f + cVersionBottom + cVersionSize * NebulaUi::cCapHeight * 0.5f;
    mVersionText->mTranslate = Vec3f(screenWidth * 0.5f - cVersionRight, NebulaUi::textCentre(capsMiddle, cVersionSize), 0.0f);
    mVersionRoot->SetAlpha(mVersionAlpha * cVersionOpacity);
    const Ui::Rect line = mVersionText->GetTextDrawRect();
    const f32 right = screenWidth * 0.5f - cVersionRight;
    NebulaScreenshotToast::addStanding(NebulaScreenshotToast::Box{right - (line.right - line.left), cVersionBottom, right,
                                                                  cVersionBottom + cVersionSize * NebulaUi::cCapHeight});
}

void TitleSequenceProduct::exeBgmPrepare() {
    if (MR::isFirstStep(this)) {
        MR::startStageBGM("STM_TITLE", true);
    }

    if (MR::isPreparedStageBgm() || MR::isStageBgmGone()) {
        setNerve(GET_NERVE_ANON(TitleSequenceProductLogoFadein));
    }
}

void TitleSequenceProduct::exeLogoFadein() {
    if (MR::isFirstStep(this)) {
        mLogoLayout->appear();
        MR::startAnim(mLogoLayout, "Appear", 0);
        MR::unlockStageBGM();
    }

    if (MR::isAnimStopped(mLogoLayout, 0)) {
        setNerve(GET_NERVE_ANON(TitleSequenceProductLogoWait));
    }
}

void TitleSequenceProduct::exeLogoWait() {
    if (MR::isFirstStep(this)) {
        MR::startAnim(mLogoLayout, "Wait", 0);
        MR::emitEffect(mLogoLayout, "TitleLogoLight");
        MR::emitEffect(mLogoLayout, "TitleLogoLightB");
        MR::emitEffect(mLogoLayout, "TitleLogoLightC");
        MR::emitEffect(mLogoLayout, "TitleLogoLightD");
        MR::emitEffect(mLogoLayout, "TitleLogoLightE");
        MR::emitEffect(mLogoLayout, "TitleLogoLightF");
        MR::emitEffect(mLogoLayout, "TitleLogoLightG");
    }

    if (MR::isStep(this, ::sPressABAppearFrame)) {
        setNerve(GET_NERVE_ANON(TitleSequenceProductLogoDisplay));
    }
}

void TitleSequenceProduct::exeLogoDisplay() {
    if (MR::isFirstStep(this)) {
        mPressStartLayout->appear();
        MR::startAnim(mPressStartLayout, "Appear", 0);
        if (mOpenSoundtrack != nullptr) {
            mOpenSoundtrack->appear();
            ::syncOpenSoundtrackPos(mOpenSoundtrack, mLogoLayout);
        }
    }
    stepVersion(1.0f);

    if (MR::isAnimStopped(mPressStartLayout, 0)) {
        MR::startAnim(mPressStartLayout, "Wait", 0);
    }

    if (mOpenSoundtrack != nullptr) {
        ::syncOpenSoundtrackPos(mOpenSoundtrack, mLogoLayout);
        if (const Ui::Pane* pPressPane = MR::getPane(mPressStartLayout, "PressAB")) {
            NebulaMenuFocus::offerPane(mPressStartLayout, pPressPane);
        }
        if (mOpenSoundtrack->isSelected() && MR::isDead(mOpenSoundtrack)) {
            MR::stopStageBGM(15);
            MR::startAnim(mPressStartLayout, "End", 0);
            mLogoLayout->kill();
            mSoundtrackMenu->appear();
            setNerve(GET_NERVE_ANON(TitleSequenceProductSoundtrack));
            return;
        }
        if (mOpenSoundtrack->isSelected() || mOpenSoundtrack->isPointing() || MR::isHeldMap(PLAYER_1) || MR::isPressedMap(PLAYER_1)) {
            mAButtonChecker->update(false);
            mBButtonChecker->update(false);
            return;
        }
    }

    mAButtonChecker->update(MR::isHeldJump(PLAYER_1));
    mBButtonChecker->update(MR::isHeldFire(PLAYER_1));

    const bool dpadOnly = (MR::isHeldUp(PLAYER_1) || MR::isHeldDown(PLAYER_1) || MR::isHeldLeft(PLAYER_1) ||
                           MR::isHeldRight(PLAYER_1)) &&
                          !(MR::isHeldJump(PLAYER_1) || MR::isHeldFire(PLAYER_1) || MR::isHeldPause(PLAYER_1) ||
                            MR::isHeldMap(PLAYER_1) || MR::isHeldCamera(PLAYER_1) || MR::isHeldCrouch(PLAYER_1));
    const bool padStart = mOpenSoundtrack != nullptr ? (MR::isHeldAnyWithoutHome(PLAYER_1) && !dpadOnly && !MR::isHeldMap(PLAYER_1))
                                                     : MR::isHeldAnyWithoutHome(PLAYER_1);
    const bool isStart = ::hasTouchScreen() ? mAButtonChecker->getLevel() || mBButtonChecker->getLevel() : padStart;
    if (isStart) {
        // An update the start's check found (Check for updates at start): its notice first, once a session.
        if (NebulaLauncher::openNotice()) {
            setNerve(GET_NERVE_ANON(TitleSequenceProductUpdateNotice));
        } else {
            decide();
        }
    } else {
        updateButtonReaction(mAButtonChecker, "ReactionA");
        updateButtonReaction(mBButtonChecker, "ReactionB");
        updatePressStartReaction();
    }
}

void TitleSequenceProduct::exeSoundtrack() {
    stepVersion(0.0f);
    if (!MR::isDead(mPressStartLayout) && MR::isAnimStopped(mPressStartLayout, 0)) {
        mPressStartLayout->kill();
    }
    if (mSoundtrackMenu == nullptr || MR::isDead(mSoundtrackMenu)) {
        mLogoLayout->appear();
        MR::startAnim(mLogoLayout, "Wait", 0);
        MR::startStageBGM("STM_TITLE", false);
        setNerve(GET_NERVE_ANON(TitleSequenceProductLogoDisplay));
    }
}

// The notice over the title: Later goes on to the game; Update leaves it (Windows: Nebula Setup installs it, then starts
// Nebula again) or installs it behind the game (Linux, macOS: the settings' System page restarts into it), which goes on.
void TitleSequenceProduct::exeUpdateNotice() {
    stepVersion(1.0f);
    NebulaLauncher::update();
    if (!NebulaLauncher::isHolding()) {
        decide();
    }
}

void TitleSequenceProduct::decide() {
    MR::stopStageBGM(75);
    MR::startSystemSE("SE_SY_GAME_START");
    MR::startCSSound("CS_CLICK_CLOSE", nullptr, 0);
    MR::tryRumblePadMiddle(this, PLAYER_1);
    setNerve(GET_NERVE_ANON(TitleSequenceProductDecide));
}

void TitleSequenceProduct::exeDecide() {
    stepVersion(0.0f);
    if (MR::isFirstStep(this)) {
        MR::startAnim(mLogoLayout, "Decide", 0);
        MR::deleteEffectAll(mLogoLayout);
        MR::startAnim(mPressStartLayout, "End", 0);
        if (mOpenSoundtrack != nullptr) {
            mOpenSoundtrack->disappear();
        }
    }

    if (MR::isAnimStopped(mLogoLayout, 0) && MR::isAnimStopped(mPressStartLayout, 0)) {
        setNerve(GET_NERVE_ANON(TitleSequenceProductDead));
    }
}

void TitleSequenceProduct::exeDead() {
    if (MR::isFirstStep(this)) {
        mLogoLayout->kill();
        mPressStartLayout->kill();
        if (mOpenSoundtrack != nullptr) {
            mOpenSoundtrack->kill();
        }
        if (mSoundtrackMenu != nullptr) {
            if (!MR::isDead(mSoundtrackMenu)) {
                OstStreamPlayer::stopStream(0);
            }
            mSoundtrackMenu->kill();
        }
        mVersionAlpha = 0.0f;
        stepVersion(0.0f);

    }
}

void TitleSequenceProduct::appear() {
    setNerve(GET_NERVE_ANON(TitleSequenceProductBgmPrepare));
}

void TitleSequenceProduct::kill() {
    setNerve(GET_NERVE_ANON(TitleSequenceProductDead));
}

bool TitleSequenceProduct::isActive() const {
    return !isNerve(GET_NERVE_ANON(TitleSequenceProductDead));
}

void TitleSequenceProduct::updateButtonReaction(TriggerChecker* pButtonChecker, const char* pAnimName) {
    if (pButtonChecker->getOnTrigger()) {
        MR::startAnim(mLogoLayout, pAnimName, 1);
        MR::setAnimFrameAndStop(mLogoLayout, 0.0f, 1);
    } else if (pButtonChecker->getOffTrigger()) {
        MR::startAnim(mLogoLayout, pAnimName, 1);
    }
}

void TitleSequenceProduct::updatePressStartReaction() {
    if (mAButtonChecker->getOnTrigger()) {
        MR::startAnim(mPressStartLayout, "ButtonReaction", 0);
    } else if (mBButtonChecker->getOnTrigger()) {
        MR::startAnim(mPressStartLayout, "ButtonReaction", 0);
    }
}
