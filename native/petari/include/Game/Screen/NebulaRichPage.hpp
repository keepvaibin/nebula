#pragma once

// A mod's ABOUT page drawn styled (MODQA-032): the host's page text with Nebula Rich Text's marks (rich_text.h
// to_styled) laid out as pieces of text and filled boxes for the settings menu to draw. Header only and free of the
// game's types, so its tests run alone (native/tests/rich_page_tests.cpp).
//
// The marks, each a control character the description itself never holds (its reader refuses them):
// - at a line's start, U+0001 then the line's kind: '1' to '3' a heading; 'N', 'T', 'W' a card's label line (note,
//   tip, warning); 'n', 't', 'w', 'q' a line of a card of that kind ('q' a quote), the lines of one kind in a row
//   being one card; '-' a line across the page; 'u' an item of a list, after its dot (an update's notes: fromNotes);
// - in a line, U+0002 then a mark's letter opens it and U+0003 closes the last one open: 'b' bold, 'i' italic, 's'
//   struck, 'c' code, 'l' a link's label, 'k' and six hex digits a colour, 'g' and a digit (0 to 6) a badge of that
//   colour (rich_text.h kBadgeColors' order).
// A line's end closes what is open in it. Any other character under U+0020 is not drawn.

namespace NebulaRichPage {
    typedef unsigned char u8;
    typedef unsigned int u32;
    typedef float f32;

    const char16_t cLineMark = 0x0001;
    const char16_t cOpenMark = 0x0002;
    const char16_t cCloseMark = 0x0003;

    // A colour as the menu's panes take it (NEBULA_RGBA): red, green, blue and alpha in a word.
    constexpr u32 rgba(u32 r, u32 g, u32 b, u32 a) {
        return (r << 24) | (g << 16) | (b << 8) | a;
    }

    // The look, in the menu's units and colours (RGBA).
    const u32 cBody = rgba(0x4A, 0x52, 0x74, 0xFF);    // the menu's text
    const u32 cStrong = rgba(0x23, 0x2A, 0x45, 0xFF);  // bold and headings
    const u32 cLink = rgba(0x2F, 0x6F, 0xD0, 0xFF);    // with a line under it
    const u32 cCode = rgba(0x9C, 0x3D, 0x6E, 0xFF);    // on a chip
    const u32 cCodeFill = rgba(0xEE, 0xF1, 0xF7, 0xFF);
    const u32 cCodeRing = rgba(0xD5, 0xDC, 0xEA, 0xFF);
    const u32 cRule = rgba(0xB4, 0xC2, 0xDE, 0xFF);  // the line across the page
    // A badge's fill by its colour (gold, cyan, green, red, purple, blue, gray), its ring, and its letters.
    const u32 cBadgeFill[7] = {
        rgba(0xE6, 0xB4, 0x22, 0xFF),
        rgba(0x1F, 0xB5, 0xC9, 0xFF),
        rgba(0x3F, 0xA3, 0x4D, 0xFF),
        rgba(0xD8, 0x44, 0x3A, 0xFF),
        rgba(0x8E, 0x5C, 0xD9, 0xFF),
        rgba(0x3C, 0x78, 0xD8, 0xFF),
        rgba(0x8A, 0x90, 0xA0, 0xFF)
    };
    const u32 cBadgeRing[7] = {
        rgba(0xC2, 0x95, 0x16, 0xFF),
        rgba(0x15, 0x92, 0xA3, 0xFF),
        rgba(0x2F, 0x82, 0x3B, 0xFF),
        rgba(0xB2, 0x33, 0x2B, 0xFF),
        rgba(0x72, 0x44, 0xB8, 0xFF),
        rgba(0x2C, 0x5F, 0xB2, 0xFF),
        rgba(0x6E, 0x74, 0x84, 0xFF)
    };
    const u32 cBadgeText[7] = {
        rgba(0x3A, 0x3A, 0x3A, 0xFF),
        rgba(0xFF, 0xFF, 0xFF, 0xFF),
        rgba(0xFF, 0xFF, 0xFF, 0xFF),
        rgba(0xFF, 0xFF, 0xFF, 0xFF),
        rgba(0xFF, 0xFF, 0xFF, 0xFF),
        rgba(0xFF, 0xFF, 0xFF, 0xFF),
        rgba(0xFF, 0xFF, 0xFF, 0xFF)
    };
    // A card's fill, ring (and its bar on the left) and label by its kind: note, tip, warning, quote.
    const u32 cCardFill[4] = {
        rgba(0xEA, 0xF2, 0xFE, 0xFF),
        rgba(0xE9, 0xF7, 0xEC, 0xFF),
        rgba(0xFF, 0xF1, 0xE6, 0xFF),
        rgba(0xF1, 0xF3, 0xF7, 0xFF)
    };
    const u32 cCardRing[4] = {
        rgba(0x7F, 0xB0, 0xF0, 0xFF),
        rgba(0x6C, 0xC4, 0x87, 0xFF),
        rgba(0xF0, 0xA0, 0x50, 0xFF),
        rgba(0xC6, 0xCE, 0xDD, 0xFF)
    };
    const u32 cCardLabel[4] = {
        rgba(0x2F, 0x6F, 0xD0, 0xFF),
        rgba(0x2E, 0x8B, 0x4A, 0xFF),
        rgba(0xC0, 0x60, 0x2A, 0xFF),
        rgba(0x73, 0x7B, 0x9A, 0xFF)
    };
    const f32 cLineGap = 1.5f;    // a line's height for its letters' size
    const f32 cBlankLine = 0.6f;  // a blank line's height for the body's size
    const f32 cHeadingScale[3] = {1.5f, 1.25f, 1.1f};
    const f32 cHeadingBefore = 0.35f;  // more room above a heading that is not the page's first line, for the body's size
    const f32 cCardPad = 8.0f;         // a card's text from its edges
    const f32 cCardBar = 3.0f;
    const f32 cCardGap = 4.0f;  // room above and below a card
    const f32 cCardRadius = 6.0f;
    const f32 cBadgeSize = 0.85f;  // a badge's letters for the line's size
    const f32 cChipPad = 0.35f;    // a badge's or code's letters from its ends, for the letters' size
    const f32 cChipHigh = 1.3f;    // a badge's or code's height for its letters' size
    const f32 cChipRadius = 0.3f;  // for its height
    const f32 cBadgeAfter = 0.25f;  // room after a badge, for the line's size
    const f32 cBoldShift = 0.045f;  // bold: drawn again this far to the right, for the size

