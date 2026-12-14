#include "Game/Ui/ResFontBase.hpp"
#include <nebula_module.h>
#include <nebula_cooked_texture.h>
#include <string.h>

namespace Ui {
    void makeGlyphSheet(GlyphSheet& rSheet, void* pImage, u16 width, u16 height) {
        memset(&rSheet, 0, sizeof(rSheet));
        SiteTexture& rSite = rSheet.site;
        rSite.mImage = pImage;
        rSite.mWidth = width;
        rSite.mHeight = height;
        rSite.mWrapS = NEBULA_WRAP_CLAMP;
        rSite.mWrapT = NEBULA_WRAP_CLAMP;
        rSite.mMinFilter = NEBULA_FILTER_LINEAR;
        rSite.mMagFilter = NEBULA_FILTER_LINEAR;
        rSite.mSampler = nebula_sampler_from_codes(rSite.mWrapS, rSite.mWrapT, rSite.mMinFilter, rSite.mMagFilter, rSite.mMaxAniso,
                                                   rSite.mMinLod, rSite.mMaxLod, rSite.mLodBias);
        rSheet.generation = 0xFFFFFFFFu;
    }

    namespace detail {
        ResFontBase::ResFontBase() : mResource(nullptr), mFile(nullptr), mSheets(nullptr), mFit(), mMissingBeyondNum(0) {
            mTables.pSheets = nullptr;
            mTables.sheetNum = 0;
            mTables.pGlyphs = nullptr;
            mTables.glyphNum = 0;
            mTables.pRanges = nullptr;
            mTables.rangeNum = 0;
            mTables.pCodeGlyphs = nullptr;
            for (u32 i = 0; i < sizeof(mMissingLogged) / sizeof(mMissingLogged[0]); i++) {
                mMissingLogged[i] = 0;
            }
        }

        ResFontBase::~ResFontBase() {
            delete[] mSheets;
        }

        void ResFontBase::SetResourceBuffer(void* pBuffer, FontFile* pFile) {
            mResource = pBuffer;
            mFile = pFile;
            u8* const pBase = static_cast< u8* >(pBuffer);
            mTables.pSheets = pBase + pFile->sheets;
            mTables.sheetNum = pFile->sheetNum;
            mTables.pGlyphs = reinterpret_cast< FontGlyph* >(pBase + pFile->glyphs);
            mTables.glyphNum = pFile->glyphNum;
            mTables.pRanges = reinterpret_cast< FontCodeRange* >(pBase + pFile->ranges);
            mTables.rangeNum = pFile->rangeNum;
            mTables.pCodeGlyphs = reinterpret_cast< GlyphIndex* >(pBase + pFile->codeGlyphs);
            mFit = OutlineFit();
            mIcons = nullptr;
            MakeSheets();
        }

        bool ResFontBase::DrawFrom(const OutlineFace& rFace) {
            OutlineFit fit = {};
            if (mFile == nullptr || !fit.measure(*this, rFace)) {
                return false;
            }
            mFit = fit;
            return true;
        }

        void ResFontBase::SetTables(const Tables& rTables) {
            mTables = rTables;
            MakeSheets();
        }

        // Each sheet's sampler, decided here once.
        void ResFontBase::MakeSheets() {
            delete[] mSheets;
            mSheets = new GlyphSheet[mTables.sheetNum != 0 ? mTables.sheetNum : 1];
            for (u32 i = 0; i < mTables.sheetNum; i++) {
                makeGlyphSheet(mSheets[i], mTables.pSheets + i * mFile->sheetSize, mFile->sheetWidth, mFile->sheetHeight);
            }
        }

        void* ResFontBase::RemoveResourceBuffer() {
            void* pUserData = mResource;
            mResource = nullptr;
            mFile = nullptr;
            mFit = OutlineFit();
            mIcons = nullptr;
            mTables.pSheets = nullptr;
            mTables.sheetNum = 0;
            mTables.pGlyphs = nullptr;
            mTables.glyphNum = 0;
            mTables.pRanges = nullptr;
            mTables.rangeNum = 0;
            mTables.pCodeGlyphs = nullptr;
            delete[] mSheets;
            mSheets = nullptr;
            return pUserData;
        }

        int ResFontBase::GetWidth() const {
            return mFile->width;
        }

        int ResFontBase::GetHeight() const {
            return mFile->height;
        }

        int ResFontBase::GetAscent() const {
            return mFile->ascent;
        }

        int ResFontBase::GetDescent() const {
            return mFile->height - mFile->ascent;
        }

        int ResFontBase::GetBaselinePos() const {
            return mFile->baselinePos;
        }

        int ResFontBase::GetCellHeight() const {
            return mFile->cellHeight;
        }

        int ResFontBase::GetCellWidth() const {
            return mFile->cellWidth;
        }

        int ResFontBase::GetMaxCharWidth() const {
            return mFile->maxCharWidth;
        }

