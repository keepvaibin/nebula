#include "Game/Screen/NebulaAchievementToast.hpp"
#include <nebula_module.h>

#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/GameSceneLayoutHolder.hpp"
#include "Game/Screen/CoinCounter.hpp"
#include "Game/Screen/CounterLayoutController.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaPaneKit.hpp"
#include "Game/Screen/NebulaSettingsMenu.hpp"
#include "Game/Screen/NebulaUi.hpp"
#include "Game/Screen/StarPieceCounter.hpp"
#include "Game/System/Arenas.hpp"
#include "Game/System/LayoutHolder.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaAchievements.hpp"
#include "Game/System/NebulaText.hpp"
#include "Game/Util/DemoUtil.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/ObjUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/Util/SystemUtil.hpp"
#include "Game/Util/MessageTag.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include "Game/Util/TextString.hpp"
#include <cstring>
#include <Game/Ui/Layout.hpp>
#include <Game/Ui/Material.hpp>
#include <Game/Ui/Pane.hpp>
#include <Game/Ui/Picture.hpp>
#include <Game/Ui/TextBox.hpp>
#include <Game/Ui/Window.hpp>
#include <Game/Ui/Font.hpp>
#include "Game/System/LumaCore.hpp"
#include <nebula_format.h>
#include <nebula_game_api.h>

namespace {
    enum {
        StepIdle,
        StepRise,
        StepHold,
        StepFall,
    };

    // In the canvas's units (the screen's height is 456 at every resolution): the window's padding, the gap between
    // icon and text, the icon's height, the space between the title line and the name, the longest the text may run
    // before it narrows, the window's scale, and its distance from the screen's right and bottom edges (the same on
    // screen for both).
    const f32 cPadding = 16.0f;
    const f32 cGap = 14.0f;
    const f32 cIconSize = 60.0f;
    const f32 cLineSpace = 8.0f;
    const f32 cTextMax = 440.0f;
    const f32 cScale = 0.65f;
    const f32 cMargin = 8.0f;

    const s32 cRiseFrames = 24;
    const s32 cIconDelay = 8;   // the icon pops in once the window is mostly up
    const s32 cIconFrames = 16;
    const s32 cFallFrames = 16;
    const s32 cHoldFrames = 270;
    const s32 cHoldFramesQueued = 180;  // when another one waits

    // The game's size and colour tags as records: the size is the tag (0: three quarters, 1: the box's size), the colour
    // the system group's tag 0 with the colour in its parameter's high byte (the game's text colours: 0 white, 4 gold).
    void addSizeAndColor(TextRunBuffer& rText, u16 size, u8 color) {
        rText.addTag(MessageTagGroup_FontSize, size, nullptr, 0);
        const u16 param = static_cast< u16 >(color << 8);
        rText.addTag(MessageTagGroup_System, 0, &param, 1);
    }

    Ui::TextBox* asTextBox(Ui::Pane* pPane) {
        return Ui::PaneCast< Ui::TextBox >(pPane);
    }

    // A text pane's boxes (its shadow and its text) at the top-left of their pane; the text's drawn size.
    void fitText(Ui::Pane* pParent, f32 fontSize, f32 lineSpace, f32* pWidth, f32* pHeight) {
        *pWidth = 0.0f;
        *pHeight = 0.0f;
        // The Japanese boxes (InformationWindow's "JpJa" ones) sit by their top centre, 251 to the right; the others by
        // their top-left. Every language's at the top-left, the shadow kept at its offset from the text.
        Vec3f textAt(0.0f, 0.0f, 0.0f);
        for (Ui::Pane* pChild : pParent->GetChildList()) {
            if (asTextBox(pChild) != nullptr && MR::isEqualStringPrefix(pChild->mName, "Inf")) {
                textAt = pChild->mTranslate;
            }
        }
        for (Ui::Pane* pChild : pParent->GetChildList()) {
            if (asTextBox(pChild) != nullptr) {
                pChild->mBasePosition = 0;
                pChild->mTranslate.x -= textAt.x;
                pChild->mTranslate.y -= textAt.y;
            }
        }
        for (Ui::Pane* pChild : pParent->GetChildList()) {
            Ui::TextBox* pText = asTextBox(pChild);
            if (pText == nullptr || !pText->IsVisible()) {
                continue;
            }
            if (fontSize > 0.0f) {
                // A picture-font glyph is scaled by the box's own font (the message font, 27 wide for 33 high): its
                // width follows that font's proportions so the picture keeps its own.
                const Ui::Font* pFont = pText->mpFont;
                const f32 aspect = pFont != nullptr && pFont->GetHeight() > 0 ? static_cast< f32 >(pFont->GetWidth()) / pFont->GetHeight() : 1.0f;
                pText->SetFontSize(Ui::Size(fontSize * aspect, fontSize));
            }
            pText->SetTextPositionH(0);
            pText->SetTextPositionV(0);
            pText->mLineSpace = lineSpace;
            // Measured in a wide box: the game's text boxes break lines at their width (the last name's).
            pText->mSize = Ui::Size(2000.0f, 400.0f);
            const Ui::Rect rect = pText->GetTextDrawRect();
            const f32 width = rect.right - rect.left;
            const f32 height = rect.bottom - rect.top;
            *pWidth = width > *pWidth ? width : *pWidth;
            *pHeight = height > *pHeight ? height : *pHeight;
        }
        for (Ui::Pane* pChild : pParent->GetChildList()) {
            if (asTextBox(pChild) != nullptr) {
                pChild->mSize.width = *pWidth + 4.0f;
                pChild->mSize.height = *pHeight + 4.0f;
            }
        }
    }

    f32 clamp01(f32 t) {
        return t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    }

    // Eases out past 1 and settles back (overshoot `s`: 1.70158 is about 10%).
    f32 easeOutBack(f32 t, f32 s) {
        const f32 u = t - 1.0f;
        return 1.0f + u * u * ((s + 1.0f) * u + s);
    }

    f32 easeInCubic(f32 t) {
        return t * t * t;
    }

    // What a card is made of: the game's information window, whose centred window holds its text and an icon's pane made
    // here with the upper window's text pane in it. mToast null: the layout lacks one (a mod's file).
    struct Parts {
        Ui::Pane* mToast;
        Ui::Pane* mWindow;
        Ui::Pane* mText;
        Ui::Pane* mGlyph;
        Ui::Pane* mIcon;
    };

