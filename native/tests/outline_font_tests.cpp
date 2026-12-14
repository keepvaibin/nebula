// SPDX-License-Identifier: GPL-3.0-only
// The game's text drawn from outlines (Game/Ui/OutlineFont.hpp): a version 4 file is read whole or refused, a game font
// takes the letters a face holds in its own place and size and keeps the rest, and what they are grown, ringed and coloured
// by is measured from its own pictures. The files are made here, their letters boxes: the game font's sheets as
// cook::distance and the disc have them, the face's as nebula-import cook/font_cook.rs outline_font writes them.
#include "Game/Ui/GlyphInk.hpp"
#include "Game/Ui/OutlineFont.hpp"
#include "Game/Ui/ResFont.hpp"
#include <nebula_cooked_texture.h>
#include <nebula_game_api.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

extern "C" void nebula_log(const char* format, ...) {
    (void)format;
}

namespace {
    int sFailures;

    void expect(bool ok, const char* pWhat, double value = 0.0) {
        if (!ok) {
            printf("FAIL %s (%f)\n", pWhat, value);
            sFailures++;
        }
    }

    bool near(double a, double b, double by) {
        return fabs(a - b) <= by;
    }

    // What the session's host gives (NebulaHostServices::text_font).
    std::vector< u8 > sParts[3];
    u32 sAsked;

    const void* hostFont(void* pUser, uint32_t part, uint64_t* pSize) {
        (void)pUser;
        sAsked++;
        *pSize = part < 3 ? sParts[part].size() : 0;
        return *pSize != 0 ? sParts[part].data() : nullptr;
    }

    template < typename T >
    void put(std::vector< u8 >& rOut, const T& rValue) {
        const u8* const p = reinterpret_cast< const u8* >(&rValue);
        rOut.insert(rOut.end(), p, p + sizeof(T));
    }

    struct Letter {
        u32 code;
        f32 left;  // the ink's box from the pen on the baseline, y up, in the font's pixels
        f32 top;
        f32 right;
        f32 bottom;
        f32 advance;
    };

    u8 distanceAt(f32 x, f32 y, f32 left, f32 top, f32 right, f32 bottom, f32 range) {
        const f32 across = fminf(x - left, right - x);
        const f32 down = fminf(y - top, bottom - y);
        const f32 d = across < 0.0f && down < 0.0f ? -hypotf(across, down) : fminf(across, down);
        return static_cast< u8 >(fminf(fmaxf((d / range + 0.5f) * 255.0f + 0.5f, 0.0f), 255.0f));
    }

    const u32 cSheet = 512;
    const u32 cGap = 2;

