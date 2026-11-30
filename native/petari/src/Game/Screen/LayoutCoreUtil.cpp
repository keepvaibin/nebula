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

    const char* getPaneUserData(const Ui::Pane* pPane, char* pUserData) {
        MR::copyMemory(pUserData, pPane->mUserData, 8);
        pUserData[8] = '\0';
        return pUserData;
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
    void convertScreenPosToLayoutPos(Vec2f* pLayoutPos, const Vec2f& rScreenPos) {
        // The layout canvas setupDrawForLayout projects (pointer hit tests, panes following screen positions).
        if (MR::isScreen16Per9() && MR::getDisplay().wide) {
            const NebulaDisplay& display = MR::getDisplay();
            pLayoutPos->x = rScreenPos.x * display.layout_width / MR::getScreenWidth() - display.layout_width * 0.5f;
            pLayoutPos->y = -(rScreenPos.y * MR::getScreenHeight() / MR::getScreenHeight() - (MR::getScreenHeight() * 0.5f)) *
                            display.vertical_fit;
            return;
        }
        pLayoutPos->x = rScreenPos.x * NebulaFrameClock::cLayoutWidth / MR::getScreenWidth() - NebulaFrameClock::cLayoutWidth * 0.5f;
        pLayoutPos->y = -(rScreenPos.y * MR::getScreenHeight() / MR::getScreenHeight() - (MR::getScreenHeight() * 0.5f));
    }

    void convertLayoutPosToScreenPos(Vec2f* pScreenPos, const Vec2f& rLayoutPos) {
        if (MR::isScreen16Per9() && MR::getDisplay().wide) {
            const NebulaDisplay& display = MR::getDisplay();
            pScreenPos->x = rLayoutPos.x * MR::getScreenWidth() / display.layout_width + MR::getScreenWidth() * 0.5f;
            pScreenPos->y = MR::getScreenHeight() * 0.5f +
                            -(rLayoutPos.y / display.vertical_fit) * MR::getScreenHeight() / MR::getScreenHeight();
            return;
        }
        pScreenPos->x = rLayoutPos.x * MR::getScreenWidth() / NebulaFrameClock::cLayoutWidth + MR::getScreenWidth() * 0.5f;
        pScreenPos->y = MR::getScreenHeight() * 0.5f + -rLayoutPos.y * MR::getScreenHeight() / MR::getScreenHeight();
    }

    void convertPaneLocalPosToScreenPos(Vec2f* pScreenPos, const Ui::Pane* pPane, const Vec2f& rLocalPos) {
        Vec3f pos(rLocalPos);
        Vec3f layoutPos;
        NebulaMtxMultVec(pPane->mGlbMtx, pos, layoutPos);
        convertLayoutPosToScreenPos(pScreenPos, layoutPos);
    }
};  // namespace MR