    Parts makeParts(LayoutActor* pActor, const char* pLayoutName) {
        pActor->initLayoutManager("InformationWindow", 2);

        // Its own name for the canvas rules (LayoutAspect): the window follows the right and bottom edges.
        LayoutManager* pManager = pActor->getLayoutManager();
        const u32 size = strlen(pLayoutName) + 1;
        delete[] pManager->mLayoutName;
        pManager->mLayoutName = new char[size];
        memcpy(pManager->mLayoutName, pLayoutName, size);

        Parts parts = {MR::getPane(pActor, "InfoWindowCenter"), MR::getPane(pActor, "InfoWinC"), MR::getPane(pActor, "ConfirmC"),
                       MR::getPane(pActor, "ConfirmU"), nullptr};
        if (parts.mToast == nullptr || parts.mWindow == nullptr || parts.mText == nullptr || parts.mGlyph == nullptr ||
            parts.mGlyph->mpParent == nullptr) {
            parts.mToast = nullptr;
            return parts;
        }
        parts.mIcon = parts.mToast->GetLayout()->NewPane< Ui::Pane >();
        parts.mIcon->SetName("NebulaIcon");
        parts.mGlyph->mpParent->RemoveChild(parts.mGlyph);
        parts.mIcon->AppendChild(parts.mGlyph);
        parts.mToast->AppendChild(parts.mIcon);
        // (The Japanese text boxes are already gone, or stand in for the others in Japanese: LayoutManager.)
        if (Ui::Pane* pUpper = MR::getPane(pActor, "InfoWindowUp")) {
            pUpper->SetVisible(false);
        }
        parts.mToast->SetInfluencedAlpha(true);
        parts.mIcon->SetInfluencedAlpha(true);
        parts.mToast->SetVisible(false);

        // Over the HUD's corner the window reads as solid: its colour's alpha, 200 of 255 in the game's information
        // window, 235 here (its content and frame).
        if (Ui::Window* pWindow = Ui::PaneCast< Ui::Window >(parts.mWindow)) {
            Ui::Material* pMaterials[1 + 4] = {pWindow->GetContentMaterial()};
            u32 materialNum = 1;
            for (u32 i = 0; i < pWindow->mFrameNum && materialNum < 5; i++) {
                pMaterials[materialNum++] = pWindow->GetFrameMaterial(i);
            }
            for (u32 i = 0; i < materialNum; i++) {
                if (pMaterials[i] != nullptr) {
                    Ui::StageColor color = pMaterials[i]->GetStageColor(1);
                    color.a = 235.0f / 255.0f;
                    pMaterials[i]->SetStageColor(1, color);
                }
            }
        }
        return parts;
    }

    // The window round the icon and the text beside it, each centred on its height, and its size.
    void fitWindow(const Parts& rParts, f32 iconWidth, f32 iconHeight, f32 textWidth, f32 textHeight, f32* pWidth, f32* pHeight) {
        const f32 iconBox = iconWidth > cIconSize ? iconWidth : cIconSize;
        const f32 content = textHeight > iconHeight ? textHeight : iconHeight;
        *pWidth = cPadding + iconBox + cGap + textWidth + cPadding;
        *pHeight = cPadding + content + cPadding;
        rParts.mWindow->mSize = Ui::Size(*pWidth, *pHeight);
        rParts.mWindow->mTranslate = Vec3f(0.0f, 0.0f, 0.0f);
        rParts.mIcon->mTranslate = Vec3f(-*pWidth * 0.5f + cPadding + iconBox * 0.5f, 0.0f, 0.0f);
        rParts.mText->mTranslate = Vec3f(-*pWidth * 0.5f + cPadding + iconBox + cGap, textHeight * 0.5f, 0.0f);
        rParts.mToast->mScale = Vec2f(cScale, cScale);
    }
};  // namespace

NebulaAchievementToast::NebulaAchievementToast()
    : LayoutActor("NebulaAchievementToast", true), mToast(nullptr), mWindow(nullptr), mText(nullptr), mGlyph(nullptr), mIcon(nullptr),
      mPicture(nullptr), mTextures(nullptr), mStep(StepIdle), mFrame(0), mHoldFrames(cHoldFrames), mWidth(0.0f), mHeight(0.0f) {
    lumacore::setClass(this, lumacore::kClassId< NebulaAchievementToast >);
}

void NebulaAchievementToast::init(const TableIter& /*rIter*/) {
    // The icon's pane holds the glyph's text pane and a picture (for a texture).
    const Parts parts = makeParts(this, "NebulaAchievementToast");
    mToast = parts.mToast;
    mWindow = parts.mWindow;
    mText = parts.mText;
    mGlyph = parts.mGlyph;
    mIcon = parts.mIcon;
    if (mToast == nullptr) {
        return;
    }

    loadTextures();
    LayoutActor::appear();
}

// The icons' textures, from the game's own files, once per scene: a texture missing from a mod's files leaves its icon
// as a glyph.
void NebulaAchievementToast::loadTextures() {
    const s32 count = NebulaAchievements::getIconTextureNum();
    mTextures = new Ui::TexMap*[count];
    for (s32 i = 0; i < count; i++) {
        mTextures[i] = nullptr;
        const NebulaAchievementIcon* pIcon = NebulaAchievements::getIconTexture(i);
        if (pIcon->mLayoutArchive) {
            LayoutHolder* pHolder = MR::createAndAddLayoutHolder(pIcon->mArchive);
            u32 bytes = 0;
            void* pTpl = pHolder != nullptr ? pHolder->GetResource('timg', pIcon->mTexture, &bytes) : nullptr;
            if (const void* pChecked = pTpl != nullptr ? Ui::TexMap::CheckFile(pTpl, bytes, pIcon->mTexture) : nullptr) {
                mTextures[i] = new Ui::TexMap();
                mTextures[i]->ReplaceImage(pChecked, 0);
            }
        } else if (MR::isExistResourceInArc(pIcon->mArchive, pIcon->mTexture)) {
            mTextures[i] = MR::createLytTexMap(pIcon->mArchive, pIcon->mTexture);
        }
        if (mTextures[i] == nullptr) {
            nebula_log("NebulaAchievementToast: no %s in %s\n", pIcon->mTexture, pIcon->mArchive);
        }
    }
    // No icon textures at all: no picture (the first slot does not exist).
    if (count > 0 && mTextures[0] != nullptr) {
        mPicture = mIcon->GetLayout()->NewPane< Ui::Picture >(*mTextures[0]);
    }
    if (mPicture != nullptr) {
        mPicture->SetName("NebulaIconPic");
        for (u32 i = 0; i < 4; i++) {
            mPicture->SetVtxColor(i, Color8(0xFFFFFFFFu));
        }
        mPicture->SetInfluencedAlpha(true);
        mPicture->SetVisible(false);
        mIcon->AppendChild(mPicture);
    }
}

