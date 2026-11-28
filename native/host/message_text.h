// The game's message text as the host shows it (Discord's status, the settings' galaxy select): UTF-16 as UTF-8, at most
// 256 units. The game gives a name's characters with its tags left out (MR::getPlainText, Game/Util/TextRunBuffer.hpp); a
// tag that reaches the host all the same (0x1A, then its length in bytes in the next unit's low byte and its group in the
// high byte, P-275) is skipped as the game's one reader skips it, never past the text's end. Header only (host_main.cpp
// and message_text_tests.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace galaxy::host {

inline std::string message_utf8(const uint16_t* text) {
    std::string out;
    if (text == nullptr) return out;
    size_t length = 0;
    while (length < 256u && text[length] != 0u) ++length;
    for (size_t i = 0; i < length; ++i) {
        uint32_t c = text[i];
        if (c == 0x1Au) {
            // The units after the 0x1A: (length - 2) / 2, none for a length under 2 (TextRunBuffer.cpp readInTextTag).
            const uint32_t bytes = i + 1u < length ? (static_cast<uint32_t>(text[i + 1u]) & 0xFFu) : 0u;
            const size_t skip = bytes >= 2u ? (bytes - 2u) / 2u : 0u;
            const size_t left = length - 1u - i;
            i += skip < left ? skip : left;
            continue;
        }
        if (c >= 0xD800u && c <= 0xDBFFu && i + 1u < length && text[i + 1u] >= 0xDC00u && text[i + 1u] <= 0xDFFFu) {
            c = 0x10000u + ((c - 0xD800u) << 10u) + (text[i + 1u] - 0xDC00u);
            ++i;
        }
        if (c < 0x20u) c = ' ';
        if (c < 0x80u) {
            out += static_cast<char>(c);
        } else if (c < 0x800u) {
            out += static_cast<char>(0xC0u | (c >> 6u));
            out += static_cast<char>(0x80u | (c & 0x3Fu));
        } else if (c < 0x10000u) {
            out += static_cast<char>(0xE0u | (c >> 12u));
            out += static_cast<char>(0x80u | ((c >> 6u) & 0x3Fu));
            out += static_cast<char>(0x80u | (c & 0x3Fu));
        } else {
            out += static_cast<char>(0xF0u | (c >> 18u));
            out += static_cast<char>(0x80u | ((c >> 12u) & 0x3Fu));
            out += static_cast<char>(0x80u | ((c >> 6u) & 0x3Fu));
            out += static_cast<char>(0x80u | (c & 0x3Fu));
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    return out;
}

}  // namespace galaxy::host
