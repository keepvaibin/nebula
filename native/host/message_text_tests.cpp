// Tests for message_text.h: the host's reading of the game's message text (P-275): plain text, read to its 0 or its
// 256th unit and never past either, a control unit a space, a pair one code point.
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

    // A control unit (a line end, a 0x1A) is a space: no unit after it is skipped or read as a length. The units after
    // the 0 are a guard: were they read, 'X' would show.
    const std::vector<uint16_t> control = {u'A', u'\n', u'B', 0x1A, 8 | (0xFF << 8), 0, u'X', u'X', 0};
    ok &= expect(message_utf8(control.data()) == "A B \xEF\xBC\x88", "control units are spaces, the next unit a character");
    const std::vector<uint16_t> controlOnly = {u'A', 0x1A, u'B', 0, u'X'};
    ok &= expect(message_utf8(controlOnly.data()) == "A B", "a 0x1A is a space");

    // A high surrogate as the text's last unit: not paired with the unit past the 0.
    const std::vector<uint16_t> lastHigh = {u'A', 0xD83D, 0, 0xDE00};
    ok &= expect(message_utf8(lastHigh.data()) == "A\xED\xA0\xBD", "a lone high surrogate at the end is not paired past it");

    // A text of more than 256 units: the first 256 are read, a pair split at the 256th not joined past it.
    std::vector<uint16_t> longText(300, u'a');
    longText[255] = 0xD83D;
    longText[256] = 0xDE00;
    longText[299] = 0;
    ok &= expect(message_utf8(longText.data()) == std::string(255, 'a') + "\xED\xA0\xBD", "at most 256 units, a pair cut at them");

    // A pair is one code point.
    const std::vector<uint16_t> pair = {u'A', 0xD83D, 0xDE00, 0};
    ok &= expect(message_utf8(pair.data()) == "A\xF0\x9F\x98\x80", "a pair is one code point");

    if (ok) {
        std::cout << "message_text: all passed\n";
    }
    return ok ? 0 : 1;
}