void NebulaAchievementToast::update() {
    movement();
    calcAnim();
}

void NebulaAchievementToast::drawOnTop() const {
    if (mToast != nullptr && mStep != StepIdle) {
        draw();
    }
}

void NebulaAchievementToast::control() {
    if (mToast == nullptr) {
        return;
    }

    switch (mStep) {
    case StepIdle: {
        // At once, whatever the scene is doing: over cutscenes and their bars, menus and wipes.
        const NebulaAchievementIcon* pIcon = nullptr;
        const char16_t* pName = NebulaAchievements::getWaiting(&pIcon);
        if (pName != nullptr) {
            start(pName, pIcon);
        }
        break;
    }
    case StepRise: {
        mFrame++;
        const f32 t = clamp01(static_cast< f32 >(mFrame) / cRiseFrames);
        const f32 icon = clamp01(static_cast< f32 >(mFrame - cIconDelay) / cIconFrames);
        place(easeOutBack(t, 1.2f), t * 3.0f, mFrame > cIconDelay ? easeOutBack(icon, 2.6f) : 0.0f);
        if (mFrame >= cRiseFrames + cIconFrames) {
            // Up and settled: it counts as shown even if the scene ends now.
            NebulaAchievements::popWaiting();
            mHoldFrames = NebulaAchievements::isMoreWaiting() ? cHoldFramesQueued : cHoldFrames;
            mStep = StepHold;
            mFrame = 0;
        }
        break;
    }
    case StepHold:
        if (++mFrame >= mHoldFrames) {
            mStep = StepFall;
            mFrame = 0;
        }
        break;
    case StepFall: {
        mFrame++;
        const f32 t = clamp01(static_cast< f32 >(mFrame) / cFallFrames);
        place(1.0f - easeInCubic(t), (1.0f - t) * 2.5f, 1.0f);
        if (mFrame >= cFallFrames) {
            mToast->SetVisible(false);
            mStep = StepIdle;
            mFrame = 0;
        }
        break;
    }
    }
}

// The icon as a glyph of the picture font, or a picture of its texture; its drawn size.
void NebulaAchievementToast::setIcon(const NebulaAchievementIcon* pIcon, f32* pWidth, f32* pHeight) {
    const s32 texture = pIcon != nullptr && pIcon->mGlyph == 0 ? NebulaAchievements::findIconTexture(pIcon) : -1;
    if (texture >= 0 && mTextures[texture] != nullptr && mPicture != nullptr) {
        mPicture->GetMaterial()->SetTexture(0, *mTextures[texture]);
        Vec2f(*pCoords)[4] = mPicture->mTexCoordAry.mData;
        if (pCoords != nullptr && mPicture->mTexCoordAry.mNum > 0) {
            pCoords[0][0] = Vec2f(pIcon->mU0, pIcon->mV0);
            pCoords[0][1] = Vec2f(pIcon->mU1, pIcon->mV0);
            pCoords[0][2] = Vec2f(pIcon->mU0, pIcon->mV1);
            pCoords[0][3] = Vec2f(pIcon->mU1, pIcon->mV1);
        }
        // A texture with room around its picture (the faces) is drawn larger so every icon looks the same size.
        const f32 fill = pIcon->mFill > 0.0f ? pIcon->mFill : 1.0f;
        *pHeight = cIconSize * fill;
        *pWidth = cIconSize * fill * pIcon->mWidth / pIcon->mHeight;
        mPicture->mSize = Ui::Size(*pWidth, *pHeight);
        mPicture->mTranslate = Vec3f(0.0f, 0.0f, 0.0f);
        mPicture->SetVisible(true);
        mGlyph->SetVisible(false);
        return;
    }

    // A glyph (or a texture that is missing: the Power Star): the picture font's tag, its number the code less '0'.
    const s32 code = pIcon != nullptr && pIcon->mGlyph != 0 ? pIcon->mGlyph : '7';
    TextRunBuffer picture;
    picture.addTag(MessageTagGroup_Picture, static_cast< u16 >(code - '0'), nullptr, 0);
    MR::setTextBoxMessageRecursive(this, "ConfirmU", picture.view());
    fitText(mGlyph, cIconSize, 0.0f, pWidth, pHeight);
    mGlyph->mTranslate = Vec3f(-*pWidth * 0.5f, *pHeight * 0.5f, 0.0f);
    mGlyph->SetVisible(true);
    if (mPicture != nullptr) {
        mPicture->SetVisible(false);
    }
}

void NebulaAchievementToast::makeText(TextRunBuffer* pText, const TextRuns& rHeading, const TextRuns& rName) {
    pText->clear();
    addSizeAndColor(*pText, 0, 4);
    pText->addRuns(rHeading);
    pText->addCode(u'\n');
    addSizeAndColor(*pText, 1, 0);
    pText->addRuns(rName);
}

void NebulaAchievementToast::start(const char16_t* pName, const NebulaAchievementIcon* pIcon) {
    MR::Text16 headingText;
    NebulaUi::getText(headingText, "AchievementGet");
    TextRunBuffer heading;
    heading.addUnits(headingText.c_str());
    TextRunBuffer name;
    name.addUnits(pName);
    TextRunBuffer text;
    makeText(&text, heading.view(), name.view());
    MR::setTextBoxMessageRecursive(this, "ConfirmC", text.view());

    f32 textWidth, textHeight, iconWidth, iconHeight;
    setIcon(pIcon, &iconWidth, &iconHeight);
    fitText(mText, 0.0f, cLineSpace, &textWidth, &textHeight);

    // A long name (some languages) narrows the text to `cTextMax`, keeping the window's height.
    const f32 textScale = textWidth > cTextMax ? cTextMax / textWidth : 1.0f;
    mText->mScale = Vec2f(textScale, 1.0f);
    textWidth *= textScale;

    fitWindow(Parts{mToast, mWindow, mText, mGlyph, mIcon}, iconWidth, iconHeight, textWidth, textHeight, &mWidth, &mHeight);

    mStep = StepRise;
    mFrame = 0;
    place(0.0f, 0.0f, 0.0f);
    mToast->SetVisible(true);
    if (!NebulaAchievements::isWaitingSilent()) {
        MR::startSystemSE("SE_SY_LETTER_APPEAR");
    }
}

