#pragma once

#include "Game/Util/Array.hpp"
#include "Game/Util/TextRuns.hpp"

// A tag of the text of version 1 as the game's readers take it (MessageEditorMessageTag): at a 0x1A unit, a unit of its
// length in bytes (the low byte) and its group (the high byte), its tag, then its parameter units. Bounded by the text's
// end: a claimed length past it is cut there.
struct InTextTag {
    u8 mGroup;
    u16 mTag;
    const u16* mParams;
    u32 mParamNum;
    // The units from the 0x1A to the next item.
    u32 mUnits;
};

namespace MR {
    class Text16;

    // The most parameter units a tag of version 1 holds: its length in bytes is one byte, 6 + 2 a parameter.
    const u32 cInTextTagParamsMost = 124;

    // The tag whose 0x1A is at pTag, the text ending at pEnd.
    InTextTag readInTextTag(const char16_t* pTag, const char16_t* pEnd);
    // The units of a text of version 1 to its end: its first 0 outside a tag (a tag's parameters may hold a 0), or num.
    u32 inTextLength(const char16_t* pText, u32 num);
    // The one writer of a tag of version 1, as readInTextTag reads it: the 0x1A, its length in bytes and group, its tag,
    // its parameters (at most cInTextTagParamsMost). Written to pDst unless it is null; returns its units.
    u32 writeInTextTag(char16_t* pDst, u8 group, u16 tag, const u16* pParams, u32 paramNum);
}  // namespace MR

// A text in runs the game makes while it plays (a text box's, a replaced message's): the same records as a message
// file's (MessageHolder.hpp), built from the text of version 1 by the cook's rules (crates/nebula-import cook/message.rs
// parse_runs and tag_string), or run by run. Its own room; view() is the TextRuns of what it holds, good until it grows.
class TextRunBuffer {
public:
    TextRunBuffer() : mRuns(), mRunNum(0), mCodes(), mCodeNum(0), mTags(), mTagNum(0), mParams(), mParamNum(0) {
    }
    ~TextRunBuffer();
    TextRunBuffer(const TextRunBuffer&) = delete;
    TextRunBuffer& operator=(const TextRunBuffer&) = delete;

    void clear();
    void assign(const TextRunBuffer& rOther);
    // A code point after the last item.
    void addCode(char32_t code);
    // UTF-16 units as code points (a surrogate pair as one, a lone surrogate as its value), no tags read.
    void addUnits(const char16_t* pUnits, u32 num);
    // A tag record with its parameters and the string the cook's rules give it; its index.
    u32 addTag(u8 group, u16 tag, const u16* pParams, u32 paramNum);
    // A record of another text with its parameters and its string as they are; its index.
    u32 addRecord(const TextRuns& rFrom, const MessageTagRecord& rTag);
    // The items of rFrom from rBegin up to rEnd (places at whole code points), as they are.
    void addRuns(const TextRuns& rFrom, const TextRunPos& rBegin, const TextRunPos& rEnd);
    // The text of version 1 (num units, or to its end if sooner: inTextLength), its tags as records.
    void addInText(const char16_t* pText, u32 num);
    // A record's string replaced by pString (to its 0, as code points; null is none).
    void setString(u32 tag, const char16_t* pString);

    TextRuns view() const;
    u32 getTagNum() const {
        return mTagNum;
    }
    MessageTagRecord& getTag(u32 tag) {
        return mTags[tag];
    }
    u16* getParams(u32 tag) {
        return &mParams[mTags[tag].mParam];
    }
    // The records of a group, counted.
    u32 countTags(u8 group) const;

private:
    u32 addString(const u16* pUnits, u32 num, u32* pCodeNum);

    MR::GrowBuffer< MessageRun > mRuns;
    u32 mRunNum;
    MR::GrowBuffer< char32_t > mCodes;
    u32 mCodeNum;
    MR::GrowBuffer< MessageTagRecord > mTags;
    u32 mTagNum;
    MR::GrowBuffer< u16 > mParams;
    u32 mParamNum;
};

namespace MR {
    // The text of version 1 that rText stands for (its records by writeInTextTag), into pDst: room units with the 0, cut
    // to fit; null measures. Returns the whole text's units without the 0. The form the readers not yet on runs take (a
    // box's buffer, the message API's text), until G7.5.
    u32 writeInText(const TextRuns& rText, char16_t* pDst, u32 room);
    // rText's characters with its tags left out (a code point past U+FFFF as its two units), into rDst; returns its units.
    u32 getPlainText(Text16& rDst, const TextRuns& rText);
    // The same of a text of version 1, read into runs (null is the empty text).
    u32 getPlainText(Text16& rDst, const char16_t* pText);
    // rText's parts between its characters `separator` (a tag's record is never one): each part's first place in
    // *pBegins and its end in *pEnds, the separators left out; as many parts as separators and one. The staff roll's
    // columns ('|').
    void splitRuns(const TextRuns& rText, u16 separator, InlineVector< TextRunPos, 3 >* pBegins, InlineVector< TextRunPos, 3 >* pEnds);
}  // namespace MR
