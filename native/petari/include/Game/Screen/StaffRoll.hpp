#pragma once

#include "Game/Screen/LayoutActor.hpp"
#include "Game/Util/TextRuns.hpp"

namespace Ui {
    class TexMap;
}  // namespace Ui

class InformationMessage;

class StaffRollLine : public LayoutActor {
public:
    /// @brief Creates a new `StaffRollLine`.
    /// @param pName A pointer to the null-terminated name of the object.
    StaffRollLine(const char* pName);

    virtual ~StaffRollLine() override {
    }

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;

    void exeScroll();

    void setPositionX(f32 x) {
        mPosition.x = x;
    }

private:
    Vec2f mPosition;
};

class StaffRollPicture : public LayoutActor {
public:
    /// @brief Creates a new `StaffRollPicture`.
    /// @param pName A pointer to the null-terminated name of the object.
    StaffRollPicture(const char* pName);

    virtual ~StaffRollPicture() override {
    }

    virtual void init(const TableIter& rIter) override;

    void initReplaceTexture();
    void startPictureAction(s32, const char*, const char*);
    void disappearAllPane();
    void exeWork();

private:
    Ui::TexMap** mReplaceTexture;
    // The music's steps when the pictures started, and the last of the music's steps their timings are taken to: each
    // picture starts when the music passes its step (P-206).
    s32 mMusicAtStart;
    s32 mMusicTaken;
};

class StaffRoll : public LayoutActor {
public:
    /// @brief Creates a new `StaffRoll`.
    /// @param pName A pointer to the null-terminated name of the object.
    StaffRoll(const char* pName);

    virtual ~StaffRoll() override {
    }

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;
    virtual void movement() override;
    virtual void draw() const override;
    virtual void calcAnim() override;
    virtual void kill() override;

    void startInfo();
    bool isPauseOrEnd() const;
    bool isNextLineEmpty() const;
    void setNrvNextInfo();
    bool tryGenerateLine();
    void makeLine();
    StaffRollLine* getDeadLineLayout() const;
    StaffRollLine* addLineLayout();
    void exePrepareDemo();
    void exePrepareBgm();
    void exeTitleLogoAppear();
    void exeTitleLogoScroll();
    void exeLineScroll();
    void exeEndLogoScroll();
    void exeAllRights();
    void exePrepareInfo();
    void exeInfoAppear();
    void exeInfoDisappear();
    void exePause();
    void exeRestart();
    void exePrepareSave();
    void exeSave();
    void exeEnd();

private:
    InformationMessage* mInfo;
    StaffRollLine** mLine;
    s32 mLineNum;   // the line layouts made: more are made when a list shows more lines at once (P-208)
    s32 mLineRoom;  // mLine's room
    StaffRollPicture* mPicture;
    TextRuns mMsg;
    u32 mMsgLineNum;
    u32 mMsgLine;
    Vec2f mTitleLogoPos;
    Vec2f mEndLogoPos;
    s32 mLineStep;
    s32 mBgmFrame;  // the music's steps played when it was let go (getStageBgmPlayedSteps)
};

namespace MR {
    StaffRoll* getStaffRoll();
};  // namespace MR
