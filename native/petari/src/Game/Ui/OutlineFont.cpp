#include "Game/Ui/OutlineFont.hpp"
#include "Game/Ui/GlyphInk.hpp"
#include "Game/Ui/ResFontBase.hpp"
#include "Game/Util/Table.hpp"
#include <nebula_cooked_texture.h>
#include <nebula_game_api.h>
#include <nebula_module.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>

extern "C" const NebulaHostServices* nebula_host(void);

namespace Ui {
    namespace {
        const u64 cMostFile = 256ull << 20;

        // Whether `count` records of `size` bytes from `at` lie in a file of `bytes`.
        bool within(u64 at, u64 count, u64 size, u64 bytes) {
            return at <= bytes && count * size <= bytes - at;
        }

        // Every place and number the file names, inside it.
        bool isWhole(const FontFile& rFile, const u8* pBase, u64 size) {
            if (memcmp(rFile.signature, "NFNT", 4) != 0 || rFile.version != cOutlineFontVersion || rFile.fileSize > size ||
                rFile.sheetKind != SHEET_FIELDS || rFile.fieldRange < 2 || rFile.height == 0 || rFile.sheetNum == 0 ||
                rFile.sheetWidth == 0 || rFile.sheetHeight == 0 || rFile.glyphNum == 0 || rFile.rangeNum == 0) {
                return false;
            }
            const u64 texels = static_cast< u64 >(rFile.sheetWidth) * rFile.sheetHeight * 4u;
            if (rFile.sheetSize < NEBULA_TEXTURE_HEADER + texels || !within(rFile.sheets, rFile.sheetNum, rFile.sheetSize, size) ||
                !within(rFile.glyphs, rFile.glyphNum, sizeof(OutlineGlyph), size) ||
                !within(rFile.ranges, rFile.rangeNum, sizeof(FontCodeRange), size) || (rFile.glyphs & 3u) != 0 || (rFile.ranges & 3u) != 0 ||
                (rFile.codeGlyphs & 3u) != 0) {
                return false;
            }
            for (u32 i = 0; i < rFile.sheetNum; i++) {
                const NebulaTexture* const pRecord = nebula_texture_record(pBase + rFile.sheets + static_cast< u64 >(i) * rFile.sheetSize);
                if (pRecord == nullptr || pRecord->layout != NEBULA_TEXTURE_RGBA8 || pRecord->width != rFile.sheetWidth ||
                    pRecord->height != rFile.sheetHeight) {
                    return false;
                }
            }
            const OutlineGlyph* const pGlyphs = reinterpret_cast< const OutlineGlyph* >(pBase + rFile.glyphs);
            for (u32 i = 0; i < rFile.glyphNum; i++) {
                const OutlineGlyph& g = pGlyphs[i];
                const bool real = std::isfinite(g.advance) && std::isfinite(g.left) && std::isfinite(g.top) && std::isfinite(g.right) &&
                                  std::isfinite(g.bottom);
                if (!real || g.sheet >= rFile.sheetNum || g.atlasRight > rFile.sheetWidth || g.atlasBottom > rFile.sheetHeight ||
                    g.atlasLeft > g.atlasRight || g.atlasTop > g.atlasBottom) {
                    return false;
                }
            }
            const FontCodeRange* const pRanges = reinterpret_cast< const FontCodeRange* >(pBase + rFile.ranges);
            for (u32 i = 0; i < rFile.rangeNum; i++) {
                const FontCodeRange& r = pRanges[i];
                if (r.last < r.first || r.last > 0x10FFFF || (i != 0 && r.first <= pRanges[i - 1].last) ||
                    !within(rFile.codeGlyphs, static_cast< u64 >(r.entry) + (r.last - r.first) + 1u, sizeof(GlyphIndex), size)) {
                    return false;
                }
                const GlyphIndex* const pEntries = reinterpret_cast< const GlyphIndex* >(pBase + rFile.codeGlyphs) + r.entry;
                for (u32 k = 0; k <= r.last - r.first; k++) {
                    if (pEntries[k] != cNoGlyph && pEntries[k] >= rFile.glyphNum) {
                        return false;
                    }
                }
            }
            return true;
        }

        bool isNoBreakSpace(CharCode ch) {
            return ch == 0x00A0 || ch == 0x202F;
        }
    }  // namespace

    OutlineFile::OutlineFile() : mFile(nullptr), mBase(nullptr), mSheets(nullptr) {
    }

    OutlineFile::~OutlineFile() {
        ::free(mSheets);
    }