    // A font of either version: the codes one range each, their cells side by side in rows on one sheet. Version 4: cells
    // around the ink and the field's spread. Version 3: whole cells of `cell` pixels under a baseline `base` from their top,
    // their sheets intensities (kind 0), or a letter in a ring `ring` wide (kind 1), or a picture in colours (kind 2).
    std::vector< u8 > makeFont(u32 version, u16 kind, const std::vector< Letter >& rLetters, u16 height, u32 cell, f32 base, u8 range, f32 ring) {
        std::vector< u8 > out(sizeof(Ui::FontFile), 0);
        std::vector< u8 > glyphs;
        const u32 channels = kind == 0 ? 1 : kind == 1 ? 2 : 4;
        std::vector< u8 > sheet(NEBULA_TEXTURE_HEADER + cSheet * cSheet * channels, 0);
        nebula_texture_init(sheet.data(), cSheet, cSheet, 1, static_cast< u8 >(kind == 0 ? NEBULA_TEXTURE_L8 : kind == 1 ? NEBULA_TEXTURE_LA8 : NEBULA_TEXTURE_RGBA8), 0);
        u32 x = 1;
        u32 y = 1;
        u32 row = 0;
        for (const Letter& r : rLetters) {
            const f32 spread = static_cast< f32 >(range) * 0.5f;
            const bool outline = version == Ui::cOutlineFontVersion;
            const bool blank = r.right <= r.left;
            const f32 planeLeft = outline ? r.left - spread : 0.0f;
            const f32 planeTop = outline ? r.top + spread : base;
            const u32 w = outline ? (blank ? 0 : static_cast< u32 >(ceilf(r.right - r.left + 2.0f * spread))) : cell;
            const u32 h = outline ? (blank ? 0 : static_cast< u32 >(ceilf(r.top - r.bottom + 2.0f * spread))) : cell;
            if (x + w + cGap > cSheet) {
                x = 1;
                y += row + cGap;
                row = 0;
            }
            for (u32 ty = 0; ty < h && !blank; ty++) {
                for (u32 tx = 0; tx < w; tx++) {
                    const f32 px = static_cast< f32 >(tx) + 0.5f;
                    const f32 py = static_cast< f32 >(ty) + 0.5f;
                    const f32 left = r.left - planeLeft;
                    const f32 right = r.right - planeLeft;
                    const f32 top = planeTop - r.top;
                    const f32 bottom = planeTop - r.bottom;
                    u8* const p = sheet.data() + NEBULA_TEXTURE_HEADER + ((y + ty) * cSheet + x + tx) * channels;
                    const u8 ink = distanceAt(px, py, left, top, right, bottom, range != 0 ? range : 1.0f);
                    const u8 whole = distanceAt(px, py, left - ring, top - ring, right + ring, bottom + ring, range != 0 ? range : 1.0f);
                    if (kind == 2) {
                        // Yellow above, red below, in a black ring.
                        const bool lit = ink >= 128;
                        p[0] = lit ? 240 : 0;
                        p[1] = lit ? static_cast< u8 >(230.0f - 200.0f * (py - top) / (bottom - top)) : 0;
                        p[2] = 0;
                        p[3] = whole >= 128 ? 255 : 0;
                    } else {
                        for (u32 c = 0; c < channels; c++) {
                            p[c] = c + 1 == channels ? whole : ink;
                        }
                    }
                }
            }
            if (outline) {
                const f32 numbers[7] = {r.advance, r.left, r.top, planeLeft, planeTop, planeLeft + static_cast< f32 >(w), planeTop - static_cast< f32 >(h)};
                const u16 places[6] = {0, static_cast< u16 >(x), static_cast< u16 >(y), static_cast< u16 >(x + w), static_cast< u16 >(y + h), 0};
                put(glyphs, numbers);
                put(glyphs, places);
            } else {
                const Ui::FontGlyph glyph = {0, static_cast< u16 >(x), static_cast< u16 >(y), {0, static_cast< u16 >(w), static_cast< s16 >(r.advance)}};
                put(glyphs, glyph);
            }
            x += w + cGap;
            row = h > row ? h : row;
        }
        Ui::FontFile file = {};
        memcpy(file.signature, "NFNT", 4);
        file.version = version;
        file.fontType = 1;
        file.encoding = Ui::FONT_ENCODING_UTF16;
        file.fieldRange = range;
        file.linefeed = static_cast< s16 >(height);
        file.height = height;
        file.width = height;
        file.ascent = static_cast< u16 >(base);
        file.cellWidth = static_cast< u16 >(cell);
        file.cellHeight = static_cast< u16 >(cell);
        file.baselinePos = static_cast< s16 >(base);
        file.sheetKind = kind;
        file.sheetNum = 1;
        file.sheetWidth = cSheet;
        file.sheetHeight = cSheet;
        file.sheetRow = 1;
        file.sheetLine = 1;
        file.sheetSize = static_cast< u32 >(sheet.size());
        file.glyphNum = static_cast< u32 >(rLetters.size());
        file.rangeNum = static_cast< u32 >(rLetters.size());
        file.ranges = static_cast< u32 >(out.size());
        for (u32 i = 0; i < rLetters.size(); i++) {
            put(out, Ui::FontCodeRange{rLetters[i].code, rLetters[i].code, i});
        }
        file.codeGlyphs = static_cast< u32 >(out.size());
        for (u32 i = 0; i < rLetters.size(); i++) {
            put(out, static_cast< Ui::GlyphIndex >(i));
        }
        file.glyphs = static_cast< u32 >(out.size());
        out.insert(out.end(), glyphs.begin(), glyphs.end());
        out.resize((out.size() + 31u) & ~static_cast< size_t >(31), 0);
        file.sheets = static_cast< u32 >(out.size());
        out.insert(out.end(), sheet.begin(), sheet.end());
        file.fileSize = static_cast< u32 >(out.size());
        memcpy(out.data(), &file, sizeof(file));
        return out;
    }