    // Italic: the game's font has no slanted letters, so its letters are slanted where they are drawn, x moving
    // cSlant across for each unit up (about 11 degrees) about the text's left middle (MODQA-052: drawn upright in a
    // colour of its own, it read as a link). A pane takes a scale, then a rotation, then its parent's: a group rotated
    // cSlantOuter degrees and scaled by cSlantScaleX and cSlantScaleY, holding the text rotated cSlantInner degrees,
    // draws R(outer) S R(inner), which is the slant (the 2 by 2 matrix's singular value decomposition; the test checks
    // the product).
    const f32 cSlant = 0.2f;
    const f32 cSlantOuter = 42.1447034f;
    const f32 cSlantInner = -47.8552966f;
    const f32 cSlantScaleX = 1.1049876f;
    const f32 cSlantScaleY = 0.9049876f;
    const f32 cStrikeDrop = 0.06f;  // a struck line below the capitals' middle, for the size
    const f32 cUnderDrop = 0.62f;   // a link's line below the capitals' middle
    const f32 cThinLine = 0.075f;   // those lines' thickness, for the size (at least cThinnest)
    const f32 cThinnest = 1.0f;
    const f32 cRuleHeight = 1.5f;
    // A list's item: its dot, and its lines all beginning at cBulletIndent, set a little closer than a paragraph's.
    const f32 cBulletDot = 3.8f;
    const f32 cBulletLeft = 8.0f;     // the dot from the page's left
    const f32 cBulletIndent = 21.0f;
    const f32 cBulletLine = 1.38f;    // a line's height for its letters' size
    const f32 cBulletGap = 5.0f;      // room under an item

    enum Flag {
        FlagBold = 1,
        FlagItalic = 2,
        FlagStrike = 4,
        FlagCode = 8,
        FlagLink = 16,
    };

