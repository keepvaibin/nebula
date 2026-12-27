#include "Game/System/NebulaTextReplace.hpp"
#include "Game/System/DisplayShape.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/Screen/LayoutCoreUtil.hpp"
#include "Game/Screen/CustomTagProcessor.hpp"
#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/Util/MemoryUtil.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include <cstring>
#include <nebula_math.h>

static const char16_t sDefaultMsg[] = u"XXXXXXXX";

namespace LayoutCoreUtil {

    const char* getPaneUserData(const Ui::Pane* pPane) {
        return pPane->mUserData;
    }

    namespace {
        // The UTF-16 units of a text's characters (a code point past U+FFFF two), its tags left out.
        u32 countUnits(const TextRuns& rText) {
            u32 units = 0;
            for (u32 r = 0; r < rText.mRunNum; r++) {
                const MessageRun& rRun = rText.mRuns[r];
                for (u32 c = 0; rRun.mKind == MessageRunKind_Text && c < rRun.mCount; c++) {
                    units += rText.getText(rRun)[c] > 0xFFFF ? 2 : 1;
                }
            }
            return units;
        }
    }  // namespace

    void setTextBoxMessage(Ui::TextBox* pTextBox, const TextRuns& rText) {
        // A box with no room takes no text (TextBox::SetText).
        if (pTextBox->GetTextRoom() == 0) {
            return;
        }
        TextRunBuffer runs;
        ReplaceTagProcessor::ReplaceRuns(&runs, rText, ReplaceTagProcessor::makeRaceTimeText);
        pTextBox->GrowTextRoom(countUnits(runs.view()));
        pTextBox->SetText(runs);
    }

    void initTextBoxPane(Ui::TextBox* pTextBox, const char* pMessageId, u32 allocSize, bool keepLayoutText) {
        CustomTagProcessor* processor = new CustomTagProcessor(pTextBox);

        if (MR::isEqualStringPrefix(pTextBox->mName, "Sha")) {
            processor->mIsShadow = true;
        } else {
            processor->mIsShadow = false;
        }

        if (MR::isEqualStringPrefix(pTextBox->mName, "Txt")) {
            processor->mIsText = true;
        } else {
            processor->mIsText = false;
        }

        if (MR::isEqualStringPrefix(pTextBox->mName, "Inf")) {
            processor->mIsInfo = true;
        } else {
            processor->mIsInfo = false;
        }

        pTextBox->mpTagProcessor = processor;

        const TextRuns message = pMessageId != nullptr ? MR::getLayoutMessageDirect(pMessageId) : TextRuns::none();

        if (!message.isNone()) {
            reallocateTextBoxMessage(pTextBox, countUnits(message));
            setTextBoxMessage(pTextBox, message);
            // A layout's own words that a mod's replacement changed: kept in the lines the box was laid out for.
            if (NebulaTextReplace::isActive()) {
                const NebulaTextReplace::Original original;
                if (MR::getLayoutMessageDirect(pMessageId).mRuns != message.mRuns) {
                    pTextBox->FitReplacedText();
                }
            }
        } else if (!keepLayoutText) {
            // A mod's own layout (keepLayoutText) keeps the box as its layout made it
            // (docs/modding/how-tos/adding-screens-and-fonts.md): its room, the pane's `length`, where ui.set_text cuts,
            // and its words (TextBox's constructor).
            reallocateTextBoxMessage(pTextBox, allocSize - 1);
            pTextBox->SetString(::sDefaultMsg);
        }
    }

    void reallocateTextBoxMessage(Ui::TextBox* pTextBox, u32 allocSize) {
        pTextBox->GrowTextRoom(allocSize + 1);
    }
};  // namespace LayoutCoreUtil

namespace MR {
    // The layout canvas setupDrawForLayout projects, square (pointer hit tests, panes following screen positions).
    void convertScreenPosToLayoutPos(Vec2f* pLayoutPos, const Vec2f& rScreenPos) {
        DisplayShape::screenToCanvas(MR::getDisplay(), rScreenPos.x, rScreenPos.y, &pLayoutPos->x, &pLayoutPos->y);
    }

    void convertLayoutPosToScreenPos(Vec2f* pScreenPos, const Vec2f& rLayoutPos) {
        DisplayShape::canvasToScreen(MR::getDisplay(), rLayoutPos.x, rLayoutPos.y, &pScreenPos->x, &pScreenPos->y);
    }

    void convertPaneLocalPosToScreenPos(Vec2f* pScreenPos, const Ui::Pane* pPane, const Vec2f& rLocalPos) {
        Vec3f pos(rLocalPos);
        Vec3f layoutPos;
        NebulaMtxMultVec(pPane->mGlbMtx, pos, layoutPos);
        convertLayoutPosToScreenPos(pScreenPos, layoutPos);
    }
};  // namespace MR
