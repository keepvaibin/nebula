// SPDX-License-Identifier: GPL-3.0-only
// The matching of a mod's text replacements (Game/Util/TextReplaceMatch.hpp, LumaCore's game service): whole words in
// each script, the message's capitals, the mods' order, tags and ruby left as they are, and the player's names as the
// game's languages write them. Words are short forms and made sentences, none of the game's text.
//
// With --names it reads lines of UTF-8 from standard input ("\n" for a line break), shows the player's names as
// "Pico" and writes each changed line: for a sweep of a disc's own messages, which are not in the tree.
#include "Game/Util/TextReplaceMatch.hpp"

#include <stdio.h>
#include <string.h>
#include <deque>
#include <string>
#include <vector>

namespace {
    using TextReplaceMatch::Matcher;
    using TextReplaceMatch::Rule;

    int sFailures;

    // Kept here: a rule is past the stack frame a game build allows.
    std::deque< Rule > sRules;
    using Rules = std::vector< const Rule* >;

    const Rule* rule(const char32_t* pTarget, const char32_t* pText, u32 flags = 0) {
        sRules.emplace_back();
        Rule& out = sRules.back();
        out.mFlags = flags;
        for (; pTarget[out.mTargetNum] != 0; out.mTargetNum++) {
            out.mTarget[out.mTargetNum] = pTarget[out.mTargetNum];
        }
        for (; pText[out.mTextNum] != 0; out.mTextNum++) {
            out.mText[out.mTextNum] = pText[out.mTextNum];
        }
        return &out;
    }

    const Rule* names(const char32_t* pText) {
        return rule(U"", pText, TextReplaceMatch::Rule_PlayerName);
    }

    // A text in runs written as a string: "{g.t}" or "{g.t.p}" is a tag of group g, tag t and one parameter unit p.
    struct Text {
        std::vector< MessageRun > mRuns;
        std::vector< char32_t > mCodes;
        std::vector< MessageTagRecord > mTags;
        std::vector< u16 > mParams;

        explicit Text(const std::u32string& rText) {
            u32 first = 0;
            const auto endRun = [&]() {
                if (mCodes.size() > first) {
                    mRuns.push_back(MessageRun{MessageRunKind_Text, first, static_cast< u32 >(mCodes.size()) - first});
                }
                first = static_cast< u32 >(mCodes.size());
            };
            for (size_t i = 0; i < rText.size(); i++) {
                if (rText[i] != U'{') {
                    mCodes.push_back(rText[i]);
                    continue;
                }
                endRun();
                u32 value[3] = {};
                u32 num = 1;
                for (i++; rText[i] != U'}'; i++) {
                    if (rText[i] == U'.') {
                        num++;
                    } else {
                        value[num - 1] = value[num - 1] * 10 + (rText[i] - U'0');
                    }
                }
                MessageTagRecord tag = {};
                tag.mGroup = static_cast< u8 >(value[0]);
                tag.mTag = static_cast< u16 >(value[1]);
                if (num == 3) {
                    tag.mParam = static_cast< u32 >(mParams.size());
                    tag.mParamNum = 1;
                    mParams.push_back(static_cast< u16 >(value[2]));
                }
                mRuns.push_back(MessageRun{MessageRunKind_Tag, static_cast< u32 >(mTags.size()), 1});
                mTags.push_back(tag);
            }
            endRun();
        }

        TextRuns view() const {
            return TextRuns{mRuns.data(), static_cast< u32 >(mRuns.size()), mCodes.data(), mTags.data(), mParams.data(), nullptr};
        }
    };

    struct Sink {
        const u16* mParams;
        std::u32string mOut;
        void code(char32_t c) {
            mOut += c;
        }
        void tag(const MessageTagRecord& rTag) {
            std::string text = "{" + std::to_string(rTag.mGroup) + "." + std::to_string(rTag.mTag);
            if (rTag.mParamNum != 0) {
                text += "." + std::to_string(mParams[rTag.mParam]);
            }
            text += "}";
            mOut.append(text.begin(), text.end());
        }
    };

    std::u32string shown(const Rules& rRules, const std::u32string& rText, u32* pNum = nullptr) {
        const Text text(rText);
        Sink sink = {text.mParams.data(), {}};
        Matcher matcher(rRules.data(), static_cast< u32 >(rRules.size()));
        const u32 num = matcher.run(text.view(), sink);
        if (pNum != nullptr) {
            *pNum = num;
        }
        return sink.mOut;
    }