    // A piece to draw. Text: text[mBegin, mEnd) from mX (its left) on a line whose capitals are centred mY down from
    // the page's top, mW its width, at mSize, drawn twice when mBold. Box: a filled rounded box mW x mH centred on
    // (mX, mY), drawn over the text when mOver, else under it.
    struct Item {
        enum Kind { Text, Box };
        Kind mKind;
        f32 mX;
        f32 mY;
        f32 mW;
        f32 mH;
        f32 mSize;
        f32 mRadius;
        u32 mColor;  // a text's colour, a box's fill
        u32 mRing;   // a box's ring
        u32 mBegin;
        u32 mEnd;
        u8 mFlags;
        bool mBold;
        bool mOver;
    };

    // A text's advance at a size, as the menu's font draws it: from where its first letter starts to where a letter
    // after it would (writerAdvance). mBreaks: whether a line may end between two characters with no space between them
    // (Japanese); without it lines end only at spaces, or where a word fills one.
    struct Measure {
        void* mUser;
        f32 (*mWidth)(void* pUser, const char16_t* pText, u32 length, f32 size);
        bool (*mBreaks)(char16_t before, char16_t after) = nullptr;
    };

    // The menu's text writer (TextWriterBase) measures letters as a box from the first one's left to the last one's
    // right, its letter gap between letters and none after the last, and has no box for spaces alone. The layout puts
    // pieces one after another, so it needs advances: the box and one gap, and for spaces alone the advance each adds
    // between two letters ("x x" less "xx"). MODQA-032: with the box alone, each piece and space took a gap too few, so
    // a styled run started a little left of where the same line drawn whole would, and after a few words the space at
    // its edge was gone ("turnsgold") or the letters after it ran into it.
    struct WriterBox {
        void* mUser;
        f32 (*mBox)(void* pUser, const char16_t* pText, u32 length, f32 size);
        f32 mGap;  // the writer's letter gap for a size of 1
    };

    inline f32 writerAdvance(const WriterBox& rWriter, const char16_t* pText, u32 length, f32 size) {
        if (length == 0) {
            return 0.0f;
        }
        u32 spaces = 0;
        while (spaces < length && pText[spaces] == u' ') {
            spaces++;
        }
        if (spaces == length) {
            f32 one = rWriter.mBox(rWriter.mUser, u"x x", 3, size) - rWriter.mBox(rWriter.mUser, u"xx", 2, size);
            one = one > 0.0f ? one : size * 0.3f;
            return one * static_cast< f32 >(length);
        }
        return rWriter.mBox(rWriter.mUser, pText, length, size) + rWriter.mGap * size;
    }

    const u32 cMostItems = 400;
    const u32 cMostOpen = 8;  // marks open at once; one past them is read and changes nothing

    struct Layout {
        Item mItems[cMostItems];
        u32 mCount;
        u32 mTexts;  // text boxes the items take (a bold piece two)
        u32 mBoxes;  // boxes under the text
        u32 mOvers;  // boxes over it
        f32 mHeight;
        bool mFull;  // more pieces than cMostItems: the page is to be shown plain
    };

    enum LineKind { LinePlain, LineHeading, LineCardLabel, LineCard, LineRule, LineBullet };

    // A line's kind from its mark (*pFrom past it), its heading's level (0 to 2) and its card's kind (0 to 3).
    inline LineKind lineKind(const char16_t* pText, u32 begin, u32 end, u32* pFrom, u32* pLevel, u32* pCard) {
        *pFrom = begin;
        *pLevel = 0;
        *pCard = 0;
        if (end - begin < 2 || pText[begin] != cLineMark) {
            return LinePlain;
        }
        *pFrom = begin + 2;
        switch (pText[begin + 1]) {
        case u'1': return LineHeading;
        case u'2': *pLevel = 1; return LineHeading;
        case u'3': *pLevel = 2; return LineHeading;
        case u'N': return LineCardLabel;
        case u'T': *pCard = 1; return LineCardLabel;
        case u'W': *pCard = 2; return LineCardLabel;
        case u'n': return LineCard;
        case u't': *pCard = 1; return LineCard;
        case u'w': *pCard = 2; return LineCard;
        case u'q': *pCard = 3; return LineCard;
        case u'-': return LineRule;
        case u'u': return LineBullet;
        default: return LinePlain;
        }
    }

