#pragma once

#include "Game/Screen/SimpleLayout.hpp"
#include "Game/System/NerveExecutor.hpp"

class NebulaPaneKit;
class OpenSoundtrack;
class SoundtrackMenu;
class TextRunBuffer;
class TriggerChecker;
struct TextRuns;
namespace Ui {
    class Pane;
    class TextBox;
};  // namespace Ui

namespace TitleSequenceProductSub {
    class LogoLayout;
    // The touch screen's prompt into *pPrompt (cleared first): rText with its first square (U+25A0) the game's tag for
    // A, the picture group's tag 0 (on Android, the title's "Press A or tap the screen").
    void makeTapPrompt(TextRunBuffer* pPrompt, const TextRuns& rText);
};  // namespace TitleSequenceProductSub

class TitleSequenceProduct : public NerveExecutor {
public:
    /// @brief Creates a new `TitleSequenceProduct`.
    TitleSequenceProduct();

    void appear();
    void kill();
    bool isActive() const;
    void updateButtonReaction(TriggerChecker* pButtonChecker, const char* pAnimName);
    void updatePressStartReaction();
    void exeBgmPrepare();
    void exeLogoFadein();
    void exeLogoWait();
    void exeLogoDisplay();
    void exeSoundtrack();
    void exeUpdateNotice();
    void exeDecide();
    void exeDead();

private:
    void decide();
    void initVersion();
    void stepVersion(f32 target);
    void setVersionText();

    TitleSequenceProductSub::LogoLayout* mLogoLayout;
    SimpleLayout* mPressStartLayout;
    TriggerChecker* mAButtonChecker;
    TriggerChecker* mBButtonChecker;
    // Nebula's version, small at the bottom right while the title waits for a press (null when its panes are missing).
    SimpleLayout* mVersionLayout;
    NebulaPaneKit* mVersionKit;
    Ui::Pane* mVersionRoot;
    Ui::TextBox* mVersionText;
    f32 mVersionAlpha;
    u32 mVersionBadge;  // the mods' title badge (ui 1.4) the line shows: luma::ui::panels::badgeRevision()
    OpenSoundtrack* mOpenSoundtrack;
    SoundtrackMenu* mSoundtrackMenu;
};

namespace TitleSequenceProductSub {
    class LogoLayout : public SimpleLayout {
    public:
        /// @brief Creates a new `LogoLayout`.
        LogoLayout();
    };
};  // namespace TitleSequenceProductSub