    std::string utf8(const std::u32string& rText) {
        std::string out;
        for (char32_t c : rText) {
            if (c == U'\n') {
                out += "\\n";
            } else if (c < 0x80) {
                out += static_cast< char >(c);
            } else if (c < 0x800) {
                out += static_cast< char >(0xC0 | (c >> 6));
                out += static_cast< char >(0x80 | (c & 63));
            } else if (c < 0x10000) {
                out += static_cast< char >(0xE0 | (c >> 12));
                out += static_cast< char >(0x80 | ((c >> 6) & 63));
                out += static_cast< char >(0x80 | (c & 63));
            } else {
                out += static_cast< char >(0xF0 | (c >> 18));
                out += static_cast< char >(0x80 | ((c >> 12) & 63));
                out += static_cast< char >(0x80 | ((c >> 6) & 63));
                out += static_cast< char >(0x80 | (c & 63));
            }
        }
        return out;
    }

    void is(const Rules& rRules, const std::u32string& rText, const std::u32string& rWant) {
        const std::u32string got = shown(rRules, rText);
        if (got != rWant) {
            printf("FAIL \"%s\" gave \"%s\", not \"%s\"\n", utf8(rText).c_str(), utf8(got).c_str(), utf8(rWant).c_str());
            sFailures++;
        }
    }

    void keeps(const Rules& rRules, const std::u32string& rText) {
        is(rRules, rText, rText);
    }

    void words() {
        const Rules coin = {rule(U"coin", U"gem")};
        is(coin, U"a coin, one Coin and a COIN!", U"a gem, one Gem and a GEM!");
        keeps(coin, U"coins, coinage, acoin, coin5, coiné");
        is(coin, U"coin-op (coin) coin's", U"gem-op (gem) gem's");
        keeps({rule(U"coin", U"gem", TextReplaceMatch::Rule_MatchCase)}, U"Coin COIN");
        is({rule(U"coin", U"Gem", TextReplaceMatch::Rule_MatchCase)}, U"coin", U"Gem");
        is({rule(U"coin", U"gem", TextReplaceMatch::Rule_AnyPart)}, U"Coins coinage", U"Gems gemage");
        is({rule(U"étoile", U"perle")}, U"Étoile ÉTOILE étoile", U"Perle PERLE perle");
        is({rule(U"звезда", U"луна")}, U"Звезда ЗВЕЗДА", U"Луна ЛУНА");
        // A target of two words, across a line break too, which is kept.
        is({rule(U"Star Bit", U"sugar drop")}, U"a Star\nBit and a star bit", U"a Sugar\ndrop and a sugar drop");
        is({rule(U"Star Bit", U"gem")}, U"a Star\nBit here", U"a Gem\nhere");
        // Order: the first rule that matches at a place; a replacement is never replaced again.
        is({rule(U"coin", U"gem"), rule(U"coin", U"nut"), rule(U"gem", U"rock")}, U"coin gem", U"gem rock");
        is({rule(U"Luma", U"Luma Luma")}, U"a Luma", U"a Luma Luma");
        u32 num = 0;
        shown(coin, U"coin coin x", &num);
        if (num != 2) {
            printf("FAIL the count of replacements: %u\n", static_cast< unsigned >(num));
            sFailures++;
        }
    }

    void scripts() {
        const Rules ja = {names(U"ピコ")};
        is(ja, U"マリオへ", U"ピコへ");
        is(ja, U"ルイージさんを救え！", U"ピコさんを救え！");
        is(ja, U"オン　マリオ", U"オン　ピコ");
        is(ja, U"マリオさ～～ん", U"ピコさ～～ん");
        keeps(ja, U"マリオギャラクシー");
        keeps(ja, U"スーパーマリオ");
        keeps(ja, U"スーパー マリオ");
        const Rules ko = {names(U"피코")};
        is(ko, U"마리오의 편지", U"피코의 편지");
        is(ko, U"마리오님께, 루이지야!", U"피코님께, 피코야!");
        is(ko, U"마리오", U"피코");
        keeps(ko, U"마리오카트");
        keeps(ko, U"슈퍼 마리오 갤럭시");
        const Rules zh = {names(U"皮可")};
        is(zh, U"和马力欧一起，路易吉在哪里", U"和皮可一起，皮可在哪里");
        is(zh, U"親愛的瑪利歐：", U"親愛的皮可：");
        keeps(zh, U"超级马力欧银河");
        keeps(zh, U"超級瑪利歐銀河");
        is({rule(U"星", U"月")}, U"星之碎片", U"月之碎片");
    }

