#pragma once

#include "Game/Ui/UiCommon.hpp"
#include "Game/Ui/Pane.hpp"
#include "Game/Util/Color.hpp"
#include "Game/Util/TextRuns.hpp"

class TextRunBuffer;

namespace Ui {
    class Font;
    template < typename CharType >
    class TagProcessorBase;

    template < typename CharType >
    class TextWriterBase;

    class DrawInfo;
    struct ResBlockSet;

    class TextBox : public Pane {
    public:
        static constexpr UiPaneKind cKind = UiPaneKind_TextBox;

        TextBox(Layout&, const UiPaneData*, const ResBlockSet&);

        virtual ~TextBox() override;
        virtual void DrawSelf(const DrawInfo& drawInfo) override;
        // The text walked as DrawSelf prints it, with nothing drawn: the tag processor meets every character and tag where
        // the draw would (the step's half of a message's sound tags, CustomTagProcessor, P-214).
        void PrintSilent();
        virtual const Color8 GetVtxColor(u32) const override;
        virtual void SetVtxColor(u32, Color8) override;
        virtual u8 GetVtxColorElement(u32) const override;
        virtual void SetVtxColorElement(u32, u8) override;
        virtual void AllocStringBuffer(u32);
        virtual void FreeStringBuffer();
        virtual u32 SetString(const char16_t*, u32 dstIdx = 0);
        virtual u32 SetString(const char16_t*, u32, u32);
        // A message the game composed in both forms: its text (as SetString sets it) and the same text in runs, which the
        // box takes whole (a text cut to the buffer is read again into runs). Returns the units set.
        u32 SetMessage(const char16_t* pText, u32 length, const TextRunBuffer& rRuns);
        // The box's text in runs, which it measures and draws (NMSG version 2's form; mTextBuf keeps the same text of
        // version 1 for the readers not yet on runs, until G7.5). Good until the text changes.
        const TextRuns& GetTextRuns() const {
            return mRunsView;
        }
        // The runs to change in place (CustomTagProcessor's arguments; null before the first text); UpdateTextRuns after.
        TextRunBuffer* EditTextRuns() {
            return mRuns;
        }
        void UpdateTextRuns();

        const Rect GetTextDrawRect(TextWriterBase< char16_t >*) const;
        // The writer as the box prints with it: its font, size, spaces, width limit (none for a number), draw flag and
        // processor; then its colours. PlaceTextRect moves a text's measured rectangle to where the box draws it.
        void SetupTextWriter(TextWriterBase< char16_t >* pWriter, bool isNumber) const;
        void SetupTextColors(TextWriterBase< char16_t >* pWriter) const;
        Rect PlaceTextRect(Rect rect) const;
        void SetTextColor(Color8, Color8);
        void SetFont(const Font*);
        u32 GetStringBufferLength() const;
        u32 MakeDrawFlag() const;
        f32 GetTextMagH() const;
        f32 GetTextMagV() const;
        void SetTextColor(u32, Color8);
        const Rect GetTextDrawRect() const;
        const Rect GetTextDrawRect(const DrawInfo&) const;

        void Init(u32);
        void SetTagProcessor(TagProcessorBase< char16_t >* pTagProcessor) {
            mpTagProcessor = pTagProcessor;
        }

        void SetFontSize(const Size& rFontSize) {
            mFontSize = rFontSize;
        }

        void SetTextPositionH(u8 val) {
            detail::SetHorizontalPosition(&mTextPosition, val);
        }

        void SetTextPositionV(u8 val) {
            detail::SetVerticalPosition(&mTextPosition, val);
        }

        u8 GetTextPositionH() const {
            return detail::GetHorizontalPosition(mTextPosition);
        }

        u8 GetTextPositionV() const {
            return detail::GetVerticalPosition(mTextPosition);
        }

        const Color8 GetTextColor(u32 type) const {
            return mTextColors[type];
        }

        u8 GetTextAlignment() const {
            return mBits.textAlignment;
        }

        char16_t* mTextBuf;
        Color8 mTextColors[2];
        const Font* mpFont;
        Size mFontSize;
        f32 mLineSpace;
        f32 mCharSpace;
        TagProcessorBase< char16_t >* mpTagProcessor;
        u32 mTextBufBytes;
        u32 mTextLen;
        TextRunBuffer* mRuns;  // made at the first text
        TextRuns mRunsView;
        u8 mTextPosition;
        union {
            struct {
                u8 bAllocFont : 1;
                u8 textAlignment : 2;
            } mBits;
            u8 mBitsu8;
        };
    };
}  // namespace Ui
