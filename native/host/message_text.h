// The game's message text as the host shows it (Discord's status, the settings' galaxy select): UTF-16 as UTF-8, at most
// 256 units. The game gives a name's characters, its tags left out (MR::getPlainText, Game/Util/TextRunBuffer.hpp): the
// text is plain, a control unit shows as a space. Header only (host_main.cpp and message_text_tests.cpp).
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