    inline int hexDigit(char16_t c) {
        return c >= u'0' && c <= u'9' ? c - u'0' : c >= u'a' && c <= u'f' ? c - u'a' + 10 : c >= u'A' && c <= u'F' ? c - u'A' + 10 : -1;
    }

    // What a run of text is drawn with: the marks open over it.
    struct Look {
        u8 mFlags;
        u8 mBadge;   // 0 none, else the badge's colour + 1
        u32 mColor;  // 0: none named
    };

    class Builder {
    public:
        Builder(const char16_t* pText, f32 width, f32 body, const Measure& rMeasure, Layout* pOut)
            : mText(pText), mWidth(width), mBody(body), mMeasure(rMeasure), mOut(pOut), mY(0.0f), mLineX(0.0f),
              mLineFirst(0), mIndent(0.0f), mRight(width), mSize(body), mLineHeight(body * cLineGap), mBaseColor(cBody),
              mBaseBold(false), mCardOpen(false), mCardKind(0), mCardBox(0), mCardTop(0.0f) {
            mOut->mCount = 0;
            mOut->mTexts = 0;
            mOut->mBoxes = 0;
            mOut->mOvers = 0;
            mOut->mHeight = 0.0f;
            mOut->mFull = false;
        }

        void run(u32 length) {
            u32 at = 0;
            bool first = true;
            while (at <= length) {
                u32 end = at;
                while (end < length && mText[end] != u'\n') {
                    end++;
                }
                line(at, end, first);
                first = false;
                at = end + 1;
            }
            closeCard();
            mOut->mHeight = mY;
        }

    private:
        Item* add(Item::Kind kind) {
            if (mOut->mCount >= cMostItems) {
                mOut->mFull = true;
                return nullptr;
            }
            Item* p = &mOut->mItems[mOut->mCount++];
            p->mKind = kind;
            p->mX = p->mY = p->mW = p->mH = p->mSize = p->mRadius = 0.0f;
            p->mColor = p->mRing = 0;
            p->mBegin = p->mEnd = 0;
            p->mFlags = 0;
            p->mBold = false;
            p->mOver = false;
            return p;
        }

        void box(f32 x, f32 y, f32 w, f32 h, f32 radius, u32 fill, u32 ring, bool over) {
            if (Item* p = add(Item::Box)) {
                p->mX = x;
                p->mY = y;
                p->mW = w;
                p->mH = h;
                p->mRadius = radius;
                p->mColor = fill;
                p->mRing = ring;
                p->mOver = over;
                if (over) {
                    mOut->mOvers++;
                } else {
                    mOut->mBoxes++;
                }
            }
        }

        f32 width(u32 begin, u32 end, f32 size) {
            return end > begin ? mMeasure.mWidth(mMeasure.mUser, mText + begin, end - begin, size) : 0.0f;
        }

        f32 centre() const {
            return mY + mLineHeight * 0.5f;
        }

        // The line so far is done: struck and link pieces get their lines; the next starts below it.
        void endVisualLine() {
            for (u32 i = mLineFirst; i < mOut->mCount; i++) {
                const Item item = mOut->mItems[i];
                if (item.mKind != Item::Text || (item.mFlags & (FlagStrike | FlagLink)) == 0) {
                    continue;
                }
                f32 thick = item.mSize * cThinLine;
                thick = thick < cThinnest ? cThinnest : thick;
                // A piece's trailing spaces are not struck or underlined.
                u32 end = item.mEnd;
                while (end > item.mBegin && mText[end - 1] == u' ') {
                    end--;
                }
                const f32 w = width(item.mBegin, end, item.mSize);
                if ((item.mFlags & FlagStrike) != 0) {
                    box(item.mX + w * 0.5f, item.mY + item.mSize * cStrikeDrop, w, thick, 0.0f, item.mColor, item.mColor, true);
                }
                if ((item.mFlags & FlagLink) != 0) {
                    box(item.mX + w * 0.5f, item.mY + item.mSize * cUnderDrop, w, thick, 0.0f, item.mColor, item.mColor, true);
                }
            }
        }