    bool OutlineFile::open(const void* pData, u64 size) {
        ::free(mSheets);
        mSheets = nullptr;
        mFile = nullptr;
        mBase = nullptr;
        const FontFile* const pFile = static_cast< const FontFile* >(pData);
        if (pData == nullptr || size < sizeof(FontFile) || size > cMostFile || !isWhole(*pFile, static_cast< const u8* >(pData), size)) {
            return false;
        }
        // Kept for as long as the file is, in no arena.
        mSheets = static_cast< GlyphSheet* >(::malloc(pFile->sheetNum * sizeof(GlyphSheet)));
        if (mSheets == nullptr) {
            return false;
        }
        mFile = pFile;
        // Only read: a sheet's image is handed to the writer as every font's is.
        mBase = const_cast< u8* >(static_cast< const u8* >(pData));
        for (u32 i = 0; i < pFile->sheetNum; i++) {
            makeGlyphSheet(mSheets[i], sheetImage(i), pFile->sheetWidth, pFile->sheetHeight);
        }
        return true;
    }

    const OutlineGlyph* OutlineFile::find(CharCode ch) const {
        if (mFile == nullptr) {
            return nullptr;
        }
        const FontCodeRange* const pRanges = reinterpret_cast< const FontCodeRange* >(mBase + mFile->ranges);
        // The last range whose first code is at or below ch.
        u32 low = 0;
        u32 high = mFile->rangeNum;
        while (low < high) {
            const u32 middle = low + (high - low) / 2;
            if (pRanges[middle].first <= ch) {
                low = middle + 1;
            } else {
                high = middle;
            }
        }
        if (low == 0 || ch > pRanges[low - 1].last) {
            return nullptr;
        }
        const FontCodeRange& rRange = pRanges[low - 1];
        const GlyphIndex index = reinterpret_cast< const GlyphIndex* >(mBase + mFile->codeGlyphs)[rRange.entry + (ch - rRange.first)];
        return index != cNoGlyph ? reinterpret_cast< const OutlineGlyph* >(mBase + mFile->glyphs) + index : nullptr;
    }

    KernPairs::~KernPairs() {
        ::free(mPairs);
    }

    void KernPairs::read(const void* pTable) {
        ::free(mPairs);
        mPairs = nullptr;
        mCount = 0;
        ::Table table;
        if (pTable == nullptr || !table.attach(pTable)) {
            return;
        }
        const s32 leftAt = table.searchItemInfo("left");
        const s32 rightAt = table.searchItemInfo("right");
        const s32 xAt = table.searchItemInfo("x");
        const u32 rows = static_cast< u32 >(table.getNumEntries());
        const u32 most = rows < cMost ? rows : cMost;
        if (leftAt < 0 || rightAt < 0 || xAt < 0 || most == 0) {
            return;
        }
        mPairs = static_cast< Pair* >(::malloc(most * sizeof(Pair)));
        for (u32 r = 0; mPairs != nullptr && r < most; r++) {
            s32 left = 0;
            s32 right = 0;
            s32 x = 0;
            const int row = static_cast< int >(r);
            if (table.getValueFast(row, leftAt, &left) && table.getValueFast(row, rightAt, &right) && table.getValueFast(row, xAt, &x) &&
                left > 0 && left <= 0xFFFF && right > 0 && right <= 0xFFFF && x != 0) {
                mPairs[mCount++] = Pair{static_cast< u32 >(left) << 16 | static_cast< u32 >(right), x};
            }
        }
        std::sort(mPairs, mPairs + mCount, [](const Pair& rA, const Pair& rB) { return rA.codes < rB.codes; });
    }

    s32 KernPairs::find(CharCode left, CharCode right) const {
        // The table holds codes up to U+FFFF (the cook kerns below U+3000).
        if (left > 0xFFFF || right > 0xFFFF) {
            return 0;
        }
        const u32 codes = static_cast< u32 >(left) << 16 | static_cast< u32 >(right);
        u32 low = 0;
        u32 high = mCount;
        while (low < high) {
            const u32 middle = low + (high - low) / 2u;
            if (mPairs[middle].codes < codes) {
                low = middle + 1u;
            } else {
                high = middle;
            }
        }
        return low < mCount && mPairs[low].codes == codes ? mPairs[low].x : 0;
    }

    bool OutlineFace::open(const void* pSet, u64 setSize, const void* pWide, u64 wideSize, const void* pKerns) {
        mWideOpen = false;
        if (!mSet.open(pSet, setSize)) {
            return false;
        }
        // The region's others are drawn at the language's own measure: a file of another one is not used.
        mWideOpen = mWide.open(pWide, wideSize) && mWide.header()->height == mSet.header()->height &&
                    mWide.header()->fieldRange == mSet.header()->fieldRange;
        mKerns.read(pKerns);
        return true;
    }

