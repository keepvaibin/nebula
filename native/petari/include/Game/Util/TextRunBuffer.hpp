#pragma once

#include "Game/Util/Array.hpp"
#include "Game/Util/TextRuns.hpp"

// A text in runs the game makes while it plays (a text box's, a replaced message's, a screen's own): the same records
// as a message file's (MessageHolder.hpp), built run by run, a tag's string by the cook's rules (crates/nebula-import
// cook/message.rs tag_string). Its own room; view() is the TextRuns of what it holds, good until it grows.
class TextRunBuffer {
public:
    TextRunBuffer()
        : mRuns(), mRunNum(0), mCodes(), mCodeNum(0), mTags(), mTagNum(0), mParams(), mParamNum(0), mArgRuns(), mArgRunNum(0) {
    }
    ~TextRunBuffer();
    TextRunBuffer(const TextRunBuffer&) = delete;
    TextRunBuffer& operator=(const TextRunBuffer&) = delete;

    void clear();
    void assign(const TextRunBuffer& rOther);
    // A code point after the last item.
    void addCode(char32_t code);
    // UTF-16 units as code points (a surrogate pair as one, a lone surrogate as its value): plain characters, every unit
    // one (a unit under U+0020 is the writer's control, a line feed or a tab).
    void addUnits(const char16_t* pUnits, u32 num);
    // The same to the units' 0 (null is none).
    void addUnits(const char16_t* pUnits);
    // A tag record with its parameters and the string the cook's rules give it; its index.
    u32 addTag(u8 group, u16 tag, const u16* pParams, u32 paramNum);
    // A record of another text with its parameters and its string or argument as they are; its index.
    u32 addRecord(const TextRuns& rFrom, const MessageTagRecord& rTag);
    // The items of rFrom from rBegin up to rEnd (places at whole code points), as they are.
    void addRuns(const TextRuns& rFrom, const TextRunPos& rBegin, const TextRunPos& rEnd);
    // All of rFrom.
    void addRuns(const TextRuns& rFrom);
    // A record's string made a string argument: a copy of rArgument (to its end; none is the empty text), which the record
    // then holds in place of a string (MessageTagString_Runs).
    void setArgument(u32 tag, const TextRuns& rArgument);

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
    u32 addParams(const u16* pParams, u32 num);
    u32 addString(const u16* pUnits, u32 num, u32* pCodeNum);
    // rTag of rFrom as a record of this text (its parameters, its string or argument copied), not placed in a run.
    u32 copyRecord(const TextRuns& rFrom, const MessageTagRecord& rTag);
    // A text copied as argument runs (and the code points and records they name); its first argument run.
    u32 copyArgument(const TextRuns& rArgument);

    MR::GrowBuffer< MessageRun > mRuns;
    u32 mRunNum;
    MR::GrowBuffer< char32_t > mCodes;
    u32 mCodeNum;
    MR::GrowBuffer< MessageTagRecord > mTags;
    u32 mTagNum;
    MR::GrowBuffer< u16 > mParams;
    u32 mParamNum;
    MR::GrowBuffer< MessageRun > mArgRuns;
    u32 mArgRunNum;
};

namespace MR {
    class Text16;

    // rText's characters with its tags left out (a code point past U+FFFF as its two units), into rDst; returns its units.
    // An argument's characters are left out with its tag.
    u32 getPlainText(Text16& rDst, const TextRuns& rText);
    // rText's parts between its characters `separator` (a tag's record is never one): each part's first place in
    // *pBegins and its end in *pEnds, the separators left out; as many parts as separators and one. The staff roll's
    // columns ('|').
    void splitRuns(const TextRuns& rText, u16 separator, InlineVector< TextRunPos, 3 >* pBegins, InlineVector< TextRunPos, 3 >* pEnds);
    // Whether every item of rText is a figure 0 to 9, and it has one (a box keeps a number on one line).
    bool isRunsNumber(const TextRuns& rText);
}  // namespace MR
