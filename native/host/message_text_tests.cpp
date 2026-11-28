// Tests for message_text.h: the host's reading of the game's message text (P-275): a tag is skipped by its length in the
// next unit's low byte, and never past the text's end, whatever length it claims.
#include "message_text.h"

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {

using galaxy::host::message_utf8;

bool expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << '\n';
    }
    return condition;
}

}  // namespace

int main() {
    bool ok = true;

    // Plain text, as the game gives a name (MR::getPlainText): its characters, the spaces at both ends trimmed.
    const std::vector<uint16_t> plain = {u' ', u'G', u'a', 0xE9, u' ', u'S', u'k', u'y', u' ', 0};
    ok &= expect(message_utf8(plain.data()) == "Ga\xC3\xA9 Sky", "plain text, UTF-8, trimmed");
    ok &= expect(message_utf8(nullptr).empty(), "no text is empty");

    // A tag of length 8 in the system group (0xFF in the high byte), its number and parameter not 0 (a 0 ends the host's
    // text): its 4 units skipped, not 127 as the high byte gave.
    const std::vector<uint16_t> colour = {u'A', 0x1A, 8 | (0xFF << 8), 3, 0x0400, u'B', u'C', 0};
    ok &= expect(message_utf8(colour.data()) == "ABC", "a tag skipped by its length, the low byte");

    // A tag whose length runs past the text (its parameter's 0 ends the text here): the reading stops at the text's end,
    // nothing past the 0 is read. The units after the 0 are a guard: were they read, 'X' would show (the old skip, by the
    // high byte, jumped 5 units and showed "AXX").
    const std::vector<uint16_t> past = {u'A', 0x1A, 6 | (12 << 8), 0, u'X', u'X', u'X', u'X', u'X', 0};
    ok &= expect(message_utf8(past.data()) == "A", "a tag running past the text stops at its end");
    const std::vector<uint16_t> longTag = {u'A', u'B', 0x1A, 200 | (0x01 << 8), 7, 0, u'X', u'X', u'X', u'X', 0};
    ok &= expect(message_utf8(longTag.data()) == "AB", "a length past the text is cut at its end");

    // A 0x1A as the text's last unit, and a high surrogate as its last unit: neither reads past the end.
    const std::vector<uint16_t> lastTag = {u'A', 0x1A, 0, u'X'};
    ok &= expect(message_utf8(lastTag.data()) == "A", "an escape as the last unit");
    const std::vector<uint16_t> lastHigh = {u'A', 0xD83D, 0, 0xDE00};
    ok &= expect(message_utf8(lastHigh.data()) == "A\xED\xA0\xBD", "a lone high surrogate at the end is not paired past it");

    // A text of more than 256 units: the first 256 are read, a tag at the 255th cut at the 256th.
    std::vector<uint16_t> longText(300, u'a');
    longText[254] = 0x1A;
    longText[255] = 20;
    longText[299] = 0;
    ok &= expect(message_utf8(longText.data()) == std::string(254, 'a'), "at most 256 units, a tag cut at them");

    // A pair after a tag is one code point.
    const std::vector<uint16_t> pair = {0x1A, 6 | (0x03 << 8), 0x12, 0xD83D, 0xDE00, 0};
    ok &= expect(message_utf8(pair.data()) == "\xF0\x9F\x98\x80", "a picture tag, then a pair");

    if (ok) {
        std::cout << "message_text: all passed\n";
    }
    return ok ? 0 : 1;
}
