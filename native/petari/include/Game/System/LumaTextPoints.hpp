#pragma once

// A mod's text as code points, for the draw and ui services (LumaDraw.cpp, LumaUi.cpp): UTF-8 read into code points,
// and the first code point of a UTF-16 text a font cannot draw. Every code point to U+10FFFF is itself (the fonts take
// code points, G7.4): one past U+FFFF is never replaced or said missing for being past it.

#include <nebula_types.h>

namespace luma {
    namespace text {
        // pOut from pText: false when not UTF-8. At most bytesMost bytes are read, cut at a character's start (*pCut);
        // pOut has room for bytesMost + 1 code points (the last 0). *pLength: the code points read.
        inline bool decodeUtf8(const char* pText, char32_t* pOut, u32 bytesMost, u32* pLength, bool* pCut) {
            const u8* p = reinterpret_cast< const u8* >(pText);
            u32 at = 0;
            u32 bytes = 0;
            *pCut = false;
            while (*p != 0) {
                u32 point = *p;
                u32 extra = 0;
                if (point >= 0xF0u && point <= 0xF4u) {
                    point &= 0x07u;
                    extra = 3;
                } else if (point >= 0xE0u && point <= 0xEFu) {
                    point &= 0x0Fu;
                    extra = 2;
                } else if (point >= 0xC2u && point <= 0xDFu) {
                    point &= 0x1Fu;
                    extra = 1;
                } else if (point >= 0x80u) {
                    return false;  // a continuation byte first, an overlong 2-byte lead, or past F4
                }
                if (bytes + 1 + extra > bytesMost) {
                    *pCut = true;
                    break;
                }
                for (u32 i = 1; i <= extra; i++) {
                    if ((p[i] & 0xC0u) != 0x80u) {
                        return false;
                    }
                    point = (point << 6) | (p[i] & 0x3Fu);
                }
                // Overlong forms, surrogates and past U+10FFFF are not UTF-8.
                if ((extra == 2 && point < 0x800u) || (extra == 3 && (point < 0x10000u || point > 0x10FFFFu)) ||
                    (point >= 0xD800u && point <= 0xDFFFu)) {
                    return false;
                }
                pOut[at++] = static_cast< char32_t >(point);
                p += 1 + extra;
                bytes += 1 + extra;
            }
            pOut[at] = 0;
            *pLength = at;
            return true;
        }

        // The first code point of pText (UTF-16, a surrogate pair one code point) that has(point) says no font glyph
        // for, 0 when every one is drawn. A control code is not drawn; a no-break space draws as the font's space
        // (ResFontBase::GetGlyphIndex), so either needs only has(0x20). A lone surrogate is missing as itself.
        template < class Has >
        u32 firstMissing(const char16_t* pText, Has has) {
            for (u32 i = 0; pText[i] != 0; i++) {
                u32 point = pText[i];
                if (point >= 0xD800u && point <= 0xDBFFu && pText[i + 1] >= 0xDC00u && pText[i + 1] <= 0xDFFFu) {
                    point = 0x10000u + ((point - 0xD800u) << 10u) + (pText[i + 1] - 0xDC00u);
                    i++;
                }
                if (point < 0x20u || has(point)) {
                    continue;
                }
                if ((point == 0xA0u || point == 0x202Fu) && has(0x20u)) {
                    continue;
                }
                return point;
            }
            return 0;
        }

        // `point` as UTF-8 in pOut (room for 5, the last 0).
        inline void encodeUtf8(u32 point, char* pOut) {
            if (point < 0x80u) {
                pOut[0] = static_cast< char >(point);
                pOut[1] = 0;
            } else if (point < 0x800u) {
                pOut[0] = static_cast< char >(0xC0u | (point >> 6u));
                pOut[1] = static_cast< char >(0x80u | (point & 0x3Fu));
                pOut[2] = 0;
            } else if (point < 0x10000u) {
                pOut[0] = static_cast< char >(0xE0u | (point >> 12u));
                pOut[1] = static_cast< char >(0x80u | ((point >> 6u) & 0x3Fu));
                pOut[2] = static_cast< char >(0x80u | (point & 0x3Fu));
                pOut[3] = 0;
            } else {
                pOut[0] = static_cast< char >(0xF0u | (point >> 18u));
                pOut[1] = static_cast< char >(0x80u | ((point >> 12u) & 0x3Fu));
                pOut[2] = static_cast< char >(0x80u | ((point >> 6u) & 0x3Fu));
                pOut[3] = static_cast< char >(0x80u | (point & 0x3Fu));
                pOut[4] = 0;
            }
        }
    }  // namespace text
}  // namespace luma