    void playerNames() {
        const Rules pico = {names(U"Pico")};
        is(pico, U"Mario! MARIO and Luigi.", U"Pico! PICO and Pico.");
        is(pico, U"Luigi's Purple Coins, Mario's face", U"Pico's Purple Coins, Pico's face");
        // German's genitive.
        is(pico, U"Luigis Aufenthaltsort", U"Picos Aufenthaltsort");
        is({names(U"Max")}, U"Marios Haus", U"Max' Haus");
        // The game draws the name out.
        is(pico, U"Mr. Maaario", U"Mr. Piiico");
        is(pico, U"Mariooooo", U"Piiiiico");
        is(pico, U"Sr. Luiiiigiiii", U"Sr. Piiiiiiico");
        is(pico, U"Maaaaarioooo!", U"Piiiiiiiico!");
        keeps(pico, U"SUPER MARIO GALAXY");
        keeps(pico, U"Super Mario Galaxy");
        keeps(pico, U"Super\nLuigi Galaxy");
        keeps(pico, U"Marion, Luigino, marionette");
        keeps(pico, U"the Mario Galaxy Orchestra");
        is(pico, U"Mario, galaxy hero", U"Pico, galaxy hero");
        is(pico, U"Superb Mario", U"Superb Pico");
        is(pico, U"Mario² and Mario-Symbol", U"Pico² and Pico-Symbol");
    }

    void tags() {
        const Rules pico = {names(U"Pico"), rule(U"coin", U"gem")};
        // Colour tags and pictures stay where they are; the name between them is replaced.
        is(pico, U"Safe: {3.28} {255.0.512}Luigi {255.0.0}here", U"Safe: {3.28} {255.0.512}Pico {255.0.0}here");
        // A word is not made of two: a colour tag between the halves leaves both.
        keeps(pico, U"co{255.0.512}in");
        keeps(pico, U"Mar{1.0}io");
        // A colour tag does not end a word; a picture or a number does.
        keeps(pico, U"coin{255.0.0}s");
        is(pico, U"coin{3.11}s {6.1}coin", U"gem{3.11}s {6.1}gem");
        is(pico, U"{6.0}coin{255.0.0}!", U"{6.0}gem{255.0.0}!");
        // The player's own name is a tag of its own: nothing of it is text.
        keeps(pico, U"{5.0} here");
        // A ruby's base characters stay: the reading is over them. The count is in its first parameter's high byte.
        keeps({rule(U"手紙", U"本")}, U"{255.2.512}手紙と");
        is({rule(U"手紙", U"本")}, U"{255.2.256}お手紙", U"{255.2.256}お本");
        keeps({rule(U"紙と", U"本")}, U"{255.2.512}手紙と");
        is({rule(U"と", U"や")}, U"{255.2.512}手紙と", U"{255.2.512}手紙や");
    }

    int sweep() {
        const Rules pico = {names(U"Pico")};
        char line[8192];
        while (fgets(line, sizeof(line), stdin) != nullptr) {
            std::u32string text;
            const u8* p = reinterpret_cast< const u8* >(line);
            while (*p != 0 && *p != '\n' && *p != '\r') {
                u32 c = *p++;
                const u32 more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
                c &= more == 3 ? 7 : more == 2 ? 15 : more == 1 ? 31 : 127;
                for (u32 i = 0; i < more && *p != 0; i++) {
                    c = (c << 6) | (*p++ & 63);
                }
                if (c == '\\' && *p == 'n') {
                    c = '\n';
                    p++;
                }
                text += static_cast< char32_t >(c);
            }
            u32 num = 0;
            const std::u32string out = shown(pico, text, &num);
            if (num != 0) {
                printf("+%u %s\n", static_cast< unsigned >(num), utf8(out).c_str());
            } else {
                printf("= %s\n", utf8(text).c_str());
            }
        }
        return 0;
    }
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "--names") == 0) {
        return sweep();
    }
    words();
    scripts();
    playerNames();
    tags();
    if (sFailures != 0) {
        printf("%d failed\n", sFailures);
        return 1;
    }
    printf("text replacements: all pass\n");
    return 0;
}
