#pragma once

#include "Game/Util/TextRuns.hpp"

// The matching of a mod's text replacements (LumaCore's game service, luma_game.h) on a text in runs: which words are
// replaced, and the text that results, item by item. Words only: a tag is passed on as it is, a match lies inside one
// text run (it never spans a tag), and a ruby's base characters are never changed. Header only, for the tests
// (native/tests/text_replace_tests.cpp); the rules and the kept results are NebulaTextReplace's.
namespace TextReplaceMatch {
    // A replacement's most code points, a target's and a result's.
    static const u32 cWordMost = 96;

    enum RuleFlags {
        Rule_MatchCase = 1,   // the target's own capitals only (and the replacement as written)
        Rule_AnyPart = 2,     // also inside a word
        Rule_PlayerName = 4,  // the target is every form of the player's names; mTarget is not read
    };

    struct Rule {
        u32 mFlags;
        u32 mTargetNum;
        u32 mTextNum;
        char32_t mTarget[cWordMost];
        char32_t mText[cWordMost];
    };

    // The player's names as the game's languages and the translations write them.
    struct PlayerName {
        const char32_t* mName;
        bool mLatin;  // the game draws it out ("Maaario") and German adds an s ("Luigis")
    };
    static const PlayerName cPlayerNames[] = {
        {U"Mario", true},   {U"Luigi", true},   {U"マリオ", false}, {U"ルイージ", false}, {U"마리오", false}, {U"루이지", false},
        {U"马力欧", false}, {U"马里奥", false}, {U"瑪利歐", false}, {U"瑪莉歐", false},   {U"路易吉", false}, {U"路易基", false},
    };

