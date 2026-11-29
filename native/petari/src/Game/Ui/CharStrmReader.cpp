#include "Game/Ui/CharStrmReader.hpp"

namespace Ui {
    namespace {
        inline bool IsSJISLeadByte(u8 c) {
            return ((0x81 <= c) && (c < 0xA0)) || (0xE0 <= c);
        }
    };  // namespace

    CharCode CharStrmReader::ReadNextCharUTF8() {
        const u8 lead = GetChar< u8 >();
        // The lead byte's length; a continuation byte missing (the text's 0 among them) makes the lead U+FFFD alone.
        const int length = lead < 0x80 ? 1 : (lead & 0xE0) == 0xC0 ? 2 : (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF8) == 0xF0 ? 4 : 0;
        CharCode code = length == 1 ? lead : length == 2 ? (lead & 0x1Fu) : length == 3 ? (lead & 0x0Fu) : (lead & 0x07u);
        for (int k = 1; k < length; k++) {
            const u8 next = GetChar< u8 >(k);
            if ((next & 0xC0) != 0x80) {
                StepStrm< u8 >();
                return 0xFFFD;
            }
            code = (code << 6) | (next & 0x3Fu);
        }
        if (length == 0) {
            StepStrm< u8 >();
            return 0xFFFD;
        }
        StepStrm< u8 >(length);
        return code;
    }

    CharCode CharStrmReader::ReadNextCharUTF16() {
        const CharCode unit = GetChar< u16 >();
        if (unit >= 0xD800 && unit < 0xDC00) {
            const CharCode low = GetChar< u16 >(1);
            if (low >= 0xDC00 && low < 0xE000) {
                StepStrm< u16 >(2);
                return 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
            }
        }
        StepStrm< u16 >();
        return unit;
    }

    CharCode CharStrmReader::ReadNextCharCP1252() {
        const CharCode code = GetChar< u8 >();
        StepStrm< u8 >();
        return code;
    }

    CharCode CharStrmReader::ReadNextCharSJIS() {
        CharCode code;

        if (IsSJISLeadByte(GetChar< u8 >())) {
            code = (static_cast< CharCode >(GetChar< u8 >(0)) << 8) | GetChar< u8 >(1);
            StepStrm< u8 >(2);
        } else {
            code = GetChar< u8 >();
            StepStrm< u8 >();
        }

        return code;
    }
}  // namespace Ui
