#pragma once

#include "Game/Screen/LayoutActor.hpp"
#include "Game/Util/StringUtil.hpp"

class ButtonPaneController;
class TextRunBuffer;
class GalaxyStatusAccessor;
class SysInfoWindow;

class PowerStarList : public LayoutActor {
public:
    class Separator {
    public:
        /// @brief Creates a new `Separator`.
        Separator();

        f32 mHeight;    // the separator pane's height once shown
        Vec2f mOffset;  // the pane's follow position: its offset in the list
    };

    /// @brief Creates a new `PowerStarList`.
    PowerStarList();

    virtual void init(const TableIter& rIter) override;
    virtual void calcAnim() override;
    virtual void appear() override;
    virtual void control() override;

    bool isAppearing() const;
    ButtonPaneController* createButtonController(const char*, const char*);
    void resetButtonAll();
    void updateButtonAppearance();
    void updateList(s32, bool);
    // Each adds a line to its column's text.
    void makeGalaxyNameText(TextRunBuffer&, const GalaxyStatusAccessor*, bool) const;
    void makeStarNumText(TextRunBuffer&, const GalaxyStatusAccessor*, bool) const;
    void makeCoinText(TextRunBuffer&, const GalaxyStatusAccessor*, bool) const;
    void makeCrownText(TextRunBuffer&, const GalaxyStatusAccessor*, bool) const;
    void makeRaceNameText(TextRunBuffer&, int, bool) const;
    void makeRaceTimeText(TextRunBuffer&, int, bool) const;
    void startScrollAnimNext(bool);
    void startScrollAnimPrev();
    bool tryShowSeparator(s32, f32);
    void setSeparatorPaneSize();
    

    void exeAppear();
    void exeWait();
    void exeDisappear();
    void exePageNext();
    void exePagePrev();

private:
    ButtonPaneController* mArrowUpButtonCtrl;
    ButtonPaneController* mArrowDownButtonCtrl;
    SysInfoWindow* mSysInfoWindow;
    s32 mPageNo;
    s32 mPageNum;
    Separator* mSeparatorArray;
};
