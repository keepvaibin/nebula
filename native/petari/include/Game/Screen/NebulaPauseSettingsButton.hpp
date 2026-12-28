#pragma once

#include "Game/Screen/LayoutActor.hpp"

class ButtonPaneController;

// The pause menu's Settings button: the pause menu's own lower button (its art, animations and pointer behaviour)
// between the menu's Back and Quit (or Return to the Observatory), the three in one even column at one size. PauseMenu
// shows and draws it with its own buttons and opens Nebula's settings menu (NebulaSettingsMenu) when it is chosen.
class NebulaPauseSettingsButton : public LayoutActor {
public:
    NebulaPauseSettingsButton();

    virtual void init(const TableIter& rIter) override;
    virtual void control() override;

    // The pause menu's own two buttons at the column's ends and size.
    static void makeRoom(LayoutActor* pPauseMenu);

    void show();
    void hide();
    ButtonPaneController* getButton() const { return mButton; }

private:
    ButtonPaneController* mButton;
};
