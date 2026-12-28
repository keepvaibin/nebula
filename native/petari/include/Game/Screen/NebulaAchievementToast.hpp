#pragma once

#include "Game/Screen/LayoutActor.hpp"

struct NebulaAchievementIcon;
class TextRunBuffer;
struct TextRuns;

namespace Ui {
    class Pane;
    class Picture;
    class TexMap;
}  // namespace Ui

// Nebula's achievement pop-up: the game's information window (InformationWindow) in the screen's bottom-right corner,
// rising from below its edge with the achievement's icon, "Achievement Get!" and its name. It shows the achievements
// NebulaAchievements has waiting, one at a time. GameScene runs and draws it only in play (not paused, not on the map,
// not in a star's get sequence or a movie), after every other 2D element, so the HUD never covers it.
class NebulaAchievementToast : public LayoutActor {
public:
    NebulaAchievementToast();

    virtual void init(const TableIter& rIter) override;
    virtual void control() override;

    // GameScene: one frame of play, and the drawing at the end of its 2D.
    void update();
    void drawOnTop() const;
    // How far its upper edge stands over the screen's lower one, in the canvas's units; 0 while it is not up.
    f32 getTop() const;
    // The toast's text in runs: the heading, a line break and the name, each after its size and colour tags.
    static void makeText(TextRunBuffer* pText, const TextRuns& rHeading, const TextRuns& rName);

private:
    void loadTextures();
    void start(const char16_t* pName, const NebulaAchievementIcon* pIcon);
    void setIcon(const NebulaAchievementIcon* pIcon, f32* pWidth, f32* pHeight);
    void place(f32 rise, f32 alpha, f32 iconScale);

    Ui::Pane* mToast;
    Ui::Pane* mWindow;
    Ui::Pane* mText;
    Ui::Pane* mGlyph;
    Ui::Pane* mIcon;  // holds the glyph or the picture, centred on the icon's place
    Ui::Picture* mPicture;
    Ui::TexMap** mTextures;  // NebulaAchievements::getIconTexture's order; null when not loaded
    s32 mStep;
    s32 mFrame;
    s32 mHoldFrames;
    f32 mWidth;
    f32 mHeight;
};

// The player's last screenshot (NebulaHostServices::screenshot_notice) on a card as the achievement's: a camera, that it
// was saved and the file's name, and on a computer that a click opens the folder. Over everything else the screen shows,
// the settings menu too, and above the achievement's card while that one is up. No screenshot has it in it (the host holds
// it back), and with the game's whole HUD hidden by a mod (ui.set_vanilla_hud_visible) none is shown, then or later.
namespace NebulaScreenshotToast {
    void init();    // GameSystem: once, with the system's screens
    void update();  // GameSystem: each frame, whatever holds the scene
    void draw();    // GameSystem::draw, last

    // The card's lower edge over the screen's: `rise` 0 just under it, 1 `margin` over what it stands on, the screen's edge
    // or the top of the achievement's card (`lift` over 0), and never over that card.
    inline f32 lowerEdge(f32 rise, f32 height, f32 margin, f32 lift) {
        const f32 edge = lift - height + rise * (height + margin);
        return lift > 0.0f && edge < lift ? lift : edge;
    }
    // The next frame's `lift` with the achievement's card's top at `top`: up with it at once, down after it softly.
    inline f32 follow(f32 lift, f32 top) {
        const f32 next = lift + (top - lift) * 0.25f;
        return next - top < 0.5f ? top : next;
    }
}  // namespace NebulaScreenshotToast