// `rise` 0: just below the screen's bottom edge; 1: `cMargin` above it, as far in from the right edge. The canvas
// rules move the branch to the real edges at any aspect ratio. The window is placed in the root's units, the layout's
// authored ones; a pane that adjusts its location (this window, as the HUD's) is square, so its width and its
// horizontal margin, which are square, count three quarters as much there.
void NebulaAchievementToast::place(f32 rise, f32 alpha, f32 iconScale) {
    Ui::Pane* pRoot = getLayoutManager()->mLayout->mpRootPane;
    const f32 adjust = mToast->IsLocationAdjust() ? Ui::cSquareToAuthored : 1.0f;
    const f32 width = mWidth * cScale * adjust;
    const f32 height = mHeight * cScale;
    const f32 bottom = -pRoot->mSize.height * 0.5f;
    mToast->mTranslate.x = pRoot->mSize.width * 0.5f - cMargin * adjust - width * 0.5f;
    mToast->mTranslate.y = bottom - height * 0.5f + rise * (height + cMargin);
    mToast->SetAlpha(clamp01(alpha));
    mIcon->mScale = Vec2f(iconScale, iconScale);
}

f32 NebulaAchievementToast::getTop() const {
    if (mToast == nullptr || mStep == StepIdle) {
        return 0.0f;
    }
    const f32 top = mToast->mTranslate.y + mHeight * cScale * 0.5f + getLayoutManager()->mLayout->mpRootPane->mSize.height * 0.5f;
    return top > 0.0f ? top : 0.0f;
}

namespace {
    // The screenshot's card, in its own units before its scale: its lines' text sizes (the heading, the file's name and what a
    // click does), the longest a line runs before its text gets smaller, the space round it all, between its lines and between
    // the camera and them. Its widest form ends right of the pause menu's and the HOME Menu's buttons at every shape.
    const f32 cLineSizes[NebulaScreenshotToast::cLinesMost] = {28.0f, 22.0f, 17.0f};
    const f32 cLineMost = 224.0f;
    const f32 cEdge = 20.0f;
    const f32 cLineGap = 12.0f;
    const f32 cBeside = 14.0f;
    // The window's file is this much wider than what is seen of it on each side, on the canvas: the two cards are `cMargin`
    // and two of these apart, and the card is as far from all else it stands on.
    const f32 cRim = 2.9f;
    // The counters' pictures end this far over the coin and the Star Bit in them.
    const f32 cCounterAir = 3.3f;
    const u32 cHintColor = 0xB9CCF2FFu;
    // The camera's ink in its 60 x 60 (drawCamera), without its shadow.
    const f32 cCameraLeft = 2.0f;
    const f32 cCameraRight = 58.0f;
    const f32 cCameraTop = 5.5f;
    const f32 cCameraFoot = 52.5f;

    // The camera, in shapes (Ui::IconInk), as wide as the achievements' icons are tall: a white body with a blue band, its
    // finder and button on top, a flash, and the lens with the light on it.
    void drawCamera(Ui::IconInk& rInk) {
        const auto colour = [](u32 word) {
            return Ui::IconColour{static_cast< f32 >(word >> 24) / 255.0f, static_cast< f32 >(word >> 16 & 0xFF) / 255.0f,
                                  static_cast< f32 >(word >> 8 & 0xFF) / 255.0f, static_cast< f32 >(word & 0xFF) / 255.0f};
        };
        struct Shape {
            f32 mX, mY, mHalfWidth, mHalfHeight, mRadius;
            f32 mRing;  // its dark line, inside its edge
            f32 mSoft;
            u32 mTop, mFoot;
        };
        static const Shape cShapes[] = {
            {30.0f, 34.0f, 28.0f, 21.0f, 9.0f, 0.0f, 5.0f, 0x00000070u, 0x00000070u},      // the shadow
            {30.0f, 14.5f, 11.5f, 9.0f, 4.5f, 1.8f, 0.0f, 0xF4F7FCFFu, 0xC3CEE0FFu},       // the finder
            {47.5f, 13.5f, 5.2f, 5.0f, 2.4f, 1.5f, 0.0f, 0xFF6A5AFFu, 0xD02A22FFu},        // the button
            {30.0f, 33.0f, 28.0f, 19.5f, 8.0f, 1.8f, 0.0f, 0xFFFFFFFFu, 0xB9C6DBFFu},      // the body
            {30.0f, 33.0f, 26.2f, 17.7f, 6.4f, 0.0f, 0.0f, 0x4FA8F5FFu, 0x2C74D8FFu},      // its band, cut below
            {11.5f, 21.5f, 4.2f, 2.4f, 1.4f, 0.9f, 0.0f, 0xFFF6C8FFu, 0xFFD75AFFu},        // the flash
            {30.0f, 33.5f, 16.0f, 16.0f, 16.0f, 1.8f, 0.0f, 0xFFFFFFFFu, 0xA9B7CFFFu},     // the lens's rim
            {30.0f, 33.5f, 11.4f, 11.4f, 11.4f, 1.3f, 0.0f, 0x0E1A3AFFu, 0x2F8CF0FFu},     // its glass
            {30.0f, 33.5f, 5.6f, 5.6f, 5.6f, 0.0f, 0.0f, 0x081026FFu, 0x123A7AFFu},        // and how deep that is
            {25.6f, 28.6f, 3.3f, 3.3f, 3.3f, 0.0f, 0.7f, 0xFFFFFFF0u, 0xFFFFFFB0u},        // the light on it
            {34.8f, 38.8f, 1.5f, 1.5f, 1.5f, 0.0f, 0.7f, 0xFFFFFFB0u, 0xFFFFFFB0u},
        };
        const s32 cBand = 4;
        for (s32 i = 0; i < static_cast< s32 >(sizeof(cShapes) / sizeof(cShapes[0])); i++) {
            const Shape& rShape = cShapes[i];
            Ui::IconInk::Layer layer =
                Ui::IconInk::box(rShape.mX, rShape.mY, rShape.mHalfWidth, rShape.mHalfHeight, rShape.mRadius, colour(0x16233FFFu));
            layer.ring = rShape.mRing;
            layer.soft = rShape.mSoft;
            layer.top = colour(rShape.mTop);
            layer.bottom = colour(rShape.mFoot);
            if (i == cBand) {
                layer.clip[1] = 27.0f;
                layer.clip[3] = 44.0f;
            }
            rInk.add(layer);
        }
    }

