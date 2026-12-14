#pragma once

#include "Game/Screen/LayoutActor.hpp"

class TalkMessageCtrl;
class TalkTextFormer;
class TableIter;
class IconAButton;

namespace Ui {
    class Pane;
}  // namespace Ui

class TalkBalloon : public LayoutActor {
public:
    TalkBalloon(const char*);

    virtual void init(const TableIter&) override;
    virtual void kill() override;

    virtual void open(TalkMessageCtrl*);
    virtual void close();
    virtual void updateBalloon();
    virtual void updateTalking();
    virtual void pauseOff();
    virtual bool turnPage();
    virtual bool hasNextPage();
    virtual void skipMessage();
    virtual bool isTextAppearedAll();

    void create(const char* pLayoutName, bool hasBeak, bool isTalkLayout);
    // The name of who speaks `pCtrl`'s message for the text to come, where the settings show it.
    void nameSpeaker(const TalkMessageCtrl* pCtrl, bool ownLine);

    TalkMessageCtrl* mMessageCtrl;
    TalkTextFormer* mTextFormer;
    bool mHasBeak;
    bool mIsBeakMoving;
};

class TalkBalloonShort : public TalkBalloon {
public:
    TalkBalloonShort(const char*);

    virtual void init(const TableIter&) override;
    virtual void open(TalkMessageCtrl*) override;
    virtual void close() override;
    virtual void updateBalloon() override;

    void initInterval();
    void exeTalk();
    void exeClose();
    void exeOpen();
    void keepBodyOnScreen();
    void keepHeightOnScreen();
    void scaleBalloon();

    u32 mInterval;
    // The body's and text's panes' own places across the layout (keepBodyOnScreen moves them from there), read once.
    f32 mBodyPlaces[4];
    bool mBodyPlacesRead;
};

class TalkBalloonEvent : public TalkBalloon {
public:
    TalkBalloonEvent(const char*);

    virtual void init(const TableIter&) override;
    virtual void open(TalkMessageCtrl*) override;
    virtual void close() override;
    virtual bool turnPage() override;
    virtual void skipMessage() override;
    virtual bool isTextAppearedAll() override;

    void initInterval();
    void exeTalk();
    void exeWait();
    void exeOpen();
    void updateBeak();
    void exeClose();

    // The balloon as tall as its page: the window grows about its middle, its foot (the beak, the A button) goes down
    // with its lower edge, and the whole balloon goes down so that its top stays.
    void fitBody();

    u32 mFormMode;
    IconAButton* mAButton;

private:
    static const s32 cGrown = 7;
    static const s32 cLowered = 4;
    Ui::Pane* mGrownPanes[cGrown];
    f32 mGrownHeights[cGrown];
    Ui::Pane* mLoweredPanes[cLowered];
    f32 mLoweredPlaces[cLowered];
    bool mBodyRead;
};

class TalkBalloonSign : public TalkBalloonEvent {
public:
    TalkBalloonSign(const char*);

    virtual void init(const TableIter&) override;
};

class TalkBalloonInfo : public TalkBalloon {
public:
    TalkBalloonInfo(const char*);

    virtual void open(TalkMessageCtrl*) override;
    virtual void close() override;
    virtual bool isTextAppearedAll() override {
        return true;
    }
    virtual void updateBalloon() override {
    }
    virtual void updateTalking() override {
    }
};

class TalkBalloonIcon : public TalkBalloonShort {
public:
    TalkBalloonIcon(const char*);

    virtual void init(const TableIter&) override;
    virtual void open(TalkMessageCtrl*) override;
};

class TalkBalloonHolder {
public:
    TalkBalloonHolder();

    void pauseOff();
    void skipMessage();
    TalkBalloon* getBalloon(const TalkMessageCtrl*);
    void balloonOff();
    void update();
    bool isActiveBalloonShort() const;
    // The short balloon in turn; one still showing is passed over for the next free one, and when every one shows a
    // new one is made (P-192: a fifth short talk took the oldest balloon with no check that it was free).
    TalkBalloonShort* takeBalloonShort();

    TalkBalloonShort** mBalloonShortArray;
    s32 mShortNum;
    s32 mShortRoom;
    TalkBalloonEvent* mBalloonEvent;
    TalkBalloonInfo* mBalloonInfo;
    TalkBalloonSign* mBalloonSign;
    TalkBalloonIcon* mBalloonIcon;
    s32 mShortIndex;
    IconAButton* mAButton;
};

namespace MR {
    void recoverSoundVolumeSetting(u32);
    bool isCameraInterpolatingNearlyEnd();
};  // namespace MR
