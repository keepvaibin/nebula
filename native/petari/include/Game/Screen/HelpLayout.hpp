#pragma once

#include "Game/Screen/LayoutActor.hpp"

class ActionGuideLayout;
class BackButton;

// Switch-derived 3-tab Help overlay opened from PauseMenu when Help.arc and ActionGuide.arc exist.
// Note: intentionally omits draw() const override so LayoutActor::draw() handles drawing cleanly.
class HelpLayout : public LayoutActor {
public:
    static const s32 cTabCount = 3;

    HelpLayout();

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;
    virtual void kill() override;

    void exeAppear();
    void exeWait();
    void exeEnd();

    s32 getCurrentTab() const { return mCurrentTab; }
    void setTab(s32 tabIndex);

    static bool isAvailable();
    static inline s32 wrapTabIndex(s32 tabIndex);
    static inline const char* tabPaneName(s32 tabIndex);
    static inline const char* tabTitleKey(s32 tabIndex);

private:
    void bindHelpTexts();
    void applyTab(s32 tabIndex);
    void beginClose();

    ActionGuideLayout* mActionGuide;
    BackButton* mBackButton;
    s32 mCurrentTab;
    bool mWasPointingPrev;
    bool mWasPointingNext;
};

inline s32 HelpLayout::wrapTabIndex(s32 tabIndex) {
    const s32 rem = tabIndex % cTabCount;
    return rem < 0 ? rem + cTabCount : rem;
}

inline const char* HelpLayout::tabPaneName(s32 tabIndex) {
    switch (wrapTabIndex(tabIndex)) {
    case 0:
        return "Help1P";
    case 1:
        return "Help2P";
    case 2:
        return "HelpActionGuide";
    default:
        return "Help1P";
    }
}

inline const char* HelpLayout::tabTitleKey(s32 tabIndex) {
    switch (wrapTabIndex(tabIndex)) {
    case 0:
        return "ZZZ_Layout_Help_1P";
    case 1:
        return "ZZZ_Layout_Help_2P";
    case 2:
        return "ZZZ_Layout_Help_ActionGuide";
    default:
        return "ZZZ_Layout_Help_1P";
    }
}
