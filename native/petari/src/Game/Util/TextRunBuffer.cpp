#include "Game/Util/TextRunBuffer.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/StringUtil.hpp"

namespace {
    // The groups (and the tag) whose tags name a string, as the cook names them (cook/message.rs tag_string).
    const u8 cGroupSound = 2;
    const u8 cGroupFont = 10;
    const u8 cGroupSystem = 255;
    const u16 cSystemRuby = 2;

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
}  // namespace

namespace MR {
    InTextTag readInTextTag(const char16_t* pTag, const char16_t* pEnd) {
        InTextTag tag = {0, 0, nullptr, 0, 1};
        const u32 left = static_cast< u32 >(pEnd - pTag);  // the 0x1A included
        if (left < 2) {
            return tag;
        }
        const u16 head = static_cast< u16 >(pTag[1]);
        const u32 length = head & 0xFF;
        tag.mGroup = static_cast< u8 >(head >> 8);
        tag.mTag = left >= 3 ? static_cast< u16 >(pTag[2]) : 0;
        // MessageEditorMessageTag: the units after the 0x1A are (length - 2) / 2, none when the length is under 2; the
        // parameters are (length - 6) / 2 units from the third.
        const u32 skip = length >= 2 ? (length - 2) / 2 : 0;
        tag.mUnits = 1 + skip < left ? 1 + skip : left;
        const u32 params = length >= 6 ? (length - 6) / 2 : 0;
        tag.mParams = reinterpret_cast< const u16* >(pTag + 3);
        tag.mParamNum = left > 3 ? (params < left - 3 ? params : left - 3) : 0;
        return tag;
    }

    u32 inTextLength(const char16_t* pText, u32 num) {
        u32 at = 0;
        while (at < num && pText[at] != 0) {
            if (pText[at] != cMessageTagEscape) {
                at++;
                continue;
            }
            // The tag's units as readInTextTag counts them: (length - 2) / 2 after the 0x1A.
            const u32 length = at + 1 < num ? static_cast< u16 >(pText[at + 1]) & 0xFF : 0;
            at += 1 + (length >= 2 ? (length - 2) / 2 : 0);
        }
        return at < num ? at : num;
    }

    u32 writeInTextTag(char16_t* pDst, u8 group, u16 tag, const u16* pParams, u32 paramNum) {
        const u32 params = paramNum < cInTextTagParamsMost ? paramNum : cInTextTagParamsMost;
        if (pDst != nullptr) {
            pDst[0] = cMessageTagEscape;
            pDst[1] = makeMessageTagHead(group, 6 + 2 * params);
            pDst[2] = static_cast< char16_t >(tag);
            for (u32 i = 0; i < params; i++) {
                pDst[3 + i] = static_cast< char16_t >(pParams[i]);
            }
        }
        return 3 + params;
    }
}  // namespace MR

namespace {
    // Units of a text written into a room (with its 0): an item (a character's units, a tag) whole or not at all, and
    // nothing after one that did not fit; every unit counted.
    struct UnitWriter {
        char16_t* mDst;
        u32 mRoom;
        u32 mCount;
        u32 mWritten;

        void put(const char16_t* pUnits, u32 num) {
            if (mDst != nullptr && mWritten == mCount && mCount + num < mRoom) {
                for (u32 i = 0; i < num; i++) {
                    mDst[mCount + i] = pUnits[i];
                }
                mWritten += num;
            }
            mCount += num;
        }

        void putCode(char32_t code) {
            char16_t units[2];
            if (code > 0xFFFF) {
                const u32 bits = static_cast< u32 >(code) - 0x10000;
                units[0] = static_cast< char16_t >(0xD800 | ((bits >> 10) & 0x3FF));
                units[1] = static_cast< char16_t >(0xDC00 | (bits & 0x3FF));
                put(units, 2);
            } else {
                units[0] = static_cast< char16_t >(code);
                put(units, 1);
            }
        }

        void end() {
            if (mDst != nullptr && mRoom != 0) {
                mDst[mWritten] = 0;
            }
        }
    };
}  // namespace

namespace MR {
    u32 writeInText(const TextRuns& rText, char16_t* pDst, u32 room) {
        UnitWriter writer = {pDst, room, 0, 0};
        for (u32 r = 0; r < rText.mRunNum; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            if (rRun.mKind == MessageRunKind_Text) {
                const char32_t* const pCodes = rText.getText(rRun);
                for (u32 i = 0; i < rRun.mCount; i++) {
                    writer.putCode(pCodes[i]);
                }
            } else {
                const MessageTagRecord& rTag = rText.getTag(rRun);
                char16_t units[3 + cInTextTagParamsMost];
                writer.put(units, writeInTextTag(units, rTag.mGroup, rTag.mTag, rText.getParams(rTag), rTag.mParamNum));
            }
        }
        writer.end();
        return writer.mCount;
    }