        Font::Type ResFontBase::GetType() const {
            return TYPE_RESOURCE;
        }

        u8 ResFontBase::GetSheetKind() const {
            return static_cast< u8 >(mFile->sheetKind);
        }

        u8 ResFontBase::GetFieldRange() const {
            return mFile->fieldRange;
        }

        int ResFontBase::GetLineFeed() const {
            return mFile->linefeed;
        }

        const CharWidths ResFontBase::GetDefaultCharWidths() const {
            return mFile->defaultWidth;
        }

        void ResFontBase::SetDefaultCharWidths(const CharWidths& widths) {
            mFile->defaultWidth = widths;
        }

        bool ResFontBase::SetAlternateChar(CharCode c) {
            const GlyphIndex index = FindGlyphIndex(c);
            if (index != cNoGlyph) {
                mFile->alterGlyph = index;
                return true;
            }
            return false;
        }

        void ResFontBase::SetLineFeed(int linefeed) {
            mFile->linefeed = static_cast< s16 >(linefeed);
        }

        f32 ResFontBase::GetCharWidth(CharCode c) const {
            return GetCharWidths(c).charWidth;
        }

        const GlyphWidths ResFontBase::GetCharWidths(CharCode c) const {
            GlyphWidths widths;
            if (mFit.widths(c, &widths)) {
                return widths;
            }
            return GetCharWidthsFromIndex(GetGlyphIndex(c));
        }

        f32 ResFontBase::GetKerning(CharCode left, CharCode right) const {
            return mFit.kern(left, right);
        }

        void ResFontBase::GetGlyph(Glyph* pGlyph, CharCode ch) const {
            if (mFit.glyph(ch, static_cast< f32 >(mFile->baselinePos), pGlyph)) {
                return;
            }
            GetGlyphFromIndex(pGlyph, GetGlyphIndex(ch));
        }

        bool ResFontBase::HasGlyph(CharCode c) const {
            return FindGlyphIndex(c) != cNoGlyph || (mFit.face != nullptr && mFit.face->find(c, nullptr) != nullptr);
        }

        FontEncoding ResFontBase::GetEncoding() const {
            return static_cast< FontEncoding >(mFile->encoding);
        }

        GlyphIndex ResFontBase::GetGlyphIndex(CharCode ch) const {
            const GlyphIndex index = FindGlyphIndex(ch);
            if (index != cNoGlyph) {
                return index;
            }
            // A no-break space (French "50 %") draws as the font's space; line breaking still keeps it.
            if (ch == 0x00A0 || ch == 0x202F) {
                const GlyphIndex space = FindGlyphIndex(0x20);
                if (space != cNoGlyph) {
                    return space;
                }
            }
            // Text that draws a code the font has no glyph for shows the alternate: said once a code, with the
            // font's cell (messagefont26 26x32, menufont64 59x63, cinemafont26 27x33): a tour in each language proves
            // its text drawable (tools/nebula_text.py --fonts checks the table against the game's fonts).
            bool first = false;
            if (ch < 0x10000) {
                u32& bits = mMissingLogged[ch >> 5];
                const u32 bit = 1u << (ch & 31u);
                first = (bits & bit) == 0;
                bits |= bit;
            } else {
                first = mMissingBeyondNum < cMissingBeyond;
                for (u32 i = 0; i < mMissingBeyondNum && first; i++) {
                    first = mMissingBeyond[i] != ch;
                }
                if (first) {
                    mMissingBeyond[mMissingBeyondNum++] = ch;
                }
            }
            if (ch >= 0x20 && first) {
                nebula_log("[font] no glyph U+%04X in the %ux%u font\n", static_cast< unsigned >(ch),
                             static_cast< unsigned >(mFile->cellWidth), static_cast< unsigned >(mFile->cellHeight));
            }
            return mFile->alterGlyph;
        }

        GlyphIndex* ResFontBase::GlyphSlot(CharCode c) const {
            // The last range whose first code is at or below c.
            u32 low = 0;
            u32 high = mTables.rangeNum;
            while (low < high) {
                const u32 middle = low + (high - low) / 2;
                if (mTables.pRanges[middle].first <= c) {
                    low = middle + 1;
                } else {
                    high = middle;
                }
            }
            if (low == 0) {
                return nullptr;
            }
            const FontCodeRange& rRange = mTables.pRanges[low - 1];
            return c <= rRange.last ? &mTables.pCodeGlyphs[rRange.entry + (c - rRange.first)] : nullptr;
        }

        GlyphIndex ResFontBase::FindGlyphIndex(CharCode ch) const {
            const GlyphIndex* pSlot = GlyphSlot(ch);
            return pSlot != nullptr ? *pSlot : cNoGlyph;
        }