    const OutlineGlyph* OutlineFace::find(CharCode ch, const OutlineFile** ppFile) const {
        const CharCode code = isNoBreakSpace(ch) ? 0x20 : ch;
        const OutlineFile* pFile = &mSet;
        const OutlineGlyph* pGlyph = mSet.find(code);
        if (pGlyph == nullptr && mWideOpen) {
            pFile = &mWide;
            pGlyph = mWide.find(code);
        }
        if (pGlyph != nullptr && ppFile != nullptr) {
            *ppFile = pFile;
        }
        return pGlyph;
    }

    const OutlineFace* OutlineFace::session() {
        // Made at the first font's load (the game's start, one thread) and kept for the process.
        static OutlineFace* spFace;
        static bool sAsked;
        if (!sAsked) {
            sAsked = true;
            const NebulaHostServices* const pHost = nebula_host();
            uint64_t sizes[3] = {};  // text_font's own type (nebula_game_api.h): u64 is another type where long is 64 bits
            const void* pParts[3] = {};
            for (u32 part = 0; part < 3; part++) {
                pParts[part] = pHost->text_font(pHost->user, part, &sizes[part]);
            }
            void* const pMemory = ::malloc(sizeof(OutlineFace));
            OutlineFace* const pFace = pMemory != nullptr ? new (pMemory) OutlineFace() : nullptr;
            if (pFace != nullptr && pFace->open(pParts[NEBULA_TEXT_FONT_SET], sizes[NEBULA_TEXT_FONT_SET], pParts[NEBULA_TEXT_FONT_WIDE],
                            sizes[NEBULA_TEXT_FONT_WIDE], pParts[NEBULA_TEXT_FONT_KERNING])) {
                spFace = pFace;
            }
        }
        return spFace;
    }

    namespace {
        // A letter both draw, as tall in each as its capitals are: the first of these the two have.
        const CharCode cMeasured[] = {'H', '0', 'A', 0x65E5};
        // A script's letters: where it counts (at least `least` in both), the face's mean advance stays within the font's.
        struct Script {
            CharCode first;
            CharCode last;
            u32 least;
            bool dense;  // many strokes to a letter: they close when grown as far as a Latin letter's
        };
        const Script cScripts[] = {
            {'A', 'Z', 20, false},        {'a', 'z', 20, false},          {'0', '9', 8, false},
            {0x3041, 0x30FE, 20, true},   {0x4E00, 0x9FFF, 20, true},     {0xAC00, 0xD7A3, 20, true},
        };
        const f32 cMostGrow = 1.25f;
        const f32 cMostDenseGrow = 0.5f;
        const f32 cMostTrack = 4.0f;

        // The field's own pixels: the glyph as its file has it, for measuring.
        void ownGlyph(const OutlineFile& rFile, const OutlineGlyph& rFrom, Glyph* pGlyph) {
            const FontFile& rHeader = *rFile.header();
            *pGlyph = Glyph();
            pGlyph->pTexture = rFile.sheetImage(rFrom.sheet);
            pGlyph->pSheet = rFile.sheet(rFrom.sheet);
            pGlyph->widths.left = rFrom.left;
            pGlyph->widths.glyphWidth = static_cast< f32 >(rFrom.atlasRight - rFrom.atlasLeft);
            pGlyph->widths.charWidth = rFrom.advance;
            pGlyph->height = static_cast< u16 >(rFrom.atlasBottom - rFrom.atlasTop);
            pGlyph->sheetKind = SHEET_FIELDS;
            pGlyph->texWidth = rHeader.sheetWidth;
            pGlyph->texHeight = rHeader.sheetHeight;
            pGlyph->cellX = rFrom.atlasLeft;
            pGlyph->cellY = rFrom.atlasTop;
            pGlyph->fieldRange = rHeader.fieldRange;
        }

        u8 channel(f32 value) {
            return static_cast< u8 >(value <= 0.0f ? 0 : value >= 255.0f ? 255 : static_cast< s32 >(value + 0.5f));
        }
    }  // namespace

