#include "Game/Screen/NebulaAchievementToast.hpp"
#include <nebula_module.h>

#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/GameSceneLayoutHolder.hpp"
#include "Game/Screen/LayoutManager.hpp"
#include "Game/Screen/NebulaUi.hpp"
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
    MR::startSystemSE("SE_SY_LETTER_APPEAR");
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
    const f32 cSmall = 0.75f;     // the size tag 0 (CustomTagProcessor::exeFontSizeGroup), which the boxes do not measure
    const f32 cHintSize = 17.0f;  // the line that names the click, under the card's text
    const f32 cHintGap = 5.0f;
    const u32 cHintColor = 0xB9CCF2FFu;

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

    class ScreenshotCard : public LayoutActor {
    public:
        ScreenshotCard() : LayoutActor("NebulaScreenshotToast", true), mParts(), mStep(StepIdle), mFrame(0), mTaken(0), mOpens(false),
                           mWidth(0.0f), mHeight(0.0f), mRise(0.0f), mFrom(1.0f), mLift(0.0f) {
        }

        virtual void init(const TableIter& /*rIter*/) override {
            mParts = makeParts(this, "NebulaScreenshotToast");
            if (mParts.mToast == nullptr) {
                return;
            }
            // The upper window's text is the hint's here, on the card beside its text.
            mParts.mIcon->RemoveChild(mParts.mGlyph);
            mParts.mToast->AppendChild(mParts.mGlyph);
            const Ui::TexMap none;
            Ui::Picture* const pCamera = mParts.mIcon->GetLayout()->NewPane< Ui::Picture >(none);
            pCamera->SetName("NebulaIconPic");
            for (u32 i = 0; i < 4; i++) {
                pCamera->SetVtxColor(i, Color8(0xFFFFFFFFu));
            }
            pCamera->SetInfluencedAlpha(true);
            pCamera->mSize = Ui::Size(cIconSize, cIconSize);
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
            const NebulaAchievementToast* const pOther = MR::isExistSceneObj(SceneObj_GameSceneLayoutHolder) ? MR::getGameSceneLayoutHolder()->mAchievementToast : nullptr;
            mLift = NebulaScreenshotToast::follow(mLift, pOther != nullptr ? pOther->getTop() : 0.0f);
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
        void scaleFont(f32 scale) {
            for (Ui::Pane* pChild : mParts.mText->GetChildList()) {
                if (Ui::TextBox* const pText = asTextBox(pChild)) {
                    pText->SetFontSize(Ui::Size(pText->mFontSize.width * scale, pText->mFontSize.height * scale));
                }
            }
        }

        void start(const NebulaScreenshotNotice& rNotice) {
            const bool saved = (rNotice.flags & NEBULA_SCREENSHOT_SAVED) != 0;
            mOpens = (rNotice.flags & NEBULA_SCREENSHOT_FOLDER) != 0;
            MR::Text16 words;
            NebulaUi::getText(words, saved ? "Screenshot.Saved" : "Screenshot.Failed");
            TextRunBuffer heading;
            addSizeAndColor(heading, 1, 4);
            heading.addUnits(words.c_str());
            TextRunBuffer line;
            if (saved) {
                // (The file's name is Nebula's own: letters, digits and signs of ASCII.)
                for (const char* pName = rNotice.file; *pName != 0; pName++) {
                    line.addCode(static_cast< u8 >(*pName));
                }
            } else {
                NebulaUi::getText(words, "Screenshot.NoFile");
                line.addUnits(words.c_str());
            }
            TextRunBuffer text;
            text.addRuns(heading.view());
            text.addCode(u'\n');
            addSizeAndColor(text, 0, 0);
            text.addRuns(line.view());

            // Each line measured alone, the second at its own size (its letters are smaller, the space between them is not);
            // then both together, for the height.
            f32 headingWidth, lineWidth, textWidth, textHeight;
            MR::setTextBoxMessageRecursive(this, "ConfirmC", heading.view());
            fitText(mParts.mText, 0.0f, cLineSpace, &headingWidth, &textHeight);
            MR::setTextBoxMessageRecursive(this, "ConfirmC", line.view());
            scaleFont(cSmall);
            fitText(mParts.mText, 0.0f, cLineSpace, &lineWidth, &textHeight);
            scaleFont(1.0f / cSmall);
            MR::setTextBoxMessageRecursive(this, "ConfirmC", text.view());
            fitText(mParts.mText, 0.0f, cLineSpace, &textWidth, &textHeight);
            textWidth = headingWidth > lineWidth ? headingWidth : lineWidth;
            const f32 linesHeight = textHeight;
            f32 hintWidth = 0.0f;
            mParts.mGlyph->SetVisible(mOpens);
            if (mOpens) {
                NebulaUi::getText(words, "Screenshot.OpenFolder");
                TextRunBuffer hint;
                hint.addUnits(words.c_str());
                MR::setTextBoxMessageRecursive(this, "ConfirmU", hint.view());
                f32 hintHeight;
                fitText(mParts.mGlyph, cHintSize, 0.0f, &hintWidth, &hintHeight);
                for (Ui::Pane* pChild : mParts.mGlyph->GetChildList()) {
                    if (asTextBox(pChild) != nullptr && MR::isEqualStringPrefix(pChild->mName, "Inf")) {
                        NebulaUi::setTextColor(asTextBox(pChild), cHintColor, cHintColor);
                    }
                }
                textHeight += cHintGap + hintHeight;
            }
            // A long line (some languages) narrows the text, as an achievement's name does.
            const f32 widest = textWidth > hintWidth ? textWidth : hintWidth;
            const f32 textScale = widest > cTextMax ? cTextMax / widest : 1.0f;
            mParts.mText->mScale = Vec2f(textScale, 1.0f);
            mParts.mGlyph->mScale = Vec2f(textScale, 1.0f);
            fitWindow(mParts, cIconSize, cIconSize, widest * textScale, textHeight, &mWidth, &mHeight);
            mParts.mGlyph->mTranslate = Vec3f(mParts.mText->mTranslate.x, mParts.mText->mTranslate.y - linesHeight - cHintGap, 0.0f);

            mStep = StepRise;
            mFrame = 0;
            mRise = 0.0f;
            mLift = 0.0f;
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

        Parts mParts;
        s32 mStep;
        s32 mFrame;
        u32 mTaken;  // the last notice shown, or passed over with the HUD hidden
        bool mOpens;
        f32 mWidth;
        f32 mHeight;
        f32 mRise;
        f32 mFrom;  // where its fall began
        f32 mLift;  // the achievement's card's top, under it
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
}  // namespace NebulaScreenshotToast
