#include "Game/System/GameSystemFontHolder.hpp"
#include "Game/System/Language.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/AssetFolder.hpp"
#include "Game/System/GameAssets.hpp"
#include "Game/Ui/OutlineFont.hpp"
#include <nebula_format.h>
#include <nebula_module.h>
#include <Game/Ui/ResFont.hpp>

namespace {
    // The letters of a game font drawn from the session language's outlines (OutlineFont.hpp). A mod's own file in the
    // font's place keeps its letters. The picture font is never one: its codes name pictures.
    void drawFromOutlines(Ui::ResFont* pFont, const char* pPath) {
        const Ui::OutlineFace* const pFace = Ui::OutlineFace::session();
        if (pFace == nullptr || GameAssets::find(pPath) != GameAssets::findGame(pPath)) {
            return;
        }
        if (!pFont->DrawFrom(*pFace)) {
            nebula_log("[font] %s keeps its own letters: too few of them to fit the outlines by\n", pPath);
        }
    }
}  // namespace

GameSystemFontHolder::GameSystemFontHolder() : mEmbeddedFontFolder(), mEmbeddedMessageFont(), mMessageFont(), mPictureFont(), mMenuFont(), mNumberFont(), mCinemaFont(), mMiiFont() {
}

Ui::Font* GameSystemFontHolder::getMiiFont() const {
    return mMiiFont;
}

Ui::Font* GameSystemFontHolder::getMessageFont() const {
    if (mEmbeddedMessageFont != nullptr) {
        return mEmbeddedMessageFont;
    }

    return mMessageFont;
}

void GameSystemFontHolder::createFontFromEmbeddedData() {
    AssetFolder* pArchive = MR::getArchive("ErrorMessageArchive");
    NebulaArena* pArena = MR::getArchiveArena("ErrorMessageArchive");

    // The Korean release keeps the font in the language's own folder of the archive, the others beside its layouts.
    char embeddedFontPath[64];
    nebula_snprintf(embeddedFontPath, sizeof(embeddedFontPath), "/%s/LayoutData/EmbeddedFont", MR::getCurrentLanguagePrefix());
    if (pArchive->findFolder(embeddedFontPath) < 0) {
        nebula_snprintf(embeddedFontPath, sizeof(embeddedFontPath), "/LayoutData/EmbeddedFont");
    }

    mEmbeddedFontFolder = pArchive->getSubFolder(embeddedFontPath, pArena);
    mEmbeddedMessageFont = new (pArena, 4) Ui::ResFont();
    mEmbeddedMessageFont->SetResource(mEmbeddedFontFolder->getResource("MessageFont26.brfnt"));
    char wholePath[128];
    nebula_snprintf(wholePath, sizeof(wholePath), "/NebulaData/ErrorMessageArchive%s/MessageFont26.brfnt", embeddedFontPath);
    drawFromOutlines(mEmbeddedMessageFont, wholePath);
}

namespace {
    inline Ui::ResFont* createFont(AssetFolder* pArchive, const char* pName) {
        Ui::ResFont* pFont = new Ui::ResFont();
        pFont->SetResource(pArchive->getResource(pName));
        return pFont;
    }
};  // namespace

void GameSystemFontHolder::createFontFromFile() {
    AssetFolder* pArchive = MR::getArchive("/LayoutData/Font");

    mMessageFont = createFont(pArchive, "/MessageFont26.brfnt");

    mPictureFont = createFont(pArchive, "/PictureFont.brfnt");

    mMenuFont = createFont(pArchive, "/MenuFont64.brfnt");

    mNumberFont = createFont(pArchive, "/NumberFont.brfnt");

    mCinemaFont = createFont(pArchive, "/CinemaFont26.brfnt");

    mMessageFont->SetAlternateChar('?');
    mPictureFont->SetAlternateChar('?');
    mMenuFont->SetAlternateChar('?');
    mNumberFont->SetAlternateChar('?');
    mCinemaFont->SetAlternateChar('?');

    drawFromOutlines(mMessageFont, "/LayoutData/Font/MessageFont26.brfnt");
    drawFromOutlines(mMenuFont, "/LayoutData/Font/MenuFont64.brfnt");
    drawFromOutlines(mNumberFont, "/LayoutData/Font/NumberFont.brfnt");
    drawFromOutlines(mCinemaFont, "/LayoutData/Font/CinemaFont26.brfnt");

    // The Korean release's font for Mii names, whose letters its message font has not all of.
    if (GameAssets::find("/LayoutData/MiiFont/MiiFont26.brfnt") >= 0) {
        mMiiFont = createFont(MR::getArchive("/LayoutData/MiiFont"), "/MiiFont26.brfnt");
        mMiiFont->SetAlternateChar('?');
        drawFromOutlines(mMiiFont, "/LayoutData/MiiFont/MiiFont26.brfnt");
    }

    if (mEmbeddedMessageFont != nullptr) {
        mEmbeddedMessageFont->RemoveResource();

        delete mEmbeddedMessageFont;
        delete mEmbeddedFontFolder;

        mEmbeddedMessageFont = nullptr;
    }
}