    // The camera as a glyph, made once: its rows stay where the renderer reads them. (File scope, zero at start: the module
    // has no run-time initialisation.)
    struct Camera {
        f32 mRows[Ui::IconInk::cMaxRows][4];
        Ui::Icon mIcon;
        Ui::Glyph mGlyph;
        bool mMade;
    };
    Camera sCamera;

    const Ui::Glyph* cameraGlyph() {
        if (!sCamera.mMade) {
            Ui::IconInk ink(cIconSize, cIconSize);
            drawCamera(ink);
            sCamera.mIcon = ink.icon();
            memcpy(sCamera.mRows, ink.icon().pRows, sCamera.mIcon.rowNum * sizeof(sCamera.mRows[0]));
            sCamera.mIcon.pRows = sCamera.mRows;
            sCamera.mGlyph.pIcon = &sCamera.mIcon;
            sCamera.mMade = true;
        }
        return &sCamera.mGlyph;
    }

    // One line of the card: the game's information window's text and its shadow, copied, so that each line stands where its
    // letters put it.
    struct Line {
        Ui::TextBox* mBoxes[2];  // its shadow (null: the window's file has none) and its text
        Vec3f mDrop;     // the shadow's place from the text, for the size the window has it at
        f32 mAuthored;   // that size
        f32 mSpace;      // and its space between two letters
        f32 mCapital;    // its band's height as set (readBand)
        f32 mWidth;      // its ink with the shadow's
        f32 mLeft;       // its ink from the box's left
        f32 mTop;        // its band's top from the box's
    };

    // How high and how low a line's letters reach in the font's cells, the same for every line of its script: a capital's top
    // and foot, or a full Japanese, Chinese or Korean character's, which is taller.
    bool readBand(const Ui::Font* pFont, const char16_t* pWords, f32* pTop, f32* pFoot) {
        char16_t model = u'H';
        for (const char16_t* p = pWords; *p != 0; p++) {
            if (*p >= 0xAC00 && *p < 0xD7A4) {
                model = 0xD55C;
            } else if (*p >= 0x3040 && *p < 0xA000) {
                model = 0x4FDD;
            }
        }
        f32 left, right;
        return NebulaUi::glyphInkBox(pFont, model, &left, pTop, &right, pFoot) || NebulaUi::glyphInkBox(pFont, u'H', &left, pTop, &right, pFoot);
    }

    // Where a line's ink is in its box: across by its first and last letters, down by its script's band (readBand), one
    // measure for every text, so that no letter with a tail or a mark moves the card's lines.
    void measureLine(Line& rLine, const char16_t* pWords, f32 size) {
        const f32 scale = size / rLine.mAuthored;
        for (Ui::TextBox* pBox : rLine.mBoxes) {
            if (pBox == nullptr) {
                continue;
            }
            pBox->SetFontSize(Ui::Size(size * NebulaUi::cFontAspect, size));
            pBox->mCharSpace = rLine.mSpace * scale;
            pBox->mBasePosition = 0;
            pBox->SetTextPositionH(0);
            pBox->SetTextPositionV(0);
            pBox->mSize = Ui::Size(2000.0f, 400.0f);
        }
        const Ui::Rect rect = rLine.mBoxes[1]->GetTextDrawRect();
        const Ui::Font* const pFont = rLine.mBoxes[1]->mpFont;
        const f32 across = pFont != nullptr && pFont->GetWidth() > 0 ? rLine.mBoxes[1]->mFontSize.width / pFont->GetWidth() : 0.0f;
        const f32 down = pFont != nullptr && pFont->GetHeight() > 0 ? rLine.mBoxes[1]->mFontSize.height / pFont->GetHeight() : 0.0f;
        rLine.mTop = rect.top + size * NebulaUi::cCapTop;
        rLine.mCapital = size * NebulaUi::cCapHeight;
        f32 before = 0.0f;
        f32 after = 0.0f;
        f32 left, top, right, foot;
        if (pFont != nullptr && readBand(pFont, pWords, &top, &foot)) {
            rLine.mTop = rect.top + (pFont->GetAscent() - pFont->GetBaselinePos() + top) * down;
            rLine.mCapital = (foot - top) * down;
            bool first = true;
            Ui::CharStrmReader reader(&Ui::CharStrmReader::ReadNextCharUTF16);
            reader.Set(pWords);
            for (Ui::CharCode code = reader.Next(); code != 0; code = reader.Next()) {
                if (!NebulaUi::glyphInkBox(pFont, code, &left, &top, &right, &foot)) {
                    continue;
                }
                const Ui::GlyphWidths widths = pFont->GetCharWidths(code);
                if (first) {
                    before = (widths.left + left) * across;
                    first = false;
                }
                after = (widths.charWidth - widths.left - right) * across;
            }
        }
        const f32 drop = rLine.mBoxes[0] != nullptr && rLine.mDrop.x > 0.0f ? rLine.mDrop.x * scale : 0.0f;
        rLine.mLeft = rect.left + before;
        rLine.mWidth = rect.right - rect.left - before - after + drop;
    }

    // A line's ink put to begin at (x, y), its capitals' top.
    void placeLine(const Line& rLine, f32 x, f32 y) {
        const Vec3f at(x - rLine.mLeft, y + rLine.mTop, 0.0f);
        rLine.mBoxes[1]->mTranslate = at;
        if (rLine.mBoxes[0] != nullptr) {
            const f32 scale = rLine.mBoxes[1]->mFontSize.height / rLine.mAuthored;
            rLine.mBoxes[0]->mTranslate = Vec3f(at.x + rLine.mDrop.x * scale, at.y + rLine.mDrop.y * scale, 0.0f);
        }
    }

    // What stands in the corner (NebulaScreenshotToast::addStanding), room for more than the game shows at once.
    const s32 cStandingMost = 24;
    NebulaScreenshotToast::Box sStanding[cStandingMost];
    s32 sStandingNum;

    void addBox(NebulaScreenshotToast::Box* pBoxes, s32* pNum, const NebulaScreenshotToast::Box& rBox) {
        if (*pNum < cStandingMost && rBox.mRight > rBox.mLeft && rBox.mTop > rBox.mBottom) {
            pBoxes[(*pNum)++] = rBox;
        }
    }

