#pragma once

#include <NebulaGpu.h>
#include <nebula_math.h>

// A text is a list of runs: text runs of code points and typed tag records (a message tag of the message editor, each
// with its own parameters and string). A message file holds its messages so (NMSG, MessageHolder.hpp); the game builds
// its own texts so (TextRunBuffer.hpp).
enum MessageRunKind {
    MessageRunKind_Text = 0,  // mFirst: the first code point, mCount of them
    MessageRunKind_Tag = 1,   // mFirst: the tag record, mCount 1
};

struct MessageRun {
    u32 mKind;
    u32 mFirst;
    u32 mCount;
};

// What a tag record's string is.
enum MessageTagString {
    // mStringNum code points and a 0 from mString: a sound's name, the number font's text, a ruby's reading; none for the
    // others. A message file's tags hold this form alone.
    MessageTagString_Codes = 0,
    // A string argument set while playing (TextRunBuffer::setArgument): a text of its own, the runs mString to
    // mString + mStringNum of the text's argument runs (TextRuns::mArgRuns).
    MessageTagString_Runs = 1,
};

// A tag: its group and tag, its parameter units (as the game reads them) and its string.
struct MessageTagRecord {
    u8 mGroup;
    u8 mStringForm;  // MessageTagString
    u16 mTag;
    u32 mParam;
    u32 mParamNum;
    u32 mString;
    u32 mStringNum;
};

static_assert(sizeof(MessageRun) == 12 && sizeof(MessageTagRecord) == 20, "NMSG run layout");

// A text in runs: its runs, and the arrays of code points, tag records, parameter units and argument runs their indices
// name (a message file's: MessageFile::getText; a TextRunBuffer's: view). The text writer prints and measures it with
// its *Runs functions (TextWriterBase.hpp); a tag processor meets each tag as its typed record. No text (a message id
// the file lacks) has no runs array (isNone).
struct TextRuns {
    const MessageRun* mRuns;
    u32 mRunNum;
    const char32_t* mCodes;
    const MessageTagRecord* mTags;
    const u16* mParams;
    const MessageRun* mArgRuns;  // null when no tag holds an argument

    static TextRuns none() {
        return TextRuns{nullptr, 0, nullptr, nullptr, nullptr, nullptr};
    }
    bool isNone() const {
        return mRuns == nullptr;
    }

    // A text run's code points (rRun.mCount of them).
    const char32_t* getText(const MessageRun& rRun) const {
        return mCodes + rRun.mFirst;
    }
    const MessageTagRecord& getTag(const MessageRun& rRun) const {
        return mTags[rRun.mFirst];
    }
    const u16* getParams(const MessageTagRecord& rTag) const {
        return mParams + rTag.mParam;
    }
    // The tag's string of code points (MessageTagString_Codes): rTag.mStringNum code points and a 0.
    const char32_t* getString(const MessageTagRecord& rTag) const {
        return mCodes + rTag.mString;
    }
    // The tag's argument (MessageTagString_Runs), a text in the same arrays.
    TextRuns getArgument(const MessageTagRecord& rTag) const {
        return TextRuns{mArgRuns + rTag.mString, rTag.mStringNum, mCodes, mTags, mParams, mArgRuns};
    }
};

// A text of plain characters (no tags) as a text in runs over code points the caller holds: one text run, nothing
// allocated. Good while the code points and this object live.
class PlainRuns {
public:
    TextRuns view(const char32_t* pCodes, u32 num) {
        mRun = MessageRun{MessageRunKind_Text, 0, num};
        return TextRuns{&mRun, num != 0 ? 1u : 0u, pCodes, nullptr, nullptr, nullptr};
    }

private:
    MessageRun mRun;
};

// At most N UTF-16 units (a number, a picture's code) as their code points, a text in runs on the stack (a surrogate
// pair is one code point, a lone surrogate keeps its value).
template < u32 N >
class PlainText {
public:
    explicit PlainText(const char16_t* pUnits) : mNum(0) {
        for (u32 i = 0; pUnits != nullptr && pUnits[i] != 0 && mNum < N; i++) {
            const u32 unit = pUnits[i];
            const u32 next = pUnits[i + 1];
            if (unit >= 0xD800 && unit < 0xDC00 && next >= 0xDC00 && next < 0xE000) {
                mCodes[mNum++] = static_cast< char32_t >(0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00));
                i++;
            } else {
                mCodes[mNum++] = static_cast< char32_t >(unit);
            }
        }
    }
    TextRuns view() {
        return mRuns.view(mCodes, mNum);
    }