    u32 getPlainText(Text16& rDst, const TextRuns& rText) {
        UnitWriter measure = {nullptr, 0, 0, 0};
        for (u32 r = 0; r < rText.mRunNum; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            for (u32 i = 0; rRun.mKind == MessageRunKind_Text && i < rRun.mCount; i++) {
                measure.putCode(rText.getText(rRun)[i]);
            }
        }
        UnitWriter writer = {rDst.room(measure.mCount + 1), measure.mCount + 1, 0, 0};
        for (u32 r = 0; r < rText.mRunNum; r++) {
            const MessageRun& rRun = rText.mRuns[r];
            for (u32 i = 0; rRun.mKind == MessageRunKind_Text && i < rRun.mCount; i++) {
                writer.putCode(rText.getText(rRun)[i]);
            }
        }
        writer.end();
        return writer.mCount;
    }

    u32 getPlainText(Text16& rDst, const char16_t* pText) {
        TextRunBuffer runs;
        runs.addInText(pText, 0xFFFFFFFFu);
        return getPlainText(rDst, runs.view());
    }

    void splitRuns(const TextRuns& rText, u16 separator, InlineVector< TextRunPos, 3 >* pBegins, InlineVector< TextRunPos, 3 >* pEnds) {
        TextRunReader reader(rText, TextRunReader::end(rText));
        pBegins->push_back(reader.GetPos());
        u16 code = 0;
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
}  // namespace MR

TextRunBuffer::~TextRunBuffer() {
    freeRoom(mRuns);
    freeRoom(mCodes);
    freeRoom(mTags);
    freeRoom(mParams);
}

void TextRunBuffer::clear() {
    mRunNum = 0;
    mCodeNum = 0;
    mTagNum = 0;
    mParamNum = 0;
}

void TextRunBuffer::assign(const TextRunBuffer& rOther) {
    copyRoom(mRuns, rOther.mRuns, rOther.mRunNum);
    copyRoom(mCodes, rOther.mCodes, rOther.mCodeNum);
    copyRoom(mTags, rOther.mTags, rOther.mTagNum);
    copyRoom(mParams, rOther.mParams, rOther.mParamNum);
    mRunNum = rOther.mRunNum;
    mCodeNum = rOther.mCodeNum;
    mTagNum = rOther.mTagNum;
    mParamNum = rOther.mParamNum;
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
    MessageTagRecord record = {group, 0, tag, mParamNum, paramNum, 0, 0};
    u16* const pTo = mParams.room(mParamNum + paramNum);
    for (u32 i = 0; i < paramNum; i++) {
        pTo[mParamNum + i] = pParams[i];
    }
    mParamNum += paramNum;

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

u32 TextRunBuffer::addRecord(const TextRuns& rFrom, const MessageTagRecord& rTag) {
    MessageTagRecord record = rTag;
    const u16* const pParams = rFrom.getParams(rTag);
    u16* const pTo = mParams.room(mParamNum + rTag.mParamNum);
    for (u32 i = 0; i < rTag.mParamNum; i++) {
        pTo[mParamNum + i] = pParams[i];
    }
    record.mParam = mParamNum;
    mParamNum += rTag.mParamNum;

    const char32_t* const pString = rFrom.getString(rTag);
    char32_t* const pCodes = mCodes.room(mCodeNum + rTag.mStringNum + 1);
    record.mString = mCodeNum;
    for (u32 i = 0; i < rTag.mStringNum; i++) {
        pCodes[mCodeNum++] = pString[i];
    }
    pCodes[mCodeNum++] = 0;

    const u32 index = mTagNum;
    mTags.room(mTagNum + 1)[mTagNum++] = record;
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

void TextRunBuffer::addInText(const char16_t* pText, u32 num) {
    if (pText == nullptr) {
        return;
    }
    const char16_t* const pEnd = pText + MR::inTextLength(pText, num);
    const char16_t* pAt = pText;
    while (pAt < pEnd) {
        const char16_t* pChars = pAt;
        while (pAt < pEnd && *pAt != cMessageTagEscape) {
            pAt++;
        }
        addUnits(pChars, static_cast< u32 >(pAt - pChars));
        if (pAt < pEnd) {
            const InTextTag tag = MR::readInTextTag(pAt, pEnd);
            addTag(tag.mGroup, tag.mTag, tag.mParams, tag.mParamNum);
            pAt += tag.mUnits;
        }
    }
}

void TextRunBuffer::setString(u32 tag, const char16_t* pString) {
    u32 num = 0;
    while (pString != nullptr && pString[num] != 0) {
        num++;
    }
    MessageTagRecord& rRecord = mTags[tag];
    rRecord.mString = addString(reinterpret_cast< const u16* >(pString), num, &rRecord.mStringNum);
}

TextRuns TextRunBuffer::view() const {
    return TextRuns{mRuns.mItems, mRunNum, mCodes.mItems, mTags.mItems, mParams.mItems};
}

u32 TextRunBuffer::countTags(u8 group) const {
    u32 count = 0;
    for (u32 i = 0; i < mTagNum; i++) {
        count += mTags[i].mGroup == group ? 1 : 0;
    }
    return count;
}
