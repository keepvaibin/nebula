#pragma once

#include "Game/Screen/LayoutActor.hpp"

class IconAButton;
struct TextRuns;

class InformationMessage : public LayoutActor {
public:
    InformationMessage();

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;

    void appearWithButtonLayout();
    void disappear();
    void setMessage(const char* pMessageId);
    void setMessage(const TextRuns& rMessage);
    void setReplaceString(const TextRuns& rString, s32 argIndex);
    void exeAppear();
    void exeWait();
    void exeDisappear();

    void setCenter(bool isCenter) {
        mIsCenter = isCenter;
    }

private:
    IconAButton* mAButtonIcon;
    bool mIsCenter;
};