    // A pane and what is drawn under it, joined to *pBox (its right not over its left: none yet). A text by its lines.
    void joinPane(const Ui::Pane* pPane, bool alone, f32 canvasHeight, NebulaScreenshotToast::Box* pBox) {
        if (!alone && !pPane->IsVisible()) {
            return;
        }
        const bool drawn = pPane->mKind == UiPaneKind_Picture || pPane->mKind == UiPaneKind_TextBox || pPane->mKind == UiPaneKind_Window;
        if (drawn || alone) {
            Ui::Rect rect;
            if (const Ui::TextBox* const pText = Ui::PaneCast< Ui::TextBox >(pPane)) {
                rect = pText->GetTextDrawRect();
            } else {
                const Vec2f from = pPane->GetVtxPos();
                rect = Ui::Rect(from.x, from.y, from.x + pPane->GetDrawSize().width, from.y + pPane->GetDrawSize().height);
            }
            const Mtx34f& rPlace = pPane->mGlbMtx;
            const f32 left = rPlace.mMtx[0][3] + rPlace.mMtx[0][0] * rect.left;
            const f32 right = rPlace.mMtx[0][3] + rPlace.mMtx[0][0] * rect.right;
            const f32 top = rPlace.mMtx[1][3] - rPlace.mMtx[1][1] * rect.top + canvasHeight * 0.5f;
            const f32 bottom = rPlace.mMtx[1][3] - rPlace.mMtx[1][1] * rect.bottom + canvasHeight * 0.5f;
            if (pBox->mRight <= pBox->mLeft) {
                *pBox = NebulaScreenshotToast::Box{left, bottom, right, top};
            } else {
                pBox->mLeft = left < pBox->mLeft ? left : pBox->mLeft;
                pBox->mRight = right > pBox->mRight ? right : pBox->mRight;
                pBox->mBottom = bottom < pBox->mBottom ? bottom : pBox->mBottom;
                pBox->mTop = top > pBox->mTop ? top : pBox->mTop;
            }
        }
        for (const Ui::Pane* pChild : pPane->GetChildList()) {
            joinPane(pChild, false, canvasHeight, pBox);
        }
    }

    // A counter's box while it shows; its top the highest since it stands still (`rHeld`).
    template < class Counter >
    bool readCounter(const Counter* pCounter, f32 canvasHeight, f32& rHeld, NebulaScreenshotToast::Box* pBox) {
        *pBox = NebulaScreenshotToast::Box{};
        if (pCounter == nullptr || MR::isDead(pCounter) || MR::isHiddenLayout(pCounter)) {
            rHeld = 0.0f;
            return false;
        }
        joinPane(pCounter->getLayoutManager()->mLayout->mpRootPane, false, canvasHeight, pBox);
        pBox->mTop -= cCounterAir;
        rHeld = NebulaScreenshotToast::holdTop(rHeld, pBox->mTop, pCounter->isWait());
        pBox->mTop = rHeld;
        return true;
    }

    class ScreenshotCard : public LayoutActor {
    public:
        ScreenshotCard() : LayoutActor("NebulaScreenshotToast", true), mParts(), mLines(), mStep(StepIdle), mFrame(0), mTaken(0), mOpens(false),
                           mWidth(0.0f), mHeight(0.0f), mRise(0.0f), mFrom(1.0f), mLift(0.0f), mCoinTop(0.0f),
                           mStarBitTop(0.0f) {
        }

        virtual void init(const TableIter& /*rIter*/) override {
            mParts = makeParts(this, "NebulaScreenshotToast");
            if (mParts.mToast == nullptr) {
                return;
            }
            mParts.mGlyph->SetVisible(false);
            if (!makeLines()) {
                mParts.mToast = nullptr;  // (a mod's file without the window's text)
                return;
            }
            const Ui::TexMap none;
            Ui::Picture* const pCamera = mParts.mIcon->GetLayout()->NewPane< Ui::Picture >(none);
            pCamera->SetName("NebulaIconPic");
            for (u32 i = 0; i < 4; i++) {
                pCamera->SetVtxColor(i, Color8(0xFFFFFFFFu));
            }
            pCamera->SetInfluencedAlpha(true);
            pCamera->mSize = Ui::Size(cIconSize, cIconSize);
            pCamera->mTranslate = Vec3f(cIconSize * 0.5f - (cCameraLeft + cCameraRight) * 0.5f, (cCameraTop + cCameraFoot) * 0.5f - cIconSize * 0.5f, 0.0f);
            pCamera->mpGlyph = cameraGlyph();
            mParts.mIcon->AppendChild(pCamera);
            LayoutActor::appear();
        }

        void step() {
            if (mParts.mToast == nullptr) {
                return;
            }
            const NebulaHostServices* const pHost = nebula_host();
            NebulaScreenshotNotice notice;
            if (pHost->screenshot_notice == nullptr || pHost->screenshot_notice(pHost->user, &notice) == 0) {
                // None yet, or the next one is on its way: the old card goes at once, and does not come back between the two.
                hide();
                return;
            }
            if (luma::ui::hudAllHidden()) {
                mTaken = notice.id;
                hide();
                return;
            }
            if (notice.id != mTaken) {
                mTaken = notice.id;
                start(notice);
            }
            if (mStep == StepIdle) {
                return;
            }
            stand();
            if ((notice.flags & NEBULA_SCREENSHOT_OPENED) != 0 && mStep != StepFall) {
                leave();
            }
            movement();
            calcAnim();
            if (mStep == StepHold && mFrame == 0 && luma::modlog::facts()) {
                // Where it stands, for a test's click.
                f32 sides[4];
                getSides(sides);
                char json[96];
                nebula_snprintf(json, sizeof(json), "[%.4f,%.4f,%.4f,%.4f]", sides[0], sides[1], sides[2], sides[3]);
                luma::modlog::fact("screenshot.card", json);
            }
        }

        virtual void control() override {
            f32 alpha = 1.0f;
            mFrame++;
            switch (mStep) {
            case StepRise: {
                const f32 t = clamp01(static_cast< f32 >(mFrame) / cRiseFrames);
                const f32 icon = clamp01(static_cast< f32 >(mFrame - cIconDelay) / cIconFrames);
                mRise = easeOutBack(t, 1.2f);
                alpha = t * 3.0f;
                const f32 scale = mFrame > cIconDelay ? easeOutBack(icon, 2.6f) : 0.0f;
                mParts.mIcon->mScale = Vec2f(scale, scale);
                if (mFrame >= cRiseFrames + cIconFrames) {
                    mStep = StepHold;
                    mFrame = 0;
                }
                break;
            }
            case StepHold:
                if (mFrame >= cHoldFrames) {
                    leave();
                }
                break;
            case StepFall: {
                const f32 t = clamp01(static_cast< f32 >(mFrame) / cFallFrames);
                mRise = mFrom * (1.0f - easeInCubic(t));
                alpha = (1.0f - t) * 2.5f;
                if (mFrame >= cFallFrames) {
                    hide();
                }
                break;
            }
            default:
                break;
            }
            place(alpha);
        }