    // The face's letters at 48 pixels an em: capitals 36 tall, their stroke (the box) 5 wide, 24 forward.
    std::vector< Letter > faceLetters(const char* pCodes) {
        std::vector< Letter > out;
        out.push_back(Letter{0x20, 0.0f, 0.0f, 0.0f, 0.0f, 12.0f});
        for (const char* p = pCodes; *p != 0; p++) {
            out.push_back(Letter{static_cast< u32 >(*p), 4.0f, 36.0f, 9.0f, 0.0f, 24.0f});
        }
        return out;
    }

    const char* const cLatin = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

    // A game font's: `tall` tall with strokes `thick` wide, `advance` forward, `left` from the cell's edge.
    std::vector< Letter > gameLetters(const char* pCodes, f32 tall, f32 thick, f32 advance, f32 left) {
        std::vector< Letter > out;
        out.push_back(Letter{0x20, 0.0f, 0.0f, 0.0f, 0.0f, 7.0f});
        for (const char* p = pCodes; *p != 0; p++) {
            out.push_back(Letter{static_cast< u32 >(*p), left, tall, left + thick, 0.0f, advance});
        }
        return out;
    }

    // The fonts lie in memory as the game maps them: 32 bytes apart.
    struct Held {
        explicit Held(const std::vector< u8 >& rBytes) : mSize(rBytes.size()), mBytes(rBytes.size() + 32) {
            const size_t at = (32 - reinterpret_cast< size_t >(mBytes.data()) % 32) % 32;
            mData = mBytes.data() + at;
            memcpy(mData, rBytes.data(), rBytes.size());
        }
        size_t mSize;
        std::vector< u8 > mBytes;
        u8* mData;
    };

    std::vector< u8 > kernTable(u32 left, u32 right, s32 x);

    void testAFaceIsReadWhole() {
        const std::vector< u8 > good = makeFont(4, Ui::SHEET_FIELDS, faceLetters(cLatin), 48, 54, 40.0f, 6, 0.0f);
        {
            Held held(good);
            Ui::OutlineFile file;
            expect(file.open(held.mData, held.mSize), "a version 4 font opens");
            const Ui::OutlineGlyph* const pH = file.find('H');
            expect(pH != nullptr && pH->advance == 24.0f && pH->left == 1.0f && pH->top == 39.0f && pH->atlasRight - pH->atlasLeft == 11, "a code's glyph");
            expect(file.find(0xE9) == nullptr && file.find(0x10FFFF) == nullptr && file.find(0) == nullptr, "a code it lacks has none");
            expect(file.sheet(0)->site.mImage == file.sheetImage(0) && file.sheet(0)->site.mWidth == cSheet, "its sheet as the writer takes it");
        }
        // Each number out of its place: refused, nothing read past the file.
        const auto refused = [&](const char* pWhat, size_t at, u32 value, size_t size) {
            Held held(good);
            memcpy(held.mData + at, &value, 4);
            Ui::OutlineFile file;
            expect(!file.open(held.mData, size) && file.find('H') == nullptr, pWhat);
        };
        const Ui::FontFile& rFile = *reinterpret_cast< const Ui::FontFile* >(good.data());
        refused("a version 3 header", offsetof(Ui::FontFile, version), 3, good.size());
        refused("a file cut short", offsetof(Ui::FontFile, version), 4, good.size() - 64);
        refused("glyphs past the end", offsetof(Ui::FontFile, glyphs), static_cast< u32 >(good.size()) - 16, good.size());
        refused("sheets past the end", offsetof(Ui::FontFile, sheets), static_cast< u32 >(good.size()) - 96, good.size());
        refused("more glyphs than the file has", offsetof(Ui::FontFile, glyphNum), 0x7FFFFFFF, good.size());
        refused("entries past the end", offsetof(Ui::FontFile, codeGlyphs), static_cast< u32 >(good.size()) - 4, good.size());
        refused("a glyph the table lacks", rFile.codeGlyphs, rFile.glyphNum, good.size());
        refused("a glyph past its sheet", rFile.glyphs + 40 + 32, 0xFFFF, good.size());
        refused("an advance that is no number", rFile.glyphs + 40, 0x7FC00000, good.size());
        refused("ranges out of order", rFile.ranges + 12, 0x10, good.size());
    }

