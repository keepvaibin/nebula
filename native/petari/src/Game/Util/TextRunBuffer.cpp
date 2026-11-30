#include "Game/Util/TextRunBuffer.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/StringUtil.hpp"

namespace {
    // The groups (and the tag) whose tags name a string, as the cook names them (cook/message.rs tag_string).
    const u8 cGroupSound = 2;
    const u8 cGroupFont = 10;
    const u8 cGroupSystem = 255;
    const u16 cSystemRuby = 2;

    // The runs of a text that has none yet: view() names this array, so a text is never none (TextRuns::isNone).
    const MessageRun cNoRuns[1] = {{MessageRunKind_Text, 0, 0}};

    bool isHigh(u32 unit) {
        return unit >= 0xD800 && unit < 0xDC00;
    }

    bool isLow(u32 unit) {
        return unit >= 0xDC00 && unit < 0xE000;
    }

    // The code point at units[*pAt] (a pair as one), and the place after it.
    char32_t nextCode(const u16* pUnits, u32 num, u32* pAt) {
        const u32 unit = pUnits[*pAt];
        if (isHigh(unit) && *pAt + 1 < num && isLow(pUnits[*pAt + 1])) {
            const u32 low = pUnits[*pAt + 1];
            *pAt += 2;
            return static_cast< char32_t >(0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00));
        }
        *pAt += 1;
        return static_cast< char32_t >(unit);
    }

    template < class T >
    void freeRoom(MR::GrowBuffer< T >& rBuffer) {
        delete[] rBuffer.mItems;
        rBuffer.mItems = nullptr;
        rBuffer.mRoom = 0;
    }

    template < class T >
    void copyRoom(MR::GrowBuffer< T >& rTo, const MR::GrowBuffer< T >& rFrom, u32 num) {
        T* const pTo = rTo.room(num);
        for (u32 i = 0; i < num; i++) {
            pTo[i] = rFrom.mItems[i];
        }
    }

    // A code point as UTF-16 units into the room (a pair past U+FFFF); counted whether or not they fit.
    struct UnitWriter {
        char16_t* mDst;
        u32 mRoom;
        u32 mCount;

        void putCode(char32_t code) {
            char16_t units[2];
            u32 num = 1;
            if (code > 0xFFFF) {
                const u32 bits = static_cast< u32 >(code) - 0x10000;
                units[0] = static_cast< char16_t >(0xD800 | ((bits >> 10) & 0x3FF));
                units[1] = static_cast< char16_t >(0xDC00 | (bits & 0x3FF));
                num = 2;
            } else {
                units[0] = static_cast< char16_t >(code);
            }
            for (u32 i = 0; i < num; i++) {
                if (mDst != nullptr && mCount + i + 1 < mRoom) {
                    mDst[mCount + i] = units[i];
                }
            }
            mCount += num;
        }
    };
}  // namespace

namespace MR {
    u32 getPlainText(Text16& rDst, const TextRuns& rText) {
        UnitWriter measure = {nullptr, 0, 0};
        for (u32 r = 0; r < rText.mRunNum; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            for (u32 i = 0; rRun.mKind == MessageRunKind_Text && i < rRun.mCount; i++) {
                measure.putCode(rText.getText(rRun)[i]);
            }
        }
        UnitWriter writer = {rDst.room(measure.mCount + 1), measure.mCount + 1, 0};
        for (u32 r = 0; r < rText.mRunNum; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            for (u32 i = 0; rRun.mKind == MessageRunKind_Text && i < rRun.mCount; i++) {
                writer.putCode(rText.getText(rRun)[i]);
            }
        }
        writer.mDst[writer.mCount] = 0;
        return writer.mCount;
    }

    void splitRuns(const TextRuns& rText, u16 separator, InlineVector< TextRunPos, 3 >* pBegins, InlineVector< TextRunPos, 3 >* pEnds) {
        TextRunReader reader(rText, TextRunReader::end(rText));
        pBegins->push_back(reader.GetPos());
        u32 code = 0;
        const MessageTagRecord* pTag = nullptr;
        for (;;) {
            const TextRunPos at = reader.GetPos();
            const TextRunReader::Item item = reader.Next(&code, &pTag);
            if (item == TextRunReader::Item_End) {
                pEnds->push_back(at);
                return;
            }
            if (item == TextRunReader::Item_Char && code == separator) {
                pEnds->push_back(at);
                pBegins->push_back(reader.GetPos());
            }
        }
    }

