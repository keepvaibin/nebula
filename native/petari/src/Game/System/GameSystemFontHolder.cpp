#include "Game/System/GameSystemFontHolder.hpp"
#include "Game/System/Language.hpp"
#include "Game/Util/FileUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/AssetFolder.hpp"
#include "Game/System/GameAssets.hpp"
#include <nebula_format.h>
#include <Game/Ui/ResFont.hpp>

// Every font here is the disc's own (or a mod's file in its place): the game's text and Nebula's own text draw with the
// letters the disc's fonts have, cooked to distance sheets by the store.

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
    if (!MR::isFileExist("ErrorMessageArchive", false)) {
        return;
    }
    AssetFolder* pArchive = MR::getArchive("ErrorMessageArchive");
    NebulaArena* pArena = MR::getArchiveArena("ErrorMessageArchive");
    if (pArchive == nullptr || pArena == nullptr) {
        return;
    }

    // The Korean release keeps the font in the language's own folder of the archive, the others beside its layouts.
    char embeddedFontPath[64];
    nebula_snprintf(embeddedFontPath, sizeof(embeddedFontPath), "/%s/LayoutData/EmbeddedFont", MR::getCurrentLanguagePrefix());
    if (pArchive->findFolder(embeddedFontPath) < 0) {
        nebula_snprintf(embeddedFontPath, sizeof(embeddedFontPath), "/LayoutData/EmbeddedFont");
    }
    if (pArchive->findFolder(embeddedFontPath) < 0) {
        return;
    }

    mEmbeddedFontFolder = pArchive->getSubFolder(embeddedFontPath, pArena);
    void* const pRes = mEmbeddedFontFolder != nullptr ? mEmbeddedFontFolder->getResource("MessageFont26.brfnt") : nullptr;
    if (pRes == nullptr) {
        return;
    }
    mEmbeddedMessageFont = new (pArena, 4) Ui::ResFont();
    mEmbeddedMessageFont->SetResource(pRes);
}

namespace {
    inline Ui::ResFont* createFont(AssetFolder* pArchive, const char* pName) {
        void* const pRes = pArchive != nullptr ? pArchive->getResource(pName) : nullptr;
        if (pRes == nullptr) {
            return nullptr;
        }
        Ui::ResFont* pFont = new Ui::ResFont();
        pFont->SetResource(pRes);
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

    if (mMessageFont != nullptr) {
        mMessageFont->SetAlternateChar('?');
    }
    if (mPictureFont != nullptr) {
        mPictureFont->SetAlternateChar('?');
    }
    if (mMenuFont != nullptr) {
        mMenuFont->SetAlternateChar('?');
    }
    if (mNumberFont != nullptr) {
        mNumberFont->SetAlternateChar('?');
    }
    if (mCinemaFont != nullptr) {
        mCinemaFont->SetAlternateChar('?');
    }

    // The Korean release's font for Mii names, whose letters its message font has not all of.
    if (GameAssets::find("/LayoutData/MiiFont/MiiFont26.brfnt") >= 0) {
        mMiiFont = createFont(MR::getArchive("/LayoutData/MiiFont"), "/MiiFont26.brfnt");
        if (mMiiFont != nullptr) {
            mMiiFont->SetAlternateChar('?');
        }
    }

    if (mEmbeddedMessageFont != nullptr) {
        mEmbeddedMessageFont->RemoveResource();

        delete mEmbeddedMessageFont;
        delete mEmbeddedFontFolder;

        mEmbeddedMessageFont = nullptr;
    }
}
