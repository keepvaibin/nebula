#pragma once

#include "Game/Util/TextRuns.hpp"


class CustomTagArg;
class LayoutActor;

namespace Ui {
    class TextBox;
}  // namespace Ui

// How a page's letters come in: quickly (talk), slowly (an event's text) or the whole page at once.
enum TalkTextForm {
    TalkTextForm_Talk = 0,
    TalkTextForm_Event = 1,
    TalkTextForm_Whole = 2,
};

class TalkTextFormer {
public:
    TalkTextFormer(LayoutActor*, const char*);

    // A message's first page in the boxes, its letters coming in as `mode` (TalkTextForm) says.
    void formMessage(const TextRuns& rText, s32 mode);
    void setArg(const CustomTagArg&, s32);
    bool nextPage();
    bool hasNextPage() const;
    void updateTalking();
    void updateTalkingAtTextSpeed();
    bool isTextAppearedAll() const;
    void formPage();

    // Who speaks, shown before each page as the boxes have room (SPEAKER NAMES): NebulaText's id of the name, or null.
    enum SpeakerPlace { SpeakerPlace_Line, SpeakerPlace_Inline };
    void setSpeaker(const char* pTextId, SpeakerPlace place) {
        mSpeaker = pTextId;
        mSpeakerPlace = place;
    }
    // The letters drawn `scale` times their size from the next page on, the boxes made taller to hold them. Off until
    // the first call, and then each page is measured: getGrown.
    void setLetterScale(f32 scale);
    // How much taller than its own the page's text makes the boxes.
    f32 getGrown() const {
        return mGrown;
    }

private:
    // A text box as its layout has it.
    struct Box {
        Ui::TextBox* mBox;
        f32 mFontWidth;
        f32 mFontHeight;
        f32 mCharSpace;
        f32 mLineSpace;
        f32 mHeight;
    };
    static const u32 cBoxes = 4;  // a balloon's text and its shadow, and the Japanese pair

    void collectBoxes(const char* pPaneName);
    void scaleBoxes();
    void fitBoxes();
    bool isTooWide(const TextRuns& rText) const;

public:
    LayoutActor* mHostActor;
    TextRuns mText;    // the message (none before the first)
    TextRunPos mPage;  // where the page shown begins
    s32 mFormMode;
    const char* mPaneName;

private:
    const char* mSpeaker = nullptr;
    SpeakerPlace mSpeakerPlace = SpeakerPlace_Line;
    Box mBoxes[cBoxes];
    u32 mBoxNum = 0;
    f32 mScale = 0.0f;  // 0: as the layout has them
    f32 mGrown = 0.0f;
};

namespace MR {
    void nextStepTagProcessorRecursive(LayoutActor*, const char*);
    bool isEndStepTagProcessorRecursive(const LayoutActor*, const char*, bool);
    void initTagProcessorRecursive(LayoutActor*, const char*, s32);
};  // namespace MR
