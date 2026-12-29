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
// the settings menu too, and in the bottom-right corner above what stands there (standOn): the achievement's card, the
// title's version, the coins and Star Bits, a menu's buttons. No screenshot has it in it (the host holds it back), and with
// the game's whole HUD hidden by a mod (ui.set_vanilla_hud_visible) none is shown, then or later.
namespace NebulaScreenshotToast {
    void init();    // GameSystem: once, with the system's screens
    void update();  // GameSystem: each frame, whatever holds the scene
    void draw();    // GameSystem::draw, last

    // A place on the screen in the canvas's units: across from the screen's middle, up from its lower edge.
    struct Box {
        f32 mLeft;
        f32 mBottom;
        f32 mRight;
        f32 mTop;
    };
    // What a scene shows where the card may stand, told by its owner each frame it shows (a held scene's stay as they are).
    // `air`: how far what is seen of it stays under the pane's upper edge.
    void addStanding(const Box& rBox);
    void addStanding(const Ui::Pane* pPane, f32 air = 0.0f);  // as it is drawn, with the panes under it
    void clearStanding();                     // GameSystem: before the scene's step

    // What the card stands on: the lowest height (0 the screen's edge, or `least`, the top of the achievement's card) over
    // which a card `height` tall between `left` and `right` keeps `margin` from every box. What is higher than the card
    // reaches is not in its way. 0 or `least` again when the screen has no such place.
    inline f32 standOn(const Box* pBoxes, s32 num, f32 left, f32 right, f32 height, f32 margin, f32 screenHeight, f32 least) {
        const f32 side = margin * 0.5f;
        f32 floor = least;
        for (s32 i = 0; i < num;) {
            const Box& rBox = pBoxes[i];
            if (rBox.mTop > floor && rBox.mBottom < floor + margin + height + side && rBox.mRight > left - side && rBox.mLeft < right + side) {
                floor = rBox.mTop;
                i = 0;
            } else {
                i++;
            }
        }
        return floor + margin + height <= screenHeight ? floor : least;
    }

    // A menu's button as a box: `width` x `height`, its middle at (x, y) from the screen's middle in the menu's units, on a
    // screen `screenHeight` of them high, `zoom` of the canvas's units each.
    inline Box buttonBox(f32 x, f32 y, f32 width, f32 height, f32 screenHeight, f32 zoom) {
        const f32 up = screenHeight * 0.5f + y;
        return Box{(x - width * 0.5f) * zoom, (up - height * 0.5f) * zoom, (x + width * 0.5f) * zoom, (up + height * 0.5f) * zoom};
    }

    // The height a thing that swings up and down as it waits is taken at: its highest so far (`held`, 0 before it waits).
    inline f32 holdTop(f32 held, f32 top, bool waits) {
        return waits && held > top ? held : top;
    }

    // The card's lower edge over the screen's: `rise` 0 just under it, 1 `margin` over what it stands on, the screen's edge
    // or the top of what is in the corner (`lift` over 0), and never over that.
    inline f32 lowerEdge(f32 rise, f32 height, f32 margin, f32 lift) {
        const f32 edge = lift - height + rise * (height + margin);
        return lift > 0.0f && edge < lift ? lift : edge;
    }
    // The next frame's `lift` on its way to `top`: softly up and down, but never under `least`, the achievement's card's top.
    inline f32 follow(f32 lift, f32 top, f32 least) {
        const f32 next = lift + (top - lift) * 0.25f;
        const f32 off = next - top;
        const f32 at = off < 0.5f && off > -0.5f ? top : next;
        return at < least ? least : at;
    }

    // The card's measures before its scale: its size, the camera's middle and the lines' left side across from the card's
    // middle, and each line's capitals' top up from it.
    const s32 cLinesMost = 3;
    struct Plan {
        f32 mWidth;
        f32 mHeight;
        f32 mCamera;
        f32 mText;
        f32 mTop[cLinesMost];
    };
    // `num` lines, their capitals `pCapitals` high, the longest `widest` with its shadow, beside a camera: `gap` between a
    // line's foot and the next one's capitals, `beside` between the camera and the lines, `edge` round it all. The lines'
    // middle, from the first one's capitals to the last one's foot, and the camera's are the card's.
    inline Plan plan(const f32* pCapitals, s32 num, f32 widest, f32 cameraWidth, f32 cameraHeight, f32 edge, f32 gap, f32 beside) {
        Plan made = {};
        f32 block = 0.0f;
        for (s32 i = 0; i < num; i++) {
            block += (i > 0 ? gap : 0.0f) + pCapitals[i];
        }
        made.mWidth = edge + cameraWidth + beside + widest + edge;
        made.mHeight = edge + (block > cameraHeight ? block : cameraHeight) + edge;
        made.mCamera = -made.mWidth * 0.5f + edge + cameraWidth * 0.5f;
        made.mText = -made.mWidth * 0.5f + edge + cameraWidth + beside;
        f32 top = block * 0.5f;
        for (s32 i = 0; i < num; i++) {
            made.mTop[i] = top;
            top -= pCapitals[i] + gap;
        }
        return made;
    }
}  // namespace NebulaScreenshotToast