    // Capitals and small letters of the Latin, Greek and Cyrillic alphabets.
    inline char32_t toUpper(char32_t c) {
        if ((c >= U'a' && c <= U'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7) || (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) ||
            (c >= 0x430 && c <= 0x44F)) {
            return c - 0x20;
        }
        if (c >= 0x450 && c <= 0x45F) {
            return c - 0x50;
        }
        if (c == 0xFF) {
            return 0x178;
        }
        // Latin Extended-A: capitals and small letters in pairs.
        if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) {
            return c & ~static_cast< char32_t >(1);
        }
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) {
            return (c & 1) != 0 ? c : c - 1;
        }
        return c;
    }

    inline char32_t toLower(char32_t c) {
        if ((c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) ||
            (c >= 0x410 && c <= 0x42F)) {
            return c + 0x20;
        }
        if (c >= 0x400 && c <= 0x40F) {
            return c + 0x50;
        }
        if (c == 0x178) {
            return 0xFF;
        }
        if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) {
            return c | 1;
        }
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) {
            return (c & 1) != 0 ? c + 1 : c;
        }
        return c;
    }

    // What a character writes a word in.
    enum Script { Script_None, Script_Alpha, Script_Digit, Script_Katakana, Script_Hiragana, Script_Han, Script_Hangul };

    inline Script scriptOf(char32_t c) {
        if (c < 0x80) {
            return (c >= U'0' && c <= U'9')                                  ? Script_Digit
                   : ((c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z')) ? Script_Alpha
                                                                            : Script_None;
        }
        if (c < 0xC0) {
            return c == 0xAA || c == 0xB5 || c == 0xBA ? Script_Alpha : Script_None;
        }
        if (c < 0x2000) {
            if (c == 0xD7 || c == 0xF7 || c == 0x37E || c == 0x387 || (c >= 0x55A && c <= 0x55F) || c == 0x589 || c == 0x58A ||
                c == 0x5BE || c == 0x5C0 || c == 0x5C3 || c == 0x5F3 || c == 0x5F4 || (c >= 0x600 && c <= 0x60F) || c == 0x61B ||
                (c >= 0x61D && c <= 0x61F) || (c >= 0x66A && c <= 0x66D) || c == 0x6D4 || c == 0x964 || c == 0x965 || c == 0xE4F) {
                return Script_None;
            }
            if ((c >= 0x660 && c <= 0x669) || (c >= 0x6F0 && c <= 0x6F9)) {
                return Script_Digit;
            }
            return c >= 0x1100 && c <= 0x11FF ? Script_Hangul : Script_Alpha;
        }
        if ((c >= 0x3041 && c <= 0x309F)) {
            return Script_Hiragana;
        }
        if ((c >= 0x30A1 && c <= 0x30FA) || (c >= 0x30FC && c <= 0x30FF) || (c >= 0x31F0 && c <= 0x31FF) || (c >= 0xFF66 && c <= 0xFF9F)) {
            return Script_Katakana;
        }
        if ((c >= 0x3130 && c <= 0x318F) || (c >= 0xAC00 && c <= 0xD7A3)) {
            return Script_Hangul;
        }
        if (c == 0x3005 || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) ||
            (c >= 0x20000 && c <= 0x3FFFF)) {
            return Script_Han;
        }
        if (c >= 0xFF10 && c <= 0xFF19) {
            return Script_Digit;
        }
        if ((c >= 0xFF21 && c <= 0xFF3A) || (c >= 0xFF41 && c <= 0xFF5A) || (c >= 0x2C00 && c <= 0x2DFF) || (c >= 0xA000 && c <= 0xABFF) ||
            (c >= 0xFB00 && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFC)) {
            return Script_Alpha;
        }
        return Script_None;
    }

    // Whether two neighbouring characters are letters of one word. Chinese characters (and kanji) are written with no
    // space between words, so they never hold a match back.
    inline bool joins(char32_t a, char32_t b) {
        const Script sa = scriptOf(a);
        const Script sb = scriptOf(b);
        if (sa == Script_None || sb == Script_None || sa == Script_Han || sb == Script_Han) {
            return false;
        }
        if (sa == Script_Digit || sb == Script_Digit) {
            const Script other = sa == Script_Digit ? sb : sa;
            return other == Script_Digit || other == Script_Alpha;
        }
        return sa == sb;
    }

    // Korean writes a name's particle and title onto it ("마리오의", "마리오님께"): whether the Hangul that follows a
    // match, num characters of it, is made of those alone.
    inline bool isKoreanParticles(const char32_t* p, u32 num) {
        static const char32_t* const cParticles[] = {
            U"씨",   U"님",     U"군",     U"양",     U"의",     U"가",   U"이",     U"은",     U"는",     U"을",     U"를",   U"와",
            U"과",   U"랑",     U"이랑",   U"도",     U"만",     U"야",   U"아",     U"여",     U"이여",   U"에",     U"에게", U"에게서",
            U"에서", U"께",     U"께서",   U"한테",   U"한테서", U"로",   U"으로",   U"부터",   U"까지",   U"처럼",   U"보다", U"같이",
            U"마저", U"조차",   U"밖에",   U"뿐",     U"들",     U"하고", U"이다",   U"다",     U"였다",   U"였어",   U"야말로",
            U"이야", U"이에요", U"예요",   U"입니다", U"이네",   U"네",   U"군요",   U"였군요", U"이었군", U"라면",   U"라고", U"이라고",
        };
        if (num == 0) {
            return true;
        }
        if (num > 12) {
            return false;
        }
        for (const char32_t* pParticle : cParticles) {
            u32 n = 0;
            while (pParticle[n] != 0 && n < num && p[n] == pParticle[n]) {
                n++;
            }
            if (pParticle[n] == 0 && isKoreanParticles(p + n, num - n)) {
                return true;
            }
        }
        return false;
    }

    // Tags that change nothing about which word a letter belongs to: colour and ruby, letter size, sound, display.
    inline bool isStyleTag(u8 group) {
        return group == 255 || group == 4 || group == 2 || group == 1;
    }

    class Matcher {
    public:
        // The rules in the order they are tried: at each place the first that matches there is taken.
        Matcher(const Rule* const* ppRules, u32 ruleNum) : mRules(ppRules), mRuleNum(ruleNum) {
        }

        // rText with its words replaced, item by item into rSink: rSink.code(c) for a character, rSink.tag(record) for
        // a tag of rText. Returns the number of replacements (0: the sink got the text as it is).
        template < class Sink >
        u32 run(const TextRuns& rText, Sink& rSink) {
            u32 replaced = 0;
            mHistoryNum = 0;
            u32 ruby = 0;  // a ruby's base characters still to come
            for (u32 r = 0; r < rText.mRunNum; r++) {
                const MessageRun& rRun = rText.mRuns[r];
                if (rRun.mKind != MessageRunKind_Text) {
                    const MessageTagRecord& rTag = rText.getTag(rRun);
                    if (rTag.mGroup == 255 && rTag.mTag == 2 && rTag.mParamNum != 0) {
                        ruby = rText.getParams(rTag)[0] >> 8;
                    } else if (!isStyleTag(rTag.mGroup)) {
                        push(U' ');
                    }
                    rSink.tag(rTag);
                    continue;
                }
                const char32_t* const p = rText.getText(rRun);
                const u32 num = rRun.mCount;
                for (u32 i = 0; i < num;) {
                    const char32_t* pText = nullptr;
                    u32 textNum = 0;
                    u32 length = 0;
                    const Rule* pRule = nullptr;
                    if (ruby == 0) {
                        for (u32 k = 0; k < mRuleNum && length == 0; k++) {
                            pRule = mRules[k];
                            length = (pRule->mFlags & Rule_PlayerName) != 0 ? matchName(*pRule, rText, r, i, &pText, &textNum)
                                                                            : matchWord(*pRule, rText, r, i, &pText, &textNum);
                        }
                    }
                    if (length == 0) {
                        rSink.code(p[i]);
                        push(p[i]);
                        ruby -= ruby != 0 ? 1 : 0;
                        i++;
                        continue;
                    }
                    // The matched span's line break, if it has one, is kept: at the replacement's first space, else
                    // after it.
                    bool broken = false;
                    for (u32 k = 0; k < length; k++) {
                        broken = broken || p[i + k] == U'\n';
                    }
                    for (u32 k = 0; k < textNum; k++) {
                        const bool here = broken && pText[k] == U' ';
                        rSink.code(here ? U'\n' : pText[k]);
                        broken = broken && !here;
                    }
                    for (u32 k = 0; k < length; k++) {
                        push(p[i + k]);
                    }
                    i += length;
                    if (broken) {
                        rSink.code(U'\n');
                        if (i < num && p[i] == U' ') {
                            i++;
                        }
                    }
                    replaced++;
                }
            }
            return replaced;
        }

    private:
        static const u32 cHistory = 8;

        void push(char32_t c) {
            mHistory[mHistoryNum % cHistory] = c;
            mHistoryNum++;
        }
        // The k-th character before the place (0: the last), 0 when there is none.
        char32_t before(u32 k) const {
            return k < cHistory && k < mHistoryNum ? mHistory[(mHistoryNum - 1 - k) % cHistory] : 0;
        }

        // The character after (run r, place i) across style tags, 0 at the text's end, a space for any other tag.
        static char32_t after(const TextRuns& rText, u32 r, u32 i) {
            for (; r < rText.mRunNum; r++, i = 0) {
                const MessageRun& rRun = rText.mRuns[r];
                if (rRun.mKind == MessageRunKind_Text) {
                    if (i < rRun.mCount) {
                        return rText.getText(rRun)[i];
                    }
                } else if (!isStyleTag(rText.getTag(rRun).mGroup)) {
                    return U' ';
                }
            }
            return 0;
        }

        // Whether the match [i, i + length) of run r stands as a word of its own.
        bool isWord(const TextRuns& rText, u32 r, u32 i, u32 length) const {
            const MessageRun& rRun = rText.mRuns[r];
            const char32_t* const p = rText.getText(rRun);
            const char32_t first = p[i];
            const char32_t last = p[i + length - 1];
            if (joins(before(0), first)) {
                return false;
            }
            if (scriptOf(last) == Script_Hangul) {
                u32 n = i + length;
                while (n < rRun.mCount && scriptOf(p[n]) == Script_Hangul) {
                    n++;
                }
                return isKoreanParticles(p + i + length, n - i - length);
            }
            return !joins(last, after(rText, r, i + length));
        }

        static bool isSameSpace(char32_t c) {
            return c == U' ' || c == U'\n' || c == 0xA0 || c == 0x3000;
        }

        // The replacement in the matched word's capitals: all capitals stay all capitals, a first capital stays one.
        void recase(const Rule& rRule, const char32_t* p, u32 length) {
            u32 cased = 0;
            bool allUpper = true;
            for (u32 k = 0; k < length; k++) {
                const bool lower = toUpper(p[k]) != p[k];
                const bool upper = toLower(p[k]) != p[k];
                cased += lower || upper ? 1 : 0;
                allUpper = allUpper && !lower;
            }
            for (u32 k = 0; k < rRule.mTextNum; k++) {
                mOut[k] = cased >= 2 && allUpper ? toUpper(rRule.mText[k]) : rRule.mText[k];
            }
            if (rRule.mTextNum != 0 && toLower(p[0]) != p[0]) {
                mOut[0] = toUpper(mOut[0]);
            }
        }

        u32 matchWord(const Rule& rRule, const TextRuns& rText, u32 r, u32 i, const char32_t** ppText, u32* pTextNum) {
            const MessageRun& rRun = rText.mRuns[r];
            const char32_t* const p = rText.getText(rRun);
            const u32 length = rRule.mTargetNum;
            if (length == 0 || length > rRun.mCount - i) {
                return 0;
            }
            const bool exact = (rRule.mFlags & Rule_MatchCase) != 0;
            for (u32 k = 0; k < length; k++) {
                const char32_t a = p[i + k];
                const char32_t b = rRule.mTarget[k];
                if (a != b && !(b == U' ' && isSameSpace(a)) && (exact || toLower(a) != toLower(b))) {
                    return 0;
                }
            }
            if ((rRule.mFlags & Rule_AnyPart) == 0 && !isWord(rText, r, i, length)) {
                return 0;
            }
            if (exact) {
                *ppText = rRule.mText;
            } else {
                recase(rRule, p + i, length);
                *ppText = mOut;
            }
            *pTextNum = rRule.mTextNum;
            return length;
        }

        // Whether the text before the place ends in "Super" (and a space or line break, if any): the title "Super Mario
        // Galaxy" and its kin keep their names.
        bool isAfterSuper() const {
            static const char32_t* const cSuper[] = {U"super", U"スーパー", U"슈퍼", U"超级", U"超級"};
            const u32 skip = isSameSpace(before(0)) ? 1 : 0;
            for (const char32_t* pWord : cSuper) {
                u32 n = 0;
                while (pWord[n] != 0) {
                    n++;
                }
                u32 k = 0;
                while (k < n && toLower(before(skip + n - 1 - k)) == pWord[k]) {
                    k++;
                }
                if (k == n && !joins(before(skip + n), before(skip + n - 1))) {
                    return true;
                }
            }
            return false;
        }

        // Whether "Galaxy" follows the place (after a space or line break, if any): the title "Mario Galaxy" keeps its name.
        static bool isBeforeGalaxy(const TextRuns& rText, u32 r, u32 i) {
            static const char32_t* const cGalaxy[] = {U"galaxy", U"갤럭시", U"银河", U"銀河", U"ギャラクシー"};
            const u32 skip = isSameSpace(after(rText, r, i)) ? 1 : 0;
            for (const char32_t* pWord : cGalaxy) {
                u32 k = 0;
                while (pWord[k] != 0 && toLower(after(rText, r, i + skip + k)) == pWord[k]) {
                    k++;
                }
                if (pWord[k] == 0) {
                    return true;
                }
            }
            return false;
        }

        u32 matchName(const Rule& rRule, const TextRuns& rText, u32 r, u32 i, const char32_t** ppText, u32* pTextNum) {
            const MessageRun& rRun = rText.mRuns[r];
            const char32_t* const p = rText.getText(rRun);
            const u32 num = rRun.mCount;
            for (const PlayerName& rName : cPlayerNames) {
                u32 at = i;
                u32 extra = 0;
                u32 k = 0;
                for (; rName.mName[k] != 0; k++) {
                    if (at >= num || toLower(p[at]) != toLower(rName.mName[k])) {
                        break;
                    }
                    at++;
                    // A letter drawn out ("Luiiiigiii"), the capital first letter aside.
                    while (rName.mLatin && k != 0 && at < num && toLower(p[at]) == toLower(rName.mName[k]) &&
                           toLower(rName.mName[k + 1]) != toLower(rName.mName[k])) {
                        at++;
                        extra++;
                    }
                }
                if (rName.mName[k] != 0 || isAfterSuper() || isBeforeGalaxy(rText, r, at)) {
                    continue;
                }
                const u32 length = at - i;
                // German's genitive: "Luigis".
                const bool genitive = rName.mLatin && at < num && p[at] == U's' && !joins(p[at], after(rText, r, at + 1));
                const u32 whole = length + (genitive ? 1 : 0);
                if (!isWord(rText, r, i, whole)) {
                    continue;
                }
                recase(rRule, p + i, length);
                u32 outNum = rRule.mTextNum;
                stretch(&outNum, extra);
                if (genitive && outNum + 1 < cWordMost * 2 && outNum != 0) {
                    const char32_t end = toLower(mOut[outNum - 1]);
                    mOut[outNum++] = end == U's' || end == U'x' || end == U'z' || end == 0xDF ? U'\'' : U's';
                }
                *ppText = mOut;
                *pTextNum = outNum;
                return whole;
            }
            return 0;
        }

        // The game draws a name out ("Maaario"): the replacement's first vowel is drawn out as far (its last letter
        // when it has none).
        void stretch(u32* pNum, u32 extra) {
            u32 num = *pNum;
            if (extra == 0 || num == 0) {
                return;
            }
            extra = extra < 16 ? extra : 16;
            u32 at = num - 1;
            for (u32 k = 0; k < num; k++) {
                const char32_t c = toLower(mOut[k]);
                if (c == U'a' || c == U'e' || c == U'i' || c == U'o' || c == U'u' || c == U'y') {
                    at = k;
                    break;
                }
            }
            for (u32 k = num; k-- > at + 1;) {
                mOut[k + extra] = mOut[k];
            }
            const char32_t c = toUpper(mOut[at]) == mOut[at] && at + 1 < num && toLower(mOut[at + 1]) == mOut[at + 1] ? toLower(mOut[at]) : mOut[at];
            for (u32 k = 1; k <= extra; k++) {
                mOut[at + k] = c;
            }
            *pNum = num + extra;
        }

        const Rule* const* mRules;
        u32 mRuleNum;
        char32_t mHistory[cHistory] = {};
        u32 mHistoryNum = 0;
        char32_t mOut[cWordMost * 2] = {};
    };
}  // namespace TextReplaceMatch
