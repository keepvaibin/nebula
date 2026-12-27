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
        void DrawPlate(const Rect& rText) const;
        virtual const Color8 GetVtxColor(u32) const override;
        virtual void SetVtxColor(u32, Color8) override;
        virtual u8 GetVtxColorElement(u32) const override;
        virtual void SetVtxColorElement(u32, u8) override;
        // The units a plain text (SetString) may hold: the layout's room for its text, grown by the texts the game sets;
        // 0: the box takes no text and draws nothing.
        u32 GetTextRoom() const {
            return mTextRoom;
        }
        // The room made at least `units` (it never shrinks).
        void GrowTextRoom(u32 units);
        // A plain text: its UTF-16 units as characters (no tags; a unit under U+0020 is the writer's line feed or tab),
        // cut to the room. Returns the units set.
        u32 SetString(const char16_t* pText);
        u32 SetString(const char16_t* pText, u32 length);
        // A text in runs (a message the game composed, LayoutCoreUtil::setTextBoxMessage), whole; a box with no room
        // takes none.
        void SetText(const TextRunBuffer& rText);
        // The box's text in runs, which it measures and draws. Good until the text changes.
        const TextRuns& GetTextRuns() const {
            return mRunsView;
        }
        // The runs to change in place (CustomTagProcessor's arguments; null before the first text); UpdateTextRuns after.
        TextRunBuffer* EditTextRuns() {
            return mRuns;
        }
        void UpdateTextRuns();
        // While a mod's text replacements stand: the text that is set drawn small enough for its widest line, so that a
        // longer word than the line was written for neither breaks in the middle nor adds a line. Never below
        // cFitLeast; the next text set is its own size again. For boxes whose lines the message broke.
        static constexpr f32 cFitLeast = 0.75f;
        void FitReplacedText();

        const Rect GetTextDrawRect(TextWriterBase< char16_t >*) const;
        // The writer as the box prints with it: its font, size, spaces, width limit (none for a number), draw flag and
        // processor; then its colours. PlaceTextRect moves a text's measured rectangle to where the box draws it.
        void SetupTextWriter(TextWriterBase< char16_t >* pWriter, bool isNumber) const;
        void SetupTextColors(TextWriterBase< char16_t >* pWriter) const;
        Rect PlaceTextRect(Rect rect) const;
        void SetTextColor(Color8, Color8);
        void SetFont(const Font*);
        u32 MakeDrawFlag() const;
        f32 GetTextMagH() const;
        f32 GetTextMagV() const;
        void SetTextColor(u32, Color8);
        const Rect GetTextDrawRect() const;
        const Rect GetTextDrawRect(const DrawInfo&) const;

        void Init(u32);
        // A plate of one colour drawn behind the text, `pad` past it on each side; alpha 0: none (the story scenes'
        // subtitles, DIALOGUE BACKGROUND).
        void SetPlate(Color8 color, f32 pad) {
            mPlateColor = color;
            mPlatePad = pad;
        }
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

        Color8 mTextColors[2];
        const Font* mpFont;
        Size mFontSize;
        f32 mLineSpace;
        f32 mCharSpace;
        TagProcessorBase< char16_t >* mpTagProcessor;
        u32 mTextRoom;
        TextRunBuffer* mRuns;  // made at the first text
        TextRuns mRunsView;
        f32 mFit = 1.0f;  // the text's size within the box (FitReplacedText)
        u8 mTextPosition;
        Color8 mPlateColor = Color8(0, 0, 0, 0);
        f32 mPlatePad = 0.0f;
        union {
            struct {
                u8 bAllocFont : 1;
                u8 textAlignment : 2;
            } mBits;
            u8 mBitsu8;
        };
    };
}  // namespace Ui