    bool isRunsNumber(const TextRuns& rText) {
        TextRunReader reader(rText, TextRunReader::end(rText));
        u32 code = 0;
        const MessageTagRecord* pTag = nullptr;
        u32 figures = 0;
        for (TextRunReader::Item item; (item = reader.Next(&code, &pTag)) != TextRunReader::Item_End; figures++) {
            if (item != TextRunReader::Item_Char || code < u'0' || code > u'9') {
                return false;
            }
        }
        return figures != 0;
    }
}  // namespace MR

TextRunBuffer::~TextRunBuffer() {
    freeRoom(mRuns);
    freeRoom(mCodes);
    freeRoom(mTags);
    freeRoom(mParams);
    freeRoom(mArgRuns);
}

void TextRunBuffer::clear() {
    mRunNum = 0;
    mCodeNum = 0;
    mTagNum = 0;
    mParamNum = 0;
    mArgRunNum = 0;
}

void TextRunBuffer::assign(const TextRunBuffer& rOther) {
    copyRoom(mRuns, rOther.mRuns, rOther.mRunNum);
    copyRoom(mCodes, rOther.mCodes, rOther.mCodeNum);
    copyRoom(mTags, rOther.mTags, rOther.mTagNum);
    copyRoom(mParams, rOther.mParams, rOther.mParamNum);
    copyRoom(mArgRuns, rOther.mArgRuns, rOther.mArgRunNum);
    mRunNum = rOther.mRunNum;
    mCodeNum = rOther.mCodeNum;
    mTagNum = rOther.mTagNum;
    mParamNum = rOther.mParamNum;
    mArgRunNum = rOther.mArgRunNum;
}

void TextRunBuffer::addCode(char32_t code) {
    // The last text run grows while its code points are the last ones (a tag's string after them starts a new run).
    MessageRun* const pRuns = mRuns.room(mRunNum + 1);
    if (mRunNum == 0 || pRuns[mRunNum - 1].mKind != MessageRunKind_Text ||
        pRuns[mRunNum - 1].mFirst + pRuns[mRunNum - 1].mCount != mCodeNum) {
        pRuns[mRunNum++] = MessageRun{MessageRunKind_Text, mCodeNum, 0};
    }
    mCodes.room(mCodeNum + 1)[mCodeNum++] = code;
    pRuns[mRunNum - 1].mCount++;
}

void TextRunBuffer::addUnits(const char16_t* pUnits, u32 num) {
    const u16* const pAt = reinterpret_cast< const u16* >(pUnits);
    for (u32 i = 0; i < num;) {
        addCode(nextCode(pAt, num, &i));
    }
}

void TextRunBuffer::addUnits(const char16_t* pUnits) {
    u32 num = 0;
    while (pUnits != nullptr && pUnits[num] != 0) {
        num++;
    }
    addUnits(pUnits, num);
}

u32 TextRunBuffer::addParams(const u16* pParams, u32 num) {
    const u32 first = mParamNum;
    u16* const pTo = mParams.room(mParamNum + num);
    for (u32 i = 0; i < num; i++) {
        pTo[mParamNum + i] = pParams[i];
    }
    mParamNum += num;
    return first;
}

u32 TextRunBuffer::addString(const u16* pUnits, u32 num, u32* pCodeNum) {
    const u32 first = mCodeNum;
    u32 count = 0;
    for (u32 i = 0; i < num; count++) {
        const char32_t code = nextCode(pUnits, num, &i);
        mCodes.room(mCodeNum + 1)[mCodeNum++] = code;
    }
    mCodes.room(mCodeNum + 1)[mCodeNum++] = 0;
    *pCodeNum = count;
    return first;
}

u32 TextRunBuffer::addTag(u8 group, u16 tag, const u16* pParams, u32 paramNum) {
    MessageTagRecord record = {group, MessageTagString_Codes, tag, addParams(pParams, paramNum), paramNum, 0, 0};

    // The string the tag names (cook/message.rs tag_string): a sound's name to its first 0, the number font's text, a
    // ruby's reading (a count byte, then big-endian units from byte 1: each the low byte of one unit and the high byte of
    // the next); none for the others.
    if (group == cGroupSound) {
        u32 num = 0;
        while (num < paramNum && pParams[num] != 0) {
            num++;
        }
        record.mString = addString(pParams, num, &record.mStringNum);
    } else if (group == cGroupFont) {
        record.mString = addString(pParams, paramNum, &record.mStringNum);
    } else if (group == cGroupSystem && tag == cSystemRuby && paramNum >= 2) {
        MR::LocalArray< u16, 64 > reading(paramNum - 1);
        for (u32 i = 0; i + 1 < paramNum; i++) {
            reading[i] = static_cast< u16 >((pParams[i] & 0xFF) << 8 | pParams[i + 1] >> 8);
        }
        record.mString = addString(&reading[0], paramNum - 1, &record.mStringNum);
    } else {
        record.mString = addString(nullptr, 0, &record.mStringNum);
    }

    const u32 index = mTagNum;
    mTags.room(mTagNum + 1)[mTagNum++] = record;
    mRuns.room(mRunNum + 1)[mRunNum++] = MessageRun{MessageRunKind_Tag, index, 1};
    return index;
}

