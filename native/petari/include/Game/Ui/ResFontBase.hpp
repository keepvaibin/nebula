#pragma once

#include "Game/Ui/Font.hpp"
#include "Game/Ui/FontResourceFormat.hpp"
#include "Game/Ui/OutlineFont.hpp"

namespace Ui {
    namespace detail {
        class ResFontBase : public Font {
        public:
            // What a lookup reads: the file's own, or larger copies a font's owner hands it (NebulaIcons adds
            // sheets, glyphs and codes to the picture font).
            struct Tables {
                u8* pSheets;
                u16 sheetNum;
                FontGlyph* pGlyphs;
                u32 glyphNum;
                FontCodeRange* pRanges;  // by code, apart
                u32 rangeNum;
                GlyphIndex* pCodeGlyphs;
            };

            // Codes first to last, which a font's owner gives entries of their own (WidenCodes).
            struct CodeSpan {
                CharCode first;
                CharCode last;
            };
            // The most spans WidenCodes takes.
            static const u32 cMaxCodeSpans = 8;

            ResFontBase();

            virtual ~ResFontBase();
            virtual int GetWidth() const;
            virtual int GetHeight() const;
            virtual int GetAscent() const;
            virtual int GetDescent() const;
            virtual int GetBaselinePos() const;
            virtual int GetCellHeight() const;
            virtual int GetCellWidth() const;
            virtual int GetMaxCharWidth() const;
            virtual Type GetType() const;
            virtual u8 GetSheetKind() const;
            virtual u8 GetFieldRange() const;
            virtual int GetLineFeed() const;
            virtual const CharWidths GetDefaultCharWidths() const;
            virtual void SetDefaultCharWidths(const CharWidths& widths);
            virtual bool SetAlternateChar(CharCode c);
            virtual void SetLineFeed(int linefeed);
            virtual f32 GetCharWidth(CharCode c) const;
            virtual const GlyphWidths GetCharWidths(CharCode c) const;
            virtual void GetGlyph(Glyph* glyph, CharCode c) const;
            virtual bool HasGlyph(CharCode c) const;
            virtual f32 GetKerning(CharCode left, CharCode right) const;
            virtual FontEncoding GetEncoding() const;

            void SetResourceBuffer(void* pBuffer, FontFile* pFile);
            void* RemoveResourceBuffer();
            // From now on each character rFace holds is drawn from it, in this font's place and size (OutlineFit); the
            // line, the size and every other character stay the font's. rFace outlives the font. False, and nothing
            // changed, for a font it cannot be fitted to.
            bool DrawFrom(const OutlineFace& rFace);
            // The face this font's characters are drawn from; its `face` is null without one.
            const OutlineFit& GetFit() const {
                return mFit;
            }
            // A code's glyph, cNoGlyph without one; GetGlyphIndex gives the alternate glyph instead.
            GlyphIndex FindGlyphIndex(CharCode c) const;
            GlyphIndex GetGlyphIndex(CharCode c) const;
            const CharWidths& GetCharWidthsFromIndex(GlyphIndex index) const;
            void GetGlyphFromIndex(Glyph* pGlyph, GlyphIndex index) const;
            // The entry naming a code's glyph, to change it; nullptr when no range holds the code.
            GlyphIndex* GlyphSlot(CharCode c) const;
            // The bytes WidenCodes writes for these spans (at most cMaxCodeSpans).
            u32 WidenedCodeBytes(const CodeSpan* pSpans, u32 spanNum) const;
            // Ranges and their entries that hold every code the lookup holds, with its glyph, and every code of the
            // spans (cNoGlyph where it has none), written to pMemory (WidenedCodeBytes of it, 4-byte aligned) and handed
            // to the lookup: GlyphSlot then gives each span's codes an entry.
            void WidenCodes(const CodeSpan* pSpans, u32 spanNum, void* pMemory);

            const FontFile* GetFile() const {
                return mFile;
            }

            const Tables& GetTables() const {
                return mTables;
            }

            // The tables handed over whole (NebulaIcons gives the picture font more sheets): each sheet's record is made
            // again from them.
            void SetTables(const Tables& rTables);
            // The glyphs from `first` on are icons of shapes: glyph `first` + i draws pIcons[i], an icon for each glyph the
            // tables hold past it; one without rows draws nothing. pIcons outlives the font.
            void SetIcons(u32 first, const Icon* pIcons) {
                mIconFirst = first;
                mIcons = pIcons;
            }

            bool IsManaging(const void* pBuffer) const {
                return mResource == pBuffer;
            }

            void* mResource;
            FontFile* mFile;
            // Each sheet of mTables as the writer draws it (GlyphSheet): made from the tables whenever they are set
            // (SetResourceBuffer, SetTables), so a glyph's sheet always has its record.
            GlyphSheet* mSheets;
            Tables mTables;
            OutlineFit mFit;
            const Icon* mIcons = nullptr;
            u32 mIconFirst = 0;
            // The codes text asked this font for without a glyph, below U+10000 a bit each, past it the first
            // cMissingBeyond (every code once in the log; past those, none).
            static const u32 cMissingBeyond = 16;
            mutable u32 mMissingLogged[0x10000 / 32];
            mutable CharCode mMissingBeyond[cMissingBeyond];
            mutable u32 mMissingBeyondNum;

        private:
            // mSheets for mTables' sheets (mFile's sheet size and bytes): clamped, linear at both sizes, one level.
            void MakeSheets();
            // The ranges that hold the lookup's ranges and the spans, joined where they meet or touch, written to
            // pRanges (with their entries counted from 0) unless null; their count, and their entries' in *pEntryNum.
            u32 JoinCodes(const CodeSpan* pSpans, u32 spanNum, FontCodeRange* pRanges, u32* pEntryNum) const;
        };
    };  // namespace detail
}  // namespace Ui
