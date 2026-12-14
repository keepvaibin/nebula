// SPDX-License-Identifier: GPL-3.0-only
// A character past U+FFFF drawn from a test font (P-187): the font the cook writes (font_code_points_fixture.inc,
// crates/nebula-import cook/font_cook_tests.rs code_points_font, which that crate's test
// the_game_reads_the_font_the_cook_writes keeps equal to the cook's bytes) loaded as the game loads its fonts (ResFont),
// and text read with the font's reader (CharStrmReader): U+1F600 finds its own glyph, cell and widths from UTF-16 (a
// surrogate pair) and from UTF-8 (four bytes); a code the font lacks draws the alternate; the picture font's widening
// (ResFontBase::WidenCodes, NebulaIcons) keeps every code's glyph and gives its spans entries.
#include "Game/Ui/GlyphInk.hpp"
#include "Game/Ui/ResFont.hpp"
#include <nebula_cooked_texture.h>

#include <stdio.h>
#include <string.h>
#include <vector>

extern "C" void nebula_log(const char* format, ...) {
    (void)format;
}

// The fonts here have no outlines to draw from.
extern "C" const struct NebulaHostServices* nebula_host(void) {
    return nullptr;
}

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, u32 value) {
        if (!ok) {
            printf("FAIL %s (%u)\n", pWhat, static_cast< unsigned >(value));
            sFailures++;
        }
    }

    alignas(32) u8 sFont[] = {
#include "font_code_points_fixture.inc"
    };

    // The fixture's codes in order: the space glyph 0, "A" 1, U+1F600 2.
    const Ui::CharCode cSmile = 0x1F600;

    void testTheFontFindsCodePoints(Ui::ResFont& rFont) {
        const Ui::FontFile& rFile = *rFont.GetFile();
        expect(rFile.version == Ui::cFontVersion && rFile.glyphNum >= 3, "the cook's font", rFile.glyphNum);
        expect(rFont.FindGlyphIndex(0x20) == 0 && rFont.FindGlyphIndex(0x41) == 1 && rFont.FindGlyphIndex(cSmile) == 2,
               "each code's glyph", rFont.FindGlyphIndex(cSmile));
        expect(rFont.HasGlyph(cSmile) && !rFont.HasGlyph(cSmile + 1) && !rFont.HasGlyph(cSmile - 1) && !rFont.HasGlyph(0x42) &&
                   !rFont.HasGlyph(0x10FFFF),
               "only the codes it maps", 0);
        // At 8 pixels an em: the glyph's ink 0 to 7 pixels with its 2 of margin each side, its pen step 900 units.
        const Ui::GlyphWidths widths = rFont.GetCharWidths(cSmile);
        expect(widths.left == -2 && widths.glyphWidth == 11 && widths.charWidth == 7, "U+1F600's widths", widths.glyphWidth);
        Ui::Glyph glyph;
        rFont.GetGlyph(&glyph, cSmile);
        // The third cell across: two cells of 11 pixels and their gaps before it.
        expect(glyph.cellX == 2 * (rFile.cellWidth + 1) + 1 && glyph.cellY == 1 && glyph.widths.charWidth == 7, "U+1F600's cell",
               glyph.cellX);
        expect(glyph.pTexture == rFont.GetTables().pSheets, "on the first sheet", 0);
        // The sheet as its font set it up at load (P-155): its image, size and a clamped linear sampler, decided once.
        expect(glyph.pSheet != nullptr && glyph.pSheet->site.mImage == glyph.pTexture && glyph.pSheet->site.mWidth == rFile.sheetWidth &&
                   glyph.pSheet->site.mHeight == rFile.sheetHeight,
               "the glyph names its sheet", 0);
        const NebulaModelSampler want = nebula_sampler_from_codes(NEBULA_WRAP_CLAMP, NEBULA_WRAP_CLAMP, NEBULA_FILTER_LINEAR,
                                                                  NEBULA_FILTER_LINEAR, 0, 0.0f, 0.0f, 0.0f);
        expect(glyph.pSheet != nullptr && memcmp(&glyph.pSheet->site.mSampler, &want, sizeof(want)) == 0, "the sheet's sampler, decided at load", 0);
        expect(rFont.GetGlyphIndex(cSmile + 1) == rFile.alterGlyph, "a code it lacks draws the alternate", rFile.alterGlyph);
    }

    void testTheReaderGivesCodePoints(const Ui::ResFont& rFont) {
        expect(rFont.GetEncoding() == Ui::FONT_ENCODING_UTF16, "the font reads UTF-16", rFont.GetEncoding());
        Ui::CharStrmReader reader = rFont.GetCharStrmReader();
        const char16_t cText[] = u"A\U0001F600 \xD800";
        reader.Set(cText);
        const Ui::CharCode a = reader.Next();
        const Ui::CharCode smile = reader.Next();
        expect(a == 0x41 && smile == cSmile && reader.GetCurrentPos() == cText + 3, "a surrogate pair is one code point", smile);
        const Ui::CharCode space = reader.Next();
        const Ui::CharCode lone = reader.Next();
        expect(space == 0x20 && lone == 0xD800 && reader.GetCurrentPos() == cText + 5, "a lone surrogate keeps its value", lone);

        Ui::CharStrmReader utf8(&Ui::CharStrmReader::ReadNextCharUTF8);
        const char cBytes[] = "A\xF0\x9F\x98\x80\xC3\xA9\xE3\x81\x82\x80";
        utf8.Set(cBytes);
        const Ui::CharCode codes[] = {utf8.Next(), utf8.Next(), utf8.Next(), utf8.Next(), utf8.Next()};
        expect(codes[0] == 0x41 && codes[1] == cSmile && codes[2] == 0xE9 && codes[3] == 0x3042 && codes[4] == 0xFFFD &&
                   utf8.GetCurrentPos() == cBytes + 11,
               "UTF-8 of one to four bytes; a stray continuation byte is U+FFFD", codes[1]);
    }

    void testWideningKeepsTheCodes(Ui::ResFont& rFont) {
        const Ui::ResFont::CodeSpan spans[2] = {{0xE000, 0xE00F}, {0x30, 0x49}};
        std::vector< u32 > memory(rFont.WidenedCodeBytes(spans, 2) / sizeof(u32) + 1);
        const u32 before = rFont.GetTables().rangeNum;
        rFont.WidenCodes(spans, 2, memory.data());
        // The space; 0x30 to 0x49 joined with "A"'s; the keys' span; U+1F600.
        expect(before == 3 && rFont.GetTables().rangeNum == 4, "the spans join the ranges they meet", rFont.GetTables().rangeNum);
        expect(rFont.FindGlyphIndex(0x20) == 0 && rFont.FindGlyphIndex(0x41) == 1 && rFont.FindGlyphIndex(cSmile) == 2,
               "every code keeps its glyph", rFont.FindGlyphIndex(0x41));
        expect(rFont.GlyphSlot(0x30) != nullptr && *rFont.GlyphSlot(0x30) == Ui::cNoGlyph && rFont.GlyphSlot(0xE00F) != nullptr &&
                   rFont.GlyphSlot(0xE010) == nullptr && rFont.GlyphSlot(0x2F) == nullptr,
               "each span's codes have an entry, none past them", 0);
        *rFont.GlyphSlot(0xE003) = 1;
        expect(rFont.FindGlyphIndex(0xE003) == 1 && rFont.FindGlyphIndex(0xE004) == Ui::cNoGlyph, "an entry set is the code's glyph", 0);
    }

    // A font's owner hands it a block of more sheets (its own first, copied) and glyphs on them: each glyph
    // names the record of its sheet in the new block, so the writer draws what was painted there.
    void testMoreSheetsHandedOver(Ui::ResFont& rFont) {
        const Ui::FontFile& rFile = *rFont.GetFile();
        const Ui::ResFont::Tables old = rFont.GetTables();
        const u32 sheets = old.sheetNum + 2u;
        std::vector< u8 > block(static_cast< size_t >(sheets) * rFile.sheetSize);
        memcpy(block.data(), old.pSheets, static_cast< size_t >(old.sheetNum) * rFile.sheetSize);
        std::vector< Ui::FontGlyph > glyphs(old.pGlyphs, old.pGlyphs + old.glyphNum);
        Ui::FontGlyph added = glyphs[0];
        added.sheet = static_cast< u16 >(sheets - 1u);
        glyphs.push_back(added);
        Ui::ResFont::Tables tables = old;
        tables.pSheets = block.data();
        tables.sheetNum = static_cast< u16 >(sheets);
        tables.pGlyphs = glyphs.data();
        tables.glyphNum = static_cast< u32 >(glyphs.size());
        rFont.SetTables(tables);
        Ui::Glyph glyph;
        rFont.GetGlyphFromIndex(&glyph, static_cast< Ui::GlyphIndex >(glyphs.size() - 1u));
        const u8* const pLast = block.data() + static_cast< size_t >(sheets - 1u) * rFile.sheetSize;
        expect(glyph.pTexture == pLast && glyph.pSheet != nullptr && glyph.pSheet->site.mImage == pLast,
               "a glyph on an added sheet names that sheet's record", 0);
        rFont.GetGlyphFromIndex(&glyph, 0);
        expect(glyph.pSheet != nullptr && glyph.pSheet->site.mImage == block.data(), "the first sheet's record is the new block's", 0);
        rFont.SetTables(old);
    }

    // NebulaIcons gives the picture font glyphs past its own that are icons of shapes: each draws its icon in the glyph's
    // box, its ink is the shapes', and the font's own glyphs stay pictures.
    void testIconsAreGlyphs(Ui::ResFont& rFont) {
        const Ui::ResFont::Tables old = rFont.GetTables();
        std::vector< Ui::FontGlyph > glyphs(old.pGlyphs, old.pGlyphs + old.glyphNum);
        glyphs.push_back(glyphs[0]);
        glyphs.push_back(glyphs[0]);
        Ui::ResFont::Tables tables = old;
        tables.pGlyphs = glyphs.data();
        tables.glyphNum = static_cast< u32 >(glyphs.size());
        rFont.SetTables(tables);
        static Ui::IconInk ink(20.0f, 30.0f);
        ink.add(Ui::IconInk::box(8.0f, 12.0f, 5.0f, 6.0f, 1.0f, Ui::IconColour{1.0f, 1.0f, 1.0f, 1.0f}));
        const Ui::Icon icons[2] = {Ui::Icon(), ink.icon()};
        rFont.SetIcons(old.glyphNum, icons);
        Ui::Glyph glyph;
        rFont.GetGlyphFromIndex(&glyph, static_cast< Ui::GlyphIndex >(old.glyphNum + 1u));
        expect(glyph.pIcon == &icons[1] && glyph.pSheet != nullptr, "a glyph past the font's own draws its icon", 0);
        Ui::InkBox box;
        expect(Ui::glyphInk(glyph, Ui::INK_WHOLE, &box) && box.left == 3.0f && box.right == 13.0f && box.top == 6.0f && box.bottom == 18.0f,
               "an icon's ink is its shapes' box", 0);
        rFont.GetGlyphFromIndex(&glyph, static_cast< Ui::GlyphIndex >(old.glyphNum));
        expect(glyph.pIcon == &icons[0] && !Ui::glyphInk(glyph, Ui::INK_WHOLE, &box), "an icon of nothing has no ink", 0);
        rFont.GetGlyphFromIndex(&glyph, static_cast< Ui::GlyphIndex >(old.glyphNum - 1u));
        expect(glyph.pIcon == nullptr, "the font's own glyph stays a picture", 0);
        rFont.GetGlyphFromIndex(&glyph, static_cast< Ui::GlyphIndex >(old.glyphNum + 2u));
        expect(glyph.pIcon == nullptr, "a glyph past the icons is none of them", 0);
        rFont.SetIcons(0, nullptr);
        rFont.SetTables(old);
    }
}  // namespace

int main() {
    // The font keeps a bit for each code below U+10000 it has logged: 8 KiB, kept off the stack.
    static Ui::ResFont font;
    expect(font.SetResource(sFont), "the font loads", 0);
    if (font.GetFile() == nullptr) {
        printf("FAIL the font does not load\n");
        return 1;
    }
    testTheFontFindsCodePoints(font);
    testTheReaderGivesCodePoints(font);
    testWideningKeepsTheCodes(font);
    testMoreSheetsHandedOver(font);
    testIconsAreGlyphs(font);
    if (sFailures == 0) {
        printf("Font code point tests passed\n");
    }
    return sFailures != 0;
}
