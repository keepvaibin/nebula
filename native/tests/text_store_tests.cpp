// The kept results of a mod's text replacements (Game/System/NebulaTextReplace.hpp): a message's result stands only
// while its source says the same, however its memory is used again, and a long play that changes a replacement holds
// no more than one scene's results.
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaTextReplace.hpp"
#include "Game/Util/StringUtil.hpp"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

// The tables NebulaArena::destroy tells; none here has a scene.
namespace lumacore {
void released(const void*, const void*) {
}
}
namespace luma {
namespace viewport {
void released(const void*, const void*) {
}
}  // namespace viewport
}  // namespace luma
namespace luma {
namespace display {
void released(const void*, const void*) {
}
}  // namespace display
}  // namespace luma
namespace luma {
namespace mii {
void released(const void*, const void*) {
}
}  // namespace mii
}  // namespace luma
namespace luma {
namespace content {
namespace fx {
void released(const void*, const void*) {
}
}
}
}
namespace luma {
namespace content {
namespace model {
void released(const void*, const void*) {
}
}
}
}
namespace luma {
namespace draw {
void released(const void*, const void*) {
}
}
}
namespace luma {
namespace draw {
namespace inst {
void released(const void*, const void*) {
}
}
}
}
namespace luma {
namespace draw {
namespace view {
void released(const void*, const void*) {
}
}
}
}
namespace luma {
namespace ui {
void released(const void*, const void*) {
}
}
}
namespace luma {
namespace anim {
void released(const void*, const void*) {
}
}
}
namespace luma {
namespace player {
void released(const void*, const void*) {
}
}
}
namespace luma {
namespace weak {
void released(const void*, const void*) {
}
void freed(const void*) {
}
}
}
namespace RenderTexture {
void forget(uintptr_t, uintptr_t) {
}
}
// MR::getPlainText's, in TextRunBuffer.cpp beside what the results use; not called here.
namespace MR {
char16_t* Text16::room(u32) {
    return nullptr;
}
}
namespace GameAssets {
void unloadArena(const NebulaArena*) {
}
}

namespace {
    int sFailed = 0;

    void expect(bool ok, const char* pWhat) {
        if (!ok) {
            printf("FAIL %s\n", pWhat);
            sFailed++;
        }
    }

    // A message at one address for the whole test, its words written anew as a reused buffer is.
    char32_t sCodes[64];
    MessageRun sRuns[2];
    MessageTagRecord sTags[1];
    u16 sParams[1];

    TextRuns plain(const char32_t* pWords) {
        u32 num = 0;
        while (pWords[num] != 0) {
            sCodes[num] = pWords[num];
            num++;
        }
        sRuns[0] = MessageRun{MessageRunKind_Text, 0, num};
        return TextRuns{sRuns, 1, sCodes, sTags, sParams, nullptr};
    }

    bool says(const TextRuns& rText, const char32_t* pWords) {
        u32 at = 0;
        for (u32 r = 0; r < rText.mRunNum; r++) {
            if (rText.mRuns[r].mKind != MessageRunKind_Text) {
                continue;
            }
            for (u32 i = 0; i < rText.mRuns[r].mCount; i++, at++) {
                if (pWords[at] == 0 || rText.getText(rText.mRuns[r])[i] != pWords[at]) {
                    return false;
                }
            }
        }
        return pWords[at] == 0;
    }

    TextReplaceMatch::Rule word(const char32_t* pTarget, const char32_t* pText) {
        TextReplaceMatch::Rule rule = {};
        while (pTarget[rule.mTargetNum] != 0) {
            rule.mTarget[rule.mTargetNum] = pTarget[rule.mTargetNum];
            rule.mTargetNum++;
        }
        while (pText[rule.mTextNum] != 0) {
            rule.mText[rule.mTextNum] = pText[rule.mTextNum];
            rule.mTextNum++;
        }
        return rule;
    }

    u64 inUse() {
        NebulaArena::Use use[4];
        const s32 num = NebulaArena::getUses(use, 4);
        u64 bytes = 0;
        for (s32 i = 0; i < num && i < 4; i++) {
            bytes += use[i].mInUse;
        }
        return bytes;
    }
}  // namespace

int main() {
    NebulaArena::create(nullptr);
    static int sOwner;
    static TextReplaceMatch::Rule sRule;
    sRule = word(U"Toad", U"Pumpkin");
    NebulaTextReplace::add(&sOwner, 0, sRule);

    expect(says(NebulaTextReplace::shown(plain(U"Toad here")), U"Pumpkin here"), "the first message");
    expect(says(NebulaTextReplace::shown(plain(U"Ask Toad")), U"Ask Pumpkin"), "another message at the same address");
    expect(says(NebulaTextReplace::shown(plain(U"Gone now")), U"Gone now"), "a message with no match at that address");
    expect(says(NebulaTextReplace::shown(plain(U"Toad here")), U"Pumpkin here"), "the first message again");

    // The same words with another tag between them: the result follows the tag too.
    const auto tagged = [](u16 param) {
        plain(U"Toad");
        sParams[0] = param;
        sTags[0] = MessageTagRecord{255, MessageTagString_Codes, 0, 0, 1, 0, 0};
        sRuns[1] = sRuns[0];
        sRuns[0] = MessageRun{MessageRunKind_Tag, 0, 1};
        return TextRuns{sRuns, 2, sCodes, sTags, sParams, nullptr};
    };
    TextRuns shown = NebulaTextReplace::shown(tagged(1));
    expect(shown.mRunNum == 2 && shown.getParams(shown.getTag(shown.mRuns[0]))[0] == 1, "a tag's parameter");
    shown = NebulaTextReplace::shown(tagged(2));
    expect(shown.mRunNum == 2 && shown.getParams(shown.getTag(shown.mRuns[0]))[0] == 2, "a tag's parameter changed in place");

    // An hour of a mod that gives the player another name every five seconds, the message shown after each change.
    static int sNamer;
    const auto hour = [](u32 round) {
        for (u32 n = 0; n < 720; n++) {
            const u32 k = round * 720 + n;
            const char32_t name[] = {U'P', static_cast< char32_t >(U'a' + k % 26), static_cast< char32_t >(U'a' + k / 26 % 26),
                                     static_cast< char32_t >(U'a' + k / 676 % 26)};
            NebulaTextReplace::setPlayerName(&sNamer, 1, name, 4);
            NebulaTextReplace::shown(plain(U"Mario, this way!"));
        }
        NebulaTextReplace::beginScene();
    };
    const s64 before = static_cast< s64 >(inUse());
    for (u32 n = 0; n < 720; n++) {
        const char32_t name[] = {U'P', static_cast< char32_t >(U'a' + n % 26), static_cast< char32_t >(U'a' + n / 26)};
        NebulaTextReplace::setPlayerName(&sNamer, 1, name, 3);
        NebulaTextReplace::shown(plain(U"Mario, this way!"));
    }
    const s64 held = static_cast< s64 >(inUse()) - before;
    NebulaTextReplace::beginScene();
    const s64 kept = static_cast< s64 >(inUse()) - before;
    hour(1);
    hour(2);
    const s64 later = static_cast< s64 >(inUse()) - before;
    printf("one message, 720 new names in one scene: %lld bytes held; at the next scene %lld; after two more such scenes %lld\n",
           static_cast< long long >(held), static_cast< long long >(kept),
           static_cast< long long >(later));
    expect(later <= kept, "a new scene lets the old results go");

    printf(sFailed == 0 ? "text store: all pass\n" : "%d failed\n", sFailed);
    return sFailed != 0;
}