        void drawOnTop() const {
            if (mStep == StepIdle) {
                return;
            }
            const NebulaHostServices* const pHost = nebula_host();
            f32 sides[4];
            getSides(sides);
            if (pHost->screenshot_card(pHost->user, sides, mOpens ? 1u : 0u) == 0) {
                return;
            }
            draw();
        }

    private:
        // Three lines, each a copy of the window's text and of its shadow (in the played language's boxes), over the window.
        bool makeLines() {
            LayoutManager* const pManager = getLayoutManager();
            if (!mKit.init(pManager->mLayoutHolder, "InformationWindow", pManager->mLayout)) {
                return false;
            }
            const Ui::TextBox* pText = nullptr;
            const Ui::TextBox* pShadow = nullptr;
            for (Ui::Pane* pChild : mParts.mText->GetChildList()) {
                const Ui::TextBox* const pBox = asTextBox(pChild);
                if (pBox != nullptr && pBox->IsVisible()) {
                    (MR::isEqualStringPrefix(pBox->mName, "Inf") ? pText : pShadow) = pBox;
                }
            }
            if (pText == nullptr) {
                return false;
            }
            mParts.mText->SetVisible(false);
            for (s32 i = 0; i < NebulaScreenshotToast::cLinesMost; i++) {
                Line& rLine = mLines[i];
                // (The names' first letters say to the text's tags which is the shadow: LayoutCoreUtil::initTextBoxPane.)
                char name[16];
                nebula_snprintf(name, sizeof(name), "ShaShot%d", static_cast< int >(i));
                rLine.mBoxes[0] = pShadow != nullptr ? mKit.makeText(pShadow->mName, name, cLineRoom) : nullptr;
                nebula_snprintf(name, sizeof(name), "InfShot%d", static_cast< int >(i));
                rLine.mBoxes[1] = mKit.makeText(pText->mName, name, cLineRoom);
                if (rLine.mBoxes[1] == nullptr) {
                    return false;
                }
                for (Ui::TextBox* pBox : rLine.mBoxes) {
                    if (pBox != nullptr) {
                        pBox->SetInfluencedAlpha(true);
                        mParts.mToast->AppendChild(pBox);
                    }
                }
                rLine.mAuthored = pText->mFontSize.height;
                rLine.mSpace = pText->mCharSpace;
                if (pShadow != nullptr) {
                    rLine.mDrop = Vec3f(pShadow->mTranslate.x - pText->mTranslate.x, pShadow->mTranslate.y - pText->mTranslate.y, 0.0f);
                }
            }
            NebulaUi::setTextColor(mLines[2].mBoxes[1], cHintColor, cHintColor);
            return true;
        }

        // A line's words; `gold`: in the colour of the achievements' heading. One longer than a card's line is set smaller.
        void setLine(s32 index, const char16_t* pWords, bool gold) {
            Line& rLine = mLines[index];
            TextRunBuffer text;
            if (gold) {
                const u16 colour = 4 << 8;
                text.addTag(MessageTagGroup_System, 0, &colour, 1);
            }
            text.addUnits(pWords);
            for (Ui::TextBox* pBox : rLine.mBoxes) {
                if (pBox != nullptr) {
                    NebulaUi::setText(pBox, text.view());
                }
            }
            measureLine(rLine, pWords, cLineSizes[index]);
            if (rLine.mWidth > cLineMost) {
                measureLine(rLine, pWords, cLineSizes[index] * cLineMost / rLine.mWidth);
            }
        }

        void start(const NebulaScreenshotNotice& rNotice) {
            const bool saved = (rNotice.flags & NEBULA_SCREENSHOT_SAVED) != 0;
            mOpens = (rNotice.flags & NEBULA_SCREENSHOT_FOLDER) != 0;
            MR::Text16 words;
            NebulaUi::getText(words, saved ? "Screenshot.Saved" : "Screenshot.Failed");
            setLine(0, words.c_str(), true);
            if (saved) {
                // (The file's name is Nebula's own: letters, digits and signs of ASCII.)
                char16_t name[sizeof(rNotice.file)];
                u32 length = 0;
                for (const char* pName = rNotice.file; *pName != 0 && length + 1 < sizeof(rNotice.file); pName++) {
                    name[length++] = static_cast< u8 >(*pName);
                }
                name[length] = 0;
                setLine(1, name, false);
            } else {
                NebulaUi::getText(words, "Screenshot.NoFile");
                setLine(1, words.c_str(), false);
            }
            const s32 num = mOpens ? 3 : 2;
            if (mOpens) {
                NebulaUi::getText(words, "Screenshot.OpenFolder");
                setLine(2, words.c_str(), false);
            }

            f32 capitals[NebulaScreenshotToast::cLinesMost];
            f32 widest = 0.0f;
            for (s32 i = 0; i < num; i++) {
                capitals[i] = mLines[i].mCapital;
                widest = mLines[i].mWidth > widest ? mLines[i].mWidth : widest;
            }
            const NebulaScreenshotToast::Plan plan =
                NebulaScreenshotToast::plan(capitals, num, widest, cCameraRight - cCameraLeft, cCameraFoot - cCameraTop, cEdge, cLineGap, cBeside);
            mWidth = plan.mWidth;
            mHeight = plan.mHeight;
            mParts.mWindow->mSize = Ui::Size(mWidth, mHeight);
            mParts.mWindow->mTranslate = Vec3f(0.0f, 0.0f, 0.0f);
            mParts.mIcon->mTranslate = Vec3f(plan.mCamera, 0.0f, 0.0f);
            mParts.mToast->mScale = Vec2f(cScale, cScale);
            for (s32 i = 0; i < NebulaScreenshotToast::cLinesMost; i++) {
                const bool shown = i < num;
                if (shown) {
                    placeLine(mLines[i], plan.mText, plan.mTop[i]);
                }
                mLines[i].mBoxes[1]->SetVisible(shown);
                if (mLines[i].mBoxes[0] != nullptr) {
                    mLines[i].mBoxes[0]->SetVisible(shown);
                }
            }

            mStep = StepRise;
            mFrame = 0;
            mRise = 0.0f;
            mParts.mIcon->mScale = Vec2f(0.0f, 0.0f);
            mParts.mToast->SetVisible(true);
            if (luma::modlog::facts()) {
                char json[128];
                nebula_snprintf(json, sizeof(json), "{\"saved\":%d,\"opens\":%d,\"file\":\"%s\"}", saved ? 1 : 0, mOpens ? 1 : 0, rNotice.file);
                luma::modlog::fact("screenshot.notice", json);
            }
        }