    void testAGameFontTakesItsLetters() {
        Held faceData(makeFont(4, Ui::SHEET_FIELDS, faceLetters(cLatin), 48, 54, 40.0f, 6, 0.0f));
        Held kerns(kernTable('A', 'V', -4));
        static Ui::OutlineFace face;
        expect(face.open(faceData.mData, faceData.mSize, nullptr, 0, kerns.mData), "the face opens");
        // The message font: 33 an em, capitals 18 tall and 3.6 thick, 16 forward on average; it has a character of its own.
        std::vector< Letter > letters = gameLetters(cLatin, 18.0f, 3.6f, 16.0f, 1.0f);
        letters.push_back(Letter{0x3A9, 1.0f, 18.0f, 12.0f, 0.0f, 20.0f});
        Held fontData(makeFont(3, Ui::SHEET_INTENSITY, letters, 33, 30, 24.0f, 8, 0.0f));
        static Ui::ResFont font;
        expect(font.SetResource(fontData.mData), "the game's font loads");
        const Ui::GlyphWidths before = font.GetCharWidths('H');
        expect(before.charWidth == 16.0f && font.GetKerning('A', 'V') == 0.0f, "alone it draws its own", before.charWidth);
        expect(font.DrawFrom(face), "the font takes the face");
        const Ui::OutlineFit& rFit = font.GetFit();
        // As thick as the font's: 3.6 pixels at half size are 7.2, 1.1 more than 5 on each side.
        expect(near(rFit.grow, 1.1, 0.15), "strokes grow to the font's", rFit.grow);
        expect(near((36.0f + 2.0f * rFit.grow) * rFit.scale, 18.0, 0.15), "capitals as tall as the font's", rFit.scale);
        expect(rFit.ring == 0.0f, "no ring without one", rFit.ring);
        const Ui::GlyphWidths widths = font.GetCharWidths('H');
        expect(near(widths.charWidth, (24.0 + rFit.track) * rFit.scale, 0.001) && widths.charWidth < 16.0f, "a letter's step is the face's, no wider", widths.charWidth);
        Ui::Glyph glyph;
        font.GetGlyph(&glyph, 'H');
        expect(glyph.sheetKind == Ui::SHEET_FIELDS && glyph.fieldRange == 6 && glyph.pTexture == face.set().sheetImage(0) && glyph.pSheet == face.set().sheet(0), "its picture is the face's");
        Ui::InkBox box;
        expect(Ui::glyphInk(glyph, Ui::INK_WHOLE, &box), "its ink can be read");
        // The ink's foot on the font's baseline, 24 pixels below its cells' top.
        expect(near(box.bottom + glyph.lift, 24.0, 0.1), "it stands on the font's baseline", box.bottom + glyph.lift);
        expect(near(box.top + glyph.lift, 24.0 - 36.0 * rFit.scale, 0.1), "and reaches its capitals' height", box.top + glyph.lift);
        expect(near(font.GetKerning('A', 'V'), -4.0 * rFit.scale, 0.001) && font.GetKerning('V', 'A') == 0.0f, "its pairs are kerned", font.GetKerning('A', 'V'));
        expect(near(font.GetCharWidths(0xA0).charWidth, font.GetCharWidths(0x20).charWidth, 0.0) && font.GetCharWidths(0x20).charWidth > 4.0f, "a no-break space is its space");
        // A character the face lacks stays the font's own; its line and size do too.
        font.GetGlyph(&glyph, 0x3A9);
        expect(glyph.sheetKind == Ui::SHEET_INTENSITY && glyph.widths.charWidth == 20.0f && glyph.scale == 1.0f && glyph.lift == 0.0f, "a character the face lacks is the font's");
        expect(font.GetHeight() == 33 && font.GetLineFeed() == 33 && font.GetBaselinePos() == 24, "the line is the font's");
        expect(font.HasGlyph(0x3A9) && font.HasGlyph('H') && !font.HasGlyph(0x3B1), "what it has");

        // The menu font: letters in a ring of 3 pixels, 32 tall.
        Held menuData(makeFont(3, Ui::SHEET_COVERAGE, gameLetters(cLatin, 32.0f, 12.0f, 34.0f, 6.0f), 64, 46, 40.0f, 8, 3.0f));
        static Ui::ResFont menu;
        expect(menu.SetResource(menuData.mData) && menu.DrawFrom(face), "the menu font takes the face");
        expect(near(menu.GetFit().ring * menu.GetFit().scale, 3.0, 0.2), "with a ring as wide as its own", menu.GetFit().ring);
        expect(menu.GetFit().grow == 1.25f, "grown as far as the field's shape holds", menu.GetFit().grow);

        // The number font: ten digits in colours, yellow to red in a black ring of 1 pixel.
        Held numberData(makeFont(3, Ui::SHEET_COLOUR, gameLetters("0123456789", 26.0f, 8.0f, 28.0f, 4.0f), 32, 32, 29.0f, 0, 1.0f));
        static Ui::ResFont number;
        expect(number.SetResource(numberData.mData) && number.DrawFrom(face), "the number font takes the face");
        number.GetGlyph(&glyph, '7');
        expect(glyph.top.r == 240 && glyph.top.g > 205 && glyph.bottom.g < 55 && glyph.bottom.r == 240 && glyph.top.b == 0, "its digits keep their colours, top to bottom",
               glyph.top.g * 1000.0 + glyph.bottom.g);
        expect(near(glyph.ring * glyph.scale, 1.0, 0.2), "in a ring as wide as theirs", glyph.ring);

        // Too few letters of any script in common: the font keeps its own.
        Held fewData(makeFont(3, Ui::SHEET_INTENSITY, gameLetters("ABH", 18.0f, 4.0f, 16.0f, 1.0f), 33, 30, 24.0f, 8, 0.0f));
        static Ui::ResFont few;
        expect(few.SetResource(fewData.mData) && !few.DrawFrom(face) && few.GetCharWidths('H').charWidth == 16.0f, "a font of three letters keeps them");
    }

