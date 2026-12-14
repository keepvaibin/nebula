#pragma once

#include "Game/Screen/LayoutActor.hpp"

class TalkTextFormer;

class MovieSubtitles : public LayoutActor {
public:
    MovieSubtitles(const char*, s32);

    virtual void appear() override;

    void exeWait();
    void exeTalk();
    void exeTalkWait();

private:
    void form();

    const char* mMessageId = nullptr;
    TalkTextFormer* mFormerText;
    s32 mAppearTime;
};
