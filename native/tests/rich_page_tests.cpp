// A mod's ABOUT page drawn styled (NebulaRichPage.hpp, MODQA-032): the marks the host writes (rich_text.h to_styled)
// laid out as pieces of text and boxes, measured here with letters of a fixed width.
#include "Game/Screen/NebulaRichPage.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
    int sFailures = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            sFailures++;
            std::fprintf(stderr, "FAIL: %s\n", pWhat);
        }
    }

    // Every letter half its size wide.
    float halfWide(void*, const char16_t*, unsigned length, float size) {
        return static_cast< float >(length) * size * 0.5f;
    }

    NebulaRichPage::Layout sLayout;
    std::u16string sText;

    const NebulaRichPage::Layout& lay(const char16_t* pText, float width = 200.0f) {
        sText = pText;
        const NebulaRichPage::Measure measure = {nullptr, halfWide};
        NebulaRichPage::lay(sText.c_str(), static_cast< unsigned >(sText.size()), width, 10.0f, measure, &sLayout);
        return sLayout;
    }

    std::u16string words(const NebulaRichPage::Item& rItem) {
        return sText.substr(rItem.mBegin, rItem.mEnd - rItem.mBegin);
    }

    // The n-th item of a kind.
    const NebulaRichPage::Item* nth(NebulaRichPage::Item::Kind kind, unsigned n, bool over = false) {
        for (unsigned i = 0; i < sLayout.mCount; i++) {
            const NebulaRichPage::Item& item = sLayout.mItems[i];
            if (item.mKind == kind && (kind == NebulaRichPage::Item::Text || item.mOver == over) && n-- == 0) {
                return &item;
            }
        }
        return nullptr;
    }

    bool near(float a, float b) {
        return a > b - 0.01f && a < b + 0.01f;
    }

    // The menu's text writer: letters 0.5 of the size wide, a space 0.3, a letter gap of 0.05 between letters and none
    // after the last; no box for spaces alone.
    float letter(char16_t c, float size) {
        return (c == u' ' ? 0.3f : 0.5f) * size;
    }

    float writerBox(void*, const char16_t* pText, unsigned length, float size) {
        unsigned spaces = 0;
        while (spaces < length && pText[spaces] == u' ') {
            spaces++;
        }
        if (spaces == length) {
            return 0.0f;
        }
        float box = 0.0f;
        for (unsigned i = 0; i < length; i++) {
            box += letter(pText[i], size) + (i != 0 ? 0.05f * size : 0.0f);
        }
        return box;
    }

    const NebulaRichPage::WriterBox sWriter = {nullptr, writerBox, 0.05f};

    float writerWidth(void*, const char16_t* pText, unsigned length, float size) {
        return NebulaRichPage::writerAdvance(sWriter, pText, length, size);
    }

    // Where the writer starts letter `at` of a line drawn whole.
    float drawnAt(const std::u16string& rLine, unsigned at, float size) {
        float x = 0.0f;
        for (unsigned i = 0; i < at; i++) {
            x += letter(rLine[i], size) + 0.05f * size;
        }
        return x;
    }

    // The text item whose letters begin with `pStart`.
    const NebulaRichPage::Item* starting(const char16_t* pStart) {
        for (unsigned i = 0; i < sLayout.mCount; i++) {
            const NebulaRichPage::Item& item = sLayout.mItems[i];
            if (item.mKind == NebulaRichPage::Item::Text && sText.compare(item.mBegin, std::char_traits< char16_t >::length(pStart), pStart) == 0) {
                return &item;
            }
        }
        return nullptr;
    }
}  // namespace

