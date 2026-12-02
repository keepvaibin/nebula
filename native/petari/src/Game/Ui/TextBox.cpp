#include "Game/Util/TextString.hpp"
#include "Game/Ui/DrawInfo.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Ui/Layout.hpp"
#include "Game/Ui/ResourceAccessor.hpp"
#include "Game/Ui/TextBox.hpp"
#include "Game/Ui/Font.hpp"
#include "Game/Ui/ResFont.hpp"
#include "Game/Ui/WideTextWriter.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/Util/TextRunBuffer.hpp"
#include <cstdio>

extern "C" {
}

namespace {

    inline u8 ClampColor(s32 colVal) {
        return u8(colVal < 0 ? 0 : (colVal > 255 ? 255 : colVal));
    }

    Color8 GetColor(const Ui::StageColor& src) {
        NebulaColor8 dst;
        dst.r = ClampColor(Ui::StageColorInt(src.r));
        dst.g = ClampColor(Ui::StageColorInt(src.g));
        dst.b = ClampColor(Ui::StageColorInt(src.b));
        dst.a = ClampColor(Ui::StageColorInt(src.a));
        return Color8(dst);
    }
};  // namespace
namespace Ui {
    TextBox::TextBox(Layout& rLayout, const UiPaneData* pRes, const ResBlockSet& resBlockSet) : Pane(rLayout, pRes, resBlockSet) {
        const UiTextBoxData* const pBlock = resBlockSet.At< UiTextBoxData >(pRes->mPayload);
        // The layout's room in bytes holds the text's units and a terminator.
        u32 room = pBlock->mBufferBytes / sizeof(char16_t);
        if (room > 0) {
            room -= 1;
        }

        Init(room);

        // The layout's own text is plain (the cook refuses a message tag there, ui_layout.rs).
        if (pBlock->mTextBytes >= sizeof(char16_t)) {
            const char16_t* const pBlockText = resBlockSet.At< char16_t >(pBlock->mText);
            SetString(pBlockText, static_cast< u32 >(pBlock->mTextBytes / sizeof(char16_t) - 1));
        }

        for (int i = 0; i < 2; ++i) {
            mTextColors[i] = detail::RecordColor(pBlock->mColors[i]);
        }

        mFontSize = Size(pBlock->mFontSize[0], pBlock->mFontSize[1]);
        mTextPosition = pBlock->mPosition;

        mBits.textAlignment = pBlock->mAlignment;

        mCharSpace = pBlock->mCharSpace;
        mLineSpace = pBlock->mLineSpace;

        const char* const fontName = resBlockSet.FontName(pBlock->mFont);

        if (Font* pFont = resBlockSet.pResAccessor->GetFont(fontName)) {
            mpFont = pFont;
        } else if (void* fontRes = resBlockSet.pResAccessor->GetResource('font', fontName, 0)) {
            void* pMem = Layout::AllocMemory(sizeof(ResFont));
            if (pMem != nullptr) {
                ResFont* pResFont = new (pMem) ResFont;
                pResFont->SetResource(fontRes);
                mpFont = pResFont;
                mBits.bAllocFont = true;
            }
        }

        mpMaterial = rLayout.NewInArena< Material >(resBlockSet.MaterialAt(pBlock->mMaterial), resBlockSet);
    }

    void TextBox::Init(u32 room) {
        mTextRoom = room;
        mRuns = nullptr;
        mRunsView = TextRuns::none();
        mpFont = 0;
        mFontSize = Size(0, 0);
        SetTextPositionH(1);
        SetTextPositionV(1);
        mLineSpace = 0;
        mCharSpace = 0;
        mpTagProcessor = 0;
        memset(&mBits, 0, sizeof(mBits));
    }

    TextBox::~TextBox() {
        SetFont(nullptr);
        delete mRuns;
    }

    const Color8 TextBox::GetVtxColor(u32 idx) const {
        return GetTextColor(idx / 2);
    }

    void TextBox::SetVtxColor(u32 idx, Color8 color) {
        SetTextColor(idx / 2, color);
    }

    void TextBox::SetTextColor(u32 type, Color8 value) {
        mTextColors[type] = value;
    }

    u8 TextBox::GetVtxColorElement(u32 idx) const {
        return reinterpret_cast< const u8* >(&mTextColors[idx / (4 * 2)])[idx % 4];
    }

    void TextBox::SetVtxColorElement(u32 idx, u8 value) {
        reinterpret_cast< u8* >(&mTextColors[idx / (4 * 2)])[idx % 4] = value;
    }

    const Rect TextBox::GetTextDrawRect() const {
        WideTextWriter writer;

        return GetTextDrawRect(&writer);
    }

    const Rect TextBox::GetTextDrawRect(const DrawInfo& drawInfo) const {
        WideTextWriter writer;
        Rect rect = GetTextDrawRect(&writer);
        if (drawInfo.IsYAxisUp()) {
            rect.top = -rect.top;
            rect.bottom = -rect.bottom;
        }
        return rect;
    }

    void TextBox::DrawSelf(const DrawInfo& drawInfo) {
        if (mTextRoom == 0 || !mpFont || !mpMaterial) {
            return;
        }

        LoadMtx(drawInfo);

        WideTextWriter writer;

        Rect textRect = GetTextDrawRect(&writer);

        SetupTextColors(&writer);

        writer.SetCursor(textRect.left, textRect.top);
        writer.PrintRuns(mRunsView, TextRunReader::begin(), TextRunReader::end(mRunsView));
    }