        void newLine() {
            endVisualLine();
            mY += mLineHeight;
            mLineX = mIndent;
            mLineFirst = mOut->mCount;
        }

        void closeCard() {
            if (!mCardOpen) {
                return;
            }
            mCardOpen = false;
            const f32 bottom = mY + cCardPad * 0.5f;
            Item& card = mOut->mItems[mCardBox];
            card.mX = mWidth * 0.5f;
            card.mY = (mCardTop + bottom) * 0.5f;
            card.mW = mWidth;
            card.mH = bottom - mCardTop;
            Item& bar = mOut->mItems[mCardBox + 1];
            bar.mX = cCardBar * 0.5f + 1.0f;
            bar.mY = card.mY;
            bar.mW = cCardBar;
            bar.mH = card.mH - 2.0f;
            mY = bottom + cCardGap;
        }

        void openCard(u32 kind) {
            mY += cCardGap;
            mCardTop = mY;
            mCardKind = kind;
            const u32 at = mOut->mCount;
            box(0.0f, 0.0f, 0.0f, 0.0f, cCardRadius, cCardFill[kind], cCardRing[kind], false);
            box(0.0f, 0.0f, 0.0f, 0.0f, cCardBar * 0.5f, cCardRing[kind], cCardRing[kind], false);
            if (mOut->mCount != at + 2) {
                return;  // full: the page is shown plain
            }
            mCardBox = at;
            mCardOpen = true;
            mY += cCardPad * 0.5f;
        }

        void line(u32 begin, u32 end, bool first) {
            u32 from = 0;
            u32 level = 0;
            u32 card = 0;
            const LineKind kind = lineKind(mText, begin, end, &from, &level, &card);
            const bool inCard = kind == LineCard || kind == LineCardLabel;
            if (mCardOpen && (!inCard || card != mCardKind || kind == LineCardLabel)) {
                closeCard();
            }
            if (kind == LineRule) {
                box(mWidth * 0.5f, mY + mBody * 0.5f, mWidth, cRuleHeight, 0.0f, cRule, cRule, false);
                mY += mBody;
                return;
            }
            bool blank = true;
            for (u32 i = from; i < end && blank; i++) {
                blank = mText[i] == u' ' || mText[i] < 0x20;
            }
            if (blank && !inCard) {
                mY += mBody * cBlankLine;
                return;
            }
            if (inCard && !mCardOpen) {
                openCard(card);
            }
            if (kind == LineHeading && !first) {
                mY += mBody * cHeadingBefore;
            }
            mSize = kind == LineHeading ? mBody * cHeadingScale[level] : mBody;
            mLineHeight = mSize * (kind == LineBullet ? cBulletLine : cLineGap);
            mIndent = inCard ? cCardBar + cCardPad : kind == LineBullet ? cBulletIndent : 0.0f;
            mRight = inCard ? mWidth - cCardPad : mWidth;
            mBaseColor = kind == LineHeading ? cStrong : kind == LineCardLabel ? cCardLabel[card] : cBody;
            mBaseBold = kind == LineHeading || kind == LineCardLabel;
            mLineX = mIndent;
            mLineFirst = mOut->mCount;
            if (blank) {
                mY += mBody * cBlankLine;
                return;
            }
            if (kind == LineBullet) {
                box(cBulletLeft + cBulletDot * 0.5f, centre(), cBulletDot, cBulletDot, cBulletDot * 0.5f, mBaseColor, mBaseColor, false);
            }
            Look open[cMostOpen + 1];
            u32 depth = 0;
            open[0].mFlags = 0;
            open[0].mBadge = 0;
            open[0].mColor = 0;
            u32 skipped = 0;  // marks past cMostOpen
            u32 i = from;
            while (i < end) {
                const char16_t c = mText[i];
                if (c == cOpenMark && i + 1 < end) {
                    Look next = open[depth];
                    const char16_t what = mText[i + 1];
                    i += 2;
                    switch (what) {
                    case u'b': next.mFlags |= FlagBold; break;
                    case u'i': next.mFlags |= FlagItalic; break;
                    case u's': next.mFlags |= FlagStrike; break;
                    case u'c': next.mFlags |= FlagCode; break;
                    case u'l': next.mFlags |= FlagLink; break;
                    case u'k': {
                        u32 value = 0;
                        u32 n = 0;
                        while (n < 6 && i + n < end && hexDigit(mText[i + n]) >= 0) {
                            value = value << 4 | static_cast< u32 >(hexDigit(mText[i + n]));
                            n++;
                        }
                        i += n;
                        if (n == 6) {
                            next.mColor = value << 8 | 0xFFu;
                        }
                        break;
                    }
                    case u'g':
                        if (i < end && mText[i] >= u'0' && mText[i] <= u'6') {
                            next.mBadge = static_cast< u8 >(mText[i] - u'0' + 1);
                            i++;
                        }
                        break;
                    default: break;
                    }
                    if (depth < cMostOpen) {
                        open[++depth] = next;
                    } else {
                        skipped++;
                    }
                    continue;
                }
                if (c == cCloseMark) {
                    if (skipped > 0) {
                        skipped--;
                    } else if (depth > 0) {
                        depth--;
                    }
                    i++;
                    continue;
                }
                if (c < 0x20) {
                    i++;
                    continue;
                }
                u32 stop = i;
                while (stop < end && mText[stop] >= 0x20) {
                    stop++;
                }
                textRun(i, stop, open[depth]);
                i = stop;
            }
            newLine();
            if (kind == LineBullet) {
                mY += cBulletGap;
            }
        }

