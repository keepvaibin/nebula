#pragma once

#include "Game/Screen/LayoutActor.hpp"
#include "Game/Screen/NebulaMenuFocus.hpp"

class BackButton;

namespace SoundtrackMenuSub {
    class ItemActor;
}  // namespace SoundtrackMenuSub

class SoundtrackMenu : public LayoutActor {
public:
    static constexpr s32 cVisibleItemCount = 8;

    explicit SoundtrackMenu(const char* pName);

    virtual void init(const TableIter& rIter) override;
    virtual void appear() override;
    virtual void control() override;

    void exeHidden();
    void exeAppear();
    void exeWait();
    void exeEnd();

private:
    void startTrack(s32 index);
    void toggleOrStartTrack(s32 index);
    void closeMenu();
    void syncItems();
    void syncScrollbar();
    void syncItemPositions();

    BackButton* mBackButton;
    SoundtrackMenuSub::ItemActor* mItems[cVisibleItemCount];
    s32 mTopIndex;
    s32 mCursorIndex;
    s32 mPlayingIndex;
    bool mUsePointer;
    NebulaMenuFocus::Repeat mFocusRepeat;
};
