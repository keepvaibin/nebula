#include "Game/Screen/ReplaceTagProcessor.hpp"
#include "Game/Util/EventUtil.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/MessageUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/Util/TextString.hpp"

namespace ReplaceTagProcessor {
    namespace {
        // The race time group: its text is the caller's (RaceTimeText).
        const u8 cGroupRaceTime = MessageTagGroup_RaceTime;

        // A text run's code points added to pDst.
        void addTextRun(TextRunBuffer* pDst, const TextRuns& rSrc, const MessageRun& rRun) {
            for (u32 i = 0; i < rRun.mCount; i++) {
                pDst->addCode(rSrc.getText(rRun)[i]);
            }
        }
    }  // namespace

    void ReplaceRuns(TextRunBuffer* pDst, const TextRuns& rSrc, RaceTimeText pRaceTime) {
        pDst->clear();
        const TextRunPos pageEnd = MR::findRunsPageEnd(rSrc, TextRunReader::begin());
        for (u32 r = 0; r < pageEnd.mRun; r++) {
            const MessageRun& rRun = rSrc.mRuns[r];
            if (rRun.mKind == MessageRunKind_Text) {
                addTextRun(pDst, rSrc, rRun);
                continue;
            }
            const MessageTagRecord& rTag = rSrc.getTag(rRun);
            if (rTag.mGroup == MessageTagGroup_Localize) {
                addLocalizeText(pDst, rTag.mTag, MessageTagView(rTag, rSrc).getParam8(0));
            } else if (rTag.mGroup == cGroupRaceTime) {
                pRaceTime(pDst, rTag.mTag);
            } else if (rTag.mGroup == MessageTagGroup_Picture) {
                // The tag alone, its parameters dropped; the player's icon is Mario's or Luigi's.
                u16 picture = rTag.mTag;
                if (static_cast< char16_t >(rTag.mTag + 0x30) == 0x5B) {
                    picture = MR::isPlayerLuigi() ? 0x1C : 0x12;
                }
                pDst->addTag(rTag.mGroup, picture, nullptr, 0);
            } else {
                pDst->addRecord(rSrc, rTag);
            }
        }
    }

    void ReplaceNumbers(TextRunBuffer* pDst, const TextRuns& rSrc, const s32* pNumbers, u32 numberNum) {
        const TextRunPos pageEnd = MR::findRunsPageEnd(rSrc, TextRunReader::begin());
        for (u32 r = 0; r < pageEnd.mRun; r++) {
            const MessageRun& rRun = rSrc.mRuns[r];
            if (rRun.mKind == MessageRunKind_Text) {
                addTextRun(pDst, rSrc, rRun);
                continue;
            }
            const MessageTagRecord& rTag = rSrc.getTag(rRun);
            if (rTag.mGroup != MessageTagGroup_Number) {
                pDst->addRecord(rSrc, rTag);
                continue;
            }
            const u32 index = MessageTagView(rTag, rSrc).getParam32(1);
            if (index < numberNum) {
                char16_t figures[cNumberRoom];
                pDst->addUnits(figures, formatNumber(figures, rTag.mTag, pNumbers[index]));
            }
        }
    }

    u32 formatNumber(char16_t* pDst, int tag, s32 number) {
        switch (tag) {
        case 5:
            return static_cast< u32 >(MR::formatText(pDst, cNumberRoom, u"%02d", number));
        case 6:
            return static_cast< u32 >(MR::formatText(pDst, cNumberRoom, u"%03d", number));
        case 7:
            return static_cast< u32 >(MR::formatText(pDst, cNumberRoom, u"%04d", number));
        case 8:
            return static_cast< u32 >(MR::formatText(pDst, cNumberRoom, u"%05d", number));
        case 9:
            return static_cast< u32 >(MR::formatText(pDst, cNumberRoom, u"%06d", number));
        default:
            return static_cast< u32 >(MR::formatText(pDst, cNumberRoom, u"%d", number));
        }
    }

    TextRuns findPlayerName(u8 form) {
        MR::FormattedName name(MR::isPlayerLuigi() ? "System_PlayerName1%02d" : "System_PlayerName0%02d", form);
        return MR::getGameMessageDirect(name.c_str());
    }

    void addLocalizeText(TextRunBuffer* pDst, int tag, u8 param) {
        if (tag != 0) {
            return;
        }
        // The name's first page, its tags as they are.
        const TextRuns name = findPlayerName(param);
        pDst->addRuns(name, TextRunReader::begin(), MR::findRunsPageEnd(name, TextRunReader::begin()));
    }

    // Tag 5 is the race being run, any other the best time of the race it numbers.
    void makeRaceTimeText(TextRunBuffer* pDst, int tag) {
        if (tag == 5) {
            MR::makeRaceCurrentTimeString(pDst);
        } else {
            MR::makeRaceBestTimeString(pDst, tag);
        }
    }
};  // namespace ReplaceTagProcessor
