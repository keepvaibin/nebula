#include "Game/Util/MessageUtil.hpp"
#include "Game/Map/RaceManager.hpp"
#include "Game/NPC/TalkMessageInfo.hpp"
#include "Game/System/MessageHolder.hpp"
#include "Game/Util/MathUtil.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/StringUtil.hpp"

namespace MR {
    TextRuns getSystemMessageDirect(const char* pMessageId) {
        TalkMessageInfo messageInfo = TalkMessageInfo();

        MessageSystem::getSystemMessageDirect(&messageInfo, pMessageId);

        return messageInfo.mText;
    }

    TextRuns getGameMessageDirect(const char* pMessageId) {
        TalkMessageInfo messageInfo = TalkMessageInfo();

        MessageSystem::getGameMessageDirect(&messageInfo, pMessageId);

        return messageInfo.mText;
    }

    TextRuns getLayoutMessageDirect(const char* pMessageId) {
        TalkMessageInfo messageInfo = TalkMessageInfo();

        MessageSystem::getLayoutMessageDirect(&messageInfo, pMessageId);

        return messageInfo.mText;
    }

    TextRuns getCurrentGalaxyNameOnCurrentLanguage() {
        return getGalaxyNameOnCurrentLanguage(getCurrentStageName());
    }

    TextRuns getCurrentScenarioNameOnCurrentLanguage() {
        s32 selectedScenarioNo = getCurrentSelectedScenarioNo();
        s32 scenarioNo = selectedScenarioNo != -1 ? selectedScenarioNo : getCurrentScenarioNo();

        return getScenarioNameOnCurrentLanguage(getCurrentStageName(), scenarioNo);
    }

    TextRuns getRaceNameOnCurrentLanguage(int raceId) {
        return getGameMessageDirect(RaceManagerFunction::getRaceMessageId(raceId));
    }

    bool isExistGameMessage(const char* pMessageId) {
        TalkMessageInfo messageInfo = TalkMessageInfo();

        if (!MessageSystem::getGameMessageDirect(&messageInfo, pMessageId)) {
            return false;
        }
        const TextRuns& rText = messageInfo.mText;
        return findRunsPageEnd(rText, TextRunReader::begin()) != TextRunReader::normal(rText, TextRunReader::begin());
    }

    bool findMessageLine(const TextRuns& rText, u32 line, TextRunPos* pBegin, TextRunPos* pEnd) {
        const TextRunPos pageEnd = findRunsPageEnd(rText, TextRunReader::begin());
        TextRunReader reader(rText, pageEnd);
        u32 currentLine = 0;
        *pBegin = reader.GetPos();
        for (;;) {
            const TextRunPos at = reader.GetPos();
            u32 code = 0;
            const MessageTagRecord* pTag = nullptr;
            const TextRunReader::Item item = reader.Next(&code, &pTag);
            const bool lineEnds = item == TextRunReader::Item_End || (item == TextRunReader::Item_Char && code == u'\n');
            if (!lineEnds) {
                continue;
            }
            if (currentLine == line) {
                *pEnd = at;
                return true;
            }
            if (item == TextRunReader::Item_End) {
                return false;
            }
            currentLine++;
            *pBegin = reader.GetPos();
        }
    }

    s32 countMessageLine(const TextRuns& rText) {
        s32 count = 1;
        TextRunReader reader(rText, findRunsPageEnd(rText, TextRunReader::begin()));
        u32 code = 0;
        const MessageTagRecord* pTag = nullptr;
        for (TextRunReader::Item item = reader.Next(&code, &pTag); item != TextRunReader::Item_End; item = reader.Next(&code, &pTag)) {
            if (item == TextRunReader::Item_Char && code == u'\n') {
                count++;
            }
        }
        return count;
    }

    s32 countMessageChar(const TextRuns& rText) {
        s32 count = 0;
        const TextRunPos pageEnd = findRunsPageEnd(rText, TextRunReader::begin());
        for (u32 i = 0; i < pageEnd.mRun; i++) {
            const MessageRun& rRun = rText.mRuns[i];
            if (rRun.mKind == MessageRunKind_Text) {
                for (u32 c = 0; c < rRun.mCount; c++) {
                    count += rText.getText(rRun)[c] > 0xFFFF ? 2 : 1;
                }
                continue;
            }
            const MessageTagRecord& rTag = rText.getTag(rRun);
            const MessageTagView tag(rTag, rText);
            if (rTag.mGroup == MessageTagGroup_Picture) {
                count++;
            } else if (rTag.mGroup == MessageTagGroup_Number) {
                count += countMessageFigure(tag.getNumber());
            } else if (rTag.mGroup == MessageTagGroup_Localize) {
                count += 3;
            } else if (rTag.mGroup == MessageTagGroup_String && tag.hasArgument()) {
                count += countMessageChar(tag.getArgument());
            }
        }
        return count;
    }

    s32 countMessageFigure(s32 value) {
        u32 magnitude = MR::abs(value);
        s32 count = 1;

        while ((magnitude /= 10) != 0) {
            count++;
        }

        return count;
    }

    TextRunPos findRunsPageEnd(const TextRuns& rText, const TextRunPos& rFrom) {
        for (TextRunPos pos = TextRunReader::normal(rText, rFrom); pos.mRun < rText.mRunNum; pos = TextRunReader::normal(rText, TextRunPos{pos.mRun + 1, 0})) {
            const MessageRun& rRun = rText.mRuns[pos.mRun];
            if (rRun.mKind == MessageRunKind_Tag && rText.getTag(rRun).mGroup == MessageTagGroup_Display &&
                rText.getTag(rRun).mTag == cMessageTagNextPage) {
                return pos;
            }
        }
        return TextRunReader::end(rText);
    }

    bool findRunsNextPage(const TextRuns& rText, const TextRunPos& rFrom, TextRunPos* pNext) {
        const TextRunPos pageEnd = findRunsPageEnd(rText, rFrom);
        if (pageEnd.mRun >= rText.mRunNum) {
            return false;
        }
        TextRunReader reader(rText, TextRunReader::end(rText));
        reader.Set(TextRunPos{pageEnd.mRun + 1, 0});
        const TextRunPos after = reader.GetPos();
        u32 code = 0;
        const MessageTagRecord* pTag = nullptr;
        *pNext = reader.Next(&code, &pTag) == TextRunReader::Item_Char && code == u'\n' ? reader.GetPos() : after;
        return true;
    }

    TextRuns getGalaxyNameOnCurrentLanguage(const char* pGalaxyName) {
        MR::FormattedName messageId("GalaxyName_%s", pGalaxyName);

        return getGameMessageDirect(messageId.c_str());
    }

    TextRuns getGalaxyNameShortOnCurrentLanguage(const char* pGalaxyName) {
        MR::FormattedName messageId("GalaxyNameShort_%s", pGalaxyName);

        return getGameMessageDirect(messageId.c_str());
    }

    TextRuns getScenarioNameOnCurrentLanguage(const char* pGalaxyName, s32 scenarioNo) {
        MR::FormattedName messageId("ScenarioName_%s%d", pGalaxyName, scenarioNo);

        return getGameMessageDirect(messageId.c_str());
    }

    void getLayoutMessageID(FormattedName& rDst, const char* pSuperMessageId, const char* pSubMessageId) {
        rDst.format("Layout_%s%s", pSuperMessageId, pSubMessageId);
    }

    void makeCometMessageID(FormattedName& rDst, const char* pCometName) {
        rDst.format("CometName_%s", pCometName);
    }
};  // namespace MR