    bool OutlineFit::measure(const detail::ResFontBase& rFont, const OutlineFace& rFace) {
        for (const CharCode letter : cMeasured) {
            const OutlineFile* pFile = nullptr;
            const OutlineGlyph* const pOutline = rFace.find(letter, &pFile);
            if (pOutline == nullptr || rFont.FindGlyphIndex(letter) == cNoGlyph) {
                continue;
            }
            Glyph theirs;
            Glyph ours;
            InkBox letterBox;
            InkBox wholeBox;
            InkBox ourBox;
            rFont.GetGlyphFromIndex(&theirs, rFont.FindGlyphIndex(letter));
            ownGlyph(*pFile, *pOutline, &ours);
            if (!glyphInk(theirs, INK_LETTER, &letterBox) || !glyphInk(theirs, INK_WHOLE, &wholeBox) || !glyphInk(ours, INK_WHOLE, &ourBox)) {
                continue;
            }
            const f32 tall = (letterBox.bottom - letterBox.top) / (ourBox.bottom - ourBox.top);
            bool dense = false;
            f32 narrowest = 1e9f;  // the font's mean advance over the face's, over the scripts
            f32 narrowestAdvance = 0.0f;
            for (const Script& rScript : cScripts) {
                f32 font = 0.0f;
                f32 face = 0.0f;
                u32 count = 0;
                for (CharCode ch = rScript.first; ch <= rScript.last; ch++) {
                    const GlyphIndex index = rFont.FindGlyphIndex(ch);
                    const OutlineGlyph* const pGlyph = index != cNoGlyph ? rFace.set().find(ch) : nullptr;
                    if (pGlyph != nullptr) {
                        font += static_cast< f32 >(rFont.GetCharWidthsFromIndex(index).charWidth);
                        face += pGlyph->advance;
                        count++;
                    }
                }
                if (count < rScript.least || face <= 0.0f) {
                    continue;
                }
                dense = dense || rScript.dense;
                if (font / face < narrowest) {
                    narrowest = font / face;
                    narrowestAdvance = face / static_cast< f32 >(count);
                }
            }
            if (narrowestAdvance <= 0.0f) {
                return false;  // no script to measure the widths by
            }
            this->face = &rFace;
            const f32 most = dense ? cMostDenseGrow : cMostGrow;
            const f32 wanted = (glyphStroke(theirs) / tall - glyphStroke(ours)) * 0.5f;
            grow = wanted < 0.0f ? 0.0f : wanted > most ? most : wanted;
            track = grow;
            const f32 wide = narrowest * narrowestAdvance / (narrowestAdvance + track);
            // Grown ink is taller by what it grew above and below.
            const f32 tallGrown = (letterBox.bottom - letterBox.top) / (ourBox.bottom - ourBox.top + 2.0f * grow);
            scale = tallGrown < wide ? tallGrown : wide;
            // Half of what the font's letters are still wider by goes between the face's.
            const f32 room = (narrowest * narrowestAdvance / scale - narrowestAdvance) * 0.5f;
            track = room < grow ? grow : room > cMostTrack ? cMostTrack : room;
            const f32 margin = ((wholeBox.right - wholeBox.left) - (letterBox.right - letterBox.left)) * 0.5f;
            ring = margin > 0.25f ? margin / scale : 0.0f;
            top = Color8();
            bottom = Color8();
            f32 upper[3];
            f32 lower[3];
            if (theirs.sheetKind == SHEET_COLOUR && glyphColour(theirs, 0.0f, 0.4f, 160, upper) && glyphColour(theirs, 0.6f, 1.0f, 160, lower)) {
                // The two means lie at a fifth and at four fifths of the way down.
                u8 ends[2][3];
                for (u32 c = 0; c < 3; c++) {
                    const f32 slope = (lower[c] - upper[c]) / 0.6f;
                    ends[0][c] = channel(upper[c] - slope * 0.2f);
                    ends[1][c] = channel(lower[c] + slope * 0.2f);
                }
                top = Color8(ends[0][0], ends[0][1], ends[0][2], 255);
                bottom = Color8(ends[1][0], ends[1][1], ends[1][2], 255);
            }
            return true;
        }
        return false;
    }

    bool OutlineFit::widths(CharCode ch, GlyphWidths* pWidths) const {
        const OutlineGlyph* const pGlyph = face != nullptr ? face->find(ch, nullptr) : nullptr;
        if (pGlyph == nullptr) {
            return false;
        }
        pWidths->left = (pGlyph->left + track * 0.5f) * scale;
        pWidths->glyphWidth = (pGlyph->right - pGlyph->left) * scale;
        pWidths->charWidth = (pGlyph->advance + track) * scale;
        return true;
    }

    bool OutlineFit::glyph(CharCode ch, f32 baseline, Glyph* pGlyph) const {
        const OutlineFile* pFile = nullptr;
        const OutlineGlyph* const pFrom = face != nullptr ? face->find(ch, &pFile) : nullptr;
        if (pFrom == nullptr) {
            return false;
        }
        ownGlyph(*pFile, *pFrom, pGlyph);
        pGlyph->widths.left = (pFrom->left + track * 0.5f) * scale;
        pGlyph->widths.charWidth = (pFrom->advance + track) * scale;
        pGlyph->scale = scale;
        pGlyph->lift = baseline - pFrom->top * scale;
        pGlyph->grow = grow;
        pGlyph->ring = ring;
        pGlyph->top = top;
        pGlyph->bottom = bottom;
        return true;
    }

    f32 OutlineFit::kern(CharCode left, CharCode right) const {
        return face != nullptr ? static_cast< f32 >(face->kern(left, right)) * scale : 0.0f;
    }
}  // namespace Ui
