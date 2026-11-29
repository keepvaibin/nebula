#pragma once


#include <NebulaGpu.h>
#include <nebula_math.h>

namespace Ui {
    // A character: its code point (any of U+0000 to U+10FFFF; a lone surrogate keeps its value).
    typedef u32 CharCode;

    // Reads a text in the encoding of its font a character at a time.
    class CharStrmReader {
    public:
        CharStrmReader(const CharStrmReader& rhs) : mCharStrm(rhs.mCharStrm), mReadFunc(rhs.mReadFunc) {
        }

        typedef CharCode (CharStrmReader::*ReadNextCharFunc)();

        explicit CharStrmReader(ReadNextCharFunc func) : mCharStrm(NULL), mReadFunc(func) {
        }

        template < typename CharType >
        CharType GetChar(int offset = 0) const {
            const CharType* charStrm = reinterpret_cast< const CharType* >(mCharStrm);
            return *(charStrm + offset);
        }

        template < typename CharType >
        void StepStrm(int step = 1) {
            const CharType*& charStrm = reinterpret_cast< const CharType*& >(mCharStrm);
            charStrm += step;
        }

        void Set(const char* stream) {
            mCharStrm = stream;
        }

        void Set(const char16_t* stream) {
            mCharStrm = stream;
        }

        CharCode Next() {
            return (this->*mReadFunc)();
        }

        const void* GetCurrentPos() const {
            return mCharStrm;
        }

        // UTF-8 of up to four bytes; UTF-16 with a surrogate pair read as one code point; CP1252 and Shift-JIS as the
        // codes their fonts map (a byte, or a Shift-JIS lead byte and the next).
        CharCode ReadNextCharUTF8();
        CharCode ReadNextCharUTF16();
        CharCode ReadNextCharCP1252();
        CharCode ReadNextCharSJIS();

        const void* mCharStrm;
        const ReadNextCharFunc mReadFunc;
    };
}  // namespace Ui
