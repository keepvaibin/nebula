/* A mod's text (UTF-8) as the game's message text (UTF-16 units), with the game's message tags written in brackets.
   The words, their groups and arguments are luma_text_tags.h's table, the one LumaScript's runtime and LumaLink's cook
   use too; "[[" is one "[", and brackets that name no tag stay as written. The UTF-8 is read by the game's one set of
   rules (nebula_utf8.h): a bad form is U+FFFD.

   Header-only, no library calls: the game module (NebulaMods) and the host's tests use it. */
#ifndef NEBULA_TEXT_TAGS_H
#define NEBULA_TEXT_TAGS_H

#include <stdint.h>

#include "luma_text_tags.h"
#include "nebula_utf8.h"

#ifdef __cplusplus

namespace nebula_text {

/* The most parameter units a tag holds: its length is a byte. */
constexpr uint32_t kTagUnitsMax = 124u;

/* pUtf8 read item by item into rSink, in order: rSink.code(c) for a character (a code point), rSink.tag(group, tag,
   params, count) for a tag (its group, its number and its parameter units). The game builds a text in runs from it
   (TextRunBuffer, the game's one builder of text: NebulaMods.cpp); encode writes the units. */
template < class Sink >
inline void parse(const char* pUtf8, Sink& rSink) {
    uint32_t length = 0;
    while (pUtf8[length] != 0) {
        length++;
    }
    for (uint32_t i = 0; i < length;) {
        if (pUtf8[i] == '[') {
            uint16_t units[3u + LUMA_TEXT_TAG_UNITS_MOST];
            size_t used = 0;
            const uint32_t count = luma_text_tag_encode(pUtf8 + i, length - i, &used, units);
            if (count == 1u) {
                // "[[": one '['.
                rSink.code(units[0]);
                i += static_cast< uint32_t >(used);
                continue;
            }
            if (count != 0) {
                // The table's tag as luma_text_tag_encode lays it out: its group in the second unit's high byte, its
                // number, then its parameters.
                rSink.tag(static_cast< uint32_t >(units[1]) >> 8, units[2], units + 3, count - 3u);
                i += static_cast< uint32_t >(used);
                continue;
            }
        }
        // The game's one set of UTF-8 rules (nebula_utf8.h): a bad form is U+FFFD.
        const uint8_t* const pText = reinterpret_cast< const uint8_t* >(pUtf8);
        const uint8_t* p = pText + i;
        const uint32_t code = nebula_utf8::next(p, pText + length);
        i = static_cast< uint32_t >(p - pText);
        rSink.code(code);
    }
}

namespace detail {

/* The units of a text into a room (with its 0): an item whole or not at all; every unit counted. */
struct Writer {
    char16_t* out;
    uint32_t room;  // units out holds, with the 0
    uint32_t count;
    uint32_t written;
    void put(const uint16_t* pUnits, uint32_t num) {
        if (out != nullptr && written == count && count + num < room) {
            for (uint32_t k = 0; k < num; k++) {
                out[count + k] = static_cast< char16_t >(pUnits[k]);
            }
            written += num;
        }
        count += num;
    }
    void code(uint32_t c) {
        char16_t units[2];
        const uint32_t num = nebula_utf8::put_utf16(c, units);
        const uint16_t words[2] = {static_cast< uint16_t >(units[0]), static_cast< uint16_t >(units[1])};
        put(words, num);
    }
    /* A tag in the game's text: 0x1A, its length in bytes (6 and 2 a parameter) and group, its number, its parameters. */
    void tag(uint32_t group, uint32_t id, const uint16_t* pParams, uint32_t num) {
        uint16_t units[3u + LUMA_TEXT_TAG_UNITS_MOST];
        const uint32_t params = num < LUMA_TEXT_TAG_UNITS_MOST ? num : LUMA_TEXT_TAG_UNITS_MOST;
        units[0] = 0x1Au;
        units[1] = static_cast< uint16_t >((6u + 2u * params) | (group << 8));
        units[2] = static_cast< uint16_t >(id);
        for (uint32_t k = 0; k < params; k++) {
            units[3 + k] = pParams[k];
        }
        put(units, 3u + params);
    }
};

}  // namespace detail

/* pUtf8 in the disc's text form (0x1A tags, luma_text_tags.h) into pOut (room units with the 0; cut to fit, a
   character or tag whole), returning the units the whole text needs without its 0. pOut null measures. Mod surface,
   out of the native work (P-320): the game builds runs with parse, never this form. */
inline uint32_t encode(const char* pUtf8, char16_t* pOut, uint32_t room) {
    detail::Writer writer = {pOut, room, 0, 0};
    parse(pUtf8, writer);
    if (pOut != nullptr && room != 0) {
        pOut[writer.written] = 0;
    }
    return writer.count;
}

}  // namespace nebula_text

#endif  // __cplusplus

#endif  // NEBULA_TEXT_TAGS_H