        // The longest start of text[begin, end) no wider than `room` at `size`: at least one character.
        u32 fitting(u32 begin, u32 end, f32 size, f32 room) {
            u32 low = begin + 1;
            u32 high = end;
            while (low < high) {
                const u32 middle = (low + high + 1) / 2;
                if (width(begin, middle, size) <= room) {
                    low = middle;
                } else {
                    high = middle - 1;
                }
            }
            // Not inside a surrogate pair.
            if (low < end && low > begin + 1 && mText[low] >= 0xDC00 && mText[low] <= 0xDFFF) {
                low--;
            }
            return low;
        }

        void textRun(u32 begin, u32 end, const Look& rLook) {
            const bool badge = rLook.mBadge != 0;
            const bool code = (rLook.mFlags & FlagCode) != 0;
            const f32 size = badge ? mSize * cBadgeSize : mSize;
            const f32 pad = badge || code ? size * cChipPad * 2.0f : 0.0f;
            const bool bold = mBaseBold || (rLook.mFlags & FlagBold) != 0;
            u32 color = rLook.mColor != 0 ? rLook.mColor : mBaseColor;
            if (rLook.mColor == 0 && !mBaseBold) {
                if ((rLook.mFlags & FlagLink) != 0) {
                    color = cLink;
                } else if (code) {
                    color = cCode;
                } else if ((rLook.mFlags & FlagBold) != 0) {
                    color = cStrong;
                }
            }
            if (badge) {
                color = cBadgeText[rLook.mBadge - 1];
            }
            const f32 space = mMeasure.mWidth(mMeasure.mUser, u" ", 1, size);
            // A badge is one piece; so is a code run of several words that fits on a line (one chip, not one a word).
            bool whole = badge;
            if (code) {
                u32 first = begin;
                u32 last = end;
                while (first < last && mText[first] == u' ') {
                    first++;
                }
                while (last > first && mText[last - 1] == u' ') {
                    last--;
                }
                whole = first < last && width(first, last, size) + pad <= mRight - mIndent;
            }
            u32 at = begin;
            while (at < end) {
                // A piece: its leading spaces, a word, its trailing spaces (a whole run: all of it).
                u32 word = at;
                while (word < end && mText[word] == u' ') {
                    word++;
                }
                u32 wordEnd = word;
                if (whole) {
                    wordEnd = end;
                    while (wordEnd > word && mText[wordEnd - 1] == u' ') {
                        wordEnd--;
                    }
                } else {
                    while (wordEnd < end && mText[wordEnd] != u' ' &&
                           !(wordEnd > word && mMeasure.mBreaks != nullptr && mMeasure.mBreaks(mText[wordEnd - 1], mText[wordEnd]))) {
                        wordEnd++;
                    }
                }
                u32 next = wordEnd;
                while (next < end && mText[next] == u' ') {
                    next++;
                }
                if (word == wordEnd) {
                    // Spaces alone: room on the line, nothing drawn.
                    if (mLineX > mIndent) {
                        mLineX += space * static_cast< f32 >(next - at);
                    }
                    at = next;
                    continue;
                }
                f32 wordWidth = width(word, wordEnd, size) + pad;
                const f32 lead = mLineX > mIndent ? space * static_cast< f32 >(word - at) : 0.0f;
                if (mLineX > mIndent && mLineX + lead + wordWidth > mRight) {
                    newLine();
                }
                const f32 room = mRight - mIndent;
                u32 cut = wordEnd;
                if (wordWidth > room) {
                    // Wider than a whole line: as much as fits, the rest on the next.
                    cut = fitting(word, wordEnd, size, room - pad);
                    wordWidth = width(word, cut, size) + pad;
                }
                const f32 x = mLineX + (mLineX > mIndent ? space * static_cast< f32 >(word - at) : 0.0f);
                const u32 drawnEnd = cut == wordEnd ? next : cut;
                if (badge || code) {
                    const f32 high = size * cChipHigh;
                    if (badge) {
                        box(x + wordWidth * 0.5f, centre(), wordWidth, high, high * cChipRadius, cBadgeFill[rLook.mBadge - 1],
                            cBadgeRing[rLook.mBadge - 1], false);
                    } else {
                        box(x + wordWidth * 0.5f, centre(), wordWidth, high, high * cChipRadius, cCodeFill, cCodeRing, false);
                    }
                    text(x + size * cChipPad, word, cut, size, color, bold, rLook.mFlags, false);
                    mLineX = x + wordWidth + (badge ? mSize * cBadgeAfter : 0.0f);
                } else {
                    text(x, word, drawnEnd, size, color, bold, rLook.mFlags, true);
                    mLineX = x + wordWidth + (drawnEnd > cut ? space * static_cast< f32 >(drawnEnd - cut) : 0.0f);
                }
                if (cut < wordEnd) {
                    newLine();
                    at = cut;
                    continue;
                }
                at = next;
            }
        }

