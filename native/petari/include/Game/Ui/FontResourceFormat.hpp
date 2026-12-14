#pragma once

#include <stddef.h>

#include <NebulaGpu.h>
#include <nebula_math.h>

// A font as the importer writes it (crates/nebula-import cook/native_data.rs font_write, "NFNT" version 3): host-order
// numbers, every place an offset from the file's start. A code point finds its range by a binary search (the ranges
// are by code, apart), then its glyph in the range's run of entries; a glyph names its sheet, its cell and its widths.
namespace Ui {
    // A glyph's place in its font's glyph table.
    typedef u32 GlyphIndex;

    // A glyph's widths in the font's pixels: where its cell starts right of the pen, its cell's inked width, the pen's
    // step.
    struct CharWidths {
        s16 left;
        u16 glyphWidth;
        s16 charWidth;
    };

    struct FontGlyph {
        u16 sheet;
        u16 cellX;  // the cell's first pixel in the sheet, source pixels
        u16 cellY;
        CharWidths widths;
    };

    // Codes first to last have the glyphs entries[entry] on (cNoGlyph: none).
    struct FontCodeRange {
        u32 first;
        u32 last;
        u32 entry;
    };

    struct FontFile {
        char signature[4];  // "NFNT"
        u32 version;        // cFontVersion
        u32 fileSize;
        u8 fontType;
        u8 encoding;
        // The sheets' distance range in their texels (nebula-import cook::distance: intensity sheets are signed
        // distance fields, the edge at one half); 0 when they are pictures.
        u8 fieldRange;
        u8 reserved0;
        s16 linefeed;
        u16 height;
        u16 width;
        u16 ascent;
        u16 cellWidth;
        u16 cellHeight;
        s16 baselinePos;
        u16 maxCharWidth;
        CharWidths defaultWidth;
        u16 sheetKind;  // how the glyph writer draws the sheets (SheetKind)
        GlyphIndex alterGlyph;  // the glyph a code without one draws
        u16 sheetNum;
        u16 sheetWidth;  // source pixels (a distance sheet's record is larger; coordinates divide by these)
        u16 sheetHeight;
        u16 sheetRow;  // cells across and down a sheet
        u16 sheetLine;
        u16 reserved1;
        u32 sheetSize;  // bytes from one sheet's record to the next
        u32 glyphNum;
        u32 rangeNum;
        u32 ranges;      // FontCodeRange[rangeNum]
        u32 codeGlyphs;  // GlyphIndex: the ranges' entries
        u32 glyphs;      // FontGlyph[glyphNum]
        u32 sheets;      // the records, sheetSize apart
        u32 reserved2[3];
    };

    const u32 cFontVersion = 3;  // version 4: OutlineFont.hpp, the same header with other glyphs
    const GlyphIndex cNoGlyph = 0xFFFFFFFFu;
    static_assert(sizeof(CharWidths) == 6 && sizeof(FontGlyph) == 12 && sizeof(FontCodeRange) == 12, "the importer's records");
    static_assert(sizeof(FontFile) == 0x60 && offsetof(FontFile, linefeed) == 0x10 && offsetof(FontFile, defaultWidth) == 0x20 &&
                      offsetof(FontFile, alterGlyph) == 0x28 && offsetof(FontFile, sheetSize) == 0x38 && offsetof(FontFile, rangeNum) == 0x40 &&
                      offsetof(FontFile, ranges) == 0x44 && offsetof(FontFile, sheets) == 0x50,
                  "the importer's header");
}  // namespace Ui