    void testTheRegionsOthers() {
        Held set(makeFont(4, Ui::SHEET_FIELDS, faceLetters("AH"), 48, 54, 40.0f, 6, 0.0f));
        Held wide(makeFont(4, Ui::SHEET_FIELDS, faceLetters("HZ"), 48, 54, 40.0f, 6, 0.0f));
        Held other(makeFont(4, Ui::SHEET_FIELDS, faceLetters("HZ"), 64, 54, 40.0f, 6, 0.0f));
        Ui::OutlineFace face;
        const Ui::OutlineFile* pFrom = nullptr;
        expect(face.open(set.mData, set.mSize, wide.mData, wide.mSize, nullptr), "two files make a face");
        expect(face.find('H', &pFrom) != nullptr && pFrom == &face.set(), "the language's own first");
        expect(face.find('Z', &pFrom) != nullptr && pFrom != &face.set(), "then the region's");
        expect(face.open(set.mData, set.mSize, other.mData, other.mSize, nullptr) && face.find('Z', nullptr) == nullptr, "a file of another measure is not used");
        expect(!face.open(nullptr, 0, wide.mData, wide.mSize, nullptr), "no face without the language's own");
    }

    void testTheSessionsFace() {
        sParts[NEBULA_TEXT_FONT_SET] = makeFont(4, Ui::SHEET_FIELDS, faceLetters(cLatin), 48, 54, 40.0f, 6, 0.0f);
        sParts[NEBULA_TEXT_FONT_KERNING] = kernTable('T', 'o', -3);
        const Ui::OutlineFace* const pFace = Ui::OutlineFace::session();
        expect(pFace != nullptr && pFace->find('Q', nullptr) != nullptr && pFace->kern('T', 'o') == -3, "the host's files make the session's face");
        expect(Ui::OutlineFace::session() == pFace && sAsked == 3, "asked once", sAsked);
    }