private:
    char32_t mCodes[N];
    u32 mNum;
    PlainRuns mRuns;
};

// A place in a text in runs: before the run mRun's item (a tag, or a text run's code point mCode). A place has one form
// (TextRunReader::normal): a text run's end is the next run's start, so two places are equal when they are the same
// place.
struct TextRunPos {
    u32 mRun;
    u32 mCode;
};

inline bool operator==(const TextRunPos& rA, const TextRunPos& rB) {
    return rA.mRun == rB.mRun && rA.mCode == rB.mCode;
}

inline bool operator!=(const TextRunPos& rA, const TextRunPos& rB) {
    return !(rA == rB);
}

inline bool operator<(const TextRunPos& rA, const TextRunPos& rB) {
    if (rA.mRun != rB.mRun) {
        return rA.mRun < rB.mRun;
    }
    return rA.mCode < rB.mCode;
}

// Reads a text in runs item by item up to an end: a character as its code point, a tag as its record.
class TextRunReader {
public:
    enum Item {
        Item_End,
        Item_Char,
        Item_Tag,
    };

    TextRunReader(const TextRuns& rText, const TextRunPos& rEnd) : mText(&rText), mPos(begin()), mEnd(normal(rText, rEnd)) {
        mPos = normal(rText, mPos);
    }

    void Set(const TextRunPos& rPos) {
        mPos = normal(*mText, rPos);
    }
    const TextRunPos& GetPos() const {
        return mPos;
    }
    const TextRunPos& GetEnd() const {
        return mEnd;
    }
    const TextRuns& GetText() const {
        return *mText;
    }

    // The next item and the place after it: a character (*pCode, its code point), a tag (*ppTag), or the end.
    Item Next(u32* pCode, const MessageTagRecord** ppTag) {
        if (!(mPos < mEnd)) {
            return Item_End;
        }
        const MessageRun& rRun = mText->mRuns[mPos.mRun];
        if (rRun.mKind != MessageRunKind_Text) {
            *ppTag = &mText->getTag(rRun);
            mPos = normal(*mText, TextRunPos{mPos.mRun + 1, 0});
            return Item_Tag;
        }
        *pCode = static_cast< u32 >(mText->getText(rRun)[mPos.mCode]);
        mPos = normal(*mText, TextRunPos{mPos.mRun, mPos.mCode + 1});
        return Item_Char;
    }

    static TextRunPos begin() {
        return TextRunPos{0, 0};
    }
    static TextRunPos end(const TextRuns& rText) {
        return TextRunPos{rText.mRunNum, 0};
    }

    // The place in its one form: past a text run's last code point (or in an empty text run) is the next run's start; a
    // tag's place has no code; past the last run is the end.
    static TextRunPos normal(const TextRuns& rText, TextRunPos pos) {
        while (pos.mRun < rText.mRunNum) {
            const MessageRun& rRun = rText.mRuns[pos.mRun];
            if (rRun.mKind == MessageRunKind_Text) {
                if (pos.mCode < rRun.mCount) {
                    return pos;
                }
            } else if (pos.mCode == 0) {
                return pos;
            }
            pos = TextRunPos{pos.mRun + 1, 0};
        }
        return end(rText);
    }

private:
    const TextRuns* mText;
    TextRunPos mPos;
    TextRunPos mEnd;
};

namespace MR {
    // The place of the first next-page tag at or after rFrom, or the end: where a page ends.
    TextRunPos findRunsPageEnd(const TextRuns& rText, const TextRunPos& rFrom);
    // The place after the first next-page tag at or after rFrom and after one line feed that follows it: where the next
    // page begins; false when there is no next page.
    bool findRunsNextPage(const TextRuns& rText, const TextRunPos& rFrom, TextRunPos* pNext);
}  // namespace MR
