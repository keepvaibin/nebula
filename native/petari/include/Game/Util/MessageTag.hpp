#pragma once

#include "Game/Util/TextRuns.hpp"

// A message tag's group (MessageTagRecord::mGroup).
enum MessageTagGroup {
    MessageTagGroup_Display = 1,
    MessageTagGroup_Sound = 2,
    MessageTagGroup_Picture = 3,
    MessageTagGroup_FontSize = 4,
    MessageTagGroup_Localize = 5,
    MessageTagGroup_Number = 6,
    MessageTagGroup_String = 7,
    MessageTagGroup_SubMessage = 8,
    MessageTagGroup_RaceTime = 9,
    MessageTagGroup_Font = 10,
    MessageTagGroup_System = 255,
};

// MessageTagGroup_Display's tag for the next page.
const u16 cMessageTagNextPage = 1;

namespace MR {
    class Text16;
}  // namespace MR

// A tag as a group function reads it (CustomTagProcessor): a typed record of a text in runs, read only inside its
// parameters and string.
class MessageTagView {
public:
    MessageTagView(const MessageTagRecord& rRecord, const TextRuns& rText) : mRecord(&rRecord), mText(&rText) {
    }

    s32 getGroup() const {
        return mRecord->mGroup;
    }
    int getTag() const {
        return mRecord->mTag;
    }
    const MessageTagRecord& getRecord() const {
        return *mRecord;
    }
    // Byte index of the parameters: the high byte of unit index / 2 for an even index, its low byte for an odd one; 0
    // past the units.
    u8 getParam8(int index) const;
    u16 getParam16(int index) const;
    // In bytes.
    s32 getParamLength() const;
    // A 32-bit parameter: units 2 * index and 2 * index + 1, high first; 0 past the units.
    u32 getParam32(int index) const;
    // The number tag's value: its first two parameter units as the game writes them (CustomTagProcessor::setArgNumber).
    s32 getNumber() const;
    // Whether the record holds a string argument (MessageTagString_Runs), and the argument.
    bool hasArgument() const {
        return mRecord->mStringForm == MessageTagString_Runs;
    }
    TextRuns getArgument() const {
        return mText->getArgument(*mRecord);
    }
    // The record's string of code points (a sound's name, the number font's text, a ruby's reading) as a text of one run
    // over them (none for an argument).
    TextRuns getString(PlainRuns* pRuns) const;
    // The same as UTF-16 units (a code point past U+FFFF as its two surrogates) and a 0, in rDst; its units.
    u32 getString(MR::Text16& rDst) const;

private:
    const MessageTagRecord* mRecord;
    const TextRuns* mText;
};
