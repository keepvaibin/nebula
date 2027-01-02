#pragma once

#include "Game/Screen/LayoutActor.hpp"

class ButtonPaneController;

// The pause menu's Settings (and optional Switch Help) buttons: the pause menu's own button panes at one even scale
// between PauseMenu's upper and lower buttons. PauseMenu shows and draws it with its own buttons and opens
// NebulaSettingsMenu or HelpLayout when chosen.
class NebulaPauseSettingsButton : public LayoutActor {
public:
    struct ColumnGeometry {
        f32 scale;
        f32 step;
        f32 middle;
        f32 upperSteps;
        f32 lowerSteps;
    };

    NebulaPauseSettingsButton();

    virtual void init(const TableIter& rIter) override;
    virtual void control() override;

    // The pause menu's own two buttons at the column's ends and size.
    static void makeRoom(LayoutActor* pPauseMenu);
    static inline ColumnGeometry columnGeometry(bool hasHelp, bool forPauseMenu);

    void show();
    void hide();
    ButtonPaneController* getButton() const { return mButton; }
    ButtonPaneController* getHelpButton() const { return mHelpButton; }

private:
    ButtonPaneController* mButton;
    ButtonPaneController* mHelpButton;
};

inline NebulaPauseSettingsButton::ColumnGeometry NebulaPauseSettingsButton::columnGeometry(bool hasHelp, bool forPauseMenu) {
    ColumnGeometry geom;
    geom.middle = -22.0f;
    if (hasHelp) {
        geom.scale = 0.56f;
        geom.step = 46.0f;
        geom.upperSteps = forPauseMenu ? 1.5f : 0.5f;
        geom.lowerSteps = forPauseMenu ? -1.5f : -0.5f;
    } else {
        geom.scale = 0.68f;
        geom.step = 64.0f;
        geom.upperSteps = forPauseMenu ? 1.0f : 0.0f;
        geom.lowerSteps = forPauseMenu ? -1.0f : 0.0f;
    }
    return geom;
}
