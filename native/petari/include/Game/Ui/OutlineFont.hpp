#pragma once

#include "Game/Ui/Font.hpp"
#include "Game/Util/Color.hpp"

// The fonts made from outlines ("NFNT" version 4, crates/nebula-import cook/font_cook.rs outline_font) that draw the game's
// text: the host gives the session language's file, its region's file of the other characters and the first one's kerning
// (NebulaHostServices::text_font). A game font keeps its own line and size; each character the files hold is drawn from them,
// fitted to the game font (OutlineFit), and the rest stay the game font's.
namespace Ui {
    namespace detail {
        class ResFontBase;
    }

    // A glyph as the file holds it: in pixels of an em of FontFile::height, from the pen on the baseline, y up.
    struct OutlineGlyph {
        f32 advance;
        f32 bearingX;
        f32 bearingY;
        f32 left;
        f32 top;
        f32 right;
        f32 bottom;
        u16 sheet;
        u16 atlasLeft;
        u16 atlasTop;
        u16 atlasRight;
        u16 atlasBottom;
        u16 reserved;
    };
    static_assert(sizeof(OutlineGlyph) == 40, "the importer's record");

    const u32 cOutlineFontVersion = 4;

    // One file. Its bytes stay where they are for as long as it is used.
    class OutlineFile {
    public:
        OutlineFile();
        ~OutlineFile();
        OutlineFile(const OutlineFile&) = delete;
        OutlineFile& operator=(const OutlineFile&) = delete;
        // False, and nothing held, for bytes that are no whole version 4 font: every place it names is checked here.
        bool open(const void* pData, u64 size);
        // The glyph that draws `ch`, null without one.
        const OutlineGlyph* find(CharCode ch) const;
        const FontFile* header() const {
            return mFile;
        }
        // A sheet's image, and how the writer draws it.
        void* sheetImage(u32 sheet) const {
            return mBase + mFile->sheets + static_cast< size_t >(sheet) * mFile->sheetSize;
        }
        const GlyphSheet* sheet(u32 sheet) const {
            return mSheets + sheet;
        }

    private:
        const FontFile* mFile;
        u8* mBase;
        GlyphSheet* mSheets;
    };

    // What is added between two characters written in a row, by pair (a font's .kern table: left, right, x).
    class KernPairs {
    public:
        KernPairs() : mPairs(nullptr), mCount(0) {
        }
        ~KernPairs();
        KernPairs(const KernPairs&) = delete;
        KernPairs& operator=(const KernPairs&) = delete;
        // The pairs of a cooked table (NTBL), at most cMost; none for anything else.
        void read(const void* pTable);
        s32 find(CharCode left, CharCode right) const;
        u32 count() const {
            return mCount;
        }

    private:
        static const u32 cMost = 65536;
        struct Pair {
            u32 codes;  // left << 16 | right
            s32 x;
        };
        Pair* mPairs;  // by codes; ::malloc
        u32 mCount;
    };

    // A language's files: its own, then its region's others.
    class OutlineFace {
    public:
        // Takes the host's files: false without the language's own.
        bool open(const void* pSet, u64 setSize, const void* pWide, u64 wideSize, const void* pKerns);
        // The glyph that draws `ch` and its file, null without one. A no-break space is the space.
        const OutlineGlyph* find(CharCode ch, const OutlineFile** ppFile) const;
        const OutlineFile& set() const {
            return mSet;
        }
        s32 kern(CharCode left, CharCode right) const {
            return mKerns.find(left, right);
        }

        // The session language's, from the host: the same one each time, null when the host has none.
        static const OutlineFace* session();

    private:
        OutlineFile mSet;
        OutlineFile mWide;
        KernPairs mKerns;
        bool mWideOpen = false;
    };

    // How a face draws in a game font's place: as tall as its letters and no wider on average, as heavy as its strokes as far
    // as the fields reach, with the ring its letters have, and in its pictures' colours where it draws pictures.
    struct OutlineFit {
        const OutlineFace* face;
        f32 scale;   // the game font's pixels for one of the face's
        f32 grow;    // how far the ink is grown on every side, in the face's pixels
        f32 ring;    // the ring around the grown ink, in the face's pixels; 0 without one
        f32 track;   // added to every advance, in the face's pixels: what the ink grew, or more where the font's letters are wider
        Color8 top;  // the ink's colour at a glyph's top and bottom
        Color8 bottom;

        // False when the two share too few letters to measure by.
        bool measure(const detail::ResFontBase& rFont, const OutlineFace& rFace);
        bool widths(CharCode ch, GlyphWidths* pWidths) const;
        // `baseline`: the game font's, from its cells' top.
        bool glyph(CharCode ch, f32 baseline, Glyph* pGlyph) const;
        f32 kern(CharCode left, CharCode right) const;
    };
}  // namespace Ui