        void text(f32 x, u32 begin, u32 end, f32 size, u32 color, bool bold, u8 flags, bool join) {
            // The piece before on this line, of the same look and right before it in the text, takes it.
            if (join && mOut->mCount > mLineFirst) {
                Item& last = mOut->mItems[mOut->mCount - 1];
                if (last.mKind == Item::Text && last.mEnd == begin && last.mColor == color && last.mSize == size &&
                    last.mBold == bold && last.mFlags == flags) {
                    last.mEnd = end;
                    last.mW = x + width(begin, end, size) - last.mX;
                    return;
                }
            }
            if (Item* p = add(Item::Text)) {
                p->mX = x;
                p->mY = centre();
                p->mW = width(begin, end, size);
                p->mSize = size;
                p->mColor = color;
                p->mBegin = begin;
                p->mEnd = end;
                p->mFlags = flags;
                p->mBold = bold;
                mOut->mTexts += bold ? 2 : 1;
            }
        }

        const char16_t* mText;
        f32 mWidth;
        f32 mBody;
        Measure mMeasure;
        Layout* mOut;
        f32 mY;           // the line's top, down from the page's
        f32 mLineX;       // the next piece's left
        u32 mLineFirst;   // the line's first item
        f32 mIndent;
        f32 mRight;
        f32 mSize;
        f32 mLineHeight;
        u32 mBaseColor;
        bool mBaseBold;
        bool mCardOpen;
        u32 mCardKind;
        u32 mCardBox;     // its box's item, its bar the next
        f32 mCardTop;
    };

    // Lays out text[0, length) `width` wide with the body's letters at `body`.
    inline void lay(const char16_t* pText, u32 length, f32 width, f32 body, const Measure& rMeasure, Layout* pOut) {
        Builder builder(pText, width, body, rMeasure, pOut);
        builder.run(length);
    }

