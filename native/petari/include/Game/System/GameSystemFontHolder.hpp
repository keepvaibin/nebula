#pragma once


namespace Ui {
    class Font;
    class ResFont;
}  // namespace Ui

class AssetFolder;

class GameSystemFontHolder {
public:
    /// @brief Creates a new `GameSystemFontHolder`.
    GameSystemFontHolder();

    Ui::Font* getMessageFont() const;
    // The release's own font for Mii names (the Korean one's); null for a release whose layouts' fonts have them all.
    Ui::Font* getMiiFont() const;
    void createFontFromEmbeddedData();
    void createFontFromFile();

    AssetFolder* mEmbeddedFontFolder;
    Ui::ResFont* mEmbeddedMessageFont;
    Ui::ResFont* mMessageFont;
    Ui::ResFont* mPictureFont;
    Ui::ResFont* mMenuFont;
    Ui::ResFont* mNumberFont;
    Ui::ResFont* mCinemaFont;
    Ui::ResFont* mMiiFont;  // null: the release has none
};