    // A cooked table of one pair (crates/nebula-import cook/table.rs to_ntbl).
    std::vector< u8 > kernTable(u32 left, u32 right, s32 x) {
        const auto hashOf = [](const char* p) {
            u32 hash = 0;
            for (; *p != 0; p++) {
                hash = hash * 31u + static_cast< u32 >(*p);
            }
            return hash;
        };
        std::vector< u8 > out;
        const u32 header[8] = {0x4C42544Eu, 1, 3, 32 + 36, 32 + 36 + 12, 1, 0, 0};
        put(out, header);
        for (const char* pName : {"left", "right", "x"}) {
            const u32 column[2] = {hashOf(pName), 0xFFFFFFFFu};
            put(out, column);
            const u8 kind[4] = {0, 32, 0, 0};
            put(out, kind);
        }
        put(out, left);
        put(out, right);
        put(out, x);
        out.push_back(0);
        return out;
    }
}  // namespace

extern "C" const NebulaHostServices* nebula_host(void) {
    static NebulaHostServices host;
    host.text_font = hostFont;
    return &host;
}

namespace {
    std::vector< u8 > fileBytes(const char* pPath) {
        std::vector< u8 > out;
        if (FILE* const pFile = fopen(pPath, "rb")) {
            static u8 block[65536];
            for (size_t got = 0; (got = fread(block, 1, sizeof(block), pFile)) != 0;) {
                out.insert(out.end(), block, block + got);
            }
            fclose(pFile);
        }
        return out;
    }

    // outline_font_tests <set.nfnt> <game font>...: how a cook's real files fit the disc's.
    int fitFiles(int count, char** pPaths) {
        Held set(fileBytes(pPaths[0]));
        static Ui::OutlineFace face;
        if (!face.open(set.mData, set.mSize, nullptr, 0, nullptr)) {
            printf("%s is no version 4 font\n", pPaths[0]);
            return 1;
        }
        for (int i = 1; i < count; i++) {
            Held held(fileBytes(pPaths[i]));
            static Ui::ResFont font;
            font.RemoveResource();
            const bool fits = font.SetResource(held.mData) && font.DrawFrom(face);
            const Ui::OutlineFit& r = font.GetFit();
            printf("%s: fits %d scale %.4f grow %.3f ring %.3f top %02x%02x%02x bottom %02x%02x%02x\n", pPaths[i], fits, r.scale, r.grow, r.ring, r.top.r, r.top.g,
                   r.top.b, r.bottom.r, r.bottom.g, r.bottom.b);
        }
        return 0;
    }
}  // namespace

int main(int count, char** pArguments) {
    if (count > 2) {
        return fitFiles(count - 1, pArguments + 1);
    }
    testAFaceIsReadWhole();
    testAGameFontTakesItsLetters();
    testTheRegionsOthers();
    testTheSessionsFace();
    if (sFailures == 0) {
        printf("Outline font tests passed\n");
    }
    return sFailures != 0;
}