    void TextBox::SetupTextColors(WideTextWriter* pWriter) const {
        Color8 topCol = detail::MultipleAlpha(mTextColors[0], mGlbAlpha);
        Color8 btmCol = detail::MultipleAlpha(mTextColors[1], mGlbAlpha);
        pWriter->SetGradationMode(topCol != btmCol ? CharWriter::GRADMODE_V : CharWriter::GRADMODE_NONE);
        pWriter->SetTextColor(topCol, btmCol);
        Color8 minCol = GetColor(mpMaterial->GetStageColor(0));
        Color8 maxCol = GetColor(mpMaterial->GetStageColor(1));
        pWriter->SetColorMapping(minCol, maxCol);
        pWriter->Setup();
    }

    void TextBox::PrintSilent() {
        if (mTextRoom == 0 || !mpFont || !mpMaterial) {
            return;
        }

        WideTextWriter writer;
        writer.SetSilent(true);

        Rect textRect = GetTextDrawRect(&writer);

        writer.SetCursor(textRect.left, textRect.top);
        writer.PrintRuns(mRunsView, TextRunReader::begin(), TextRunReader::end(mRunsView));
    }

    void TextBox::GrowTextRoom(u32 units) {
        if (units > mTextRoom) {
            mTextRoom = units;
        }
    }

    u32 TextBox::SetString(const char16_t* pText) {
        return SetString(pText, MR::textLength(pText));
    }

    u32 TextBox::SetString(const char16_t* pText, u32 length) {
        if (mTextRoom == 0) {
            return 0;
        }

        const u32 units = Min< u32 >(length, mTextRoom);
        // In the arena that holds the box: the text lives as long as the box.
        if (mRuns == nullptr) {
            mRuns = new (NebulaArena::findFromRoot(this), 0) TextRunBuffer();
        }
        mRuns->clear();
        mRuns->addUnits(pText, units);
        UpdateTextRuns();

        return units;
    }

    void TextBox::SetText(const TextRunBuffer& rText) {
        if (mTextRoom == 0) {
            return;
        }

        if (mRuns == nullptr) {
            mRuns = new (NebulaArena::findFromRoot(this), 0) TextRunBuffer();
        }
        mRuns->assign(rText);
        UpdateTextRuns();
    }

    void TextBox::UpdateTextRuns() {
        mRunsView = mRuns != nullptr ? mRuns->view() : TextRuns::none();
    }

    void TextBox::SetFont(const Font* pFont) {
        if (mBits.bAllocFont) {
            mpFont->~Font();
            Layout::FreeMemory(const_cast< Font* >(mpFont));
            mBits.bAllocFont = false;
        }

        mpFont = pFont;

        if (mpFont != NULL) {
            SetFontSize(Size(static_cast< f32 >(mpFont->GetWidth()), static_cast< f32 >(mpFont->GetHeight())));
        } else {
            SetFontSize(Size(0.0f, 0.0f));
        }
    }

    const Rect TextBox::GetTextDrawRect(WideTextWriter* pWriter) const {
        Rect rect;

        // A number stays on one line, however many digits a mod's counters reach.
        SetupTextWriter(pWriter, MR::isRunsNumber(mRunsView));

        pWriter->CalcRunsRect(&rect, mRunsView, TextRunReader::begin(), TextRunReader::end(mRunsView));

        return PlaceTextRect(rect);
    }

    void TextBox::SetupTextWriter(WideTextWriter* pWriter, bool isNumber) const {
        pWriter->SetCursor(0.0f, 0.0f);

        pWriter->SetFont(*mpFont);
        pWriter->SetFontSize(mFontSize.width, mFontSize.height);

        pWriter->SetLineSpace(mLineSpace);
        pWriter->SetCharSpace(mCharSpace);

        pWriter->SetWidthLimit(isNumber ? cWidthUnlimited : GetDrawSize().width);
        pWriter->SetDrawFlag(MakeDrawFlag());

        if (mpTagProcessor != NULL) {
            pWriter->SetTagProcessor(mpTagProcessor);
        }
    }

    Rect TextBox::PlaceTextRect(Rect rect) const {
        const Vec2f base = GetVtxPos();
        rect.MoveTo(base.x + (GetDrawSize().width - rect.GetWidth()) * GetTextMagH(), base.y + (GetDrawSize().height - rect.GetHeight()) * GetTextMagV());
        return rect;
    }

    f32 TextBox::GetTextMagH() const {
        f32 mag = 0.0f;

        switch (GetTextPositionH()) {
        default:
        case 0: {
            mag = 0.0f;
            break;
        }

        case 1: {
            mag = 0.5f;
            break;
        }

        case 2: {
            mag = 1.0f;
            break;
        }
        }

        return mag;
    }

    f32 TextBox::GetTextMagV() const {
        f32 mag = 0.0f;

        switch (GetTextPositionV()) {
        default:
        case 0: {
            mag = 0.0f;
            break;
        }

        case 1: {
            mag = 0.5f;
            break;
        }

        case 2: {
            mag = 1.0f;
            break;
        }
        }

        return mag;
    }

    u32 TextBox::MakeDrawFlag() const {
        u32 flag = 0;
        // textAlignment is bits 5-6 of the byte: mBitsu8 >> 5.
        switch (GetTextAlignment()) {
        case 0:
        default:
            switch (GetTextPositionH()) {
            case 1:
                flag = 1;

                break;
            case 2:
                flag = 2;

                break;
            }

            break;
        case 1:
            flag = 0;

            break;
        case 2:
            flag = 1;

            break;
        case 3:
            flag = 2;

            break;
        }

        return flag;
    }
}  // namespace Ui