    // text[0, length) without its marks, into pOut (room for twice `length`: a rule's two
    // characters are three without it): a page drawn plain. Its length.
    inline u32 unmark(const char16_t* pText, u32 length, char16_t* pOut) {
        u32 out = 0;
        for (u32 i = 0; i < length; i++) {
            const char16_t c = pText[i];
            if (c == cLineMark) {
                if (i + 1 < length && pText[i + 1] == u'-') {
                    pOut[out++] = u'-';
                    pOut[out++] = u'-';
                    pOut[out++] = u'-';
                } else if (i + 1 < length && pText[i + 1] == u'u') {
                    pOut[out++] = u'-';
                    pOut[out++] = u' ';
                }
                i++;  // the line's kind
                continue;
            }
            if (c == cOpenMark) {
                if (i + 1 < length) {
                    const char16_t what = pText[++i];
                    if (what == u'k') {
                        for (u32 n = 0; n < 6 && i + 1 < length && hexDigit(pText[i + 1]) >= 0; n++) {
                            i++;
                        }
                    } else if (what == u'g' && i + 1 < length && pText[i + 1] >= u'0' && pText[i + 1] <= u'6') {
                        i++;
                    }
                }
                continue;
            }
            if (c == cCloseMark) {
                continue;
            }
            pOut[out++] = c;
        }
        return out;
    }

    // An update's notes, the plain text they are kept as (update.cpp plain_notes), as a page: a line that begins with "- "
    // or "* " an item of a list (an indented line right after it is more of it), a short line that ends in a colon a bold
    // label, any other line a paragraph's. One blank line between two of a different kind, none between two items. Into
    // pOut, room for 4 * length + 8; the page's length.
    const u32 cLabelMost = 48;  // a label's characters

    inline bool isLabel(const char16_t* pText, u32 length) {
        if (length < 2 || length > cLabelMost || (pText[length - 1] != u':' && pText[length - 1] != 0xFF1A)) {
            return false;
        }
        for (u32 i = 0; i + 2 < length; i++) {
            if (pText[i] == u':' && pText[i + 1] == u'/' && pText[i + 2] == u'/') {
                return false;
            }
        }
        return true;
    }

    inline u32 fromNotes(const char16_t* pText, u32 length, char16_t* pOut) {
        enum Kind { None, Words, Label, Bullet };
        Kind before = None;
        bool blank = false;
        u32 out = 0;
        u32 at = 0;
        while (at < length) {
            u32 end = at;
            while (end < length && pText[end] != u'\n') {
                end++;
            }
            u32 from = at;
            u32 to = end;
            while (from < to && pText[from] <= u' ') {
                from++;
            }
            while (to > from && pText[to - 1] <= u' ') {
                to--;
            }
            const bool indented = from > at;
            at = end + 1;
            if (from == to) {
                blank = true;
                continue;
            }
            Kind kind = Words;
            bool more = false;
            if (to - from > 2 && (pText[from] == u'-' || pText[from] == u'*') && pText[from + 1] == u' ') {
                kind = Bullet;
                from += 2;
                while (from < to && pText[from] <= u' ') {
                    from++;
                }
            } else if (indented && before == Bullet && !blank) {
                kind = Bullet;
                more = true;
                pOut[out++] = u' ';
            } else if ((before != Words || blank) && isLabel(pText + from, to - from)) {
                kind = Label;
            }
            if (!more) {
                if (before != None) {
                    pOut[out++] = u'\n';
                    if (kind != before || kind == Label || (kind == Words && blank)) {
                        pOut[out++] = u'\n';
                    }
                }
                if (kind == Bullet) {
                    pOut[out++] = cLineMark;
                    pOut[out++] = u'u';
                } else if (kind == Label) {
                    pOut[out++] = cOpenMark;
                    pOut[out++] = u'b';
                }
            }
            for (u32 i = from; i < to; i++) {
                pOut[out++] = pText[i] < u' ' ? u' ' : pText[i];  // no mark of its own
            }
            if (kind == Label) {
                pOut[out++] = cCloseMark;
            }
            before = kind;
            blank = false;
        }
        return out;
    }

    // Whether a page holds any mark (else the menu draws it as it draws any page).
    inline bool marked(const char16_t* pText, u32 length) {
        for (u32 i = 0; i < length; i++) {
            if (pText[i] == cLineMark || pText[i] == cOpenMark) {
                return true;
            }
        }
        return false;
    }
}  // namespace NebulaRichPage