        void leave() {
            mStep = StepFall;
            mFrame = 0;
            mFrom = mRise;
        }

        void hide() {
            if (mStep == StepIdle) {
                return;
            }
            mStep = StepIdle;
            mParts.mToast->SetVisible(false);
            const NebulaHostServices* const pHost = nebula_host();
            (void)pHost->screenshot_card(pHost->user, nullptr, 0);
        }

        // What it stands on (NebulaScreenshotToast::standOn), and its way there while that changes.
        void stand() {
            f32 canvasWidth, canvasHeight;
            NebulaUi::readScreen(&canvasWidth, &canvasHeight);
            NebulaScreenshotToast::Box boxes[cStandingMost];
            s32 num = 0;
            // What the menu's window covers is out of sight; its own buttons are in sight.
            NebulaScreenshotToast::Box window;
            const bool covered = NebulaSettingsMenu::getWindow(&window);
            const auto add = [&](const NebulaScreenshotToast::Box& rBox) {
                if (!covered || rBox.mLeft < window.mLeft || rBox.mRight > window.mRight || rBox.mBottom < window.mBottom || rBox.mTop > window.mTop) {
                    addBox(boxes, &num, rBox);
                }
            };
            for (s32 i = 0; i < sStandingNum; i++) {
                add(sStanding[i]);
            }
            f32 other = 0.0f;
            if (MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder)) {
                const GameSceneLayoutHolder* const pHolder = MR::getGameSceneLayoutHolder();
                other = pHolder->mAchievementToast != nullptr ? pHolder->mAchievementToast->getTop() : 0.0f;
                if (const CounterLayoutController* const pCounters = pHolder->mCounterLayoutCtrl) {
                    NebulaScreenshotToast::Box counter;
                    if (readCounter(pCounters->mCoinCounter, canvasHeight, mCoinTop, &counter)) {
                        add(counter);
                    }
                    if (readCounter(pCounters->mStarPieceCounter, canvasHeight, mStarBitTop, &counter)) {
                        add(counter);
                    }
                }
            }
            if (covered) {
                num += NebulaSettingsMenu::getButtons(boxes + num, cStandingMost - num);
            }
            for (s32 i = 0; i < num; i++) {
                boxes[i].mTop += cRim;
            }
            const f32 right = canvasWidth * 0.5f - cMargin;
            const f32 top = NebulaScreenshotToast::standOn(boxes, num, right - mWidth * cScale, right, mHeight * cScale, cMargin, canvasHeight, other);
            mLift = mStep == StepRise && mFrame == 0 ? top : NebulaScreenshotToast::follow(mLift, top, other);
        }

        // As the achievement's (NebulaAchievementToast::place), from the lower edge.
        void place(f32 alpha) {
            Ui::Pane* pRoot = getLayoutManager()->mLayout->mpRootPane;
            const f32 adjust = mParts.mToast->IsLocationAdjust() ? Ui::cSquareToAuthored : 1.0f;
            const f32 width = mWidth * cScale * adjust;
            const f32 height = mHeight * cScale;
            const f32 edge = NebulaScreenshotToast::lowerEdge(mRise, height, cMargin, mLift);
            mParts.mToast->mTranslate.x = pRoot->mSize.width * 0.5f - cMargin * adjust - width * 0.5f;
            mParts.mToast->mTranslate.y = -pRoot->mSize.height * 0.5f + edge + height * 0.5f;
            mParts.mToast->SetAlpha(clamp01(alpha));
        }

        // The window's left, top, right and bottom sides across and down the picture, 0 to 1.
        void getSides(f32 (&rSides)[4]) const {
            const Mtx34f& rPlace = mParts.mWindow->mGlbMtx;
            f32 canvasWidth, canvasHeight;
            NebulaUi::readScreen(&canvasWidth, &canvasHeight);
            const f32 halfWidth = rPlace.mMtx[0][0] * mWidth * 0.5f / canvasWidth;
            const f32 halfHeight = rPlace.mMtx[1][1] * mHeight * 0.5f / canvasHeight;
            const f32 x = rPlace.mMtx[0][3] / canvasWidth + 0.5f;
            const f32 y = 0.5f - rPlace.mMtx[1][3] / canvasHeight;
            rSides[0] = x - halfWidth;
            rSides[1] = y - halfHeight;
            rSides[2] = x + halfWidth;
            rSides[3] = y + halfHeight;
        }

        static const u32 cLineRoom = 192;

        Parts mParts;
        NebulaPaneKit mKit;
        Line mLines[NebulaScreenshotToast::cLinesMost];
        s32 mStep;
        s32 mFrame;
        u32 mTaken;  // the last notice shown, or passed over with the HUD hidden
        bool mOpens;
        f32 mWidth;
        f32 mHeight;
        f32 mRise;
        f32 mFrom;  // where its fall began
        f32 mLift;  // the top of what it stands on
        f32 mCoinTop;  // the counters' highest while they wait
        f32 mStarBitTop;
    };

    ScreenshotCard* sScreenshotCard = nullptr;
}  // namespace

namespace NebulaScreenshotToast {
    void init() {
        NebulaArena::CurrentScope home(Arenas::permanent());
        sScreenshotCard = new ScreenshotCard();
        sScreenshotCard->initWithoutIter();
    }

    void update() {
        if (sScreenshotCard != nullptr) {
            sScreenshotCard->step();
        }
    }

    void draw() {
        if (sScreenshotCard != nullptr) {
            sScreenshotCard->drawOnTop();
        }
    }

    void addStanding(const Box& rBox) {
        addBox(sStanding, &sStandingNum, rBox);
    }

    void addStanding(const Ui::Pane* pPane, f32 air) {
        if (pPane == nullptr) {
            return;
        }
        f32 canvasWidth, canvasHeight;
        NebulaUi::readScreen(&canvasWidth, &canvasHeight);
        Box box = {};
        joinPane(pPane, true, canvasHeight, &box);
        box.mTop -= air;
        addStanding(box);
    }

    void clearStanding() {
        sStandingNum = 0;
    }
}  // namespace NebulaScreenshotToast