u32 TextRunBuffer::copyArgument(const TextRuns& rArgument) {
    // The argument's runs after this text's other argument runs (their places taken first: a record of the argument that
    // holds an argument of its own puts its runs after them); its code points and records copied in turn.
    const u32 first = mArgRunNum;
    mArgRuns.room(mArgRunNum + rArgument.mRunNum);
    mArgRunNum += rArgument.mRunNum;
    for (u32 r = 0; r < rArgument.mRunNum; r++) {
        const MessageRun& rRun = rArgument.mRuns[r];
        MessageRun run = rRun;
        if (rRun.mKind == MessageRunKind_Text) {
            run.mFirst = mCodeNum;
            char32_t* const pCodes = mCodes.room(mCodeNum + rRun.mCount);
            for (u32 i = 0; i < rRun.mCount; i++) {
                pCodes[mCodeNum++] = rArgument.getText(rRun)[i];
            }
        } else {
            run.mFirst = copyRecord(rArgument, rArgument.getTag(rRun));
        }
        mArgRuns.room(mArgRunNum)[first + r] = run;
    }
    return first;
}

u32 TextRunBuffer::copyRecord(const TextRuns& rFrom, const MessageTagRecord& rTag) {
    MessageTagRecord record = rTag;
    record.mParam = addParams(rFrom.getParams(rTag), rTag.mParamNum);
    if (rTag.mStringForm == MessageTagString_Runs) {
        record.mString = copyArgument(rFrom.getArgument(rTag));
    } else {
        const char32_t* const pString = rFrom.getString(rTag);
        char32_t* const pCodes = mCodes.room(mCodeNum + rTag.mStringNum + 1);
        record.mString = mCodeNum;
        for (u32 i = 0; i < rTag.mStringNum; i++) {
            pCodes[mCodeNum++] = pString[i];
        }
        pCodes[mCodeNum++] = 0;
    }

    const u32 index = mTagNum;
    mTags.room(mTagNum + 1)[mTagNum++] = record;
    return index;
}

u32 TextRunBuffer::addRecord(const TextRuns& rFrom, const MessageTagRecord& rTag) {
    const u32 index = copyRecord(rFrom, rTag);
    mRuns.room(mRunNum + 1)[mRunNum++] = MessageRun{MessageRunKind_Tag, index, 1};
    return index;
}

void TextRunBuffer::addRuns(const TextRuns& rFrom, const TextRunPos& rBegin, const TextRunPos& rEnd) {
    const TextRunPos begin = TextRunReader::normal(rFrom, rBegin);
    const TextRunPos end = TextRunReader::normal(rFrom, rEnd);
    for (u32 r = begin.mRun; r < rFrom.mRunNum && r <= end.mRun; r++) {
        const MessageRun& rRun = rFrom.mRuns[r];
        if (rRun.mKind != MessageRunKind_Text) {
            if (r < end.mRun) {
                addRecord(rFrom, rFrom.getTag(rRun));
            }
            continue;
        }
        const u32 first = r == begin.mRun ? begin.mCode : 0;
        const u32 last = r == end.mRun ? end.mCode : rRun.mCount;
        for (u32 i = first; i < last; i++) {
            addCode(rFrom.getText(rRun)[i]);
        }
    }
}

void TextRunBuffer::addRuns(const TextRuns& rFrom) {
    addRuns(rFrom, TextRunReader::begin(), TextRunReader::end(rFrom));
}

void TextRunBuffer::setArgument(u32 tag, const TextRuns& rArgument) {
    const u32 first = copyArgument(rArgument);
    MessageTagRecord& rRecord = mTags[tag];
    rRecord.mStringForm = MessageTagString_Runs;
    rRecord.mString = first;
    rRecord.mStringNum = rArgument.mRunNum;
}

TextRuns TextRunBuffer::view() const {
    return TextRuns{mRuns.mItems != nullptr ? mRuns.mItems : cNoRuns, mRunNum, mCodes.mItems, mTags.mItems, mParams.mItems, mArgRuns.mItems};
}

u32 TextRunBuffer::countTags(u8 group) const {
    u32 count = 0;
    for (u32 i = 0; i < mTagNum; i++) {
        count += mTags[i].mGroup == group ? 1 : 0;
    }
    return count;
}