int main() {
    using namespace NebulaRichPage;
    typedef Item::Kind K;

    // Plain text: one piece a line, words wrapped at the width (letters 5 wide at size 10; 200 wide: 40 letters).
    lay(u"one two three");
    expect(sLayout.mCount == 1 && words(sLayout.mItems[0]) == u"one two three" && sLayout.mItems[0].mColor == cBody &&
               !sLayout.mItems[0].mBold && near(sLayout.mItems[0].mY, 7.5f) && near(sLayout.mHeight, 15.0f),
           "a plain line is one piece in the body's colour, its capitals centred on its line");
    expect(!marked(sText.c_str(), static_cast< unsigned >(sText.size())), "a page without marks is not marked");
    lay(u"aaaa bbbb cccc", 50.0f);
    expect(sLayout.mCount == 2 && words(sLayout.mItems[0]) == u"aaaa bbbb " && words(sLayout.mItems[1]) == u"cccc" &&
               near(sLayout.mItems[1].mX, 0.0f) && near(sLayout.mItems[1].mY, 22.5f) && near(sLayout.mHeight, 30.0f),
           "a line wider than the page goes on below, at a word");
    lay(u"abcdefghijklmnopqrstuvwxyz", 50.0f);
    expect(sLayout.mCount == 3 && words(sLayout.mItems[0]) == u"abcdefghij" && words(sLayout.mItems[2]) == u"uvwxyz",
           "a word wider than the page is cut where it fills a line");

    // Headings: larger, strong, bold; more room above one below other lines.
    lay(u"\u00011Title\n\u00012Sub\n\u00013Third");
    const Item* h1 = nth(K::Text, 0);
    const Item* h2 = nth(K::Text, 1);
    const Item* h3 = nth(K::Text, 2);
    expect(h1 && h2 && h3 && words(*h1) == u"Title" && near(h1->mSize, 15.0f) && near(h2->mSize, 12.5f) &&
               near(h3->mSize, 11.0f) && h1->mBold && h1->mColor == cStrong && sLayout.mTexts == 6,
           "headings are 1.5, 1.25 and 1.1 times the body, strong and bold (drawn twice)");
    expect(h1 && h2 && near(h1->mY, 11.25f) && near(h2->mY, 22.5f + 3.5f + 9.375f),
           "a heading's line is as high as its letters; one below others has room above it");

    // Marks in a line: bold, italic, struck, code, link, colour, badge.
    lay(u"a \u0002bB\u0003 \u0002iI\u0003 \u0002sS\u0003 \u0002cC\u0003 \u0002lL\u0003 \u0002kFF8800K\u0003 \u0002g3R\u0003 z");
    expect(marked(sText.c_str(), static_cast< unsigned >(sText.size())), "a page with marks is marked");
    const Item* b = nullptr;
    const Item* it = nullptr;
    const Item* st = nullptr;
    const Item* co = nullptr;
    const Item* li = nullptr;
    const Item* ko = nullptr;
    const Item* ba = nullptr;
    const Item* z = nullptr;
    for (unsigned i = 0; i < sLayout.mCount; i++) {
        const Item& item = sLayout.mItems[i];
        if (item.mKind != K::Text) {
            continue;
        }
        const std::u16string w = words(item);
        if (w.rfind(u"B", 0) == 0) b = &item;
        if (w.rfind(u"I", 0) == 0) it = &item;
        if (w.rfind(u"S", 0) == 0) st = &item;
        if (w.rfind(u"C", 0) == 0) co = &item;
        if (w.rfind(u"L", 0) == 0) li = &item;
        if (w.rfind(u"K", 0) == 0) ko = &item;
        if (w.rfind(u"R", 0) == 0) ba = &item;
        if (w.rfind(u"z", 0) == 0) z = &item;
    }
    expect(b && b->mBold && b->mColor == cStrong, "bold is strong and drawn twice");
    expect(it && !it->mBold && it->mColor == cBody && (it->mFlags & FlagItalic) != 0,
           "italic is the body's colour, marked to be slanted");
    expect(co && co->mColor == cCode, "code has its own colour");
    expect(li && li->mColor == cLink, "a link has its own colour");
    expect(ko && ko->mColor == 0xFF8800FFu, "a colour mark draws its colour");
    expect(ba && ba->mColor == cBadgeText[3] && near(ba->mSize, 8.5f), "a badge's letters are smaller, light on its colour");
    expect(z && z->mColor == cBody, "a closed mark ends: the text after it is the body's");
    // Under the text: the code's chip and the badge's; over it: the struck line and the link's line.
    const Item* chip = nth(K::Box, 0);
    const Item* badge = nth(K::Box, 1);
    expect(chip && co && chip->mColor == cCodeFill && near(chip->mW, 5.0f + 7.0f) && near(chip->mX, co->mX - 3.5f + 6.0f),
           "code sits on a chip as wide as it and its two pads");
    expect(badge && ba && badge->mColor == cBadgeFill[3] && badge->mRing == cBadgeRing[3] && near(badge->mH, 8.5f * 1.3f),
           "a badge is a box of its colour behind its letters");
    const Item* strike = nth(K::Box, 0, true);
    const Item* under = nth(K::Box, 1, true);
    expect(strike && st && strike->mColor == st->mColor && near(strike->mW, 5.0f) && near(strike->mY, st->mY + 0.6f),
           "struck text has a line through it, as wide as its letters");
    expect(under && li && under->mColor == cLink && near(under->mY, li->mY + 6.2f), "a link has a line under it");
    expect(sLayout.mBoxes == 2 && sLayout.mOvers == 2, "boxes counted under and over the text");
    // A code run of several words is one chip; one wider than a line breaks at its words.
    lay(u"a \u0002cone two three\u0003 z");
    expect(sLayout.mBoxes == 1 && nth(K::Box, 0) && near(nth(K::Box, 0)->mW, 13.0f * 5.0f + 7.0f),
           "a code run of three words is one chip as wide as them and its pads");
    lay(u"a \u0002cone two three\u0003 z", 50.0f);
    expect(sLayout.mBoxes == 3, "a code run wider than a line is a chip a word");

    // Styled runs placed where the writer would draw the line whole (MODQA-032: "turnsgold", ":" over the "l"): the
    // advance is the writer's box and a gap; a space between letters, the advance "x x" has over "xx".
    {
        const NebulaRichPage::Measure measure = {nullptr, writerWidth};
        sText = u"A coin turns \u0002bgold\u0003, with \u0002ino code at all\u0003: one \u0002kFFC83Claunch star\u0003.";
        NebulaRichPage::lay(sText.c_str(), static_cast< unsigned >(sText.size()), 1000.0f, 10.0f, measure, &sLayout);
        const std::u16string whole = u"A coin turns gold, with no code at all: one launch star.";
        const Item* gold = starting(u"gold");
        const Item* with = starting(u", with");
        const Item* colon = starting(u": one");
        const Item* star = starting(u"launch");
        const Item* stop = starting(u".");
        expect(gold && near(gold->mX, drawnAt(whole, 13, 10.0f)), "a bold run starts after the space before it");
        expect(with && near(with->mX, drawnAt(whole, 17, 10.0f)), "the text after a bold run starts where its letters end");
        expect(colon && near(colon->mX, drawnAt(whole, 38, 10.0f)), "the text after an italic run of words is not drawn over it");
        expect(star && near(star->mX, drawnAt(whole, 44, 10.0f)) && stop && near(stop->mX, drawnAt(whole, 55, 10.0f)),
               "a coloured run, and the text after it, where the whole line has them");
    }

    // The slant (MODQA-052): the group's rotation and scale and the text's rotation, as a pane builds them (Pane.cpp
    // CalculateMtxSelf: scale, then rotation about z, R = [c -s; s c]; a child's matrix after its parent's), are x + 0.2y.
    {
        const double pi = 3.14159265358979323846;
        const double a = cSlantOuter * pi / 180.0;
        const double b = cSlantInner * pi / 180.0;
        // R(a) S
        const double m00 = std::cos(a) * cSlantScaleX, m01 = -std::sin(a) * cSlantScaleY;
        const double m10 = std::sin(a) * cSlantScaleX, m11 = std::cos(a) * cSlantScaleY;
        // (R(a) S) R(b)
        const double p00 = m00 * std::cos(b) + m01 * std::sin(b), p01 = -m00 * std::sin(b) + m01 * std::cos(b);
        const double p10 = m10 * std::cos(b) + m11 * std::sin(b), p11 = -m10 * std::sin(b) + m11 * std::cos(b);
        const auto same = [](double x, double y) { return x > y - 1e-5 && x < y + 1e-5; };
        expect(same(p00, 1.0) && same(p01, cSlant) && same(p10, 0.0) && same(p11, 1.0),
               "the panes draw italic slanted: x moves 0.2 a unit up, y and widths unchanged");
        if (!(same(p00, 1.0) && same(p01, cSlant) && same(p10, 0.0) && same(p11, 1.0))) {
            std::fprintf(stderr, "  slant [%f %f; %f %f]\n", p00, p01, p10, p11);
        }
    }

    // Marks in marks: a link in bold keeps both.
    lay(u"\u0002b\u0002lboth\u0003 bold\u0003 plain");
    expect(sLayout.mItems[0].mKind == K::Text && words(sLayout.mItems[0]) == u"both" && sLayout.mItems[0].mBold &&
               sLayout.mItems[0].mColor == cLink && (sLayout.mItems[0].mFlags & FlagLink) != 0,
           "marks inside marks add up");
    const Item* bold = nth(K::Text, 1);
    const Item* plain = nth(K::Text, 2);
    expect(bold && plain && words(*bold) == u"bold" && bold->mBold && words(*plain) == u"plain" && near(bold->mX, 4.0f * 5.0f + 5.0f) && !plain->mBold,
           "the outer mark goes on after the inner one closes, and ends at its close");
    // A line's end closes every mark; a stray close does nothing.
    lay(u"\u0002bopen\nnext\u0003 x");
    const Item* next = nth(K::Text, 1);
    expect(next && words(*next) == u"next" && !next->mBold && next->mColor == cBody, "a line's end closes its marks");
    // A colour that is not six hex digits names none.
    lay(u"\u0002kFF88text\u0003");
    expect(sLayout.mCount == 1 && sLayout.mItems[0].mColor == cBody, "a short colour is no colour");

    // Cards: a label line and its lines in one box with a bar; a quote without a label; a new label a new card.
    lay(u"before\n\u0001NNote\n\u0001nline one\n\u0001nline two\n\u0001TTip\n\u0001ttip line\n\u0001qquoted\nafter");
    const Item* note = nth(K::Box, 0);
    const Item* bar = nth(K::Box, 1);
    const Item* tip = nth(K::Box, 2);
    const Item* quote = nth(K::Box, 4);
    const Item* label = nth(K::Text, 1);
    const Item* first = nth(K::Text, 2);
    expect(note && bar && note->mColor == cCardFill[0] && note->mRing == cCardRing[0] && bar->mColor == cCardRing[0] &&
               near(note->mW, 200.0f),
           "a note is a card across the page with a bar of its colour");
    expect(label && first && label->mColor == cCardLabel[0] && label->mBold && near(label->mX, cCardBar + cCardPad) &&
               near(first->mX, cCardBar + cCardPad) && first->mColor == cBody,
           "a card's label is bold in its colour and its lines are inside it");
    expect(note && label && first && note->mY - note->mH * 0.5f < label->mY - 7.5f &&
               note->mY + note->mH * 0.5f > first->mY + 15.0f + 7.5f - 0.01f,
           "the card holds its three lines");
    expect(tip && tip->mColor == cCardFill[1] && note && tip->mY > note->mY + note->mH * 0.5f, "a new label starts a card below");
    expect(quote && quote->mColor == cCardFill[3], "quoted lines are a card of their own");
    const Item* after = nth(K::Text, 7);
    expect(after && words(*after) == u"after" && near(after->mX, 0.0f) && quote &&
               after->mY - 7.5f >= quote->mY + quote->mH * 0.5f,
           "the text after a card is below it, at the page's left");
    // A card's lines wrap inside it.
    lay(u"\u0001nxxxx yyyy zzzz", 60.0f);
    const Item* w1 = nth(K::Text, 0);
    const Item* w2 = nth(K::Text, 1);
    expect(w1 && w2 && near(w2->mX, cCardBar + cCardPad) && w2->mY > w1->mY, "a card's long line goes on inside the card");

    // A line across the page.
    lay(u"a\n\u0001-\nb");
    const Item* rule = nth(K::Box, 0);
    expect(rule && rule->mColor == cRule && near(rule->mW, 200.0f) && near(rule->mH, cRuleHeight), "--- is a line across the page");

    // Blank lines are shorter than a line of text.
    lay(u"a\n\nb");
    expect(near(sLayout.mHeight, 15.0f + 6.0f + 15.0f), "a blank line between paragraphs");

    // Too many pieces: the page is to be shown plain.
    std::u16string many;
    for (int i = 0; i < 500; i++) {
        many += u"\u0002bx\u0003\u0002iy\u0003";
    }
    lay(many.c_str(), 100000.0f);
    expect(sLayout.mFull && sLayout.mCount == cMostItems, "more pieces than it holds: full, and shown plain");

    // Drawn plain: the marks gone, the line across the page as ---.
    {
        const std::u16string marked = u"\u00011Title\n\u0001NNote\n\u0001nA \u0002bB\u0003 \u0002kFF8800C\u0003 \u0002g3D\u0003\n\u0001-";
        char16_t out[64];
        const unsigned n = unmark(marked.c_str(), static_cast< unsigned >(marked.size()), out);
        expect(std::u16string(out, n) == u"Title\nNote\nA B C D\n---", "a page drawn plain loses its marks");
    }

    if (sFailures != 0) {
        std::fprintf(stderr, "rich page tests FAILED (%d)\n", sFailures);
        return 1;
    }
    std::puts("rich page tests passed");
    return 0;
}
