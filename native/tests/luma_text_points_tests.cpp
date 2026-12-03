// Game/System/LumaTextPoints.hpp: a mod's text read as code points by the draw and ui services (P-374). Before it,
// LumaDraw.cpp read a character past U+FFFF as U+FFFD, and LumaUi.cpp said any surrogate pair was missing from the font
// without asking it, after the fonts took code points (G7.4).
#include "Game/System/LumaTextPoints.hpp"

#include <cstdio>
#include <cstring>

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) {
            std::printf("FAIL: %s\n", what);
            failures++;
        }
    }

    // A font with the ASCII letters, a space and U+1F600, nothing else.
    bool hasGlyph(u32 point) {
        return point == 0x20u || (point >= 'A' && point <= 'z') || point == 0x1F600u;
    }
}  // namespace

int main() {
    char32_t out[33];
    u32 length = 0;
    bool cut = false;
    // "A", U+1F600 (F0 9F 98 80), U+10FFFF (F4 8F BF BF), "z"
    expect(luma::text::decodeUtf8("A\xF0\x9F\x98\x80\xF4\x8F\xBF\xBFz", out, 32, &length, &cut) && !cut && length == 4,
           "UTF-8 past U+FFFF: four code points");
    expect(out[0] == 'A' && out[1] == 0x1F600u && out[2] == 0x10FFFFu && out[3] == 'z' && out[4] == 0,
           "UTF-8 past U+FFFF: each code point itself, never U+FFFD");
    expect(luma::text::decodeUtf8("\xE2\x82\xAC", out, 32, &length, &cut) && length == 1 && out[0] == 0x20ACu,
           "UTF-8: a three-byte character");
    expect(!luma::text::decodeUtf8("\xF4\x90\x80\x80", out, 32, &length, &cut), "UTF-8: past U+10FFFF refused");
    expect(!luma::text::decodeUtf8("\xED\xA0\x80", out, 32, &length, &cut), "UTF-8: a surrogate refused");
    expect(!luma::text::decodeUtf8("\xF0\x8F\xBF\xBF", out, 32, &length, &cut), "UTF-8: an overlong four-byte form refused");
    expect(!luma::text::decodeUtf8("\xC0\x80", out, 32, &length, &cut), "UTF-8: an overlong two-byte form refused");
    expect(luma::text::decodeUtf8("ab\xF0\x9F\x98\x80", out, 5, &length, &cut) && cut && length == 2,
           "UTF-8: cut at the start of a character that does not fit");

    // U+1F600 as a surrogate pair (D83D DE00), U+1F601 (D83D DE01) the font lacks.
    const char16_t drawn[] = {u'A', 0xD83D, 0xDE00, u' ', u'z', 0};
    expect(luma::text::firstMissing(drawn, hasGlyph) == 0, "UTF-16: a pair the font has is not missing");
    const char16_t lacking[] = {u'A', 0xD83D, 0xDE00, 0xD83D, 0xDE01, 0};
    expect(luma::text::firstMissing(lacking, hasGlyph) == 0x1F601u, "UTF-16: a pair the font lacks is said as its code point");
    const char16_t control[] = {u'A', 0x0A, 0xA0, 0x202F, 0};
    expect(luma::text::firstMissing(control, hasGlyph) == 0, "UTF-16: a line end needs none, a no-break space the space");
    const char16_t lone[] = {u'A', 0xD83D, u'z', 0};
    expect(luma::text::firstMissing(lone, hasGlyph) == 0xD83Du, "UTF-16: a lone surrogate is missing as itself");

    char found[5];
    luma::text::encodeUtf8(0x1F600u, found);
    expect(std::strcmp(found, "\xF0\x9F\x98\x80") == 0, "found: U+1F600 as four bytes");
    luma::text::encodeUtf8(0x20ACu, found);
    expect(std::strcmp(found, "\xE2\x82\xAC") == 0, "found: U+20AC as three bytes");
    if (failures == 0) {
        std::printf("mod text code points: all passed\n");
    }
    return failures == 0 ? 0 : 1;
}