        u32 ResFontBase::JoinCodes(const CodeSpan* pSpans, u32 spanNum, FontCodeRange* pRanges, u32* pEntryNum) const {
            // The spans by their first code, walked beside the ranges (by code already): the next item by first code
            // joins the range being made when it starts at most one code past that range's end.
            CodeSpan spans[cMaxCodeSpans];
            u32 spanCount = 0;
            for (u32 i = 0; i < spanNum && i < cMaxCodeSpans; i++) {
                u32 at = spanCount++;
                while (at > 0 && spans[at - 1].first > pSpans[i].first) {
                    spans[at] = spans[at - 1];
                    at--;
                }
                spans[at] = pSpans[i];
            }
            u32 count = 0;
            u32 entries = 0;
            u32 range = 0;
            u32 span = 0;
            bool open = false;
            CharCode first = 0;
            CharCode last = 0;
            for (;;) {
                const bool more = range < mTables.rangeNum || span < spanCount;
                CharCode itemFirst = 0;
                CharCode itemLast = 0;
                if (more) {
                    const bool fromRange =
                        span >= spanCount || (range < mTables.rangeNum && mTables.pRanges[range].first <= spans[span].first);
                    itemFirst = fromRange ? mTables.pRanges[range].first : spans[span].first;
                    itemLast = fromRange ? mTables.pRanges[range].last : spans[span].last;
                    if (fromRange) {
                        range++;
                    } else {
                        span++;
                    }
                    if (open && itemFirst <= last + 1) {
                        last = itemLast > last ? itemLast : last;
                        continue;
                    }
                }
                if (open) {
                    if (pRanges != nullptr) {
                        pRanges[count] = FontCodeRange{first, last, entries};
                    }
                    count++;
                    entries += last - first + 1;
                }
                if (!more) {
                    break;
                }
                open = true;
                first = itemFirst;
                last = itemLast;
            }
            *pEntryNum = entries;
            return count;
        }

        u32 ResFontBase::WidenedCodeBytes(const CodeSpan* pSpans, u32 spanNum) const {
            u32 entries = 0;
            const u32 ranges = JoinCodes(pSpans, spanNum, nullptr, &entries);
            return ranges * static_cast< u32 >(sizeof(FontCodeRange)) + entries * static_cast< u32 >(sizeof(GlyphIndex));
        }

        void ResFontBase::WidenCodes(const CodeSpan* pSpans, u32 spanNum, void* pMemory) {
            u32 entries = 0;
            FontCodeRange* const pRanges = static_cast< FontCodeRange* >(pMemory);
            const u32 rangeNum = JoinCodes(pSpans, spanNum, pRanges, &entries);
            GlyphIndex* const pEntries = reinterpret_cast< GlyphIndex* >(pRanges + rangeNum);
            // Each code's glyph as the lookup has it, before the new tables are handed to it.
            for (u32 r = 0; r < rangeNum; r++) {
                for (u32 k = 0; k <= pRanges[r].last - pRanges[r].first; k++) {
                    pEntries[pRanges[r].entry + k] = FindGlyphIndex(pRanges[r].first + k);
                }
            }
            mTables.pRanges = pRanges;
            mTables.rangeNum = rangeNum;
            mTables.pCodeGlyphs = pEntries;
        }

        const CharWidths& ResFontBase::GetCharWidthsFromIndex(GlyphIndex index) const {
            return index < mTables.glyphNum ? mTables.pGlyphs[index].widths : mFile->defaultWidth;
        }

        void ResFontBase::GetGlyphFromIndex(Glyph* pGlyph, GlyphIndex index) const {
            // A glyph past the table (an alternate the font lacks) draws the first.
            const FontGlyph& rGlyph = mTables.pGlyphs[index < mTables.glyphNum ? index : 0];
            const u32 sheet = rGlyph.sheet < mTables.sheetNum ? rGlyph.sheet : 0;
            pGlyph->pTexture = mTables.pSheets + sheet * mFile->sheetSize;
            pGlyph->pSheet = mSheets + sheet;
            pGlyph->widths = rGlyph.widths;
            pGlyph->height = mFile->cellHeight;
            pGlyph->sheetKind = static_cast< u8 >(mFile->sheetKind);
            pGlyph->texWidth = mFile->sheetWidth;
            pGlyph->texHeight = mFile->sheetHeight;
            pGlyph->cellX = rGlyph.cellX;
            pGlyph->cellY = rGlyph.cellY;
            pGlyph->scale = 1.0f;
            pGlyph->lift = 0.0f;
            pGlyph->fieldRange = mFile->fieldRange;
            pGlyph->grow = 0.0f;
            pGlyph->ring = 0.0f;
            pGlyph->top = Color8();
            pGlyph->bottom = Color8();
            pGlyph->pIcon = mIcons != nullptr && index >= mIconFirst && index < mTables.glyphNum ? &mIcons[index - mIconFirst] : nullptr;
        }
    };  // namespace detail
}  // namespace Ui
