#include "Game/Screen/MovieSubtitles.hpp"
#include "Game/LiveActor/Nerve.hpp"
#include "Game/NPC/TalkTextFormer.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/System/PlayOptions.hpp"
#include "Game/Ui/TextBox.hpp"
#include "Game/System/LumaCore.hpp"

namespace NrvMovieSubtitles {
    NEW_NERVE(HostTypeWait, MovieSubtitles, Wait);
    NEW_NERVE(HostTypeTalk, MovieSubtitles, Talk);
    NEW_NERVE(HostTypeTalkWait, MovieSubtitles, TalkWait);
};  // namespace NrvMovieSubtitles

MovieSubtitles::MovieSubtitles(const char* pMessageId, s32 appearTime) : LayoutActor("ムービーの字幕", true), mFormerText(), mAppearTime(appearTime) {
    lumacore::setClass(this, lumacore::kClassId< MovieSubtitles >);
    MR::connectToScene(this, MR::MovementType_MovieSubtitles, MR::CalcAnimType_MovieSubtitles, MR::DrawBufferType_None, MR::DrawType_MovieSubtitles);
    initLayoutManager("CinemaSuper", 1);

    mFormerText = new TalkTextFormer(this, "Text00");
    mMessageId = pMessageId;
    form();

    initNerve(GET_NERVE(MovieSubtitles, HostTypeWait));
    kill();
}

// The text at the player's DIALOGUE SIZE (its boxes stand on their foot and grow up the picture) on a dark plate as
// strong as DIALOGUE BACKGROUND says, behind the shadow, the first of the two boxes.
void MovieSubtitles::form() {
    const PlayOptions& rOptions = PlayOptionsOf::now();
    mFormerText->setLetterScale(rOptions.mDialogueScale);
    mFormerText->formMessage(MR::getLayoutMessageDirect(mMessageId), TalkTextForm_Whole);
    if (Ui::Pane* const pShadow = MR::getPane(this, "ShaText")) {
        if (Ui::TextBox* const pBox = Ui::PaneCast< Ui::TextBox >(pShadow)) {
            pBox->SetPlate(Color8(0, 0, 0, static_cast< u8 >(rOptions.mDialogueBacking * 255.0f + 0.5f)), 10.0f);
        }
    }
}

void MovieSubtitles::appear() {
    form();
    LayoutActor::appear();
    setNerve(GET_NERVE(MovieSubtitles, HostTypeTalk));
}

void MovieSubtitles::exeWait() {
}

void MovieSubtitles::exeTalk() {
    mFormerText->updateTalking();

    if (mFormerText->isTextAppearedAll()) {
        setNerve(GET_NERVE(MovieSubtitles, HostTypeTalkWait));
    }
}

void MovieSubtitles::exeTalkWait() {
    mFormerText->updateTalking();

    if (MR::isStep(this, mAppearTime)) {
        if (mFormerText->hasNextPage()) {
            mFormerText->nextPage();
            setNerve(GET_NERVE(MovieSubtitles, HostTypeTalk));
        } else {
            kill();
        }
    }
}
