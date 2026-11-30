#pragma once

#include <NebulaGpu.h>
#include <nebula_math.h>
#include <cstdarg>

namespace MR {
    class FormattedName;

    // pParent/pChild.
    void addFilePrefix(FormattedName& rDst, const char* pChild, const char* pParent);

    class Text16;
}  // namespace MR

class TextRunBuffer;

namespace MR {
    // The date or time in the played language (its message with the numbers written in), added to pDst.
    void makeDateString(TextRunBuffer* pDst, s32 year, s32 month, s32 day);
    void makeTimeString(TextRunBuffer* pDst, s32 hour, s32 minute);
    // Minutes, seconds and centiseconds of a step count, added to pDst.
    void makeClearTimeString(TextRunBuffer* pDst, u32 frame);
    void makeMinuteAndSecondString(TextRunBuffer* pDst, u32 frame);
    void makeRaceBestTimeString(TextRunBuffer* pDst, int raceId);
    void makeRaceCurrentTimeString(TextRunBuffer* pDst);

    // A picture font code as a plain character at pDst, terminated; returns the terminator.
    char16_t* addPictureFontCode(char16_t* pDst, int code);

    void removeExtensionString(FormattedName& rDst, const char* pPath);
    const char* getBasename(const char* pPath);

    // At most num - 1 characters, always terminated.
    void copyString(char* pDst, const char* pSrc, u32 num);
    void copyString(char16_t* pDst, const char16_t* pSrc, u32 num);
    // num counts the terminator; returns the characters written without it (none, and no terminator, when num <= 0).
    int convertUTF16ToASCII(char* pDst, const char16_t* pSrc, s32 num);

    int strcasecmp(const char* pStr1, const char* pStr2);
    bool isEqualString(const char* pStr1, const char* pStr2);
    // Whether pStr starts with all of pPrefix.
    bool isEqualStringPrefix(const char* pStr, const char* pPrefix);
    bool isEqualStringCase(const char* pStr1, const char* pStr2);
    // Whether pStr contains pSubStr.
    bool isEqualSubString(const char* pStr, const char* pSubStr);
    // Whether pStr starts with pHead.
    bool isHeadString(const char* pStr, const char* pHead);
    bool hasStringSpace(const char* pStr);
    // Whether the last digitNum characters are digits.
    bool isDigitStringTail(const char* pStr, int digitNum);
    bool isExistString(const char* pStr, const char* const* ppStr, u32 strNum);
    bool isNullOrEmptyString(const char* pStr);

    // When pSrc contains pSubStr, the number at the start of pSrc; pDst is left as it is otherwise.
    void scan32(const char* pSrc, const char* pSubStr, s32* pDst);
    void scan16(const char* pSrc, const char* pSubStr, u16* pDst);
    void scan8(const char* pSrc, const char* pSubStr, u8* pDst);
    void scans16x4(const char* pSrc, const char* pSubStr, s16* pDst);

    // One copy of each distinct name for the process's life (in the root arena), for names held across scenes.
    const char* internName(const char* pName);

    // A string formatted to any length: up to 255 bytes in itself, longer in the current arena, freed with it.
    class FormattedName {
    public:
        FormattedName() : mText(mInline) {
            mInline[0] = '\0';
        }
        __attribute__((format(printf, 2, 3))) explicit FormattedName(const char* pFormat, ...);
        ~FormattedName();

        // Formats again; the arguments must not read this name.
        __attribute__((format(printf, 2, 3))) void format(const char* pFormat, ...);
        __attribute__((format(printf, 2, 0))) void vformat(const char* pFormat, va_list args);
        // Writable storage of `size` bytes for a caller that fills the text itself; the previous text is gone.
        char* room(u32 size);

        FormattedName(const FormattedName&) = delete;
        FormattedName& operator=(const FormattedName&) = delete;

        const char* c_str() const {
            return mText;
        }

    private:
        char* mText;
        char mInline[256];
    };

    // UTF-16 text with no length limit: 128 code units in itself, past that the heap.
    class Text16 {
    public:
        Text16() : mText(mInline), mRoom(cInline) {
            mInline[0] = u'\0';
        }
        ~Text16();

        Text16(const Text16&) = delete;
        Text16& operator=(const Text16&) = delete;

        // Writable storage of `units` code units, the terminator included; the previous text is gone.
        char16_t* room(u32 units);
        // Room for `units` code units in all, the first `used` kept.
        char16_t* grow(u32 used, u32 units);
        // The formatted text (MR::formatTextV's conversions), whole: the room grows until it fits.
        const char16_t* format(const char16_t* pFormat, va_list args);

        const char16_t* c_str() const {
            return mText;
        }

        char16_t* data() {
            return mText;
        }

        u32 capacity() const {
            return mRoom;
        }

    private:
        static const u32 cInline = 128;
        char16_t* mText;
        u32 mRoom;
        char16_t mInline[cInline];
    };

    // UTF-8 as the game's 16-bit text: past U+FFFF a surrogate pair; a sequence cut short, a stray continuation
    // byte, a longer form than its code needs, a code past Unicode or a surrogate's own code becomes U+FFFD. Writes
    // the text and its end to pDst (when not null); returns the code units it takes, its end included.
    u32 utf8ToText16(char16_t* pDst, const char* pSrc);
    // The whole UTF-8 text as rText's text.
    const char16_t* setTextFromUtf8(Text16& rText, const char* pSrc);
};  // namespace MR
