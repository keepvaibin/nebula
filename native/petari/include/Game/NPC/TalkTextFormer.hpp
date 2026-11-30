#pragma once

#include "Game/Util/TextRuns.hpp"


class CustomTagArg;
class LayoutActor;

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

    LayoutActor* mHostActor;
    TextRuns mText;    // the message (none before the first)
    TextRunPos mPage;  // where the page shown begins
    s32 mFormMode;
    const char* mPaneName;
};

namespace MR {
    void nextStepTagProcessorRecursive(LayoutActor*, const char*);
    bool isEndStepTagProcessorRecursive(const LayoutActor*, const char*, bool);
    void initTagProcessorRecursive(LayoutActor*, const char*, s32);
};  // namespace MR
